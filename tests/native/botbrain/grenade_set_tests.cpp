// Putting what a demo's messages tell of grenades together to throws, and the
// file they are written to.

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "demo/grenade_set.h"
#include "demo_fixture.h"

namespace {

using namespace cse::botbrain::demo;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "grenade_set_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool Near(float value, float expected) {
    constexpr float Tolerance = 0.011f;
    return std::fabs(value - expected) <= Tolerance;
}

constexpr int Explosive = 4;
constexpr int Flash = 25;
constexpr int Smoke = 9;
constexpr int Recorder = 1;
constexpr int Mate = 2;
constexpr int Unseen = 3;
constexpr int Entity = 80;
constexpr float StepSeconds = 0.05f;
constexpr float ViewYaw = 90.0f;
constexpr float RunSpeed = 250.0f;
constexpr float RoundSeconds = 100.0f;
// The explosion's sprite above the grenade it stands for.
constexpr float SpriteLift = 65.6f;

// A game of a recorder and a teammate in sight, seen message by message.
class Game {
public:
    Game() {
        m_teams[Recorder] = BB_TEAM_CT;
        m_teams[Mate] = BB_TEAM_CT;
        m_teams[Unseen] = BB_TEAM_TERRORIST;
        m_players[0].entity_index = Recorder;
        m_players[1].entity_index = Mate;
        m_players[1].origin = { 1000.0f, 0.0f, 0.0f };
        for (bb_player_state &player : m_players) {
            player.flags = BB_PLAYER_ALIVE;
            player.view_angles.y = ViewYaw;
            player.velocity.x = RunSpeed;
        }

        m_snapshot.players = m_players;
        m_snapshot.player_count = 2;
        m_snapshot.time = 10.0f;
        m_snapshot.round.time_remaining = RoundSeconds;
    }

    float Time() const {
        return m_snapshot.time;
    }

    // One message, then the clock moves on.
    void Step(const std::vector<SeenGrenade> &seen, const std::vector<GrenadeSignal> &signals = {}) {
        m_tracker.Add(m_snapshot, Recorder, m_teams, seen, signals);
        m_snapshot.time += StepSeconds;
        m_snapshot.round.time_remaining -= StepSeconds;
    }

    // Messages until the seconds are over, the grenade flying along x.
    void Fly(SeenGrenade grenade, float seconds, float speed) {
        const int steps = static_cast<int>(std::lround(seconds / StepSeconds));
        for (int step = 0; step < steps; step++) {
            Step({ grenade });
            grenade.origin.x += speed * StepSeconds;
        }
    }

    void KillMate() {
        m_players[1].flags = 0;
    }

    std::vector<GrenadeThrow> Throws() {
        m_tracker.Finish();
        return m_tracker.TakeThrows();
    }

private:
    PlayerTeams m_teams {};
    bb_player_state m_players[2] {};
    bb_snapshot m_snapshot {};
    GrenadeTracker m_tracker;
};

SeenGrenade Grenade(int weaponId, int thrower, float x) {
    SeenGrenade grenade;
    grenade.entity = Entity;
    grenade.weaponId = weaponId;
    grenade.thrower = thrower;
    grenade.origin.x = x;
    return grenade;
}

GrenadeSignal Signal(GrenadeSignalKind kind, int entity, int weaponId, float x) {
    GrenadeSignal signal;
    signal.kind = kind;
    signal.entity = entity;
    signal.weaponId = weaponId;
    signal.origin.x = x;
    return signal;
}

// Seen from the hand to its burst, with the radio call in the same message.
void TestOwnThrow() {
    constexpr float FlightSeconds = 1.6f;
    constexpr float BurstX = 900.0f;
    Game game;
    const float thrownAt = game.Time();
    game.Step({ Grenade(Flash, Recorder, 30.0f) }, { Signal(GrenadeSignalKind::Called, Recorder, 0, 0.0f) });
    game.Fly(Grenade(Flash, Recorder, 60.0f), FlightSeconds - StepSeconds, 500.0f);
    const float burstAt = game.Time();
    game.Step({}, { Signal(GrenadeSignalKind::Burst, Entity, Flash, BurstX) });

    const std::vector<GrenadeThrow> throws = game.Throws();
    CHECK(throws.size() == 1);
    if (throws.size() == 1) {
        const GrenadeThrow &thrown = throws.front();
        CHECK(thrown.flags == (GrenadeThrowSeen | GrenadeBurstKnown | GrenadeCalled | GrenadeByRecorder));
        CHECK(thrown.weaponId == Flash && thrown.thrower == Recorder && thrown.team == BB_TEAM_CT);
        CHECK(Near(thrown.thrownAt, thrownAt) && Near(thrown.burstAt, burstAt));
        CHECK(Near(thrown.timeRemaining, RoundSeconds));
        CHECK(Near(thrown.origin.x, 0.0f) && Near(thrown.burst.x, BurstX));
        CHECK(Near(thrown.view.y, ViewYaw) && Near(thrown.velocity.x, RunSpeed));
    }
}

// An explosion names no entity: it belongs to the explosive that was near,
// whose height it takes, and makes no second throw.
void TestExplosionFindsItsGrenade() {
    constexpr float FlightSeconds = 1.6f;
    Game game;
    game.Fly(Grenade(Explosive, Mate, 1020.0f), FlightSeconds, 100.0f);
    GrenadeSignal burst = Signal(GrenadeSignalKind::Burst, 0, Explosive, 1190.0f);
    burst.origin.z = SpriteLift;
    game.Step({}, { burst });
    // Another, far off, that nobody saw.
    burst.origin.x = -3000.0f;
    game.Step({}, { burst });

    const std::vector<GrenadeThrow> throws = game.Throws();
    CHECK(throws.size() == 2);
    for (const GrenadeThrow &thrown : throws) {
        const bool known = thrown.thrower == Mate;
        CHECK((thrown.flags & GrenadeBurstKnown) != 0);
        CHECK(((thrown.flags & GrenadeThrowSeen) != 0) == known);
        CHECK(Near(thrown.burst.x, known ? 1190.0f : -3000.0f) && Near(thrown.burst.z, 0.0f));
        // Unseen, it was thrown a fuse before it went off.
        CHECK(known || (thrown.thrower == 0 && Near(thrown.burstAt - thrown.thrownAt, 1.6f)));
    }
}

// Only a call and a burst: the call names the thrower.
void TestCallNamesThrower() {
    Game game;
    game.Step({}, { Signal(GrenadeSignalKind::Called, Unseen, 0, 0.0f) });
    game.Fly(Grenade(Smoke, Mate, 1020.0f), 1.55f, 0.0f);
    game.Step({}, { Signal(GrenadeSignalKind::Burst, Entity + 1, Flash, 500.0f) });
    const std::vector<GrenadeThrow> throws = game.Throws();
    int called = 0;
    for (const GrenadeThrow &thrown : throws) {
        if ((thrown.flags & GrenadeCalled) != 0) {
            called++;
            CHECK(thrown.thrower == Unseen && thrown.team == BB_TEAM_TERRORIST);
            CHECK(thrown.weaponId == Flash && Near(thrown.burst.x, 500.0f));
        }
    }

    CHECK(called == 1);
}

// A smoke that lies there smoking comes into sight again, its thrower beside
// it: one throw. One that was never met before it lay still was no throw then.
void TestSmokeComesBack() {
    constexpr float BurstX = 100.0f;
    constexpr int LyingEntity = Entity + 5;
    Game game;
    game.Fly(Grenade(Smoke, Recorder, 30.0f), 2.0f, 35.0f);
    game.Step({}, { Signal(GrenadeSignalKind::Burst, Entity, Smoke, BurstX) });
    for (int step = 0; step < 100; step++) {
        game.Step({});
    }

    SeenGrenade lying = Grenade(Smoke, Mate, 5000.0f);
    lying.entity = LyingEntity;
    for (int step = 0; step < 20; step++) {
        game.Step({ Grenade(Smoke, Recorder, BurstX), lying });
    }

    const std::vector<GrenadeThrow> throws = game.Throws();
    CHECK(throws.size() == 1);
    if (throws.size() == 1) {
        CHECK(throws.front().thrower == Recorder && Near(throws.front().burst.x, BurstX));
    }
}

// Out of hearing, a grenade went off where it was last seen as its fuse ran
// out; one lost from sight before has no burst.
void TestUnheardBurst() {
    Game heardNothing;
    heardNothing.Fly(Grenade(Flash, Recorder, 30.0f), 1.6f, 100.0f);
    std::vector<GrenadeThrow> throws = heardNothing.Throws();
    CHECK(throws.size() == 1);
    CHECK(throws.size() == 1 && (throws.front().flags & GrenadeBurstGuessed) != 0 && throws.front().burstAt > 0.0f);

    Game lost;
    lost.Fly(Grenade(Flash, Recorder, 30.0f), 0.5f, 100.0f);
    throws = lost.Throws();
    CHECK(throws.size() == 1);
    CHECK(throws.size() == 1 && (throws.front().flags & (GrenadeBurstGuessed | GrenadeBurstKnown)) == 0
        && throws.front().burstAt == 0.0f);
}

// How many throws come of an own flash, lost from sight and seen again beside
// its thrower after so long.
std::size_t ThrowsAfterAbsence(float seconds) {
    Game game;
    game.Fly(Grenade(Flash, Recorder, 30.0f), 0.2f, 0.0f);
    const int steps = static_cast<int>(std::lround(seconds / StepSeconds));
    // The clock has moved on by one step since it was last seen.
    for (int step = 1; step < steps; step++) {
        game.Step({});
    }

    game.Step({ Grenade(Flash, Recorder, 30.0f) });
    return game.Throws().size();
}

// How many throws come of an own flash and a call so long after it.
std::size_t ThrowsWithCallAfter(float seconds) {
    Game game;
    game.Fly(Grenade(Flash, Recorder, 30.0f), seconds, 0.0f);
    game.Step({ Grenade(Flash, Recorder, 30.0f) }, { Signal(GrenadeSignalKind::Called, Recorder, 0, 0.0f) });
    return game.Throws().size();
}

// How many throws come of an explosive and an explosion so far from it.
std::size_t ThrowsWithExplosionAt(float distance) {
    Game game;
    game.Fly(Grenade(Explosive, Recorder, 30.0f), 1.6f, 0.0f);
    game.Step({}, { Signal(GrenadeSignalKind::Burst, 0, Explosive, 30.0f + distance) });
    return game.Throws().size();
}

// Within a limit two signs are of one throw, just outside it of two.
// Whether a flash of the recorder's, who stands at 0, first seen this far from him counts as seen leaving his hand.
bool SeenThrownFrom(float distance) {
    Game game;
    game.Fly(Grenade(Flash, Recorder, distance), 0.5f, 100.0f);
    const std::vector<GrenadeThrow> throws = game.Throws();
    return throws.size() == 1 && (throws.front().flags & GrenadeThrowSeen) != 0;
}

void TestLimits() {
    CHECK(ThrowsAfterAbsence(1.9f) == 1);
    CHECK(ThrowsAfterAbsence(2.1f) == 2);
    CHECK(ThrowsWithCallAfter(0.25f) == 1);
    CHECK(ThrowsWithCallAfter(0.35f) == 2);
    CHECK(ThrowsWithExplosionAt(480.0f) == 1);
    CHECK(ThrowsWithExplosionAt(520.0f) == 2);
    CHECK(SeenThrownFrom(140.0f));
    CHECK(!SeenThrownFrom(160.0f));
}

// A smoke has no fuse to run out: out of hearing, nobody knows where it went off.
void TestUnheardSmoke() {
    Game game;
    game.Fly(Grenade(Smoke, Recorder, 30.0f), 1.6f, 100.0f);
    const std::vector<GrenadeThrow> throws = game.Throws();
    CHECK(throws.size() == 1 && (throws.front().flags & (GrenadeBurstGuessed | GrenadeBurstKnown)) == 0);
}

// A grenade that appears where a dead player lies did not just leave his hand.
void TestDeadThrower() {
    Game game;
    game.KillMate();
    game.Fly(Grenade(Flash, Mate, 1020.0f), 0.5f, 100.0f);
    const std::vector<GrenadeThrow> throws = game.Throws();
    CHECK(throws.size() == 1 && (throws.front().flags & GrenadeThrowSeen) == 0);
}

// A throw known only from its call has its time, also on the round's clock.
void TestCallAlone() {
    Game game;
    game.Step({}, { Signal(GrenadeSignalKind::Called, Unseen, 0, 0.0f) });
    const std::vector<GrenadeThrow> throws = game.Throws();
    CHECK(throws.size() == 1 && throws.front().flags == GrenadeCalled && throws.front().weaponId == 0);
    CHECK(throws.size() == 1 && Near(throws.front().timeRemaining, RoundSeconds));
}

GrenadeFile Read(const demo_fixture::Demo &demo) {
    DemoReader reader;
    GrenadeFile grenades;
    std::string error;
    CHECK(reader.OpenMemory(demo.Finish(), error));
    CHECK(ReadGrenades(reader, grenades, error) && error.empty());
    CHECK(grenades.mapName == "de_test");
    return grenades;
}

// A flash in flight beside the players, thrown by one of them.
void SeeFlash(demo_fixture::Demo &demo, int thrower) {
    demo.See(Entity, demo_fixture::FlashModel, demo_fixture::MoveTypeBounce, thrower, 30);
}

// A player's own demo: a grenade that lies on the ground is no throw, the dead
// carry nothing, and a clock that starts afresh ends every throw before it.
void TestOwnDemo() {
    constexpr int LyingEntity = Entity + 1;
    demo_fixture::Demo demo(false);
    demo.Count(Explosive, 1);
    demo.Count(Flash, 2);
    demo.See(LyingEntity, demo_fixture::ExplosiveModel, demo_fixture::MoveTypeToss, Mate, 20);
    demo.Send(100.0f);
    demo.Count(Flash, 1);
    SeeFlash(demo, Recorder);
    demo.See(LyingEntity, demo_fixture::ExplosiveModel, demo_fixture::MoveTypeToss, Mate, 60);
    demo.Send(100.5f);
    demo.Send(101.0f, false);
    // The clock starts afresh, and the same entity is thrown again.
    demo.Count(Flash, 0);
    SeeFlash(demo, Recorder);
    demo.Send(5.0f);
    SeeFlash(demo, Recorder);
    demo.Send(5.1f);
    SeeFlash(demo, Recorder);
    demo.Send(5.2f);

    const GrenadeFile grenades = Read(demo);
    CHECK(grenades.recorderEntity == Recorder);
    CHECK(grenades.throws.size() == 2);
    if (grenades.throws.size() == 2) {
        CHECK(Near(grenades.throws[0].thrownAt, 100.5f) && Near(grenades.throws[1].thrownAt, 5.0f));
        for (const GrenadeThrow &thrown : grenades.throws) {
            CHECK(thrown.weaponId == Flash && thrown.thrower == Recorder && thrown.team == BB_TEAM_CT);
            CHECK(thrown.flags == (GrenadeThrowSeen | GrenadeByRecorder));
        }
    }

    const GrenadeCarry expected[] = {
        { 100.0f, { 1, 2, 0 } }, { 100.5f, { 1, 1, 0 } }, { 101.0f, { 0, 0, 0 } }, { 5.0f, { 1, 0, 0 } },
    };
    constexpr std::size_t ExpectedCount = sizeof(expected) / sizeof(expected[0]);
    CHECK(grenades.carries.size() == ExpectedCount);
    for (std::size_t index = 0; index < ExpectedCount && index < grenades.carries.size(); index++) {
        CHECK(Near(grenades.carries[index].time, expected[index].time));
        CHECK(grenades.carries[index].counts == expected[index].counts);
    }
}

// HLTV's demo names no recorder, whatever entity its proxy has.
void TestSpectatorDemo() {
    demo_fixture::Demo demo(true);
    demo.Count(Flash, 2);
    demo.Send(100.0f);
    SeeFlash(demo, Recorder);
    demo.Send(100.5f);

    const GrenadeFile grenades = Read(demo);
    CHECK(grenades.recorderEntity == 0 && grenades.carries.empty());
    CHECK(grenades.throws.size() == 1);
    CHECK(grenades.throws.size() == 1 && grenades.throws.front().thrower == Recorder
        && grenades.throws.front().flags == GrenadeThrowSeen);
}

// An own throw that no entity showed: the one count that falls with the call,
// or right after it, tells its kind.
void TestKindFromCount() {
    demo_fixture::Demo demo(false);
    demo.Count(Explosive, 1);
    demo.Count(Flash, 1);
    demo.Count(Smoke, 1);
    demo.Send(10.0f);
    // With the call, as he buys another flash.
    demo.Call(Recorder);
    demo.Count(Smoke, 0);
    demo.Count(Flash, 2);
    demo.Send(20.0f);
    // The recorder's grenade has nothing to do with a teammate's call.
    demo.Call(Mate);
    demo.Count(Flash, 1);
    demo.Send(30.0f);
    // Right after the call.
    demo.Call(Recorder);
    demo.Send(40.0f);
    demo.Count(Flash, 0);
    demo.Send(40.2f);
    // Too long after it, and before it.
    demo.Call(Recorder);
    demo.Send(50.0f);
    demo.Count(Explosive, 0);
    demo.Send(50.3f);
    demo.Call(Recorder);
    demo.Send(50.4f);
    // New grenades are none thrown.
    demo.Count(Explosive, 1);
    demo.Count(Flash, 1);
    demo.Send(60.0f);
    // Dead as he threw, he lost both.
    demo.Call(Recorder);
    demo.Send(70.0f);
    demo.Send(70.1f, false);

    const GrenadeFile grenades = Read(demo);
    const struct {
        float time;
        int thrower;
        int weaponId;
    } expected[] = {
        { 20.0f, Recorder, Smoke }, { 30.0f, Mate, 0 }, { 40.0f, Recorder, Flash }, { 50.0f, Recorder, 0 },
        { 50.4f, Recorder, 0 },     { 70.0f, Recorder, 0 },
    };
    constexpr std::size_t ExpectedCount = sizeof(expected) / sizeof(expected[0]);
    CHECK(grenades.throws.size() == ExpectedCount);
    for (std::size_t index = 0; index < ExpectedCount && index < grenades.throws.size(); index++) {
        const GrenadeThrow &thrown = grenades.throws[index];
        CHECK(Near(thrown.thrownAt, expected[index].time) && thrown.thrower == expected[index].thrower);
        CHECK(thrown.weaponId == expected[index].weaponId);
    }

    // The same second of a clock that starts afresh is another one.
    demo_fixture::Demo restarted(false);
    restarted.Count(Explosive, 1);
    restarted.Count(Flash, 1);
    restarted.Send(10.0f);
    restarted.Call(Recorder);
    restarted.Count(Explosive, 0);
    restarted.Send(20.0f);
    restarted.Send(5.0f);
    restarted.Call(Recorder);
    restarted.Count(Flash, 0);
    restarted.Send(20.0f);
    const std::vector<GrenadeThrow> throws = Read(restarted).throws;
    CHECK(throws.size() == 2 && throws[0].weaponId == Explosive && throws[1].weaponId == Flash);
}

void TestFile() {
    GrenadeFile written;
    written.mapName = "de_test";
    written.netProtocol = 48;
    written.recorderEntity = Recorder;
    written.mapCrc = 0x451B6DA9u;
    GrenadeThrow thrown;
    thrown.thrownAt = 12.5f;
    thrown.burstAt = 14.0f;
    thrown.weaponId = Explosive;
    thrown.thrower = Mate;
    thrown.team = BB_TEAM_CT;
    thrown.flags = GrenadeThrowSeen | GrenadeBombPlanted;
    thrown.timeRemaining = 33.0f;
    thrown.entity = Entity;
    thrown.origin = { 1.0f, 2.0f, 3.0f };
    thrown.velocity = { 4.0f, 5.0f, 6.0f };
    thrown.view = { 7.0f, 8.0f, 9.0f };
    thrown.burst = { 10.0f, 11.0f, 12.0f };
    written.throws.push_back(thrown);
    GrenadeCarry carry;
    carry.time = 3.0f;
    carry.counts = { 1, 2, 0 };
    written.carries.push_back(carry);
    carry.time = 12.5f;
    carry.counts = { 0, 2, 0 };
    written.carries.push_back(carry);

    const std::vector<std::uint8_t> bytes = SerializeGrenades(written);
    CHECK(bytes.size() == GrenadeHeaderBytes + GrenadeThrowBytes + 2 * GrenadeCarryBytes);
    GrenadeFile read;
    std::string error;
    CHECK(ParseGrenades(bytes, read, error) && error.empty());
    CHECK(read.mapName == written.mapName && read.mapCrc == written.mapCrc);
    CHECK(read.recorderEntity == Recorder && read.netProtocol == 48);
    CHECK(SerializeGrenades(read) == bytes);
    CHECK(read.throws.size() == 1 && read.throws.front().burst.z == 12.0f
        && read.throws.front().flags == thrown.flags);
    CHECK(read.carries.size() == 2 && read.carries.back().counts == carry.counts);

    // Every shorter file and a longer one are refused, and so is another version.
    for (std::size_t size = 0; size < bytes.size(); size++) {
        const std::vector<std::uint8_t> cut(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size));
        CHECK(!ParseGrenades(cut, read, error));
    }

    std::vector<std::uint8_t> wrong = bytes;
    wrong.push_back(0);
    CHECK(!ParseGrenades(wrong, read, error));
    wrong = bytes;
    wrong[8] = 2;
    CHECK(!ParseGrenades(wrong, read, error));
    // Counts no file could hold.
    constexpr std::size_t ThrowCountOffset = 92;
    wrong = bytes;
    for (std::size_t index = 0; index < 4; index++) {
        wrong[ThrowCountOffset + index] = 0xFF;
    }

    CHECK(!ParseGrenades(wrong, read, error));
}

} // namespace

int main() {
    TestOwnThrow();
    TestExplosionFindsItsGrenade();
    TestCallNamesThrower();
    TestSmokeComesBack();
    TestUnheardBurst();
    TestLimits();
    TestUnheardSmoke();
    TestDeadThrower();
    TestCallAlone();
    TestOwnDemo();
    TestSpectatorDemo();
    TestKindFromCount();
    TestFile();

    if (g_failures != 0) {
        std::fprintf(stderr, "%d grenade set check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("grenade set: all checks passed");
    return 0;
}
