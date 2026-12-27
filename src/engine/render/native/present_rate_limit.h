#pragma once

#include <algorithm>

namespace cse {
namespace render {

// Decides which frames to show so that no more reach the display than it can show. Frames keep to a schedule instead of
// a minimum gap, so uneven frame times do not lower the rate of a game that runs about as fast as the display.
class PresentRateLimit {
public:
    // Whether a frame at the given time may be shown. A refresh rate of zero sets no limit.
    bool IsDue(double seconds, float refreshRate) const {
        return refreshRate <= 0.0f || seconds >= nextSeconds_;
    }

    // Call for a frame that was shown. One that found no image to draw to leaves its turn to the next frame.
    void CountShown(double seconds, float refreshRate) {
        if (refreshRate <= 0.0f) {
            return;
        }
        // The schedule may lag by one frame, so a slower game with uneven frame times loses none of them. It never lags
        // further, so a stall is not made up with a burst.
        nextSeconds_ = std::max(nextSeconds_ + 1.0 / refreshRate, seconds);
    }

private:
    double nextSeconds_ = 0.0;
};

}
}
