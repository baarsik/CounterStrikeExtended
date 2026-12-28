// When a recorded bot pays for being in a teammate's way, and how much.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>

#include "cstrike/regamedll/bot_brain_beside.h"

namespace {

using cse::botbrain_beside::AtOpening;
using cse::botbrain_beside::Beside;
using cse::botbrain_beside::PolicyAnswers;
using cse::botbrain_beside::ShareOfCost;
using cse::botbrain_beside::WayDirections;
using cse::botbrain_beside::WayReach;
using cse::botbrain_watch::BotMover;
using cse::botbrain_watch::BotMoverCount;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "beside_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr float Run = 250.0f;
constexpr float Creep = 40.0f;
constexpr float OpenGroundShare = 0.5f;

bool Near(float value, float expected) {
    constexpr float Tolerance = 1e-4f;
    return std::fabs(value - expected) < Tolerance;
}

// Two bots that stand in a door, well into the round, with no enemy about.
Beside InDoor() {
    Beside beside;
    beside.distance = 40.0f;
    beside.atOpening = true;
    beside.sinceLive = 30.0f;
    beside.sinceEnemy = 60.0f;
    return beside;
}

float ShareAt(float distance, bool atOpening) {
    Beside beside = InDoor();
    beside.distance = distance;
    beside.atOpening = atOpening;
    return ShareOfCost(beside);
}

// In a door a step back still costs, the less the farther, and nothing from 130 units on.
void TestDistanceInDoor() {
    CHECK(Near(ShareAt(0.0f, true), 1.0f));
    CHECK(Near(ShareAt(59.9f, true), 1.0f));
    CHECK(Near(ShareAt(60.0f, true), 1.0f));
    CHECK(Near(ShareAt(67.0f, true), 0.9f));
    CHECK(Near(ShareAt(95.0f, true), 0.5f));
    CHECK(Near(ShareAt(123.0f, true), 0.1f));
    CHECK(ShareAt(129.9f, true) > 0.0f);
    CHECK(ShareAt(130.0f, true) == 0.0f);
    CHECK(ShareAt(500.0f, true) == 0.0f);
}

// On open ground people are 60 to 130 units apart nearly as often as bots.
void TestDistanceOnOpenGround() {
    CHECK(Near(ShareAt(0.0f, false), OpenGroundShare));
    CHECK(Near(ShareAt(59.9f, false), OpenGroundShare));
    CHECK(ShareAt(60.0f, false) == 0.0f);
    CHECK(ShareAt(95.0f, false) == 0.0f);
}

// One that stops where another wants to pass is in the way, and so is who runs into it.
void TestSpeeds() {
    constexpr float BelowRunning = 99.9f;
    constexpr float JustRunning = 100.1f;
    Beside beside = InDoor();
    beside.speed = Run;
    CHECK(ShareOfCost(beside) == 1.0f);
    beside.speed = Creep;
    beside.mateSpeed = Run;
    CHECK(ShareOfCost(beside) == 1.0f);
    beside.speed = Run;
    CHECK(ShareOfCost(beside) == 0.0f);
    // Each of the two by itself, from both sides of 100 units a second.
    beside.speed = BelowRunning;
    CHECK(ShareOfCost(beside) == 1.0f);
    beside.speed = JustRunning;
    CHECK(ShareOfCost(beside) == 0.0f);
    beside.speed = Run;
    beside.mateSpeed = BelowRunning;
    CHECK(ShareOfCost(beside) == 1.0f);
    beside.mateSpeed = JustRunning;
    CHECK(ShareOfCost(beside) == 0.0f);
    // A group that runs through a door together, a step apart.
    beside.distance = 95.0f;
    CHECK(ShareOfCost(beside) == 0.0f);
}

// The first moment counts: a policy without memory cannot tell how long it has stood there.
void TestRound() {
    Beside beside = InDoor();
    beside.sinceLive = 0.0f;
    CHECK(ShareOfCost(beside) == 0.0f);
    beside.sinceLive = 5.9f;
    CHECK(ShareOfCost(beside) == 0.0f);
    beside.sinceLive = 6.0f;
    CHECK(ShareOfCost(beside) == 1.0f);
    // A round whose start nobody saw is under way.
    beside.sinceLive = -1.0f;
    CHECK(ShareOfCost(beside) == 1.0f);
}

void TestEnemy() {
    Beside beside = InDoor();
    beside.sinceEnemy = 0.0f;
    CHECK(ShareOfCost(beside) == 0.0f);
    beside.sinceEnemy = 0.4f;
    CHECK(ShareOfCost(beside) == 0.0f);
    beside.sinceEnemy = 0.5f;
    CHECK(ShareOfCost(beside) == 1.0f);
    beside.sinceEnemy = std::numeric_limits<float>::infinity();
    CHECK(ShareOfCost(beside) == 1.0f);
}

// A bot pays while the policy moves it or it is freed from where the policy took it.
void TestWhoPays() {
    for (std::size_t index = 0; index < BotMoverCount; index++) {
        const BotMover mover = static_cast<BotMover>(index);
        const bool pays = mover == BotMover::Policy || mover == BotMover::Unstick || mover == BotMover::WalkOn;
        CHECK(PolicyAnswers(mover, true) == pays);
        // Blocked on a run to the bomb or to a hostage, a bot is freed just so.
        CHECK(!PolicyAnswers(mover, false));
    }
}

// How far a body can go in each direction between two long walls, its middle so far from
// where it would touch each, turned by degrees.
std::array<float, WayDirections> BetweenWalls(float left, float right, float degrees) {
    constexpr float FullTurn = 360.0f;
    constexpr float DegreesToRadians = 3.14159265f / 180.0f;
    std::array<float, WayDirections> ways {};
    for (std::size_t index = 0; index < WayDirections; index++) {
        const float angle = (FullTurn * static_cast<float>(index) / WayDirections - degrees) * DegreesToRadians;
        const float across = std::sin(angle);
        const float room = across > 0.0f ? left : right;
        ways[index] = std::fmin(WayReach, room / std::fmax(std::fabs(across), 1e-6f));
    }

    return ways;
}

void TestOpenings() {
    std::array<float, WayDirections> open {};
    open.fill(WayReach);
    CHECK(!AtOpening(open));
    std::array<float, WayDirections> shut {};
    CHECK(!AtOpening(shut));

    // A body is 32 units wide, so that ways of 99.8 and 100.2 units leave it 67.8 and 68.2.
    constexpr float Step = 22.5f;
    for (std::size_t turn = 0; turn < WayDirections; turn++) {
        const float degrees = Step * static_cast<float>(turn);
        CHECK(AtOpening(BetweenWalls(20.0f, 12.0f, degrees)));
        CHECK(AtOpening(BetweenWalls(1.0f, 1.0f, degrees)));
        CHECK(AtOpening(BetweenWalls(47.8f, 20.0f, degrees)));
        CHECK(!AtOpening(BetweenWalls(48.2f, 20.0f, degrees)));
    }

    // Along a single wall.
    CHECK(!AtOpening(BetweenWalls(0.0f, 1000.0f, 0.0f)));

    // At either end of a corridor that goes no farther, and where it bends a little.
    constexpr float TooShort = 63.9f;
    constexpr float FarEnough = 64.0f;
    for (std::size_t end : { std::size_t { 0 }, WayDirections / 2 }) {
        std::array<float, WayDirections> deadEnd = BetweenWalls(10.0f, 10.0f, 0.0f);
        const std::size_t bend = end + 1;
        for (std::size_t direction : { (end + WayDirections - 1) % WayDirections, end, bend }) {
            deadEnd[direction] = TooShort;
        }

        CHECK(!AtOpening(deadEnd));
        deadEnd[bend] = FarEnough;
        CHECK(AtOpening(deadEnd));
    }
}

} // namespace

int main() {
    TestDistanceInDoor();
    TestDistanceOnOpenGround();
    TestSpeeds();
    TestRound();
    TestEnemy();
    TestWhoPays();
    TestOpenings();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("beside tests passed");
    return 0;
}
