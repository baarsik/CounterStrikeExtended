#pragma once

#include <cmath>

namespace cse {

// Keeps yaw from 0 up to 360 degrees without rounding it. anglemod also rounds down to the 360/65536 degree steps of
// the network format; doing that to the view on every frame swallows slow turns to the left and speeds up turns to
// the right.
inline float WrapYaw(float yaw) {
    constexpr float fullTurn = 360.0f;
    if (!std::isfinite(yaw)) {
        return 0.0f;
    }
    float wrapped = std::fmod(yaw, fullTurn);
    if (wrapped < 0.0f) {
        wrapped += fullTurn;
    }
    // A tiny negative yaw rounds up to a full turn.
    return wrapped < fullTurn ? wrapped : 0.0f;
}

} // namespace cse
