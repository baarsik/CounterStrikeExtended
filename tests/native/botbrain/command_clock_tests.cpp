// How long a learned bot's commands last: together as long as the time they cover.

#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "cstrike/regamedll/bot_brain_clock.h"

namespace {

using cse::botbrain_clock::CarryMsec;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "command_clock_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr float MillisecondsPerSecond = 1000.0f;
constexpr int MostMsec = 255;
// What float times may add to the one millisecond that is still to come.
constexpr double Rounding = 0.001;

// As the game does it, in CBot::ThrottledMsec.
unsigned char GameMsec(float elapsed) {
    const int msec = static_cast<int>(elapsed * MillisecondsPerSecond);
    return static_cast<unsigned char>(msec > MostMsec ? MostMsec : msec);
}

// Whether 10,000 commands, one every seconds from start on, last as long as they take, and
// each as long as the game says or 1 ms more.
bool FollowsTime(double start, double seconds) {
    constexpr int Commands = 10000;
    double carry = 0.0;
    double sum = 0.0;
    const float first = static_cast<float>(start);
    float last = first;
    for (int index = 1; index <= Commands; index++) {
        const float now = static_cast<float>(start + index * seconds);
        const unsigned char msec = GameMsec(now - last);
        const int added = CarryMsec(now - last, msec, carry) - msec;
        sum += msec + added;
        last = now;
        const double passed = (static_cast<double>(now) - first) * MillisecondsPerSecond;
        if (added < 0 || added > 1 || std::fabs(passed - sum) > 1.0 + Rounding) {
            std::fprintf(stderr, "from %g s, every %g s: command %d adds %d, %g ms of %g\n", start, seconds, index,
                added, sum, passed);
            return false;
        }
    }

    return true;
}

void TestFollowsTime() {
    constexpr double Hour = 3600.0;
    for (const double start : { 1.0, 100.0, Hour, 10.0 * Hour, 60.0 * Hour }) {
        for (const double seconds : { 0.005, 0.0083, 0.01, 0.0105, 0.0109, 0.0155, 0.02, 0.0299, 0.03 }) {
            CHECK(FollowsTime(start, seconds));
        }
    }
}

// Binary fractions, so that sums are exact: 15.625 ms.
constexpr float Step = 1.0f / 64.0f;
constexpr unsigned char StepMsec = 15;
constexpr double StepRest = 0.625;

void TestCarries() {
    double carry = 0.0;
    CHECK(CarryMsec(Step, StepMsec, carry) == StepMsec);
    CHECK(carry == StepRest);
    CHECK(CarryMsec(Step, StepMsec, carry) == StepMsec + 1);
    CHECK(carry == 2.0 * StepRest - 1.0);
    // Two commands in one frame.
    CHECK(CarryMsec(0.0f, 0, carry) == 0);
    CHECK(carry == 2.0 * StepRest - 1.0);
}

// The command keeps the game's msec, and nothing is left for the next.
bool StartsAgain(float elapsed, unsigned char msec) {
    double carry = 0.9;
    return CarryMsec(elapsed, msec, carry) == msec && carry == 0.0;
}

void TestStartsAgain() {
    // A gap longer than a command can last.
    CHECK(StartsAgain(0.2555f, MostMsec));
    CHECK(StartsAgain(10.0f, MostMsec));
    // A clock that goes back, whose msec the game takes from a negative number.
    CHECK(StartsAgain(-Step, static_cast<unsigned char>(-StepMsec)));
    CHECK(StartsAgain(-100.0f, 0));
    // The game counted from another time, or gave a frozen bot no time.
    CHECK(StartsAgain(1.0f, StepMsec));
    CHECK(StartsAgain(Step, 0));
    // The longest command.
    double carry = 0.9;
    CHECK(CarryMsec(0.2545f, MostMsec - 1, carry) == MostMsec);
}

} // namespace

int main() {
    TestFollowsTime();
    TestCarries();
    TestStartsAgain();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d command clock check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("Command clock checks passed");
    return 0;
}
