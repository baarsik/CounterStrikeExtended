#include "bot_brain_clock.h"

#include <limits>

namespace cse::botbrain_clock {

unsigned char CarryMsec(float elapsed, unsigned char msec, double &carry) {
    constexpr double MillisecondsPerSecond = 1000.0;
    // The game multiplies floats, which may give a little more than the time that passed.
    constexpr double RoundedUp = 0.0001;
    const double lost = static_cast<double>(elapsed) * MillisecondsPerSecond - msec;
    const bool roundedDown = lost > -RoundedUp && lost < 1.0;
    if (!roundedDown || msec == std::numeric_limits<unsigned char>::max()) {
        carry = 0.0;
        return msec;
    }

    carry += lost;
    if (carry < 1.0) {
        return msec;
    }

    carry -= 1.0;
    return static_cast<unsigned char>(msec + 1);
}

} // namespace cse::botbrain_clock
