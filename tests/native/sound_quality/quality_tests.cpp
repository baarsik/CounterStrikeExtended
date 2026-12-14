#include "sound_quality.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace {
namespace snd = cse::sound;

struct Pair {
    int left;
    int right;
};

constexpr double Pi = 3.14159265358979323846;
constexpr int MixRate = 11025;
constexpr int HiresRate = 2 * MixRate;
constexpr int SourceRate = 44100;
constexpr int LowRate = 8000;
// The mixer's paint block, and an odd block size that crosses every history boundary differently.
constexpr int PaintBlock = 512;
constexpr int OddBlock = 37;
constexpr int ToneTicks = 4096;
constexpr int ToneAmplitude = 10000;
constexpr int LoudAmplitude = 60000;
// Tones well inside the 11 kHz mixer's band, near its top, and above the 11 kHz output's Nyquist frequency.
constexpr double MidTone = 1000.0;
constexpr double HighTone = 4000.0;
constexpr double FoldingTone = 15000.0;
constexpr double PassTone = 8000.0;
// Image rejection the half-band filter holds at 4 kHz, and what the original average gives there (about 11 dB).
constexpr double RequiredImageRejectionDb = 60.0;
constexpr double ClassicImageRejectionDb = 12.0;
constexpr double PassbandToleranceDb = 0.1;
constexpr double RequiredAliasRejectionDb = 60.0;
// Samples trimmed from each end of a resampled tone so the filter's start-up and tail are not measured.
constexpr int EdgeSamples = 64;
constexpr int ShortSound = 2000;

using Upsampler = snd::HalfbandUpsampler<Pair, PaintBlock>;

void Require(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "FAILED line %d: %s\n", line, expression);
        std::exit(1);
    }
}

#define REQUIRE(expression) Require(static_cast<bool>(expression), #expression, __LINE__)

double Decibels(double ratio) {
    return 20.0 * std::log10(ratio);
}

// Amplitude of one frequency in a sequence, by projection onto a complex exponential.
template <typename Sample>
double ToneAmplitudeOf(const std::vector<Sample> &samples, int first, int count, double frequency, double rate) {
    double real = 0.0;
    double imaginary = 0.0;
    for (int index = 0; index < count; ++index) {
        const double phase = 2.0 * Pi * frequency * index / rate;
        const double value = static_cast<double>(samples[first + index]);
        real += value * std::cos(phase);
        imaginary -= value * std::sin(phase);
    }
    return 2.0 * std::sqrt(real * real + imaginary * imaginary) / count;
}

std::vector<Pair> Tone(int count, double frequency, double rate, int amplitude) {
    std::vector<Pair> tone(count);
    for (int index = 0; index < count; ++index) {
        const int value = static_cast<int>(std::lround(amplitude * std::sin(2.0 * Pi * frequency * index / rate)));
        tone[index] = {value, -value};
    }
    return tone;
}

std::vector<Pair> UpsampleInBlocks(Upsampler &upsampler, const std::vector<Pair> &input, int block) {
    std::vector<Pair> output(input.size() * 2);
    for (std::size_t start = 0; start < input.size(); start += block) {
        const int count = static_cast<int>(std::min<std::size_t>(block, input.size() - start));
        upsampler.Upsample(&input[start], count, &output[start * 2]);
    }
    return output;
}

std::vector<int> Lefts(const std::vector<Pair> &pairs) {
    std::vector<int> values(pairs.size());
    for (std::size_t index = 0; index < pairs.size(); ++index) {
        values[index] = pairs[index].left;
    }
    return values;
}

void TestCvar() {
    REQUIRE(snd::MixQualityFromCvar(0.0f) == snd::MixQuality::Classic);
    REQUIRE(snd::MixQualityFromCvar(1.0f) == snd::MixQuality::High);
    REQUIRE(snd::MixQualityFromCvar(2.0f) == snd::MixQuality::High);
    REQUIRE(snd::MixQualityFromCvar(0.5f) == snd::MixQuality::Classic);
    REQUIRE(snd::MixQualityFromCvar(-1.0f) == snd::MixQuality::Classic);
    REQUIRE(snd::MixQualityFromCvar(std::numeric_limits<float>::quiet_NaN()) == snd::MixQuality::Classic);
    REQUIRE(snd::MixQualityFromCvar(static_cast<float>(std::atof(snd::DefaultMixQuality))) == snd::MixQuality::High);
}

// A constant level passes exactly, and every second output is the input delayed by DelayTicks.
void TestUpsamplerPassthrough() {
    constexpr int Level = 12345;
    Upsampler upsampler;
    const std::vector<Pair> constant(PaintBlock, Pair{Level, -Level});
    const std::vector<Pair> settled = UpsampleInBlocks(upsampler, constant, PaintBlock);
    for (int index = 2 * Upsampler::HistoryLength; index < 2 * PaintBlock; ++index) {
        REQUIRE(settled[index].left == Level && settled[index].right == -Level);
    }

    upsampler.Reset();
    const std::vector<Pair> tone = Tone(PaintBlock, MidTone, MixRate, ToneAmplitude);
    const std::vector<Pair> output = UpsampleInBlocks(upsampler, tone, PaintBlock);
    for (int tick = Upsampler::DelayTicks; tick < PaintBlock; ++tick) {
        const Pair sample = output[2 * tick + 1];
        const Pair expected = tone[tick - Upsampler::DelayTicks];
        REQUIRE(sample.left == expected.left && sample.right == expected.right);
    }
}

// Splitting the stream into other block sizes, or keeping history through Remember, changes nothing.
void TestUpsamplerBlocks() {
    const std::vector<Pair> tone = Tone(ToneTicks, HighTone, MixRate, ToneAmplitude);
    Upsampler whole;
    Upsampler odd;
    const std::vector<Pair> reference = UpsampleInBlocks(whole, tone, PaintBlock);
    const std::vector<Pair> split = UpsampleInBlocks(odd, tone, OddBlock);
    REQUIRE(Lefts(reference) == Lefts(split));

    Upsampler remembered;
    remembered.Remember(tone.data(), PaintBlock);
    std::vector<Pair> next(tone.begin() + PaintBlock, tone.begin() + 2 * PaintBlock);
    // In place, as the mixer does with its paint buffer.
    next.resize(2 * PaintBlock);
    remembered.Upsample(next.data(), PaintBlock, next.data());
    for (int index = 0; index < 2 * PaintBlock; ++index) {
        REQUIRE(next[index].left == reference[2 * PaintBlock + index].left);
        REQUIRE(next[index].right == reference[2 * PaintBlock + index].right);
    }
}

// A 4 kHz tone keeps its level and its 7025 Hz image falls by at least 60 dB, against about 11 dB before.
void TestUpsamplerImages() {
    const std::vector<Pair> tone = Tone(ToneTicks, HighTone, MixRate, ToneAmplitude);
    Upsampler upsampler;
    const std::vector<int> output = Lefts(UpsampleInBlocks(upsampler, tone, PaintBlock));
    const int first = 2 * Upsampler::HistoryLength;
    const int count = static_cast<int>(output.size()) - first;
    const double wanted = ToneAmplitudeOf(output, first, count, HighTone, HiresRate);
    const double image = ToneAmplitudeOf(output, first, count, MixRate - HighTone, HiresRate);
    REQUIRE(std::fabs(Decibels(wanted / ToneAmplitude)) < PassbandToleranceDb);
    REQUIRE(Decibels(wanted / image) > RequiredImageRejectionDb);

    std::vector<int> averaged(output.size());
    int previous = 0;
    for (int tick = 0; tick < ToneTicks; ++tick) {
        averaged[2 * tick] = (previous + tone[tick].left) >> 1;
        averaged[2 * tick + 1] = tone[tick].left;
        previous = tone[tick].left;
    }
    const double averagedWanted = ToneAmplitudeOf(averaged, first, count, HighTone, HiresRate);
    const double averagedImage = ToneAmplitudeOf(averaged, first, count, MixRate - HighTone, HiresRate);
    REQUIRE(Decibels(averagedWanted / averagedImage) < ClassicImageRejectionDb);
}

void TestLimiterPassthrough() {
    constexpr int Ceiling = snd::PeakLimiter::Ceiling;
    snd::PeakLimiter limiter;
    const int samples[] = {0, 1, -1, 12345, -12345, Ceiling, -Ceiling};
    for (const int sample : samples) {
        int left = sample;
        int right = sample;
        limiter.Process(left, right);
        REQUIRE(left == sample && right == sample);
    }
    REQUIRE(limiter.Gain() == 1.0);
}

// A peak lands exactly on the ceiling with both channels scaled alike, and nothing goes past it.
void TestLimiterPeaks() {
    constexpr int Ceiling = snd::PeakLimiter::Ceiling;
    snd::PeakLimiter limiter;
    int left = 2 * Ceiling;
    int right = Ceiling;
    limiter.Process(left, right);
    REQUIRE(left == Ceiling);
    REQUIRE(right == Ceiling / 2);

    limiter.Reset();
    left = 4 * INT16_MIN;
    right = 0;
    limiter.Process(left, right);
    REQUIRE(left == -Ceiling && right == 0);

    limiter.Reset();
    const std::vector<Pair> loud = Tone(ToneTicks, MidTone, HiresRate, LoudAmplitude);
    for (const Pair &pair : loud) {
        int loudLeft = pair.left;
        int loudRight = pair.right;
        limiter.Process(loudLeft, loudRight);
        REQUIRE(std::abs(loudLeft) <= Ceiling);
        REQUIRE(std::abs(loudRight) <= Ceiling);
    }
}

// After a peak the gain recovers by 1 - 1/e within one release time and returns to exactly one.
void TestLimiterRelease() {
    snd::PeakLimiter limiter;
    limiter.SetSampleRate(HiresRate);
    int left = 2 * snd::PeakLimiter::Ceiling;
    int right = 0;
    limiter.Process(left, right);
    const double reduced = limiter.Gain();
    REQUIRE(reduced < 0.51);
    const int releaseSamples = static_cast<int>(snd::PeakLimiter::ReleaseSeconds * HiresRate);
    for (int index = 0; index < releaseSamples; ++index) {
        int quietLeft = 0;
        int quietRight = 0;
        limiter.Process(quietLeft, quietRight);
    }
    constexpr double RecoveredShare = 1.0 - 0.36787944117144233;
    constexpr double ShareTolerance = 0.01;
    REQUIRE(std::fabs((limiter.Gain() - reduced) / (1.0 - reduced) - RecoveredShare) < ShareTolerance);
    for (int index = 0; index < HiresRate; ++index) {
        int quietLeft = 0;
        int quietRight = 0;
        limiter.Process(quietLeft, quietRight);
    }
    REQUIRE(limiter.Gain() == 1.0);
}

std::vector<float> SourceTone(int count, double frequency, double rate, double amplitude) {
    std::vector<float> tone(count);
    for (int index = 0; index < count; ++index) {
        tone[index] = static_cast<float>(amplitude * std::sin(2.0 * Pi * frequency * index / rate));
    }
    return tone;
}

std::vector<std::int16_t> Resample(const std::vector<float> &input, double fromRate, double toRate, int loopStart = -1,
                                   int outputCount = -1) {
    const double step = fromRate / toRate;
    if (outputCount < 0) {
        outputCount = static_cast<int>(input.size() / step);
    }
    std::vector<std::int16_t> output(outputCount);
    snd::ResampleWindowedSinc(input.data(), static_cast<int>(input.size()), loopStart, step, output.data(),
                              outputCount);
    return output;
}

// Downsampling 44.1 kHz keeps an in-band tone and removes what would fold back.
void TestResampleDown() {
    const std::vector<float> pass = SourceTone(SourceRate, PassTone, SourceRate, ToneAmplitude);
    const std::vector<std::int16_t> kept = Resample(pass, SourceRate, HiresRate);
    const int count = static_cast<int>(kept.size()) - 2 * EdgeSamples;
    const double keptLevel = ToneAmplitudeOf(kept, EdgeSamples, count, PassTone, HiresRate);
    REQUIRE(std::fabs(Decibels(keptLevel / ToneAmplitude)) < PassbandToleranceDb);

    // Nearest-sample decimation would play this 15 kHz tone at full level as 3975 Hz.
    const std::vector<float> folding = SourceTone(SourceRate, FoldingTone, SourceRate, ToneAmplitude);
    const std::vector<std::int16_t> removed = Resample(folding, SourceRate, MixRate);
    const int removedCount = static_cast<int>(removed.size()) - 2 * EdgeSamples;
    const double alias = ToneAmplitudeOf(removed, EdgeSamples, removedCount, SourceRate - 3 * MixRate, MixRate);
    REQUIRE(Decibels(ToneAmplitude / std::max(alias, 1.0e-9)) > RequiredAliasRejectionDb);
}

void TestResampleUp() {
    const std::vector<float> tone = SourceTone(LowRate, MidTone, LowRate, ToneAmplitude);
    const std::vector<std::int16_t> output = Resample(tone, LowRate, MixRate);
    const int count = static_cast<int>(output.size()) - 2 * EdgeSamples;
    const double level = ToneAmplitudeOf(output, EdgeSamples, count, MidTone, MixRate);
    REQUIRE(std::fabs(Decibels(level / ToneAmplitude)) < PassbandToleranceDb);
}

// A looping sound stays level across its end; a one-shot falls silent once the filter has passed its end.
void TestResampleEdges() {
    constexpr float Level = 8000.0f;
    constexpr int LevelTolerance = 2;
    const std::vector<float> constant(ShortSound, Level);
    const int outputCount = ShortSound / 2 + EdgeSamples;
    // A sound looping from its first sample replays its cached start after every loop end, so both edges of the
    // cache hold the level, including the samples the mixer plays right after jumping back.
    const std::vector<std::int16_t> looped = Resample(constant, SourceRate, HiresRate, 0, outputCount);
    for (int index = 0; index < outputCount; ++index) {
        REQUIRE(std::abs(looped[index] - static_cast<int>(Level)) <= LevelTolerance);
    }
    // A loop that starts later, and a one-shot, start from silence: their first samples play once.
    constexpr int LaterLoopStart = ShortSound / 2;
    const std::vector<std::int16_t> introLoop = Resample(constant, SourceRate, HiresRate, LaterLoopStart, outputCount);
    REQUIRE(introLoop[0] < static_cast<int>(Level) - LevelTolerance);
    REQUIRE(std::abs(introLoop[outputCount - 1] - static_cast<int>(Level)) <= LevelTolerance);
    const std::vector<std::int16_t> oneShot = Resample(constant, SourceRate, HiresRate, -1, outputCount);
    REQUIRE(oneShot[0] < static_cast<int>(Level) - LevelTolerance);
    REQUIRE(std::abs(oneShot[outputCount / 2] - static_cast<int>(Level)) <= LevelTolerance);
    REQUIRE(oneShot[outputCount - 1] == 0);

    std::vector<std::int16_t> untouched(4, 1);
    snd::ResampleWindowedSinc(nullptr, 0, -1, 1.0, untouched.data(), static_cast<int>(untouched.size()));
    REQUIRE(untouched == std::vector<std::int16_t>(4, 0));
}

// The hires layer's delay matches the upsampler's, so both layers keep the relative timing the original mixer gave
// them, whatever the block sizes. The upsampler emits tick T's own sample at 2T + 1 (after its midpoint at 2T), and
// the mixer paints a hires sound that starts on tick T from sample 2T.
void TestHiresDelay() {
    constexpr int Delay = Upsampler::OutputDelaySamples;
    constexpr int ImpulseTick = 100;
    constexpr int Impulse = 5000;
    std::vector<Pair> ticks(ToneTicks, Pair{0, 0});
    ticks[ImpulseTick] = {Impulse, -Impulse};
    Upsampler upsampler;
    const std::vector<Pair> upsampled = UpsampleInBlocks(upsampler, ticks, OddBlock);

    std::vector<Pair> hires(ticks.size() * 2, Pair{0, 0});
    hires[2 * ImpulseTick] = {Impulse, -Impulse};
    snd::PairDelay<Pair, Delay, PaintBlock> delay;
    for (std::size_t start = 0; start < hires.size(); start += OddBlock) {
        const int count = static_cast<int>(std::min<std::size_t>(OddBlock, hires.size() - start));
        delay.Process(&hires[start], count);
    }
    const std::size_t hiresAt = 2 * ImpulseTick + Delay;
    REQUIRE(upsampled[hiresAt + 1].left == Impulse);
    REQUIRE(hires[hiresAt].left == Impulse);
    REQUIRE(hires[hiresAt].right == -Impulse);
    for (std::size_t index = 0; index < hires.size(); ++index) {
        if (index != hiresAt) {
            REQUIRE(hires[index].left == 0);
        }
    }

    delay.Reset();
    std::vector<Pair> after(Delay, Pair{1, 1});
    delay.Process(after.data(), Delay);
    REQUIRE(after[0].left == 0);
}

snd::MixSettings Settings(snd::MixQuality quality, bool hires, bool narrow) {
    snd::MixSettings settings;
    settings.mixRate = MixRate;
    settings.hires = hires;
    settings.narrow = narrow;
    settings.quality = quality;
    return settings;
}

void TestPlan() {
    constexpr int Narrow = 1;
    constexpr int Wide = 2;
    const snd::MixSettings classic = Settings(snd::MixQuality::Classic, true, false);
    const snd::MixSettings high = Settings(snd::MixQuality::High, true, false);
    const snd::MixSettings highLowres = Settings(snd::MixQuality::High, false, false);
    const snd::MixSettings highNarrow = Settings(snd::MixQuality::High, true, true);

    // Stock rates load as they are, at either quality.
    for (const snd::MixSettings &settings : {classic, high}) {
        const snd::ResamplePlan paint = snd::PlanResample(MixRate, Narrow, settings);
        REQUIRE(!paint.resampled && paint.cacheRate == MixRate && paint.cacheWidth == Narrow);
        const snd::ResamplePlan hires = snd::PlanResample(HiresRate, Narrow, settings);
        REQUIRE(!hires.resampled && hires.cacheRate == HiresRate);
    }
    REQUIRE(snd::SameCacheFormat(snd::PlanResample(MixRate, Narrow, classic),
                                 snd::PlanResample(MixRate, Narrow, high)));

    // Without hisound, 22 kHz sounds come down to the paint rate.
    const snd::ResamplePlan halved = snd::PlanResample(HiresRate, Narrow, highLowres);
    REQUIRE(halved.resampled && halved.cacheRate == MixRate && halved.stepScale == 2.0f);

    // High keeps a 44.1 kHz sound at the hires rate and an 8-bit source 8-bit, so mouths and sentence pitch work.
    const snd::ResamplePlan highSource = snd::PlanResample(SourceRate, Narrow, high);
    REQUIRE(highSource.resampled && highSource.cacheRate == HiresRate && highSource.cacheWidth == Narrow);
    REQUIRE(highSource.stepScale == 2.0f);
    const snd::ResamplePlan classicSource = snd::PlanResample(SourceRate, Narrow, classic);
    REQUIRE(classicSource.cacheRate == MixRate && classicSource.cacheWidth == Narrow);
    REQUIRE(!snd::SameCacheFormat(highSource, classicSource));
    REQUIRE(snd::PlanResample(SourceRate, Wide, high).cacheWidth == Wide);
    REQUIRE(snd::PlanResample(SourceRate, Wide, highNarrow).cacheWidth == Narrow);
    REQUIRE(snd::PlanResample(SourceRate, Narrow, highLowres).cacheRate == MixRate);

    // Below the paint rate both qualities convert to it, but with different filters, so the caches differ.
    const snd::ResamplePlan highLow = snd::PlanResample(LowRate, Narrow, high);
    const snd::ResamplePlan classicLow = snd::PlanResample(LowRate, Narrow, classic);
    REQUIRE(highLow.cacheRate == MixRate && classicLow.cacheRate == MixRate);
    REQUIRE(!snd::SameCacheFormat(highLow, classicLow));

    snd::MixSettings silent = high;
    silent.mixRate = 0;
    REQUIRE(!snd::PlanResample(SourceRate, Narrow, silent).resampled);
}

void TestSwitch() {
    using Action = snd::CachedSoundAction;
    REQUIRE(snd::ChooseCachedSoundAction(true, false, false) == Action::Keep);
    REQUIRE(snd::ChooseCachedSoundAction(true, false, true) == Action::Free);
    REQUIRE(snd::ChooseCachedSoundAction(true, true, true) == Action::Wait);
    REQUIRE(snd::ChooseCachedSoundAction(true, true, false) == Action::Keep);
    REQUIRE(snd::ChooseCachedSoundAction(false, false, true) == Action::Forget);
    REQUIRE(snd::ChooseCachedSoundAction(false, false, false) == Action::Forget);
    // An evicted cache that still plays keeps its record, and the switch stays pending until it stops.
    REQUIRE(snd::ChooseCachedSoundAction(false, true, true) == Action::Wait);
    REQUIRE(snd::ChooseCachedSoundAction(false, true, false) == Action::Keep);

    // So its reload uses the quality the channel was positioned under.
    const snd::MixQuality classic = snd::MixQuality::Classic;
    const snd::MixQuality high = snd::MixQuality::High;
    REQUIRE(snd::QualityForLoad(classic, true, high, true) == high);
    REQUIRE(snd::QualityForLoad(classic, true, high, false) == classic);
    REQUIRE(snd::QualityForLoad(classic, false, high, true) == classic);
}

void TestRescale() {
    constexpr int Started = 100;
    constexpr int Played = 500;
    constexpr int Now = Started + Played;
    constexpr int HiresLength = 2000;
    constexpr int PaintLength = HiresLength / 2;

    // A hires sound halfway through, rebuilt at the paint rate after hisound was turned off: the mixer stops it at
    // end + length / 2 - length, tick 1100, and it keeps that tick.
    snd::ChannelTiming hires;
    hires.pos = Played * 2;
    hires.end = Started + HiresLength;
    const snd::ChannelTiming lowered = snd::RescaleChannelTiming(hires, Now, MixRate, HiresRate, HiresLength, MixRate,
                                                                 PaintLength);
    REQUIRE(lowered.pos == Played);
    REQUIRE(lowered.end == Started + PaintLength);

    // And back.
    const snd::ChannelTiming raised = snd::RescaleChannelTiming(lowered, Now, MixRate, MixRate, PaintLength, HiresRate,
                                                                HiresLength);
    REQUIRE(raised.pos == hires.pos);
    REQUIRE(raised.end == hires.end);

    // A sentence word trimmed to end early keeps its trimmed end.
    constexpr int TrimmedEnd = Started + PaintLength - 100;
    snd::ChannelTiming trimmed;
    trimmed.pos = Played;
    trimmed.end = TrimmedEnd;
    const snd::ChannelTiming trimmedHires = snd::RescaleChannelTiming(trimmed, Now, MixRate, MixRate, PaintLength,
                                                                      HiresRate, HiresLength);
    REQUIRE(trimmedHires.end + (HiresLength >> 1) - HiresLength == TrimmedEnd);

    // A rebuilt cache shorter than the time left never lets the channel read past it.
    constexpr int ShortLength = PaintLength - 300;
    const snd::ChannelTiming clipped = snd::RescaleChannelTiming(hires, Now, MixRate, HiresRate, HiresLength, MixRate,
                                                                 ShortLength);
    REQUIRE(clipped.pos == Played);
    REQUIRE(clipped.end - Now == ShortLength - Played);
    const snd::ChannelTiming past = snd::RescaleChannelTiming(hires, Now, MixRate, HiresRate, HiresLength, MixRate,
                                                              Played - 1);
    REQUIRE(past.pos == Played - 1);
    REQUIRE(past.end == Now);

    // Without a paint rate there is nothing to scale against.
    const snd::ChannelTiming unchanged = snd::RescaleChannelTiming(hires, Now, 0, HiresRate, HiresLength, MixRate,
                                                                   PaintLength);
    REQUIRE(unchanged.pos == hires.pos && unchanged.end == hires.end);
}

// A loop restart plays from the loop start through the cache's last sample. For a hires cache the mixer reads the
// channel's end as end + length / 2 - length, so the end has to be built for that, or a loop starting in the second
// half ends before it starts and the paint loop restarts it forever.
void TestLoopRestart() {
    constexpr int HiresLength = 2000;
    constexpr int LateLoop = 1500;
    constexpr int EarlyLoop = 500;
    constexpr int Time = 1000;
    const auto lastTick = [](int end, int rate, int length) { return snd::LastPaintTick(end, rate, length, MixRate); };

    // The case that hung: 250 ticks of loop are left, not -500.
    const int lateEnd = snd::ChannelEndFor(Time, LateLoop, HiresLength, HiresRate, MixRate);
    REQUIRE(lastTick(lateEnd, HiresRate, HiresLength) == Time + (HiresLength - LateLoop) / 2);
    // An early loop plays its whole region instead of stopping short of the cache end.
    const int earlyEnd = snd::ChannelEndFor(Time, EarlyLoop, HiresLength, HiresRate, MixRate);
    REQUIRE(lastTick(earlyEnd, HiresRate, HiresLength) == Time + (HiresLength - EarlyLoop) / 2);
    // From the first sample it matches the end the engine gives a sound when it starts.
    REQUIRE(snd::ChannelEndFor(Time, 0, HiresLength, HiresRate, MixRate) == Time + HiresLength);

    // Laps through the late loop advance time by the loop's length each restart.
    int time = Time;
    for (int lap = 0; lap < 4; ++lap) {
        const int end = snd::ChannelEndFor(time, LateLoop, HiresLength, HiresRate, MixRate);
        const int next = lastTick(end, HiresRate, HiresLength);
        REQUIRE(next > time);
        time = next;
    }

    // At the paint rate the end is unchanged from the original.
    constexpr int PaintLength = 1000;
    constexpr int PaintLoop = 600;
    REQUIRE(snd::ChannelEndFor(Time, PaintLoop, PaintLength, MixRate, MixRate) == Time + PaintLength - PaintLoop);
    REQUIRE(snd::ChannelEndFor(Time, PaintLoop, PaintLength, MixRate, 0) == Time + PaintLength - PaintLoop);
}

// Sentence words keep their pitch-path position and trim in cache samples; both follow a rebuilt cache.
void TestSampleScale() {
    constexpr int SampleFractionBits = 8;
    constexpr int Trim = 1800;
    constexpr int NewLength = 900;
    REQUIRE(snd::ScaleSampleCount(Trim, HiresRate, MixRate, NewLength) == Trim / 2);
    REQUIRE(snd::ScaleSampleCount(Trim, MixRate, HiresRate, NewLength) == NewLength);
    constexpr long long Fraction = 700LL << SampleFractionBits;
    constexpr long long FractionLimit = static_cast<long long>(Trim / 2) << SampleFractionBits;
    REQUIRE(snd::ScaleSampleCount(Fraction, HiresRate, MixRate, FractionLimit) == Fraction / 2);
    REQUIRE(snd::ScaleSampleCount(-5, HiresRate, MixRate, NewLength) == 0);
    REQUIRE(snd::ScaleSampleCount(Trim, 0, MixRate, NewLength) == Trim);
}

struct Case {
    const char *name;
    void (*run)();
};

constexpr Case Cases[] = {
    {"cvar", TestCvar},
    {"upsampler-passthrough", TestUpsamplerPassthrough},
    {"upsampler-blocks", TestUpsamplerBlocks},
    {"upsampler-images", TestUpsamplerImages},
    {"limiter-passthrough", TestLimiterPassthrough},
    {"limiter-peaks", TestLimiterPeaks},
    {"limiter-release", TestLimiterRelease},
    {"resample-down", TestResampleDown},
    {"resample-up", TestResampleUp},
    {"resample-edges", TestResampleEdges},
    {"hires-delay", TestHiresDelay},
    {"plan", TestPlan},
    {"switch", TestSwitch},
    {"rescale", TestRescale},
    {"loop-restart", TestLoopRestart},
    {"sample-scale", TestSampleScale},
};

} // namespace

int main(int argc, char **argv) {
    int ran = 0;
    for (const Case &testCase : Cases) {
        if (argc > 1 && std::strcmp(argv[1], testCase.name) != 0) {
            continue;
        }
        testCase.run();
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "No such case\n");
        return 1;
    }
    return 0;
}
