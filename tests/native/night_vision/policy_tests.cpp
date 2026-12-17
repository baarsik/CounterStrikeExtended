#include "night_vision_policy.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {
namespace nv = cse::nightvision;

constexpr float Tolerance = 1.0e-5f;
constexpr float LooseTolerance = 1.0e-3f;
constexpr double ThirtyHertzStep = 1.0 / 60.0;
constexpr double LongGapSeconds = 10.0;
constexpr int TestWidth = 1280;
constexpr int TestHeight = 720;
constexpr int GrainFrame = 2049;
constexpr int ByteMaximum = 255;
constexpr int HalfAlpha = 128;
constexpr int SampleCount = 11;
constexpr int ToneSampleCount = 101;
constexpr float ToneSampleMaximum = 10.0f;
// The least blue excess over red anywhere on the white ramp.
constexpr float WhiteBlueTint = 0.05f;
constexpr float MaximumExposureOverrun = 5.0f;
constexpr float ReferenceTimeConstant = 0.3f;
// A dark scene seen at full gain, a moderate bright fade, and the toned level that counts as saturated glare.
constexpr float DarkScene = 0.02f;
constexpr nv::FadeLight ModerateFade{1.0f, 0.3f};
constexpr float SaturatedTone = 0.98f;
// Adaptation reached in daylight, a low-alpha white tint a server keeps up, and how many darkening time constants
// adaptation is given to follow the scene.
constexpr float DaylightAdaptation = 0.5f;
constexpr nv::FadeLight StayOutTint{1.0f, 0.1f};
constexpr float SettleTimeConstants = 3.0f;
// The gain counts as recovered at this share of the gain the settled measurement gives.
constexpr float RecoveredGainShare = 0.8f;
// A fade end time well past the hold cap, and the margin used to probe either side of the cap.
constexpr double LongFadeEnd = 30.0;
constexpr double CapMargin = 0.01;

void Require(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "FAILED line %d: %s\n", line, expression);
        std::exit(1);
    }
}

#define REQUIRE(expression) Require(static_cast<bool>(expression), #expression, __LINE__)

bool Near(float actual, float expected, float tolerance = Tolerance) {
    return std::fabs(actual - expected) <= tolerance;
}

bool NearRgb(nv::Rgb actual, nv::Rgb expected) {
    return Near(actual.r, expected.r) && Near(actual.g, expected.g) && Near(actual.b, expected.b);
}

void TestStyle() {
    REQUIRE(nv::StyleFromCvar(0.0f) == nv::Style::Classic);
    REQUIRE(nv::StyleFromCvar(1.0f) == nv::Style::GreenPhosphor);
    REQUIRE(nv::StyleFromCvar(2.0f) == nv::Style::WhitePhosphor);
    REQUIRE(nv::StyleFromCvar(1.5f) == nv::Style::Classic);
    REQUIRE(nv::StyleFromCvar(3.0f) == nv::Style::Classic);
    REQUIRE(nv::StyleFromCvar(-1.0f) == nv::Style::Classic);
    REQUIRE(nv::StyleFromCvar(std::numeric_limits<float>::quiet_NaN()) == nv::Style::Classic);
}

void TestExposure() {
    REQUIRE(Near(nv::ExposureFromAdjust(110), 0.0f));
    REQUIRE(Near(nv::ExposureFromAdjust(200), 1.0f));
    REQUIRE(Near(nv::ExposureFromAdjust(20), -1.0f));
    REQUIRE(Near(nv::ExposureFromAdjust(30), -0.889f, LooseTolerance));
    REQUIRE(Near(nv::ExposureFromAdjust(220), 1.222f, LooseTolerance));
}

void TestGain() {
    REQUIRE(Near(nv::Gain(0.30f, 0.0f), 1.0f));
    REQUIRE(Near(nv::Gain(0.05f, 0.0f), 6.0f));
    REQUIRE(Near(nv::Gain(0.001f, 0.0f), nv::kMaximumGain));
    REQUIRE(Near(nv::Gain(0.001f, 1.0f), nv::kMaximumGain));
    REQUIRE(Near(nv::Gain(0.9f, 0.0f), nv::kMinimumGain));
    REQUIRE(std::isfinite(nv::Gain(0.0f, 0.0f)));
}

void TestTone() {
    REQUIRE(Near(nv::ToneCurve(0.0f), 0.0f));
    REQUIRE(Near(nv::ToneCurve(-1.0f), 0.0f));
    float previous = nv::ToneCurve(0.0f);
    for (int i = 1; i < ToneSampleCount; ++i) {
        const float value = nv::ToneCurve(ToneSampleMaximum * static_cast<float>(i) / (ToneSampleCount - 1));
        REQUIRE(value >= previous);
        previous = value;
    }
    REQUIRE(nv::ToneCurve(ToneSampleMaximum) < 1.0f);
}

void TestRamp() {
    const nv::Rgb greenShadow{0.00f, 0.05f, 0.02f};
    const nv::Rgb greenMid{0.20f, 0.85f, 0.30f};
    const nv::Rgb greenHigh{0.85f, 1.00f, 0.80f};
    REQUIRE(NearRgb(nv::Ramp(nv::Style::GreenPhosphor, 0.0f), greenShadow));
    REQUIRE(NearRgb(nv::Ramp(nv::Style::GreenPhosphor, nv::kRampMidpoint), greenMid));
    REQUIRE(NearRgb(nv::Ramp(nv::Style::GreenPhosphor, 1.0f), greenHigh));
    REQUIRE(NearRgb(nv::Ramp(nv::Style::GreenPhosphor, 2.0f), greenHigh));
    const nv::Rgb whiteShadow{0.02f, 0.04f, 0.08f};
    const nv::Rgb whiteMid{0.50f, 0.62f, 0.82f};
    const nv::Rgb whiteHigh{0.85f, 0.92f, 1.00f};
    REQUIRE(NearRgb(nv::Ramp(nv::Style::WhitePhosphor, 0.0f), whiteShadow));
    REQUIRE(NearRgb(nv::Ramp(nv::Style::WhitePhosphor, nv::kRampMidpoint), whiteMid));
    REQUIRE(NearRgb(nv::Ramp(nv::Style::WhitePhosphor, 1.0f), whiteHigh));
    for (int i = 0; i < SampleCount; ++i) {
        const float t = static_cast<float>(i) * 0.1f;
        const nv::Rgb green = nv::Ramp(nv::Style::GreenPhosphor, t);
        REQUIRE(green.g > green.r && green.g > green.b);
        const nv::Rgb white = nv::Ramp(nv::Style::WhitePhosphor, t);
        REQUIRE(white.b >= white.g && white.g >= white.r);
        REQUIRE(white.b - white.r >= WhiteBlueTint);
    }
}

void TestVignette() {
    REQUIRE(Near(nv::Vignette(0.5f, 0.5f), 1.0f));
    REQUIRE(Near(nv::Vignette(0.0f, 0.0f), 1.0f - nv::kVignetteStrength));
    REQUIRE(Near(nv::Vignette(0.2f, 0.4f), nv::Vignette(0.8f, 0.4f)));
    REQUIRE(Near(nv::Vignette(0.2f, 0.4f), nv::Vignette(0.2f, 0.6f)));
}

void TestGrain() {
    REQUIRE(nv::GrainAmplitude(0.0f, 1.0f) > nv::GrainAmplitude(1.0f, 1.0f));
    REQUIRE(nv::GrainAmplitude(0.5f, nv::kMaximumGain) > nv::GrainAmplitude(0.5f, 1.0f));
    REQUIRE(nv::GrainAmplitude(1.0f, nv::kMinimumGain) >= 0.0f);
    REQUIRE(nv::GrainAmplitude(0.0f, nv::kMaximumGain) >= 0.0f);
}

void TestFade() {
    const nv::FadeLight white = nv::FadeInput(ByteMaximum, false, ByteMaximum, ByteMaximum, ByteMaximum);
    REQUIRE(Near(white.luminance, 1.0f));
    REQUIRE(Near(white.opacity, 1.0f));
    const nv::FadeLight modulate = nv::FadeInput(HalfAlpha, true, ByteMaximum, ByteMaximum, ByteMaximum);
    REQUIRE(Near(modulate.opacity, 0.0f));
    REQUIRE(Near(nv::MeasuredWithFade(0.05f, {1.0f, 0.8f}), 0.81f));
    REQUIRE(Near(nv::MeasuredWithFade(0.3f, {0.0f, 1.0f}), 0.3f));
    REQUIRE(Near(nv::MeasuredWithFade(0.3f, {1.0f, 0.0f}), 0.3f));
}

void TestGlow() {
    REQUIRE(Near(nv::FadeGlow(ModerateFade), 0.3f));
    REQUIRE(Near(nv::FadeGlow({0.0f, 1.0f}), 0.0f));
    const nv::FadeLight modulate = nv::FadeInput(ByteMaximum, true, ByteMaximum, ByteMaximum, ByteMaximum);
    REQUIRE(Near(nv::FadeGlow(modulate), 0.0f));
    REQUIRE(Near(nv::LitLuminance(DarkScene, ModerateFade), DarkScene + 0.3f));
    REQUIRE(Near(nv::LitLuminance(DarkScene, {}), DarkScene));
    // At the gain of a dark scene the fade's light saturates the tube; without it the scene stays mid-tone.
    const float gain = nv::Gain(DarkScene, 0.0f);
    REQUIRE(Near(gain, nv::kMaximumGain));
    REQUIRE(nv::ToneCurve(gain * nv::LitLuminance(DarkScene, ModerateFade)) >= SaturatedTone);
    REQUIRE(nv::ToneCurve(gain * DarkScene) < SaturatedTone / 2.0f);
}

void TestHold() {
    constexpr float Previous = 0.6f;
    constexpr float Weight = 0.5f;
    // Brightening toward a bright fade's measurement still happens.
    REQUIRE(Near(nv::Adapt(DarkScene, DarkScene, ModerateFade, true, Weight, Weight),
        DarkScene + (nv::MeasuredWithFade(DarkScene, ModerateFade) - DarkScene) * Weight));
    // While the fade raises the measurement, adaptation does not darken.
    REQUIRE(Near(nv::Adapt(Previous, DarkScene, ModerateFade, true, Weight, Weight), Previous));
    // Without a fade, or under a dark or modulate fade, it darkens as usual.
    const float darkened = Previous + (DarkScene - Previous) * Weight;
    REQUIRE(Near(nv::Adapt(Previous, DarkScene, {}, true, Weight, Weight), darkened));
    REQUIRE(Near(nv::Adapt(Previous, DarkScene, {0.0f, 1.0f}, true, Weight, Weight), darkened));
    const nv::FadeLight modulate = nv::FadeInput(ByteMaximum, true, ByteMaximum, ByteMaximum, ByteMaximum);
    REQUIRE(Near(nv::Adapt(Previous, DarkScene, modulate, true, Weight, Weight), darkened));
}

// A server tint that stays up does not freeze adaptation: walking from daylight into the dark under it, adaptation
// follows the scene at the normal darkening rate and the gain recovers.
void TestStayOut() {
    nv::FadeHoldClock clock;
    const nv::FadePhase phase{true, false, LongFadeEnd};
    const float weight = nv::AdaptationWeight(static_cast<float>(ThirtyHertzStep), nv::kDarkenSeconds);
    const int steps = static_cast<int>(std::ceil(SettleTimeConstants * nv::kDarkenSeconds / ThirtyHertzStep));
    float adapted = DaylightAdaptation;
    for (int step = 1; step <= steps; ++step) {
        const bool hold = clock.Advance(phase, step * ThirtyHertzStep);
        REQUIRE(!hold);
        adapted = nv::Adapt(adapted, DarkScene, StayOutTint, hold, weight, weight);
    }
    const float measured = nv::MeasuredWithFade(DarkScene, StayOutTint);
    const auto expected = static_cast<float>(
        measured + (DaylightAdaptation - measured) * std::pow(1.0f - weight, steps));
    REQUIRE(Near(adapted, expected, LooseTolerance));
    REQUIRE(adapted - measured <= (DaylightAdaptation - measured) * std::exp(-SettleTimeConstants) + LooseTolerance);
    REQUIRE(nv::Gain(adapted, 0.0f) > nv::Gain(DaylightAdaptation, 0.0f));
    REQUIRE(nv::Gain(adapted, 0.0f) >= nv::Gain(measured, 0.0f) * RecoveredGainShare);
    // Fading out toward a colour is not a fade that wears off either.
    REQUIRE(!clock.Advance({false, true, LongFadeEnd}, 0.0));
}

// A fade that wears off on its own holds adaptation for at most kMaximumFadeHoldSeconds; a new fade holds again.
void TestHoldCap() {
    REQUIRE(nv::kMaximumFadeHoldSeconds >= nv::kFlashbangHoldSeconds + nv::kFlashbangFadeSeconds);
    REQUIRE(LongFadeEnd > nv::kMaximumFadeHoldSeconds);
    nv::FadeHoldClock clock;
    const nv::FadePhase phase{false, false, LongFadeEnd};
    REQUIRE(clock.Advance(phase, 0.0));
    REQUIRE(clock.Advance(phase, nv::kFlashbangHoldSeconds + nv::kFlashbangFadeSeconds - CapMargin));
    const bool released = clock.Advance(phase, nv::kMaximumFadeHoldSeconds);
    REQUIRE(!released);
    constexpr float Previous = 0.6f;
    constexpr float Weight = 0.5f;
    REQUIRE(Near(nv::Adapt(Previous, DarkScene, ModerateFade, released, Weight, Weight),
        Previous + (nv::MeasuredWithFade(DarkScene, ModerateFade) - Previous) * Weight));
    REQUIRE(!clock.Advance(phase, nv::kMaximumFadeHoldSeconds + LongFadeEnd));
    const nv::FadePhase next{false, false, LongFadeEnd + LongFadeEnd};
    REQUIRE(clock.Advance(next, nv::kMaximumFadeHoldSeconds + CapMargin));
    clock.Reset();
    REQUIRE(clock.Advance(next, LongFadeEnd + LongFadeEnd));
}

void TestAdaptation() {
    REQUIRE(Near(nv::AdaptationWeight(0.0f, ReferenceTimeConstant), 0.0f));
    REQUIRE(Near(nv::AdaptationWeight(static_cast<float>(LongGapSeconds), ReferenceTimeConstant),
        nv::AdaptationWeight(nv::kMaximumStepSeconds, ReferenceTimeConstant)));
    REQUIRE(nv::AdaptationWeight(0.1f, nv::kBrightenSeconds) > nv::AdaptationWeight(0.1f, nv::kDarkenSeconds));
}

void TestSanitize() {
    REQUIRE(!nv::Sanitize(nullptr));
    nv::Request request{sizeof(nv::Request), static_cast<std::uint32_t>(nv::Style::GreenPhosphor), 0.5f};
    REQUIRE(nv::Sanitize(&request));
    request.size = sizeof(nv::Request) - 1;
    REQUIRE(!nv::Sanitize(&request));
    request.size = sizeof(nv::Request);
    request.style = static_cast<std::uint32_t>(nv::Style::Classic);
    REQUIRE(!nv::Sanitize(&request));
    request.style = 3;
    REQUIRE(!nv::Sanitize(&request));
    request.style = static_cast<std::uint32_t>(nv::Style::WhitePhosphor);
    request.exposureEv = std::numeric_limits<float>::quiet_NaN();
    REQUIRE(!nv::Sanitize(&request));
    request.exposureEv = MaximumExposureOverrun;
    const auto clamped = nv::Sanitize(&request);
    REQUIRE(clamped && Near(clamped->exposureEv, nv::kMaximumExposureEv));
    request.exposureEv = -MaximumExposureOverrun;
    const auto lowClamped = nv::Sanitize(&request);
    REQUIRE(lowClamped && Near(lowClamped->exposureEv, nv::kMinimumExposureEv));
}

void TestSlot() {
    const nv::Request request{sizeof(nv::Request), static_cast<std::uint32_t>(nv::Style::GreenPhosphor), 0.0f};
    nv::RequestSlot slot;
    REQUIRE(!slot.Current(0));
    slot.Submit(request, 10);
    REQUIRE(slot.Current(10));
    REQUIRE(slot.Current(11));
    REQUIRE(!slot.Current(12));
    REQUIRE(!slot.Current(9));
    slot.Clear();
    REQUIRE(!slot.Current(10));
}

void TestClock() {
    nv::AdaptationClock clock;
    nv::Step step = clock.Advance(1, 0.0, TestWidth, TestHeight);
    REQUIRE(step.reset);
    step = clock.Advance(2, ThirtyHertzStep, TestWidth, TestHeight);
    REQUIRE(!step.reset);
    REQUIRE(Near(step.brightenWeight, nv::AdaptationWeight(static_cast<float>(ThirtyHertzStep), nv::kBrightenSeconds)));
    REQUIRE(Near(step.darkenWeight, nv::AdaptationWeight(static_cast<float>(ThirtyHertzStep), nv::kDarkenSeconds)));
    step = clock.Advance(4, 2.0 * ThirtyHertzStep + ThirtyHertzStep, TestWidth, TestHeight);
    REQUIRE(step.reset);
    step = clock.Advance(5, 4.0 * ThirtyHertzStep, TestWidth + 1, TestHeight);
    REQUIRE(step.reset);
    step = clock.Advance(6, 5.0 * ThirtyHertzStep, TestWidth + 1, TestHeight);
    REQUIRE(!step.reset);
    step = clock.Advance(7, 5.0 * ThirtyHertzStep, TestWidth + 1, TestHeight);
    REQUIRE(!step.reset);
    REQUIRE(step.brightenWeight == 0.0f && step.darkenWeight == 0.0f);
    REQUIRE(std::isfinite(step.brightenWeight) && std::isfinite(step.darkenWeight));
    step = clock.Advance(8, 5.0 * ThirtyHertzStep + LongGapSeconds, TestWidth + 1, TestHeight);
    REQUIRE(!step.reset);
    REQUIRE(Near(step.brightenWeight, nv::AdaptationWeight(nv::kMaximumStepSeconds, nv::kBrightenSeconds)));
    clock.Reset();
    step = clock.Advance(9, 20.0, TestWidth + 1, TestHeight);
    REQUIRE(step.reset);
}

nv::NightVisionApi g_api{};

void* CSE_ABI_CALL Factory(const char* name, int* returnCode) {
    if (returnCode) {
        *returnCode = 0;
    }
    return std::strcmp(name, nv::NightVisionInterface) == 0 ? &g_api : nullptr;
}

bool CSE_ABI_CALL AvailableStub() {
    return true;
}

bool CSE_ABI_CALL SubmitStub(const nv::Request*) {
    return true;
}

void TestQuery() {
    g_api = {sizeof(g_api), nv::NightVisionVersion, AvailableStub, SubmitStub};
    REQUIRE(nv::QueryNightVision(Factory) == &g_api);
    g_api.version = nv::NightVisionVersion + 1;
    REQUIRE(!nv::QueryNightVision(Factory));
    g_api.version = nv::NightVisionVersion;
    g_api.size = sizeof(g_api) - 1;
    REQUIRE(!nv::QueryNightVision(Factory));
    g_api.size = sizeof(g_api);
    g_api.Submit = nullptr;
    REQUIRE(!nv::QueryNightVision(Factory));
    g_api.Submit = SubmitStub;
    g_api.Available = nullptr;
    REQUIRE(!nv::QueryNightVision(Factory));
    REQUIRE(!nv::QueryNightVision(nullptr));
}

void TestFrame() {
    const nv::Request request{sizeof(nv::Request), static_cast<std::uint32_t>(nv::Style::WhitePhosphor), 0.5f};
    const nv::Step step{0.1f, 0.2f, true};
    const nv::FadeLight fade{0.7f, 0.4f};
    const nv::Frame frame = nv::MakeFrame(request, step, fade, true, GrainFrame);
    REQUIRE(frame.style == nv::Style::WhitePhosphor);
    REQUIRE(Near(frame.exposureEv, 0.5f));
    REQUIRE(Near(frame.brightenWeight, 0.1f) && Near(frame.darkenWeight, 0.2f));
    REQUIRE(frame.resetAdaptation);
    REQUIRE(Near(frame.fadeLuminance, 0.7f) && Near(frame.fadeOpacity, 0.4f));
    REQUIRE(frame.holdFade);
    REQUIRE(Near(frame.grainSeed, static_cast<float>(GrainFrame % nv::kGrainSeedPeriod)));
    REQUIRE(Near(frame.grainScale, 1.0f));
}

struct Case {
    const char* name;
    void (*run)();
};

constexpr Case Cases[] = {
    {"style", TestStyle}, {"exposure", TestExposure}, {"gain", TestGain}, {"tone", TestTone},
    {"ramp", TestRamp}, {"vignette", TestVignette}, {"grain", TestGrain}, {"fade", TestFade}, {"glow", TestGlow},
    {"hold", TestHold}, {"stay-out", TestStayOut}, {"hold-cap", TestHoldCap}, {"adaptation", TestAdaptation},
    {"sanitize", TestSanitize}, {"slot", TestSlot}, {"clock", TestClock}, {"query", TestQuery}, {"frame", TestFrame},
};
} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& testCase : Cases) {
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
