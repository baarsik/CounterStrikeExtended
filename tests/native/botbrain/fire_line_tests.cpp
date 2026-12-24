// Whether a shot may hit somebody the shooter does not aim at.

#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "cstrike/regamedll/bot_brain_fire.h"
#include "cstrike/regamedll/bot_brain_weapons.h"

namespace {

using cse::botbrain_fire::Attack;
using cse::botbrain_fire::MayHit;
using cse::botbrain_fire::Reach;
using cse::botbrain_fire::ReachAtPlayer;
namespace weapons = cse::botbrain_weapons;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "fire_line_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr float GunHeight = 53.0f;
constexpr bb_vec3 Gun = { 0.0f, 0.0f, GunHeight };

constexpr float ShotRange = 8192.0f;
constexpr float SlashRange = 80.0f;
constexpr float HostageHalfWidth = 10.0f;
constexpr float HostageHeight = 62.0f;
constexpr float PlayerHalfWidth = 16.0f;

bb_vec3 Direction(float pitch, float yaw) {
    constexpr float Radians = 3.14159265f / 180.0f;
    const float level = std::cos(pitch * Radians);
    return { level * std::cos(yaw * Radians), level * std::sin(yaw * Radians), -std::sin(pitch * Radians) };
}

bool HitsWithin(const Reach &reach, float pitch, float yaw, float x, float y, Attack attack) {
    return MayHit(attack, Gun, Direction(pitch, yaw), reach, { x - HostageHalfWidth, y - HostageHalfWidth, 0.0f },
        { x + HostageHalfWidth, y + HostageHalfWidth, HostageHeight });
}

// Whether an attack from the origin with this view, in degrees, that goes through nobody
// may hit a hostage with its feet at x and y.
bool Hits(float pitch, float yaw, float x, float y, float reach = ShotRange, Attack attack = Attack::Shot) {
    return HitsWithin({ reach, reach }, pitch, yaw, x, y, attack);
}

// Whether a shot along x may hit a hostage when it hits a player at enemy first, both
// given by the middles of their boxes.
bool HitsPast(int weapon, float enemy, float x, float y, bool hitsShield = false) {
    const Reach reach = ReachAtPlayer(weapon, ShotRange, enemy - PlayerHalfWidth, hitsShield);
    return HitsWithin(reach, 0.0f, 0.0f, x, y, Attack::Shot);
}

void TestStraight() {
    CHECK(Hits(0.0f, 0.0f, 300.0f, 0.0f));
    CHECK(Hits(0.0f, 90.0f, 0.0f, 300.0f));
    CHECK(Hits(0.0f, 225.0f, -300.0f, -300.0f));
    CHECK(Hits(5.0f, 0.0f, 300.0f, 0.0f));
    // Right beside the shooter, who looks at it.
    CHECK(Hits(0.0f, 0.0f, 32.0f, 0.0f));
}

void TestPast() {
    // Edge to edge 20 units aside: within the spread from 300 units on, not beside the gun.
    for (const float side : { -30.0f, 30.0f }) {
        CHECK(Hits(0.0f, 0.0f, 300.0f, side));
        CHECK(Hits(0.0f, 0.0f, 1500.0f, side));
        CHECK(!Hits(0.0f, 0.0f, 60.0f, side));
    }

    // The margin grows with the distance, but not without end.
    CHECK(!Hits(0.0f, 0.0f, 300.0f, 40.0f));
    CHECK(Hits(0.0f, 0.0f, 900.0f, 45.0f));
    CHECK(!Hits(0.0f, 0.0f, 3000.0f, 60.0f));
    // Over its head.
    CHECK(Hits(-5.0f, 0.0f, 300.0f, 0.0f));
    CHECK(!Hits(-20.0f, 0.0f, 300.0f, 0.0f));
}

void TestBehind() {
    CHECK(!Hits(0.0f, 180.0f, 300.0f, 0.0f));
    CHECK(!Hits(0.0f, 0.0f, -40.0f, 0.0f));
    CHECK(!Hits(0.0f, 90.0f, 300.0f, 0.0f));
}

// The shot hits a player's box this far away; a hostage counts that is nearer, whatever
// the way from the gun to its feet.
void TestReach() {
    const auto enemyAt = [](float distance) { return distance - PlayerHalfWidth; };
    CHECK(Hits(0.0f, 0.0f, 60.0f, 20.0f, enemyAt(90.0f)));
    CHECK(Hits(0.0f, 0.0f, 40.0f, 16.0f, enemyAt(70.0f)));
    CHECK(Hits(0.0f, 0.0f, 300.0f, 20.0f, enemyAt(330.0f)));
    // Behind that player.
    CHECK(!Hits(0.0f, 0.0f, 120.0f, 0.0f, enemyAt(90.0f)));
    CHECK(!Hits(0.0f, 0.0f, 1040.0f, 0.0f, enemyAt(1000.0f)));
}

// Rounds that go through a player go on to the hostage behind, as far from the gun as
// the round does that.
void TestThroughPlayer() {
    constexpr float Behind = 40.0f;
    constexpr float Past = 1.0f;
    struct Piercing {
        int weapon;
        float range;
    };
    constexpr Piercing PiercingWeapons[] = { { weapons::Deagle, 1000.0f }, { weapons::Ak47, 5000.0f },
        { weapons::M4a1, 4000.0f }, { weapons::Galil, 4000.0f }, { weapons::Famas, 4000.0f },
        { weapons::Aug, 4000.0f }, { weapons::Sg552, 4000.0f }, { weapons::Sg550, 4000.0f },
        { weapons::M249, 4000.0f }, { weapons::Awp, 8000.0f }, { weapons::Scout, 5000.0f },
        { weapons::G3sg1, 5000.0f } };
    for (const Piercing &piercing : PiercingWeapons) {
        const float last = piercing.range + PlayerHalfWidth;
        for (const float enemy : { 60.0f, 300.0f, 900.0f, last }) {
            CHECK(HitsPast(piercing.weapon, enemy, enemy + Behind, 0.0f));
            CHECK(HitsPast(piercing.weapon, enemy, enemy - Behind, 0.0f));
            CHECK(!HitsPast(piercing.weapon, enemy, enemy + Behind, 0.0f, true));
        }

        CHECK(HitsPast(piercing.weapon, 300.0f, 1500.0f, 0.0f));
        CHECK(!HitsPast(piercing.weapon, last + Past, last + Past + Behind, 0.0f));
        CHECK(HitsPast(piercing.weapon, last + Past, last + Past - Behind, 0.0f));
    }

    // Every other weapon: the pistols, submachine guns and shotguns, and none at all.
    constexpr int LastWeapon = 30;
    for (int weapon = weapons::NoWeapon; weapon <= LastWeapon; weapon++) {
        bool pierces = false;
        for (const Piercing &piercing : PiercingWeapons) {
            pierces = pierces || piercing.weapon == weapon;
        }

        for (const float enemy : { 60.0f, 300.0f, 900.0f }) {
            CHECK(pierces || !HitsPast(weapon, enemy, enemy + Behind, 0.0f));
            CHECK(HitsPast(weapon, enemy, enemy - Behind, 0.0f));
        }
    }
}

// A hostage close behind the enemy but aside of it keeps no bot from firing, though one
// before it at the same distance from the line does. What goes through the enemy spreads
// on, so one far behind it does as well.
void TestAsideBehind() {
    for (const float side : { -1.0f, 1.0f }) {
        CHECK(HitsPast(weapons::M4a1, 1000.0f, 1040.0f, side * 20.0f));
        CHECK(!HitsPast(weapons::M4a1, 1000.0f, 1040.0f, side * 30.0f));
        CHECK(HitsPast(weapons::M4a1, 1000.0f, 940.0f, side * 30.0f));
        CHECK(HitsPast(weapons::M4a1, 200.0f, 800.0f, side * 40.0f));
        CHECK(HitsPast(weapons::M4a1, 300.0f, 3000.0f, side * 30.0f));
        CHECK(!HitsPast(weapons::M4a1, 300.0f, 3000.0f, side * 60.0f));
    }

    // Never wider than for one before the enemy.
    CHECK(!HitsPast(weapons::M4a1, 60.0f, 100.0f, 25.0f));
}

// Whether a slash hits a hostage: it traces a line of 48 units and then a ducked
// player's hull along that.
bool Slashes(const bb_vec3 &direction, float x, float y) {
    constexpr int Steps = 96;
    constexpr float StepLength = 0.5f;
    constexpr float HalfWidth = 16.0f;
    constexpr float HalfHeight = 18.0f;
    for (int step = 0; step <= Steps; step++) {
        const float along = static_cast<float>(step) * StepLength;
        const float z = Gun.z + direction.z * along;
        if (std::fabs(Gun.x + direction.x * along - x) <= HostageHalfWidth + HalfWidth
            && std::fabs(Gun.y + direction.y * along - y) <= HostageHalfWidth + HalfWidth
            && z >= -HalfHeight && z <= HostageHeight + HalfHeight) {
            return true;
        }
    }

    return false;
}

void TestKnife() {
    for (const float distance : { 30.0f, 54.0f, 60.0f, 74.0f }) {
        CHECK(Hits(0.0f, 0.0f, distance, 0.0f, SlashRange, Attack::Knife));
        CHECK(Hits(0.0f, 0.0f, distance, 24.0f, SlashRange, Attack::Knife));
    }

    // Out of reach, aside, behind, and behind the player it hits.
    CHECK(!Hits(0.0f, 0.0f, 100.0f, 0.0f, SlashRange, Attack::Knife));
    CHECK(!Hits(0.0f, 0.0f, 50.0f, 40.0f, SlashRange, Attack::Knife));
    CHECK(!Hits(0.0f, 0.0f, -30.0f, 0.0f, SlashRange, Attack::Knife));
    CHECK(!Hits(0.0f, 0.0f, 70.0f, 0.0f, 40.0f, Attack::Knife));

    // Whatever a slash hits is held back, wherever the hostage stands.
    constexpr float Around = 84.0f;
    constexpr float Spacing = 3.0f;
    constexpr float Touching = HostageHalfWidth + 16.0f;
    int slashed = 0;
    int missed = 0;
    for (const float yaw : { 0.0f, 20.0f, 45.0f }) {
        for (const float pitch : { -30.0f, 0.0f, 15.0f, 40.0f, 70.0f }) {
            const bb_vec3 direction = Direction(pitch, yaw);
            for (float x = -Around; x <= Around; x += Spacing) {
                for (float y = -Around; y <= Around; y += Spacing) {
                    const bool apart = std::fabs(x) > Touching || std::fabs(y) > Touching;
                    if (apart && Slashes(direction, x, y)) {
                        slashed++;
                        missed += Hits(pitch, yaw, x, y, SlashRange, Attack::Knife) ? 0 : 1;
                    }
                }
            }
        }
    }

    CHECK(slashed > 1000 && missed == 0);
}

} // namespace

int main() {
    TestStraight();
    TestPast();
    TestBehind();
    TestReach();
    TestThroughPlayer();
    TestAsideBehind();
    TestKnife();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d line of fire check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("Line of fire checks passed");
    return 0;
}
