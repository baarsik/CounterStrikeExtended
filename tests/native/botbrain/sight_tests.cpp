// Which enemies ZBot must overlook under a bbot with a reaction.

#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "cstrike/regamedll/bbot_sight.h"

namespace {

using cse::bbot::EnemySight;
using cse::bbot::IsNoticed;
using cse::bbot::Overlooks;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "sight_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr int LastPlayer = 32;
constexpr std::uint32_t Nobody = 0;
constexpr std::uint32_t Everybody = ~0u;

std::uint32_t Only(int entityIndex) {
    return 1u << (entityIndex - 1);
}

bb_known_enemy Known(bool noticed, bool pending, float noticedTime) {
    bb_known_enemy enemy {};
    enemy.entity_index = 1;
    enemy.noticed = noticed ? 1 : 0;
    enemy.pending = pending ? 1 : 0;
    enemy.noticed_time = noticedTime;
    return enemy;
}

EnemySight Living(int entityIndex) {
    return { entityIndex, false, true, false };
}

void TestNoticed() {
    constexpr float Now = 100.0f;
    CHECK(IsNoticed(Known(true, false, Now), Now));
    // A decision is up to 40 ms old, and a hitch of the server makes it older.
    CHECK(IsNoticed(Known(true, false, Now - 0.04f), Now));
    CHECK(IsNoticed(Known(true, false, Now - 0.25f), Now));
    CHECK(!IsNoticed(Known(true, false, Now - 0.26f), Now));
    // The clock starts again with a map.
    CHECK(!IsNoticed(Known(true, false, Now + 0.01f), Now));
    // Neither one still pending, whatever the bot knew before, nor one out of sight.
    CHECK(!IsNoticed(Known(false, true, Now), Now));
    CHECK(!IsNoticed(Known(false, true, -1.0f), Now));
    CHECK(!IsNoticed(Known(false, false, Now), Now));
}

void TestLiving() {
    for (int index = 1; index <= LastPlayer; index++) {
        CHECK(!Overlooks(Living(index), Only(index)));
        CHECK(!Overlooks(Living(index), Everybody));
        CHECK(Overlooks(Living(index), Nobody));
        CHECK(Overlooks(Living(index), ~Only(index)));
        // That ZBot saw it a moment ago, or fights it, does not make it noticed.
        CHECK(Overlooks({ index, false, true, true }, ~Only(index)));
    }
}

void TestDead() {
    // Noticed or not, the library's list of the latest decision says nothing of the dead.
    for (const std::uint32_t noticed : { Nobody, Everybody }) {
        CHECK(!Overlooks({ 3, false, false, true }, noticed));
        CHECK(Overlooks({ 3, false, false, false }, noticed));
    }
}

void TestTeammate() {
    for (const bool alive : { false, true }) {
        for (const bool wasInSight : { false, true }) {
            CHECK(!Overlooks({ 3, true, alive, wasInSight }, Nobody));
        }
    }
}

void TestNoPlayer() {
    for (const int index : { -1, 0, LastPlayer + 1, 1000 }) {
        CHECK(Overlooks(Living(index), Everybody));
    }
}

} // namespace

int main() {
    TestNoticed();
    TestLiving();
    TestDead();
    TestTeammate();
    TestNoPlayer();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    return 0;
}
