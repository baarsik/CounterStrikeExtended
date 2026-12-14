#pragma once

// Mixer quality processing shared by the software mixer and its native fixtures. Classic keeps the original
// mixer's output; High replaces its nearest-sample rate conversion, its 11 kHz to 22 kHz averaging and its hard
// output clipping with filtered equivalents. None of it depends on engine globals.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace cse::sound {

enum class MixQuality {
    Classic = 0,
    High = 1,
};

constexpr char MixQualityCvar[] = "snd_mixquality";
constexpr char DefaultMixQuality[] = "1";

// Only values of 1 and above select High, so NaN and stray fractions keep the original mixer.
inline MixQuality MixQualityFromCvar(float value) {
    constexpr float HighQualityValue = 1.0f;
    return value >= HighQualityValue ? MixQuality::High : MixQuality::Classic;
}

// Doubles the mixer's 11025 Hz paint rate. Each input tick produces the interpolated point halfway to the
// previous sample followed by the sample itself, the same order as the original averaging, delayed by
// TapsPerSide - 1 ticks (about 1 ms) so the filter can see the samples after the midpoint.
template <typename Pair, int MaxBlock>
class HalfbandUpsampler {
public:
    static constexpr int TapsPerSide = 12;
    static constexpr int HistoryLength = 2 * TapsPerSide - 1;
    static constexpr int DelayTicks = TapsPerSide - 1;
    // The same delay counted in output samples, which the 22 kHz layer needs to line up with this one.
    static constexpr int OutputDelaySamples = 2 * DelayTicks;

    void Reset() {
        scratch_.fill(Pair{});
    }

    // Writes 2 * count pairs. The output may alias the input.
    void Upsample(const Pair *input, int count, Pair *output) {
        count = (std::clamp)(count, 0, MaxBlock);
        std::copy(input, input + count, scratch_.begin() + HistoryLength);
        for (int tick = 0; tick < count; ++tick) {
            // The delayed sample this tick emits; the interpolated midpoint lies just before it.
            const int centre = tick + HistoryLength - DelayTicks;
            Pair midpoint;
            midpoint.left = Interpolate(centre, &Pair::left);
            midpoint.right = Interpolate(centre, &Pair::right);
            output[2 * tick] = midpoint;
            output[2 * tick + 1] = scratch_[centre];
        }
        KeepHistory(count);
    }

    // Keeps the history current while Classic averages instead, so switching back needs no warm-up.
    void Remember(const Pair *input, int count) {
        count = (std::clamp)(count, 0, MaxBlock);
        std::copy(input, input + count, scratch_.begin() + HistoryLength);
        KeepHistory(count);
    }

private:
    // Kaiser-windowed (beta 6) half-sample sinc taps in Q15, nearest first, each side summing to exactly one
    // half. At 11025 Hz they pass up to 4.5 kHz within 0.01 dB and hold images at least 61 dB down there; the
    // original two-point average loses 3.9 dB at 4.5 kHz and leaves images 9 dB down.
    static constexpr int CoefficientBits = 15;
    static constexpr std::array<std::int32_t, TapsPerSide> Coefficients = {
        20769, -6664, 3702, -2351, 1557, -1036, 676, -425, 253, -139, 67, -25,
    };

    int Interpolate(int centre, int Pair::*component) const {
        constexpr std::int64_t RoundingBias = std::int64_t{1} << (CoefficientBits - 1);
        std::int64_t sum = 0;
        for (int tap = 0; tap < TapsPerSide; ++tap) {
            const std::int64_t before = scratch_[centre - 1 - tap].*component;
            const std::int64_t after = scratch_[centre + tap].*component;
            sum += Coefficients[tap] * (before + after);
        }
        return static_cast<int>((sum + RoundingBias) >> CoefficientBits);
    }

    // The newest HistoryLength samples move to the front, ahead of the next block.
    void KeepHistory(int count) {
        std::copy(scratch_.begin() + count, scratch_.begin() + count + HistoryLength, scratch_.begin());
    }

    std::array<Pair, HistoryLength + MaxBlock> scratch_{};
};

// Fixed delay line, so sounds mixed straight at 22 kHz line up with the 11 kHz layer the upsampler delays.
template <typename Pair, int Delay, int MaxBlock>
class PairDelay {
public:
    void Reset() {
        scratch_.fill(Pair{});
    }

    // Replaces count pairs with the pairs Delay positions earlier in the stream.
    void Process(Pair *samples, int count) {
        count = (std::clamp)(count, 0, MaxBlock);
        std::copy(samples, samples + count, scratch_.begin() + Delay);
        std::copy(scratch_.begin(), scratch_.begin() + count, samples);
        std::copy(scratch_.begin() + count, scratch_.begin() + count + Delay, scratch_.begin());
    }

private:
    std::array<Pair, Delay + MaxBlock> scratch_{};
};

// Stereo-linked peak limiter for the final 16-bit transfer. Samples within the ceiling are returned unchanged; a
// peak above it lowers the gain at once so it lands on the ceiling, and the gain then recovers smoothly.
class PeakLimiter {
public:
    // 1 dB below full scale (32767 * 10^(-1/20)). The 22050 Hz output is converted to the device rate after the
    // engine, and that conversion overshoots between samples; with peaks at full scale it clipped there instead.
    static constexpr int Ceiling = 29204;
    // Long enough to avoid audible pumping on repeated gunfire, short enough to recover between shots.
    static constexpr double ReleaseSeconds = 0.1;
    static constexpr int DefaultSampleRate = 22050;

    PeakLimiter() {
        SetSampleRate(DefaultSampleRate);
    }

    void SetSampleRate(int sampleRate) {
        if (sampleRate <= 0 || sampleRate == sampleRate_) {
            return;
        }
        sampleRate_ = sampleRate;
        releaseStep_ = 1.0 - std::exp(-1.0 / (ReleaseSeconds * static_cast<double>(sampleRate)));
    }

    void Reset() {
        gain_ = 1.0;
    }

    double Gain() const {
        return gain_;
    }

    void Process(int &left, int &right) {
        // Below this distance from unity the gain moves no 16-bit sample, so snap back to the exact passthrough.
        constexpr double UnityTolerance = 1.0 / 65536.0;
        const double target = (std::min)(FittingGain(left), FittingGain(right));
        if (target < gain_) {
            gain_ = target;
        } else {
            gain_ += (target - gain_) * releaseStep_;
            if (1.0 - gain_ < UnityTolerance) {
                gain_ = 1.0;
            }
        }
        if (gain_ < 1.0) {
            left = static_cast<int>(std::lround(static_cast<double>(left) * gain_));
            right = static_cast<int>(std::lround(static_cast<double>(right) * gain_));
        }
    }

private:
    // The largest gain that keeps the sample within the ceiling.
    static double FittingGain(int sample) {
        if (sample > Ceiling) {
            return static_cast<double>(Ceiling) / sample;
        }
        if (sample < -Ceiling) {
            return static_cast<double>(-Ceiling) / sample;
        }
        return 1.0;
    }

    int sampleRate_ = 0;
    double releaseStep_ = 0.0;
    double gain_ = 1.0;
};

namespace detail {

constexpr int ResampleZeroCrossings = 16;
constexpr int ResampleTableSteps = 256;
// Kaiser beta for roughly 80 dB sidelobes.
constexpr double ResampleKaiserBeta = 8.0;

inline double BesselI0(double x) {
    constexpr int Terms = 40;
    double sum = 1.0;
    double term = 1.0;
    for (int index = 1; index < Terms; ++index) {
        const double half = x / (2.0 * index);
        term *= half * half;
        sum += term;
    }
    return sum;
}

using ResampleKernel = std::array<float, ResampleZeroCrossings * ResampleTableSteps + 2>;

// Windowed sinc sampled at ResampleTableSteps points per zero crossing, indexed by distance in cutoff periods.
inline const ResampleKernel &ResampleKernelTable() {
    static const ResampleKernel table = [] {
        constexpr double Pi = 3.14159265358979323846;
        ResampleKernel values{};
        const double windowScale = 1.0 / BesselI0(ResampleKaiserBeta);
        for (int index = 0; index < static_cast<int>(values.size()); ++index) {
            const double distance = static_cast<double>(index) / ResampleTableSteps;
            const double edge = distance / ResampleZeroCrossings;
            if (edge >= 1.0) {
                values[index] = 0.0f;
                continue;
            }
            const double window = BesselI0(ResampleKaiserBeta * std::sqrt(1.0 - edge * edge)) * windowScale;
            const double sinc = distance == 0.0 ? 1.0 : std::sin(Pi * distance) / (Pi * distance);
            values[index] = static_cast<float>(sinc * window);
        }
        return values;
    }();
    return table;
}

inline double ResampleKernelAt(double distance) {
    const ResampleKernel &table = ResampleKernelTable();
    const double position = distance * ResampleTableSteps;
    const int index = static_cast<int>(position);
    if (index + 1 >= static_cast<int>(table.size())) {
        return 0.0;
    }
    const double fraction = position - index;
    return table[index] + (table[index + 1] - table[index]) * fraction;
}

} // namespace detail

// Fraction of the lower Nyquist frequency the resampler keeps; the rest is the filter's transition band.
constexpr double ResamplePassband = 0.92;

// Band-limited conversion of mono samples at inputStep source samples per output sample. Past the end a looping
// sound (loopStart >= 0) continues from its loop start, otherwise it is silent. Before the start it is silent too,
// except for a sound that loops from its first sample: every pass through the loop replays those cached samples
// right after the loop end, so they are filtered as if the loop end preceded them.
inline void ResampleWindowedSinc(const float *input, int inputCount, int loopStart, double inputStep,
                                 std::int16_t *output, int outputCount) {
    if (inputCount <= 0 || inputStep <= 0.0) {
        std::fill(output, output + (std::max)(outputCount, 0), std::int16_t{0});
        return;
    }
    const bool loops = loopStart >= 0 && loopStart < inputCount;
    const int loopLength = inputCount - loopStart;
    const bool loopsFromStart = loops && loopStart == 0;
    const auto sampleAt = [&](long long index) -> double {
        if (index < 0) {
            if (!loopsFromStart) {
                return 0.0;
            }
            index = inputCount - 1 - (-index - 1) % inputCount;
        }
        if (index >= inputCount) {
            if (!loops) {
                return 0.0;
            }
            index = loopStart + (index - inputCount) % loopLength;
        }
        return input[index];
    };
    // Cutoff in cycles per input sample, and the kernel argument per input sample of distance.
    const double cutoff = 0.5 * ResamplePassband * (std::min)(1.0, 1.0 / inputStep);
    const double kernelScale = 2.0 * cutoff;
    const double halfWidth = detail::ResampleZeroCrossings / kernelScale;
    for (int index = 0; index < outputCount; ++index) {
        const double centre = static_cast<double>(index) * inputStep;
        const long long first = static_cast<long long>(std::ceil(centre - halfWidth));
        const long long last = static_cast<long long>(std::floor(centre + halfWidth));
        double weighted = 0.0;
        double weights = 0.0;
        for (long long source = first; source <= last; ++source) {
            const double weight = detail::ResampleKernelAt(std::fabs(centre - static_cast<double>(source)) *
                                                           kernelScale);
            weights += weight;
            weighted += weight * sampleAt(source);
        }
        const double value = weights > 0.0 ? weighted / weights : 0.0;
        output[index] = static_cast<std::int16_t>((std::clamp)(std::lround(value), static_cast<long>(INT16_MIN),
                                                             static_cast<long>(INT16_MAX)));
    }
}

// The engine settings that decide a cached sound's format.
struct MixSettings {
    // The mixer's paint rate (shm->speed); zero without an audio device.
    int mixRate = 0;
    // hisound: sounds at twice the paint rate are mixed at their own rate.
    bool hires = false;
    // loadas8bit: caches store 8-bit samples.
    bool narrow = false;
    MixQuality quality = MixQuality::Classic;
};

struct ResamplePlan {
    // Source samples per cached sample; 1 when the sound is cached at its own rate.
    float stepScale = 1.0f;
    int cacheRate = 0;
    int cacheWidth = 0;
    bool resampled = false;
    MixQuality quality = MixQuality::Classic;
};

// Classic converts every rate except the hires one to the paint rate. High keeps sounds above the paint rate at the
// hires rate when hisound allows it. Both keep the source sample width, because the mixer only moves mouths and
// applies sentence pitch and time compression to 8-bit sounds, unless loadas8bit narrows every cache.
inline ResamplePlan PlanResample(int inputRate, int inputWidth, const MixSettings &settings) {
    constexpr int HiresRateMultiple = 2;
    constexpr int NarrowWidth = 1;
    ResamplePlan plan;
    plan.quality = settings.quality;
    plan.cacheRate = inputRate;
    plan.cacheWidth = settings.narrow ? NarrowWidth : inputWidth;
    const int hiresRate = settings.mixRate * HiresRateMultiple;
    if (settings.mixRate <= 0 || inputRate == settings.mixRate || (inputRate == hiresRate && settings.hires)) {
        return plan;
    }
    plan.resampled = true;
    plan.cacheRate = settings.mixRate;
    if (settings.quality == MixQuality::High && settings.hires && inputRate > settings.mixRate) {
        plan.cacheRate = hiresRate;
    }
    plan.stepScale = static_cast<float>(inputRate) / static_cast<float>(plan.cacheRate);
    return plan;
}

// Whether two plans build the same cache. The quality only matters for sounds that are converted.
inline bool SameCacheFormat(const ResamplePlan &first, const ResamplePlan &second) {
    if (first.cacheRate != second.cacheRate || first.cacheWidth != second.cacheWidth ||
        first.resampled != second.resampled) {
        return false;
    }
    return !first.resampled || first.quality == second.quality;
}

// What a change of mixer settings does to a loaded sound's record.
enum class CachedSoundAction {
    // The cache already has the current format, or it is gone and the sound plays on from a reload.
    Keep,
    // The cache has an old format but a channel plays it; check again later.
    Wait,
    // Free the cache so the next use loads it in the current format, and drop the record.
    Free,
    // Drop the record: the cache is gone and nothing plays it.
    Forget,
};

// A playing sound keeps its record even when its cache was evicted, so a reload while it plays rebuilds the cache
// its channel's position was measured in.
inline CachedSoundAction ChooseCachedSoundAction(bool cached, bool playing, bool stale) {
    if (playing) {
        return stale ? CachedSoundAction::Wait : CachedSoundAction::Keep;
    }
    if (!cached) {
        return CachedSoundAction::Forget;
    }
    return stale ? CachedSoundAction::Free : CachedSoundAction::Keep;
}

// A sound reloaded while it plays keeps the quality it was converted under; anything else loads under the current one.
inline MixQuality QualityForLoad(MixQuality current, bool recorded, MixQuality recordedQuality, bool playing) {
    return recorded && playing ? recordedQuality : current;
}

// The mixer stops a channel when paint time reaches its last tick. For a cache above the paint rate (hires) it reads
// that tick as end + length / 2 - length, which is exact when the channel starts at the cache's first sample with
// end = time + length; for any other cache the last tick is end itself.
inline int LastPaintTick(int end, int rate, int length, int mixRate) {
    return rate > mixRate ? end + (length >> 1) - length : end;
}

// The end the mixer needs to stop a channel at lastTick.
inline int ChannelEndAt(int lastTick, int rate, int length, int mixRate) {
    return rate > mixRate ? lastTick - (length >> 1) + length : lastTick;
}

// The end that plays a cache from pos through its last sample, starting at tick time, as a loop restart needs. At the
// paint rate this is the original time + length - pos. A hires loop used that too, which the mixer read as ending at
// time + length / 2 - pos: a loop starting in the cache's second half then ended before it began and the paint loop
// restarted it forever without advancing.
inline int ChannelEndFor(int time, int pos, int length, int rate, int mixRate) {
    if (mixRate <= 0 || rate <= mixRate) {
        return time + length - pos;
    }
    const long long remaining = static_cast<long long>((std::max)(length - pos, 0)) * mixRate / rate;
    return ChannelEndAt(time + static_cast<int>(remaining), rate, length, mixRate);
}

// A sample position or count moved to a cache of another rate, within [0, limit].
inline long long ScaleSampleCount(long long value, int oldRate, int newRate, long long limit) {
    if (oldRate <= 0 || newRate <= 0) {
        return value;
    }
    const double scaled = static_cast<double>(value) * static_cast<double>(newRate) / static_cast<double>(oldRate);
    return (std::clamp)(std::llround(scaled), 0LL, (std::max)(limit, 0LL));
}

struct ChannelTiming {
    int pos = 0;
    int end = 0;
};

// Moves a playing channel onto a rebuilt cache of another rate or length, such as a hires cache rebuilt at the paint
// rate after hisound was turned off. The position scales with the rate and the time left stays the same, but never
// runs past the new cache's data.
inline ChannelTiming RescaleChannelTiming(ChannelTiming timing, int paintedTime, int mixRate, int oldRate,
                                          int oldLength, int newRate, int newLength) {
    if (mixRate <= 0 || oldRate <= 0 || newRate <= 0) {
        return timing;
    }
    newLength = (std::max)(newLength, 0);
    ChannelTiming result;
    result.pos = static_cast<int>(ScaleSampleCount(timing.pos, oldRate, newRate, newLength));
    const long long remainingTicks =
        (std::max)(LastPaintTick(timing.end, oldRate, oldLength, mixRate) - paintedTime, 0);
    const long long availableTicks = static_cast<long long>(newLength - result.pos) * mixRate / newRate;
    const int lastTick = paintedTime + static_cast<int>((std::min)(remainingTicks, availableTicks));
    result.end = ChannelEndAt(lastTick, newRate, newLength, mixRate);
    return result;
}

} // namespace cse::sound
