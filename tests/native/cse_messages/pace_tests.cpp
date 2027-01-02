// Checks how many bytes a receiver gets over time.
#include "test_messages.h"

#include <cmath>
#include <limits>

using namespace test;

namespace {
constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kNotANumber = std::numeric_limits<double>::quiet_NaN();
constexpr std::size_t kFastBurst = 1024;

// Sends full parts for this long, as often as the pace allows, and returns the bytes.
std::size_t Send(Pace& pace, double start, double seconds, double rate, double framesPerSecond) {
    std::size_t sent = 0;
    const int frames = static_cast<int>(seconds * framesPerSecond);
    for (int frame = 0; frame <= frames; ++frame) {
        const double now = start + frame / framesPerSecond;
        while (pace.Room(now, rate) >= kMaxPartBytesOnWire) {
            pace.Spend(kMaxPartBytesOnWire);
            sent += kMaxPartBytesOnWire;
        }
    }
    return sent;
}

void TestSpeed() {
    constexpr double kSeconds = 20.0;
    const std::pair<double, double> speeds[] = {{20000.0, 5000.0}, {30000.0, 7500.0}, {32768.0, 8192.0},
        {100000.0, 8192.0}, {1e300, 8192.0}, {kInfinity, 8192.0}, {1000.0, 250.0}, {999.0, 250.0}, {0.0, 250.0},
        {-5.0, 250.0}, {-kInfinity, 250.0}, {kNotANumber, 250.0}};
    for (const auto& [rate, bytesPerSecond] : speeds) {
        for (const double framesPerSecond : {20.0, 100.0, 1000.0}) {
            Pace pace;
            const double sent = static_cast<double>(Send(pace, 5000.0, kSeconds, rate, framesPerSecond));
            assert(sent <= bytesPerSecond * kSeconds + kFastBurst);
            assert(sent >= bytesPerSecond * kSeconds - kMaxPartBytesOnWire);
        }
    }
}

void TestBurst() {
    Pace pace;
    assert(pace.Room(0.0, 100000.0) == kFastBurst);
    // Asking changes nothing.
    assert(pace.Room(0.0, 100000.0) == kFastBurst);
    pace.Spend(1000);
    assert(pace.Room(0.0, 100000.0) == 24);
    // A receiver that waited an hour, or whose clock jumped ahead, gets one burst.
    assert(pace.Room(3600.0, 100000.0) == kFastBurst && pace.Room(1e300, 100000.0) == kFastBurst);
    // A slow one can always get a full part, but not two.
    assert(pace.Room(1e300, 1000.0) == kMaxPartBytesOnWire);
    Pace slow;
    assert(slow.Room(0.0, 0.0) == kMaxPartBytesOnWire);
    slow.Spend(kMaxPartBytesOnWire);
    assert(slow.Room(0.1, 0.0) == 25 && slow.Room(0.5, 0.0) == 125 && slow.Room(1.0, 0.0) == kMaxPartBytesOnWire);
}

void TestClock() {
    Pace pace;
    assert(pace.Room(100.0, 32768.0) == kFastBurst);
    pace.Spend(kFastBurst);
    assert(pace.Room(100.0, 32768.0) == 0);
    // It goes on from the earlier time.
    assert(pace.Room(1.0, 32768.0) == 0 && pace.Room(1.0625, 32768.0) == 512);
    for (const double bad : {kNotANumber, kInfinity, -kInfinity}) {
        assert(pace.Room(bad, 32768.0) == 0);
    }
    assert(pace.Room(1.0625, 32768.0) == 512 && pace.Room(1.09375, 32768.0) == 768);

    // What was sent beyond the room is paid back first.
    pace.Spend(768 + 512);
    assert(pace.Room(1.09375, 32768.0) == 0 && pace.Room(1.15625, 32768.0) == 0);
    assert(pace.Room(1.1875, 32768.0) == 256);
    pace.Reset();
    assert(pace.Room(0.0, 32768.0) == kFastBurst);
}
} // namespace

int main() {
    TestSpeed();
    TestBurst();
    TestClock();
}
