// How far rules may turn a learned bot's view within a second.

#include <cstdio>

#include "cstrike/regamedll/bot_brain_turn.h"

namespace {

using cse::botbrain_turn::TurnLimit;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "turn_limit_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

// Binary fractions, so that sums are exact.
constexpr float Start = 100.0f;
constexpr float Step = 1.0f / 64.0f;
constexpr float HalfTurn = 180.0f;

// Turns the view by degrees in steps equal turns, one every Step seconds; returns the
// time of the last.
float Turn(TurnLimit &limit, float time, float degrees, int steps) {
    for (int index = 0; index < steps; index++) {
        time += Step;
        limit.Turned(time, degrees / static_cast<float>(steps));
    }

    return time;
}

void TestSingleTurn() {
    TurnLimit limit;
    CHECK(limit.Allows(Start, HalfTurn));
    CHECK(limit.Allows(Start, -HalfTurn));

    // Half a turn from rest goes through to its end, also while its target
    // moves on a little as the bot runs.
    constexpr int Steps = 32;
    constexpr float Drift = 16.0f;
    float left = HalfTurn;
    float time = Start;
    for (int index = 0; index < Steps; index++) {
        CHECK(limit.Allows(time, left));
        limit.Turned(time, HalfTurn / Steps);
        left += (Drift - HalfTurn) / Steps;
        time += Step;
    }
}

void TestChainedTurns() {
    constexpr int Steps = 16;
    for (const float way : { 1.0f, -1.0f }) {
        TurnLimit limit;
        const float time = Turn(limit, Start, way * 120.0f, Steps);
        CHECK(limit.Allows(time, way * 80.0f));
        CHECK(!limit.Allows(time, way * 81.0f));
        CHECK(!limit.Allows(time, way * HalfTurn));
        // Back again is no spin.
        CHECK(limit.Allows(time, way * -HalfTurn));
    }

    // Settling on a target is none either.
    TurnLimit spent;
    const float time = Turn(spent, Start, 240.0f, Steps);
    CHECK(spent.Allows(time, 5.0f));
    CHECK(!spent.Allows(time, 6.0f));
}

void TestForgetting() {
    constexpr int Steps = 16;
    TurnLimit limit;
    const float time = Turn(limit, Start, HalfTurn, Steps);
    CHECK(!limit.Allows(time + 0.5f, HalfTurn));
    CHECK(limit.Allows(time + 1.05f, HalfTurn));

    // A turn after a long pause does not bring back what was before it.
    limit.Turned(time + 10.0f, 1.0f);
    CHECK(limit.Allows(time + 10.0f, HalfTurn));

    limit.Reset();
    Turn(limit, Start, HalfTurn, Steps);
    limit.Reset();
    CHECK(limit.Allows(time, HalfTurn));

    // The clock starts again with a new map.
    Turn(limit, Start, HalfTurn, Steps);
    CHECK(limit.Allows(1.0f, HalfTurn));
    limit.Turned(1.0f, 1.0f);
    CHECK(limit.Allows(1.0f, HalfTurn));
}

void TestManyCommands() {
    constexpr int Commands = 1024;
    constexpr float Seconds = 0.5f;
    constexpr float Total = 128.0f;
    TurnLimit limit;
    for (int index = 0; index < Commands; index++) {
        limit.Turned(Start + Seconds * static_cast<float>(index) / Commands, Total / Commands);
    }

    CHECK(limit.Allows(Start + Seconds, 71.0f));
    CHECK(!limit.Allows(Start + Seconds, 73.0f));
}

} // namespace

int main() {
    TestSingleTurn();
    TestChainedTurns();
    TestForgetting();
    TestManyCommands();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d turn limit check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("Turn limit checks passed");
    return 0;
}
