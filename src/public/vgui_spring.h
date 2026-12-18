#pragma once

// A value that follows its target like a damped spring, for Smoked Tactical Glass motion. A spring can be
// retargeted at any time without a jump and moves the same at any frame rate.
//
// Ported from rust-glass (https://github.com/MasterKPG/rust-glass at 92ca11a5, crates/rust-glass/src/animation.rs,
// MIT, Copyright (c) 2026 Mohammad Amara; the licence is in LICENSES/MIT.txt).

#include <algorithm>
#include <cmath>

namespace cse {
namespace ui {

// How a spring moves, in the SwiftUI convention: `response` is the period of the undamped spring in seconds,
// `damping` the damping ratio (1 arrives without overshoot, lower values bounce).
struct SpringTuning {
    float response;
    float damping;
};

// Fast and without overshoot, for colour and opacity.
inline constexpr SpringTuning SnapSpring{0.22f, 1.0f};
// The default for position and size.
inline constexpr SpringTuning SmoothSpring{0.38f, 0.86f};
// Lifts, presses and stretches.
inline constexpr SpringTuning PressSpring{0.36f, 0.62f};

class Spring {
public:
    // How close a step comes to the target before it stops: a few thousandths of a pixel for positions, and half a
    // step of an 8-bit colour for values from 0 to 1.
    static constexpr float Precision = 0.002f;

    Spring() = default;
    explicit Spring(float value) : value_(value), started_(true) {}

    float Value() const {
        return value_;
    }

    float Velocity() const {
        return velocity_;
    }

    // Jumps to `value` and stops.
    void Set(float value) {
        *this = Spring(value);
    }

    // Moves towards `target` by `seconds` and returns true while still moving. The first step of a default spring
    // jumps straight to the target. The step uses the exact solution of the damped oscillator, so a long frame
    // cannot make it unstable.
    bool Step(float target, SpringTuning tuning, float seconds, float precision = Precision) {
        if (!started_ || !std::isfinite(target)) {
            Set(std::isfinite(target) ? target : value_);
            return false;
        }
        constexpr float TwoPi = 6.28318530718f;
        constexpr float MinimumResponse = 0.01f;
        constexpr float MinimumDamping = 0.05f;
        constexpr float CriticalDamping = 0.999f;
        constexpr float Euler = 2.71828182846f;
        seconds = std::isfinite(seconds) ? (std::max)(seconds, 0.0f) : 0.0f;
        const float w = TwoPi / (std::max)(tuning.response, MinimumResponse);
        const float z = (std::clamp)(tuning.damping, MinimumDamping, 1.0f);
        const float x0 = value_ - target;
        const float v0 = velocity_;
        float x = 0.0f;
        float v = 0.0f;
        float reach = 0.0f;
        if (z > CriticalDamping) {
            const float c = v0 + w * x0;
            const float decay = std::exp(-w * seconds);
            x = (x0 + c * seconds) * decay;
            v = (v0 - w * c * seconds) * decay;
            // From here x(t) = (x + c t) e^(-w t), and t e^(-w t) peaks at 1 / (e w).
            reach = (std::fabs)(x) + (std::fabs)(v + w * x) / (Euler * w);
        } else {
            const float wd = w * std::sqrt(1.0f - z * z);
            const float decay = std::exp(-z * w * seconds);
            const float sine = std::sin(wd * seconds);
            const float cosine = std::cos(wd * seconds);
            const float b = (v0 + z * w * x0) / wd;
            x = decay * (x0 * cosine + b * sine);
            v = decay * (v0 * cosine - (z * w * b + wd * x0) * sine);
            // The envelope of the oscillation from here on.
            reach = std::hypot(x, (v + z * w * x) / wd);
        }
        value_ = target + x;
        velocity_ = v;
        if (reach < precision) {
            Set(target);
            return false;
        }
        return true;
    }

private:
    float value_ = 0.0f;
    float velocity_ = 0.0f;
    bool started_ = false;
};

} // namespace ui
} // namespace cse
