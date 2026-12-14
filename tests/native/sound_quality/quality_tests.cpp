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
    const std::vector<std::int16_t> looped = Resample(constant, SourceRate, HiresRate, 0, outputCount);
    for (int index = EdgeSamples; index < outputCount; ++index) {
        REQUIRE(std::abs(looped[index] - static_cast<int>(Level)) <= LevelTolerance);
    }
    const std::vector<std::int16_t> oneShot = Resample(constant, SourceRate, HiresRate, -1, outputCount);
    REQUIRE(std::abs(oneShot[outputCount / 2] - static_cast<int>(Level)) <= LevelTolerance);
    REQUIRE(oneShot[outputCount - 1] == 0);

    std::vector<std::int16_t> untouched(4, 1);
    snd::ResampleWindowedSinc(nullptr, 0, -1, 1.0, untouched.data(), static_cast<int>(untouched.size()));
    REQUIRE(untouched == std::vector<std::int16_t>(4, 0));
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
