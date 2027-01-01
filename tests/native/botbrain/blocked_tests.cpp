// When a learned bot that holds keys and gets nowhere is freed, and how.

#include <cmath>
#include <cstdio>
#include <optional>
#include <vector>

#include "cstrike/regamedll/bot_brain_blocked.h"

namespace {

using cse::botbrain_blocked::BlockedSeconds;
using cse::botbrain_blocked::BlockTest;
using cse::botbrain_blocked::Frees;
using cse::botbrain_blocked::Moment;
using cse::botbrain_blocked::MoveKeys;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "blocked_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr float Start = 100.0f;
constexpr float Step = 0.01f;
constexpr MoveKeys Forward = { 1, 0 };
constexpr MoveKeys None = { 0, 0 };

bool Same(const std::optional<MoveKeys> &keys, int forward, int side) {
    return keys.has_value() && keys->forward == forward && keys->side == side;
}

// Follows a bot until its keys are replaced; returns the seconds that took, or -1 if limit passed first.
template <typename Change>
float SecondsUntilFreed(BlockTest &test, Moment &moment, float limit, Change change) {
    const float start = moment.time;
    while (moment.time - start < limit) {
        change(moment);
        if (test.Follow(moment).has_value()) {
            return moment.time - start;
        }

        moment.time += Step;
    }

    return -1.0f;
}

Moment Pressing() {
    Moment moment;
    moment.time = Start;
    moment.keys = Forward;
    return moment;
}

void TestWhen() {
    constexpr float Long = 20.0f;
    constexpr float Tolerance = 2.0f * Step;
    // Against a wall, also one it slides along a little, jumps at, or lets go of for a decision or two.
    {
        BlockTest test;
        Moment moment = Pressing();
        const float seconds = SecondsUntilFreed(test, moment, Long, [](Moment &now) {
            now.origin.x = 10.0f * std::sin(now.time);
            now.origin.z = 40.0f * std::fabs(std::sin(5.0f * now.time));
        });
        CHECK(std::fabs(seconds - BlockedSeconds) < Tolerance);
    }
    {
        BlockTest test;
        Moment moment = Pressing();
        int command = 0;
        const float seconds = SecondsUntilFreed(test, moment, Long, [&command](Moment &now) {
            now.keys = command++ % 40 < 8 ? None : Forward;
        });
        CHECK(seconds > BlockedSeconds && seconds < 1.5f * BlockedSeconds);
    }

    // Not one that walks, however slowly people do, nor one that stands without a key or taps one, nor
    // one that climbs.
    {
        BlockTest test;
        Moment moment = Pressing();
        CHECK(SecondsUntilFreed(test, moment, Long, [](Moment &now) {
            now.origin.y += 40.0f * Step;
        }) < 0.0f);
    }
    {
        BlockTest test;
        Moment moment = Pressing();
        moment.keys = None;
        CHECK(SecondsUntilFreed(test, moment, Long, [](Moment &) {}) < 0.0f);
        CHECK(!test.Counts());
        int command = 0;
        const auto taps = [&command](Moment &now) {
            now.keys = command++ % 60 < 30 ? Forward : None;
        };
        CHECK(SecondsUntilFreed(test, moment, Long, taps) < 0.0f);
    }
    {
        BlockTest test;
        Moment moment = Pressing();
        moment.climbs = true;
        CHECK(SecondsUntilFreed(test, moment, Long, [](Moment &now) {
            now.origin.z += 100.0f * Step;
        }) < 0.0f);
        CHECK(SecondsUntilFreed(test, moment, Long, [](Moment &) {}) > 0.0f);
    }

    // What came before a gap, a step back in time or Reset does not count.
    {
        BlockTest test;
        Moment moment = Pressing();
        constexpr float Almost = 0.9f * BlockedSeconds;
        CHECK(SecondsUntilFreed(test, moment, Almost, [](Moment &) {}) < 0.0f);
        CHECK(test.Counts() && std::fabs(test.Since() - Start) < Tolerance);
        moment.time += 1.0f;
        CHECK(SecondsUntilFreed(test, moment, Almost, [](Moment &) {}) < 0.0f);
        moment.time = Start;
        CHECK(SecondsUntilFreed(test, moment, Almost, [](Moment &) {}) < 0.0f);
        test.Reset();
        CHECK(!test.Counts());
        CHECK(SecondsUntilFreed(test, moment, Almost, [](Moment &) {}) < 0.0f);
    }
}

// The keys that a bot which stays blocked gets, each once, until its own count again.
std::vector<MoveKeys> Tries(Moment moment) {
    BlockTest test;
    CHECK(SecondsUntilFreed(test, moment, 10.0f, [](Moment &) {}) > 0.0f);
    std::vector<MoveKeys> tries;
    while (const std::optional<MoveKeys> keys = test.Follow(moment)) {
        if (tries.empty() || !Same(keys, tries.back().forward, tries.back().side)) {
            tries.push_back(*keys);
        }

        moment.time += Step;
    }

    CHECK(!test.Counts());
    return tries;
}

void TestHow() {
    // Without a way: aside, to the other side, back.
    std::vector<MoveKeys> tries = Tries(Pressing());
    CHECK(tries.size() == 3);
    CHECK(Same(tries[0], 0, -1) && Same(tries[1], 0, 1) && Same(tries[2], -1, 0));

    // With a way a little to the right of where it pushes: to the right first.
    Moment moment = Pressing();
    moment.hasWay = true;
    moment.viewYaw = 170.0f;
    moment.wayYaw = 150.0f;
    tries = Tries(moment);
    CHECK(tries.size() == 3);
    CHECK(Same(tries[0], 0, 1) && Same(tries[1], 0, -1) && Same(tries[2], -1, 0));

    // One that pushes elsewhere than its way leads goes that way first, its view as it was: here the way
    // lies behind it to the left, over the border of the angles.
    moment.wayYaw = -55.0f;
    tries = Tries(moment);
    CHECK(tries.size() == 4);
    CHECK(Same(tries[0], -1, -1) && Same(tries[1], 0, -1) && Same(tries[2], 0, 1) && Same(tries[3], -1, 0));
}

void TestUntilFree() {
    // It has its own keys back once it has come a player's width away, and is not freed again at once.
    BlockTest test;
    Moment moment = Pressing();
    CHECK(SecondsUntilFreed(test, moment, 10.0f, [](Moment &) {}) > 0.0f);
    const float start = moment.time;
    constexpr float RunSpeed = 200.0f;
    while (test.Follow(moment).has_value()) {
        moment.origin.y += RunSpeed * Step;
        moment.time += Step;
    }

    CHECK(std::fabs(moment.origin.y - 34.0f) < 3.0f);
    CHECK(moment.time - start < 0.2f);
    CHECK(SecondsUntilFreed(test, moment, 10.0f, [](Moment &) {}) >= BlockedSeconds - 2.0f * Step);

    // While it goes, its view turns and the way over the ground stays.
    BlockTest turning;
    moment = Pressing();
    CHECK(SecondsUntilFreed(turning, moment, 10.0f, [](Moment &) {}) > 0.0f);
    CHECK(Same(turning.Follow(moment), 0, -1));
    moment.viewYaw = 90.0f;
    CHECK(Same(turning.Follow(moment), 1, 0));
}

// Where a bot is that the swinging door of de_nuke carries to and fro: 40 units over the ground and back in .8 s.
void Swing(Moment &moment) {
    constexpr float Range = 40.0f;
    constexpr float Period = 0.8f;
    const float part = std::fmod(moment.time - Start, Period) / Period;
    moment.origin.y = Range * (part < 0.5f ? 2.0f * part : 2.0f - 2.0f * part);
}

void TestCarried() {
    // One that a door carries to and fro moves all the time and is freed all the same, along its way first,
    // and what the door does to it meanwhile does not count as having come away.
    constexpr float Long = 20.0f;
    constexpr float Soon = 2.5f;
    {
        BlockTest test;
        Moment moment = Pressing();
        moment.hasWay = true;
        moment.wayYaw = 30.0f;
        const float seconds = SecondsUntilFreed(test, moment, Long, Swing);
        CHECK(seconds >= 0.0f && seconds < Soon);
        std::vector<MoveKeys> tries;
        while (const std::optional<MoveKeys> keys = test.Follow(moment)) {
            if (tries.empty() || !Same(keys, tries.back().forward, tries.back().side)) {
                tries.push_back(*keys);
            }

            moment.time += Step;
            Swing(moment);
        }

        CHECK(tries.size() == 4);
        CHECK(tries.size() == 4 && Same(tries[0], 1, -1) && Same(tries[1], 0, -1) && Same(tries[2], 0, 1)
            && Same(tries[3], -1, 0));
    }

    // Once it comes past where the door takes it, it has its own keys back.
    {
        BlockTest test;
        Moment moment = Pressing();
        CHECK(SecondsUntilFreed(test, moment, Long, Swing) >= 0.0f);
        const float from = moment.origin.y;
        moment.origin.y = from + 45.0f;
        CHECK(test.Follow(moment).has_value());
        moment.origin.y = from + 50.0f;
        CHECK(!test.Follow(moment).has_value());
    }

    // Not one that goes to and fro by its own keys, nor one that runs on or round in a wider ring.
    {
        BlockTest test;
        Moment moment = Pressing();
        CHECK(SecondsUntilFreed(test, moment, Long, [](Moment &now) {
            const float before = now.origin.y;
            Swing(now);
            now.keys = now.origin.y >= before ? Forward : MoveKeys { -1, 0 };
        }) < 0.0f);
    }
    {
        BlockTest test;
        Moment moment = Pressing();
        CHECK(SecondsUntilFreed(test, moment, Long, [](Moment &now) {
            constexpr float Radius = 40.0f;
            now.origin.x = Radius * std::cos(5.0f * now.time);
            now.origin.y = Radius * std::sin(5.0f * now.time);
        }) < 0.0f);
    }
}

void TestOnlyCarried() {
    // One that is to be freed from being carried alone holds its keys against a wall for as long as it likes,
    constexpr float Long = 20.0f;
    constexpr float Soon = 2.5f;
    {
        BlockTest test { Frees::Carried };
        Moment moment = Pressing();
        CHECK(SecondsUntilFreed(test, moment, Long, [](Moment &) {}) < 0.0f);
    }

    // and is freed from a door that carries it, as often as that happens, also where its way leads as it presses:
    // then the other sides follow.
    BlockTest test { Frees::Carried };
    Moment moment = Pressing();
    moment.hasWay = true;
    moment.wayYaw = moment.viewYaw + 8.0f;
    for (int time = 0; time < 3; time++) {
        const float seconds = SecondsUntilFreed(test, moment, Long, Swing);
        CHECK(seconds >= 0.0f && seconds < Soon);
        bool sideways = false;
        while (const std::optional<MoveKeys> keys = test.Follow(moment)) {
            sideways = sideways || keys->forward == 0;
            moment.time += Step;
            Swing(moment);
        }

        CHECK(sideways);
    }

    // Forgetting what it saw does not make it free others.
    test.Reset();
    Moment still = Pressing();
    CHECK(SecondsUntilFreed(test, still, Long, [](Moment &) {}) < 0.0f);
}

void TestNearestKeys() {
    static constexpr float Speed = 250.0f;
    static constexpr float RadiansPerDegree = 0.0174532925f;
    const auto toward = [](float degrees) {
        const float turn = degrees * RadiansPerDegree;
        return cse::botbrain_blocked::NearestKeys(Speed * std::cos(turn), -Speed * std::sin(turn));
    };
    // A few degrees to either side are still straight on.
    CHECK(Same(toward(8.0f), 1, 0) && Same(toward(-8.0f), 1, 0));
    CHECK(Same(toward(30.0f), 1, -1) && Same(toward(-60.0f), 1, 1));
    CHECK(Same(toward(90.0f), 0, -1) && Same(toward(-170.0f), -1, 0));
    CHECK(Same(cse::botbrain_blocked::NearestKeys(0.0f, 0.0f), 0, 0));
}

} // namespace

int main() {
    TestWhen();
    TestHow();
    TestUntilFree();
    TestCarried();
    TestOnlyCarried();
    TestNearestKeys();
    return g_failures == 0 ? 0 : 1;
}
