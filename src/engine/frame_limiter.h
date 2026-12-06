#pragma once

#include <algorithm>

namespace cse::frame_limiter {

// The engine loop polls input and window events while it waits, so the limiter sleeps only until shortly
// before the frame is due and leaves this last stretch to that loop.
inline constexpr double SpinMarginSeconds = 0.0002;

// One sleep never exceeds this, so window events and the browser host keep being serviced at very low caps.
inline constexpr double MaximumSleepSeconds = 0.02;

// Real seconds left before the next frame may run. Interval and elapsed time are in scaled game time, as
// Host_FilterTime measures them, so the remainder is divided by the time scale.
inline double RemainingSeconds(double scaledInterval, double scaledElapsed, double timeScale) {
    if (!(timeScale > 0.0) || !(scaledInterval > scaledElapsed)) {
        return 0.0;
    }
    return (scaledInterval - scaledElapsed) / timeScale;
}

// Seconds to sleep before returning to the engine loop; zero when the wait is too short to be worth a sleep.
inline double SleepSeconds(double remainingSeconds) {
    if (!(remainingSeconds > SpinMarginSeconds)) {
        return 0.0;
    }
    return (std::min)(remainingSeconds - SpinMarginSeconds, MaximumSleepSeconds);
}

} // namespace cse::frame_limiter
