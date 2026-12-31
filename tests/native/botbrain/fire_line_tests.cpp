// Whether a shot may hit somebody the shooter does not aim at.

#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "cstrike/regamedll/bot_brain_fire.h"
#include "cstrike/regamedll/bot_brain_weapons.h"

namespace {

using cse::botbrain_fire::Attack;
using cse::botbrain_fire::Body;
using cse::botbrain_fire::MateBlocks;
using cse::botbrain_fire::MateGuard;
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

Body Mate(float x, float y, float height = 72.0f) {
    return { { x - PlayerHalfWidth, y - PlayerHalfWidth, 0.0f }, { x + PlayerHalfWidth, y + PlayerHalfWidth, height },
        true };
}

Body Enemy(float x, float y) {
    Body body = Mate(x, y);
    body.mate = false;
    return body;
}

bool Blocks(std::initializer_list<Body> bodies, float pitch = 0.0f, float yaw = 0.0f, Attack attack = Attack::Shot) {
    return MateBlocks(attack, Gun, Direction(pitch, yaw), bodies.begin(), bodies.size());
}

// A teammate in the line keeps a gun silent, near and as far as people mind one.
void TestMateInLine() {
    constexpr float DuckedHeight = 36.0f;
    CHECK(!Blocks({}));
    CHECK(Blocks({ Mate(33.0f, 0.0f) }));
    CHECK(Blocks({ Mate(150.0f, 0.0f) }));
    CHECK(Blocks({ Mate(600.0f, 0.0f) }));
    CHECK(!Blocks({ Mate(1000.0f, 0.0f) }));
    CHECK(Blocks({ Mate(0.0f, 150.0f) }, 0.0f, 90.0f));
    CHECK(!Blocks({ Mate(-60.0f, 0.0f) }));
    CHECK(!Blocks({ Mate(0.0f, 33.0f) }));

    // A little aside is still in it, more is not, however near.
    for (const float side : { -1.0f, 1.0f }) {
        for (const float distance : { 40.0f, 150.0f, 600.0f }) {
            CHECK(Blocks({ Mate(distance, side * 22.0f) }));
            CHECK(!Blocks({ Mate(distance, side * 26.0f) }));
        }
    }

    // Over one that ducks, and over the head of one who stands.
    CHECK(!Blocks({ Mate(100.0f, 0.0f, DuckedHeight) }));
    CHECK(Blocks({ Mate(100.0f, 0.0f, DuckedHeight) }, 15.0f));
    CHECK(!Blocks({ Mate(100.0f, 0.0f) }, -20.0f));
}

// A teammate on the head of a ducked player, whose gun is 6 units under his feet, is in no shot but one upwards.
void TestMateOnHead() {
    constexpr float DuckedGunHeight = 30.0f;
    constexpr float DuckedTop = 36.0f;
    constexpr bb_vec3 DuckedGun = { 0.0f, 0.0f, DuckedGunHeight };
    Body above = Mate(0.0f, 0.0f);
    above.low.z += DuckedTop;
    above.high.z += DuckedTop;
    constexpr float Turn = 10.0f;
    for (float yaw = 0.0f; yaw < 360.0f; yaw += Turn) {
        CHECK(!MateBlocks(Attack::Shot, DuckedGun, Direction(0.0f, yaw), &above, 1));
    }

    CHECK(MateBlocks(Attack::Shot, DuckedGun, Direction(-60.0f, 0.0f), &above, 1));
}

// Whoever the line meets first counts.
void TestEnemyBeforeMate() {
    CHECK(!Blocks({ Enemy(150.0f, 0.0f) }));
    CHECK(!Blocks({ Enemy(150.0f, 0.0f), Mate(200.0f, 0.0f) }));
    CHECK(!Blocks({ Mate(200.0f, 0.0f), Enemy(150.0f, 0.0f) }));
    CHECK(Blocks({ Enemy(150.0f, 0.0f), Mate(100.0f, 0.0f) }));
    CHECK(Blocks({ Enemy(150.0f, 60.0f), Mate(200.0f, 0.0f) }));
    CHECK(Blocks({ Enemy(150.0f, 0.0f), Mate(300.0f, 0.0f), Mate(100.0f, 0.0f) }));
}

// A slash is kept from a teammate it would reach, and from no other.
void TestMateBeforeKnife() {
    const auto slashes = [](std::initializer_list<Body> bodies) {
        return !Blocks(bodies, 0.0f, 0.0f, Attack::Knife);
    };
    CHECK(slashes({}));
    CHECK(!slashes({ Mate(33.0f, 0.0f) }));
    CHECK(!slashes({ Mate(90.0f, 0.0f) }));
    CHECK(slashes({ Mate(110.0f, 0.0f) }));
    CHECK(slashes({ Mate(-33.0f, 0.0f) }));
    CHECK(slashes({ Enemy(45.0f, 0.0f), Mate(80.0f, 0.0f) }));

    // It hits at once, so none goes on as he comes.
    MateGuard guard;
    CHECK(guard.Lets(Attack::Knife, true, false, 50.0f));
    CHECK(!guard.Lets(Attack::Knife, true, true, 50.01f));
    CHECK(guard.Lets(Attack::Knife, true, false, 50.02f));
}

// The time of a command of a bot that sends one every hundredth of a second.
float CommandTime(int command) {
    constexpr float FirstTime = 50.0f;
    constexpr float CommandSeconds = 0.01f;
    return FirstTime + static_cast<float>(command) * CommandSeconds;
}

void TestGuard() {
    // Nobody in the way: the key does what the bot wants.
    MateGuard free;
    CHECK(free.Lets(Attack::Shot, true, false, CommandTime(0)));
    CHECK(!free.Lets(Attack::Shot, false, false, CommandTime(1)));

    // No press begins with a teammate in the line, however long he stands there, but as soon as he is gone.
    MateGuard waits;
    for (int command = 0; command < 100; command++) {
        CHECK(!waits.Lets(Attack::Shot, true, true, CommandTime(command)));
    }

    CHECK(waits.Lets(Attack::Shot, true, false, CommandTime(100)));

    // A burst goes on as one runs through it.
    MateGuard burst;
    for (int command = 0; command < 100; command++) {
        CHECK(burst.Lets(Attack::Shot, true, command >= 20 && command < 35, CommandTime(command)));
    }

    // It stops when he stays, and does not begin anew before he has gone.
    MateGuard stays;
    int fired = 0;
    for (int command = 0; command < 100; command++) {
        fired += stays.Lets(Attack::Shot, true, command >= 20, CommandTime(command)) ? 1 : 0;
    }

    CHECK(fired >= 38 && fired <= 42);
    CHECK(stays.Lets(Attack::Shot, true, false, CommandTime(100)));

    // Let go and pressed again behind him is a new press.
    MateGuard again;
    CHECK(again.Lets(Attack::Shot, true, false, CommandTime(0)));
    CHECK(again.Lets(Attack::Shot, true, true, CommandTime(1)));
    CHECK(!again.Lets(Attack::Shot, false, true, CommandTime(2)));
    CHECK(!again.Lets(Attack::Shot, true, true, CommandTime(3)));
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
    TestMateInLine();
    TestMateOnHead();
    TestEnemyBeforeMate();
    TestMateBeforeKnife();
    TestGuard();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d line of fire check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("Line of fire checks passed");
    return 0;
}
