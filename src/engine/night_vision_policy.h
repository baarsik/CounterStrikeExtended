#pragma once

// Pure night vision policy shared by the renderers. The OpenGL and SDL_GPU shaders mirror this math.

#include "night_vision_api.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace cse {
namespace nightvision {

// Automatic gain targets this scene brightness and is limited to the range below.
constexpr float kTargetBrightness = 0.30f;
constexpr float kMinimumGain = 0.75f;
constexpr float kMaximumGain = 8.0f;
constexpr float kMinimumMeasure = 1.0e-4f;
constexpr float kToneShoulder = 1.7f;

// Adaptation time constants and the longest frame step that counts.
constexpr float kBrightenSeconds = 0.3f;
constexpr float kDarkenSeconds = 0.6f;
constexpr float kMaximumStepSeconds = 0.25f;

// The longest stock CS flashbang, from ReGameDLL: Explode3 in dlls/ggrenade.cpp passes damage 4 to RadiusFlash in
// dlls/combat.cpp, which for a player facing the blast at point blank sends a fade-in held for damage / 1.5 s that
// then fades over damage * 3 s.
constexpr float kFlashbangDamage = 4.0f;
constexpr float kFlashbangHoldSeconds = kFlashbangDamage / 1.5f;
constexpr float kFlashbangFadeSeconds = kFlashbangDamage * 3.0f;
// The adaptation hold lasts at most this long after a fade begins: the whole of the longest stock flashbang.
constexpr float kMaximumFadeHoldSeconds = kFlashbangHoldSeconds + kFlashbangFadeSeconds;

// Halo blurs the bright part of the scene at quarter resolution (33 taps).
constexpr float kHaloThreshold = 0.8f;
constexpr float kHaloStrength = 0.6f;
constexpr float kHaloSigmaTexels = 6.0f;
// The halo blur reads this many texels on each side of the center: 33 taps.
constexpr int kHaloRadius = 16;
constexpr int kHaloTaps = 2 * kHaloRadius + 1;

constexpr float kGrainStrength = 0.06f;
constexpr float kGrainFloor = 0.4f;
constexpr int kGrainSeedPeriod = 1024;
// Grain noise is the sine-free hash13 ("Hash without Sine", Dave Hoskins) of the rectangle's pixel, counted from its
// bottom-left corner, and the seed. It uses only fract and dot, so every GPU agrees closely.
constexpr float kGrainHashScale = 0.1031f;
constexpr float kGrainHashOffset = 31.32f;
constexpr float kVignetteStrength = 0.35f;
constexpr float kVignetteStart = 0.5f;
constexpr float kSoftness = 0.2f;
constexpr float kRampMidpoint = 0.6f;
constexpr float kMinimumExposureEv = -2.0f;
constexpr float kMaximumExposureEv = 2.0f;

// Rec. 709 luminance weights.
constexpr float kRedWeight = 0.2126f;
constexpr float kGreenWeight = 0.7152f;
constexpr float kBlueWeight = 0.0722f;

constexpr float kChannelMaximum = 255.0f;
constexpr float kCenter = 0.5f;
constexpr float kGrainGainShare = 0.5f;
constexpr float kHalf = 0.5f;
constexpr float kSmoothstepLinear = 3.0f;
constexpr float kSmoothstepQuadratic = 2.0f;

struct Rgb {
    float r;
    float g;
    float b;
};

constexpr Rgb kGreenShadow{0.00f, 0.05f, 0.02f};
constexpr Rgb kGreenMid{0.20f, 0.85f, 0.30f};
constexpr Rgb kGreenHigh{0.85f, 1.00f, 0.80f};
// White phosphor (P45) reads as a cool blue-white, most strongly in the mid tones where scenes sit.
constexpr Rgb kWhiteShadow{0.02f, 0.04f, 0.08f};
constexpr Rgb kWhiteMid{0.50f, 0.62f, 0.82f};
constexpr Rgb kWhiteHigh{0.85f, 0.92f, 1.00f};

inline float Luminance(Rgb color) {
    return kRedWeight * color.r + kGreenWeight * color.g + kBlueWeight * color.b;
}

inline float ToneCurve(float exposed) {
    return 1.0f - std::exp(-kToneShoulder * (std::max)(exposed, 0.0f));
}

inline float Gain(float adapted, float exposureEv) {
    const float gain = kTargetBrightness * std::exp2(exposureEv) / (std::max)(adapted, kMinimumMeasure);
    return (std::min)((std::max)(gain, kMinimumGain), kMaximumGain);
}

inline Rgb MixRgb(Rgb from, Rgb to, float t) {
    return {from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t, from.b + (to.b - from.b) * t};
}

inline Rgb Ramp(Style style, float toned) {
    const bool white = style == Style::WhitePhosphor;
    const Rgb shadow = white ? kWhiteShadow : kGreenShadow;
    const Rgb mid = white ? kWhiteMid : kGreenMid;
    const Rgb high = white ? kWhiteHigh : kGreenHigh;
    const float t = (std::min)((std::max)(toned, 0.0f), 1.0f);
    if (t <= kRampMidpoint) {
        return MixRgb(shadow, mid, t / kRampMidpoint);
    }
    return MixRgb(mid, high, (t - kRampMidpoint) / (1.0f - kRampMidpoint));
}

inline float Smoothstep(float edge0, float edge1, float x) {
    const float t = (std::min)((std::max)((x - edge0) / (edge1 - edge0), 0.0f), 1.0f);
    return t * t * (kSmoothstepLinear - kSmoothstepQuadratic * t);
}

// u and v are in [0, 1]; the corner distance is normalized to 1.
inline float Vignette(float u, float v) {
    const float x = (u - kCenter) * 2.0f;
    const float y = (v - kCenter) * 2.0f;
    const float r = std::sqrt(x * x + y * y) / std::sqrt(2.0f);
    return 1.0f - kVignetteStrength * Smoothstep(kVignetteStart, 1.0f, r);
}

inline float GrainAmplitude(float toned, float gain) {
    return kGrainStrength * (kGrainFloor + (1.0f - kGrainFloor) * (1.0f - toned)) *
        (kGrainGainShare + kHalf * gain / kMaximumGain);
}

struct FadeLight {
    float luminance;
    float opacity;
};

inline FadeLight FadeInput(int alpha, bool modulate, int red, int green, int blue) {
    const Rgb color{static_cast<float>(red) / kChannelMaximum, static_cast<float>(green) / kChannelMaximum,
        static_cast<float>(blue) / kChannelMaximum};
    return {Luminance(color), modulate ? 0.0f : static_cast<float>(alpha) / kChannelMaximum};
}

// Bright fades raise the measurement; dark and modulate fades never lower it.
inline float MeasuredWithFade(float scene, FadeLight fade) {
    return (std::max)(scene, scene + (fade.luminance - scene) * fade.opacity);
}

// Light a fade adds to the scene the tube sees, so a bright fade is amplified like any other light. Dark fades
// (zero luminance) and modulate fades (zero opacity) add nothing.
inline float FadeGlow(FadeLight fade) {
    return fade.luminance * fade.opacity;
}

inline float LitLuminance(float scene, FadeLight fade) {
    return scene + FadeGlow(fade);
}

inline float AdaptationWeight(float seconds, float timeConstant) {
    return 1.0f - std::exp(-(std::min)((std::max)(seconds, 0.0f), kMaximumStepSeconds) / timeConstant);
}

// One adaptation step toward the measurement. While holdFade is set and a bright fade raises the measurement,
// adaptation brightens but does not darken, so the gain starts to recover only once the flash has gone.
inline float Adapt(float previous, float scene, FadeLight fade, bool holdFade, float brightenWeight,
    float darkenWeight) {
    const float measured = MeasuredWithFade(scene, fade);
    if (measured > previous) {
        return previous + (measured - previous) * brightenWeight;
    }
    if (holdFade && measured > scene) {
        return previous;
    }
    return previous + (measured - previous) * darkenWeight;
}

// The parts of the engine's screen fade that decide whether the adaptation hold may apply.
struct FadePhase {
    // FFADE_STAYOUT: the fade stays until the server replaces it.
    bool stayOut;
    // FFADE_OUT: the fade rises toward its colour rather than wearing off.
    bool fadingOut;
    // When the fade ends; each new fade message sets a new end.
    double end;
};

// Decides whether the adaptation hold may apply. It applies only to a fade that wears off on its own, and only for
// kMaximumFadeHoldSeconds after that fade begins, so a lasting tint never freezes adaptation.
class FadeHoldClock {
public:
    bool Advance(FadePhase phase, double nowSeconds) {
        if (phase.stayOut || phase.fadingOut) {
            valid_ = false;
            return false;
        }
        if (!valid_ || phase.end != end_ || nowSeconds < start_) {
            valid_ = true;
            end_ = phase.end;
            start_ = nowSeconds;
        }
        return nowSeconds - start_ < kMaximumFadeHoldSeconds;
    }

    void Reset() {
        valid_ = false;
    }

private:
    bool valid_ = false;
    double end_ = 0.0;
    double start_ = 0.0;
};

inline std::optional<Request> Sanitize(const Request* request) {
    if (!request || request->size < sizeof(Request) || !std::isfinite(request->exposureEv)) {
        return std::nullopt;
    }
    const std::uint32_t style = request->style;
    if (style != static_cast<std::uint32_t>(Style::GreenPhosphor) &&
        style != static_cast<std::uint32_t>(Style::WhitePhosphor)) {
        return std::nullopt;
    }
    Request result = *request;
    result.exposureEv = (std::min)((std::max)(result.exposureEv, kMinimumExposureEv), kMaximumExposureEv);
    return result;
}

// Whether the client library draws night vision itself.
inline bool IsClassic(const Request* request) {
    return request && request->size >= sizeof(Request) && request->style == static_cast<std::uint32_t>(Style::Classic);
}

// Holds the latest request; it stays current for the frame it was submitted in and the next one.
class RequestSlot {
public:
    void Submit(const Request& request, std::uint64_t frame) {
        request_ = request;
        submitted_ = frame;
        valid_ = true;
    }

    std::optional<Request> Current(std::uint64_t frame) const {
        if (valid_ && (submitted_ == frame || submitted_ + 1 == frame)) {
            return request_;
        }
        return std::nullopt;
    }

    void Clear() {
        valid_ = false;
    }

private:
    Request request_{};
    std::uint64_t submitted_ = 0;
    bool valid_ = false;
};

struct Step {
    float brightenWeight;
    float darkenWeight;
    bool reset;
};

// Turns frame numbers and wall time into adaptation weights. Gaps, size changes and Reset restart adaptation.
class AdaptationClock {
public:
    Step Advance(std::uint64_t frame, double nowSeconds, int width, int height) {
        const bool reset = !valid_ || frame != lastFrame_ + 1 || width != width_ || height != height_;
        const float seconds = valid_ ? static_cast<float>(nowSeconds - lastSeconds_) : 0.0f;
        valid_ = true;
        lastFrame_ = frame;
        lastSeconds_ = nowSeconds;
        width_ = width;
        height_ = height;
        return {AdaptationWeight(seconds, kBrightenSeconds), AdaptationWeight(seconds, kDarkenSeconds), reset};
    }

    void Reset() {
        valid_ = false;
    }

private:
    bool valid_ = false;
    std::uint64_t lastFrame_ = 0;
    double lastSeconds_ = 0.0;
    int width_ = 0;
    int height_ = 0;
};

struct Frame {
    Style style;
    float exposureEv;
    float brightenWeight;
    float darkenWeight;
    bool resetAdaptation;
    float fadeLuminance;
    float fadeOpacity;
    bool holdFade;
    float grainSeed;
    float grainScale;
};

inline Frame MakeFrame(const Request& request, const Step& step, FadeLight fade, bool holdFade, std::uint64_t frame) {
    return {static_cast<Style>(request.style), request.exposureEv, step.brightenWeight, step.darkenWeight, step.reset,
        fade.luminance, fade.opacity, holdFade, static_cast<float>(frame % kGrainSeedPeriod), 1.0f};
}

} // namespace nightvision
} // namespace cse
