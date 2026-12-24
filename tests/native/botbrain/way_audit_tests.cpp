// Checks of the audit of navigation against recordings: people made up here
// move over the maps of map_fixture.h, some as players do and some as they
// cannot, and the audit must find and learn just what bots can repeat.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "demo/map_files.h"
#include "demo/snapshot_file.h"
#include "demo/threat_builder.h"
#include "demo/way_audit.h"
#include "map/movement.h"
#include "map/ways.h"
#include "map_fixture.h"
#include "navtool/nav_log.h"
#include "navtool/navtool.h"
#include "world.h"

namespace {

using namespace cse::botbrain;
using namespace cse::botbrain::demo;
using namespace botbrain_fixture;

int g_failures = 0;
std::string g_scratch;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "way_audit_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr float FrameSeconds = 0.01f;
constexpr char MapName[] = "way_audit_map";
constexpr std::uint32_t Plays = BB_PLAYER_ALIVE;

// ---------------------------------------------------------------- people

// One player's part of a recording, frame by frame. A sample that is not listed
// is one of a frame that did not hold the player.
struct Sample {
    Vec3 origin;
    std::uint32_t flags = Plays;
    int team = BB_TEAM_TERRORIST;
    bool listed = true;
};

using Trip = std::vector<Sample>;

Vec3 AlongWay(float beyond, float aside = 0.0f, float height = WayTop) {
    Vec3 place(0.0f, 0.0f, height);
    PlaceAlong(beyond, aside, place.x, place.y);
    return place;
}

constexpr float WayTakeoff = -4.0f;
constexpr float WayLanding = WayGap + 30.0f;

NavWay WayOver(float aside = 0.0f, WayStyle style = WayStyle::Jump) {
    NavWay way;
    way.takeoff = AlongWay(WayTakeoff, aside);
    way.landing = AlongWay(WayLanding, aside);
    way.style = style;
    return way;
}

// A player that goes over a way by itself, and then stands for a while.
// Running, it comes from behind the start at full speed.
Trip GoOver(const Bsp &map, const NavWay &way, bool running = false) {
    constexpr int MaxFrames = 300;
    constexpr int RestFrames = 20;
    constexpr float RunFrom = 128.0f;
    WayPlan plan;
    CHECK(PlanWay(map, way, plan));
    plan.runsIn = running;
    const MovementParams params;
    const PlayerMover mover(map, params, TraceMask::Navigation);
    const Vec3 along = (way.landing - way.takeoff) * (1.0f / Length2D(way.landing - way.takeoff));
    PlayerMoveState state = mover.Stand(running ? way.takeoff - along * RunFrom : plan.start);
    state.velocity = along * (running ? params.maxSpeed : 0.0f);
    WayProgress progress;
    WaySteps steps;
    Trip trip;
    int rest = 0;
    for (int frame = 0; frame < MaxFrames && rest < RestFrames; frame++) {
        Sample sample;
        sample.origin = state.origin;
        sample.flags |= (state.onGround ? BB_PLAYER_ON_GROUND : 0u) | (state.ducked ? BB_PLAYER_DUCKING : 0u);
        trip.push_back(sample);
        const Vec3 feet(state.origin.x, state.origin.y, PlayerMover::FeetZ(state));
        const WayOutcome outcome =
            SteerWay(plan, feet, state.velocity, state.onGround, params.maxSpeed, progress, steps);
        MoveInput input;
        if (outcome == WayOutcome::UnderWay && rest == 0) {
            input.yaw = steps.yaw;
            input.forward = steps.speed;
            input.jump = steps.jump;
            input.duck = steps.duck;
        } else {
            CHECK(rest > 0 || outcome == WayOutcome::Landed);
            rest++;
        }

        mover.Step(state, input);
    }

    CHECK(rest == RestFrames);
    return trip;
}

// A player that stands at a place, is moved from one place to the next in a
// straight line, whatever is there, and stands at the last. Feet positions.
Trip Pull(const std::vector<Vec3> &places, float seconds, std::uint32_t flags = 0) {
    constexpr int RestFrames = 10;
    const Vec3 lift(0.0f, 0.0f, StandingHalfHeight);
    Trip trip(RestFrames, { places.front() + lift });
    const int legs = static_cast<int>(places.size()) - 1;
    const int frames = static_cast<int>(std::lround(seconds / FrameSeconds)) / legs;
    for (int leg = 0; leg < legs; leg++) {
        const Vec3 &from = places[static_cast<std::size_t>(leg)];
        const Vec3 &to = places[static_cast<std::size_t>(leg) + 1];
        for (int frame = 1; frame < frames; frame++) {
            Sample sample;
            sample.origin = from + (to - from) * (static_cast<float>(frame) / static_cast<float>(frames)) + lift;
            sample.flags |= flags;
            trip.push_back(sample);
        }
    }

    trip.insert(trip.end(), RestFrames, { places.back() + lift });
    return trip;
}

// From one place to another through the air, up to a height above the first.
Trip Leap(const Vec3 &from, const Vec3 &to, float height, float seconds) {
    constexpr int RestFrames = 10;
    const Vec3 lift(0.0f, 0.0f, StandingHalfHeight);
    Trip trip(RestFrames, { from + lift });
    const int frames = static_cast<int>(std::lround(seconds / FrameSeconds));
    for (int frame = 1; frame < frames; frame++) {
        const float share = static_cast<float>(frame) / static_cast<float>(frames);
        Sample sample;
        sample.origin = from + (to - from) * share + lift;
        sample.origin.z += height * 4.0f * share * (1.0f - share);
        trip.push_back(sample);
    }

    trip.insert(trip.end(), RestFrames, { to + lift });
    return trip;
}

// ---------------------------------------------------------------- recordings

void WriteFile(const std::string &name, const std::vector<std::uint8_t> &bytes) {
    std::FILE *file = std::fopen((g_scratch + "/" + name).c_str(), "wb");
    CHECK(file != nullptr);
    if (file != nullptr) {
        CHECK(std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size());
        std::fclose(file);
    }
}

std::string Record(const std::string &name, const std::vector<Trip> &people, std::uint32_t crc,
    const std::string &mapName = MapName) {
    constexpr float StartSeconds = 100.0f;
    SnapshotFileHeader header;
    header.mapName = mapName;
    header.gameDirectory = "cstrike";
    header.recorderEntity = 1;
    header.maxClients = MaxPlayers;
    header.mapCrc = crc;
    const std::string path = g_scratch + "/" + name;
    std::string error;
    SnapshotWriter writer;
    CHECK(writer.Open(path, header, error));
    std::size_t frames = 0;
    for (const Trip &trip : people) {
        frames = std::max(frames, trip.size());
    }

    for (std::size_t frame = 0; frame < frames; frame++) {
        std::vector<bb_player_state> players;
        for (std::size_t person = 0; person < people.size(); person++) {
            if (frame >= people[person].size() || !people[person][frame].listed) {
                continue;
            }

            const Sample &sample = people[person][frame];
            bb_player_state player {};
            player.entity_index = static_cast<std::int32_t>(person) + 1;
            player.team = sample.team;
            player.flags = sample.flags;
            player.origin = { sample.origin.x, sample.origin.y, sample.origin.z };
            players.push_back(player);
        }

        bb_snapshot snapshot {};
        snapshot.time = StartSeconds + static_cast<float>(frame) * FrameSeconds;
        snapshot.self = SnapshotNoSelf;
        snapshot.players = players.data();
        snapshot.player_count = static_cast<std::uint32_t>(players.size());
        CHECK(writer.Write(snapshot, SnapshotCommands(), error));
    }

    CHECK(writer.Close(error));
    return path;
}

// A map with its recordings and what the audit makes of them.
struct Audited {
    std::vector<WayFinding> findings;
    std::vector<NavWay> ways;
    std::vector<WayUse> uses;
    WayAuditStats stats;
};

std::vector<std::uint8_t> MeshFor(const std::vector<std::uint8_t> &bsp) {
    return NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
}

void LoadFixture(const std::vector<std::uint8_t> &bsp, World &world, const std::vector<NavWay> &known = {}) {
    const std::vector<std::uint8_t> nav = MeshFor(bsp);
    std::string error;
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    if (!known.empty()) {
        const std::vector<std::uint8_t> ways = SerializeWays(world.MapCrc(), MinThreatRecordings, known);
        CHECK(world.LoadWays(ways.data(), ways.size(), error));
    }

    world.BuildGraph();
}

// Audits recordings of the people of each.
Audited AuditOf(const World &world, const std::vector<std::vector<Trip>> &recordings) {
    Audited result;
    WayAudit audit(world);
    for (const std::vector<Trip> &people : recordings) {
        SnapshotReader reader;
        std::string error;
        CHECK(reader.Open(Record("way_audit.bbsnap", people, world.MapCrc()), error));
        CHECK(audit.Add(reader, error) && error.empty());
    }

    audit.Finish(result.findings, result.ways);
    result.uses = audit.Uses();
    result.stats = audit.Stats();
    std::remove((g_scratch + "/way_audit.bbsnap").c_str());
    return result;
}

// Three people in two recordings who all do the same.
Audited AuditThree(const World &world, const Trip &trip) {
    return AuditOf(world, { { trip, trip }, { trip } });
}

bool IsOnly(const Audited &audited, WayKind kind, WayVerdict verdict) {
    return audited.findings.size() == 1 && audited.findings[0].kind == kind && audited.findings[0].verdict == verdict
        && audited.ways.size() == (verdict == WayVerdict::Learned ? 1u : 0u);
}

bool SameFindings(const Audited &left, const Audited &right) {
    return left.findings.size() == right.findings.size()
        && std::equal(left.findings.begin(), left.findings.end(), right.findings.begin(),
            [](const WayFinding &one, const WayFinding &other) {
                return one.kind == other.kind && one.verdict == other.verdict && one.people == other.people
                    && one.moves == other.moves && Length(one.from - other.from) == 0.0f
                    && Length(one.to - other.to) == 0.0f && one.seconds == other.seconds
                    && one.graphSeconds == other.graphSeconds;
            })
        && SerializeWays(1, 1, left.ways) == SerializeWays(1, 1, right.ways);
}

// ---------------------------------------------------------------- checks

// The first and the last sample that is in the air, or as many as there are.
std::pair<std::size_t, std::size_t> Flight(const Trip &trip) {
    const auto flies = [](const Sample &sample) { return (sample.flags & BB_PLAYER_ON_GROUND) == 0; };
    const auto first = std::find_if(trip.begin(), trip.end(), flies);
    const auto last = std::find_if(trip.rbegin(), trip.rend(), flies);
    CHECK(first != trip.end());
    return { static_cast<std::size_t>(first - trip.begin()), static_cast<std::size_t>(trip.rend() - last) - 1 };
}

void TestLearned() {
    const std::vector<std::uint8_t> bsp = BoxesMap(WayBoxes(), {}, WaySpawn);
    World world(MapName);
    LoadFixture(bsp, world);
    const Trip trip = GoOver(world.Map(), WayOver());
    const Audited audited = AuditThree(world, trip);
    CHECK(IsOnly(audited, WayKind::Move, WayVerdict::Learned));
    CHECK(audited.stats.recordings == 2 && audited.stats.moves == 3 && audited.stats.slower == 3);
    CHECK(audited.stats.samples == trip.size() * 3);
    if (audited.findings.size() != 1 || audited.ways.size() != 1) {
        return;
    }

    const WayFinding &finding = audited.findings[0];
    CHECK(finding.people == 3 && finding.recordings == 2 && finding.moves == 3);
    CHECK(std::isinf(finding.graphSeconds) && finding.seconds > 0.4f && finding.seconds < 0.9f);
    CHECK(Length(finding.from - WayOver().takeoff) < 8.0f && Length(finding.to - WayOver().landing) < 40.0f);
    CHECK(audited.ways[0].people == 3 && audited.ways[0].style == WayStyle::Jump);

    // The map's navigation takes the way, and with it there is nothing to find.
    World taught(MapName);
    LoadFixture(bsp, taught, audited.ways);
    CHECK(taught.Graph().Ways().size() == 1);
    const Audited again = AuditThree(taught, trip);
    CHECK(again.findings.empty() && again.ways.empty() && again.stats.moves == 3 && again.stats.slower == 0);
    CHECK(again.uses.size() == 1 && again.uses[0].moves == 3 && again.uses[0].stopped == 3);
    const Audited through = AuditThree(taught, GoOver(world.Map(), WayOver(), true));
    CHECK(through.uses.size() == 1 && through.uses[0].moves == 3 && through.uses[0].stopped == 0);

    // The same input gives the same file.
    CHECK(SameFindings(audited, AuditThree(world, trip)));
}

// Moves nearly like the learned one, of which nothing may be learned.
void TestNotLearned() {
    const std::vector<std::uint8_t> bsp = BoxesMap(WayBoxes(), {}, WaySpawn);
    World world(MapName);
    LoadFixture(bsp, world);
    const Trip good = GoOver(world.Map(), WayOver());
    const auto [first, last] = Flight(good);
    const std::size_t middle = (first + last) / 2;

    // Too few people, or one recording's only.
    CHECK(IsOnly(AuditOf(world, { { good }, { good } }), WayKind::Move, WayVerdict::Reported));
    CHECK(IsOnly(AuditOf(world, { { good, good, good } }), WayKind::Move, WayVerdict::Reported));
    CHECK(AuditOf(world, { { good } }).findings.empty());
    Trip often = good;
    often.push_back({});
    often.back().listed = false;
    often.insert(often.end(), 20, often.back());
    often.insert(often.end(), good.begin(), good.end());
    CHECK(AuditOf(world, { { often } }).findings.empty());

    // Nobody crossed where the player was not seen all the time.
    Trip teleport(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(first));
    teleport.insert(teleport.end(), good.begin() + static_cast<std::ptrdiff_t>(last), good.end());
    CHECK(AuditThree(world, teleport).findings.empty());
    constexpr std::size_t HiddenHalf = 10;
    Trip hidden = good;
    Trip dead = good;
    Trip watching = good;
    Trip nowhere = good;
    for (std::size_t index = middle - HiddenHalf; index < middle + HiddenHalf; index++) {
        hidden[index].listed = false;
        dead[index].flags = 0;
    }

    CHECK(AuditThree(world, hidden).findings.empty());
    CHECK(AuditThree(world, dead).findings.empty());
    for (Sample &sample : watching) {
        sample.team = BB_TEAM_SPECTATOR;
    }

    const Audited watched = AuditThree(world, watching);
    CHECK(watched.findings.empty() && watched.stats.samples == 0);
    nowhere[middle].origin = Vec3();
    CHECK(AuditThree(world, nowhere).findings.empty());
    nowhere[middle].origin = Vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
    CHECK(AuditThree(world, nowhere).findings.empty());
    nowhere[middle].origin = Vec3(1.0e30f, 0.0f, 0.0f);
    CHECK(AuditThree(world, nowhere).findings.empty());

    // A frame without the player is short enough.
    Trip blink = good;
    blink[middle].listed = false;
    CHECK(IsOnly(AuditThree(world, blink), WayKind::Move, WayVerdict::Learned));

    // Farther than a simulated player jumps, by somebody who is faster.
    World apart(MapName);
    LoadFixture(BoxesMap({ { 60.0f, -400.0f, 160.0f, -300.0f, WayTop }, { 390.0f, -400.0f, 490.0f, -300.0f, WayTop } }),
        apart);
    const Trip far = Leap(Vec3(170.0f, -350.0f, WayTop), Vec3(390.0f, -350.0f, WayTop), 45.0f, 0.65f);
    CHECK(IsOnly(AuditThree(apart, far), WayKind::Move, WayVerdict::Refused));

    // Two places with a way between their ends that is learned first.
    constexpr float Aside = 60.0f;
    const Trip beside = GoOver(world.Map(), WayOver(Aside));
    const Audited two = AuditOf(world, { { beside, good, good }, { beside, good, good }, { beside } });
    CHECK(two.findings.size() == 2 && two.ways.size() == 1);
    if (two.findings.size() == 2) {
        CHECK(two.findings[0].people == 4 && two.findings[0].verdict == WayVerdict::Learned);
        CHECK(two.findings[1].people == 3 && two.findings[1].verdict == WayVerdict::Covered);
    }
}

// Ways that land, but are not worth it.
void TestNotWorthIt() {
    constexpr float LeapHeight = 45.0f;
    constexpr float LandingRoom = 30.0f;
    const auto leap = [&](const std::vector<TestBox> &boxes, float lower, float gap, float seconds) {
        World world(MapName);
        LoadFixture(BoxesMap(boxes, {}, WaySpawn), world);
        NavWay way = WayOver();
        way.landing = AlongWay(gap + LandingRoom, 0.0f, WayTop - lower);
        WayPlan plan;
        float takes = 0.0f;
        int frameBudget = WayFrameBudget;
        CHECK(FindRunUp(world.Map(), way) && CheckWay(world.Map(), way, plan, takes, frameBudget));
        return AuditThree(world, Leap(way.takeoff, way.landing, LeapHeight, seconds));
    };

    // The simulated player takes over a second longer from its stand than somebody
    // who comes flying.
    constexpr float Lower = 60.0f;
    constexpr float WideGap = 130.0f;
    constexpr float FlyingSeconds = 0.1f;
    constexpr float LeapSeconds = 0.65f;
    std::vector<TestBox> apart = WayBoxes(Lower, WideGap);
    // The lower platform is too high to climb from below, and walls along both sides
    // of the way keep the graph's own gap jumps, which lead in other directions, out
    // of the gap.
    constexpr float WallAside = 38.0f;
    constexpr float WallOver = 100.0f;
    constexpr float WallHalf[2] = { 50.0f, 4.0f };
    for (const float aside : { -WallAside, WallAside }) {
        const Vec3 middle = AlongWay(WideGap * 0.5f, aside);
        apart.push_back({ middle.x - WallHalf[0], middle.y - WallHalf[1], middle.x + WallHalf[0],
            middle.y + WallHalf[1], WayTop + WallOver, WayTurn });
    }

    CHECK(IsOnly(leap(apart, Lower, WideGap, FlyingSeconds), WayKind::Move, WayVerdict::Refused));
    CHECK(IsOnly(leap(apart, Lower, WideGap, LeapSeconds), WayKind::Move, WayVerdict::Learned));

    // Over a step in the gap the graph's way is hardly longer than the run-up and
    // the jump; without the step it is.
    constexpr float Low = 80.0f;
    constexpr float StepHalf = 16.0f;
    constexpr float StepTop = 40.0f;
    std::vector<TestBox> boxes = WayBoxes(Low);
    CHECK(IsOnly(leap(boxes, Low, WayGap, FlyingSeconds), WayKind::Move, WayVerdict::Learned));
    const Vec3 step = AlongWay(WayGap * 0.5f, -WestHalf[1]);
    boxes.push_back({ step.x - StepHalf, step.y - StepHalf, step.x + StepHalf, step.y + StepHalf, StepTop, WayTurn });
    CHECK(IsOnly(leap(boxes, Low, WayGap, FlyingSeconds), WayKind::Move, WayVerdict::Refused));
}

// With as many ways as a file holds, nothing is learned any more.
void TestFull() {
    std::vector<TestBox> boxes = WayBoxes();
    boxes.push_back(SideBox());
    const std::vector<std::uint8_t> bsp = BoxesMap(boxes, {}, WaySpawn);
    NavWay beside = WayOver();
    PlaceBeside(WayTakeoff, beside.takeoff.x, beside.takeoff.y);
    PlaceBeside(WayLanding, beside.landing.x, beside.landing.y);
    for (const std::size_t known : { MaxNavWays - 1, MaxNavWays }) {
        World world(MapName);
        LoadFixture(bsp, world, std::vector<NavWay>(known, WayOver()));
        CHECK(world.Graph().Ways().size() == known);
        CHECK(IsOnly(AuditThree(world, GoOver(world.Map(), beside)), WayKind::Move,
            known < MaxNavWays ? WayVerdict::Learned : WayVerdict::Full));
    }
}

// What people do that a player cannot repeat alone, or not without harm.
void TestKinds() {
    constexpr float BoxTop = 90.0f;
    std::vector<TestBox> boxes = WayBoxes();
    boxes.push_back({ 380.0f, 300.0f, 480.0f, 400.0f, BoxTop });
    World world(MapName);
    LoadFixture(BoxesMap(boxes, {}, WaySpawn), world);
    const auto reported = [&world](const Trip &trip, WayKind kind) {
        return IsOnly(AuditThree(world, trip), kind, WayVerdict::Reported);
    };

    // Up a box as high as one gets with another's help only, and over the gap
    // without coming down in time.
    const Vec3 below(340.0f, 350.0f, 0.0f);
    CHECK(reported(Pull({ below, below + Vec3(0.0f, 0.0f, BoxTop + 8.0f), Vec3(430.0f, 350.0f, BoxTop) }, 0.6f),
        WayKind::Assisted));
    CHECK(reported(Leap(AlongWay(WayTakeoff), AlongWay(WayLanding), 45.0f, 1.2f), WayKind::Assisted));
    CHECK(reported(Pull({ below, below + Vec3(0.0f, 0.0f, BoxTop + 8.0f), Vec3(430.0f, 350.0f, BoxTop) }, 0.6f,
                       BB_PLAYER_ON_LADDER),
        WayKind::Ladder));
    // The control: the same leap in time.
    CHECK(IsOnly(AuditThree(world, Leap(AlongWay(WayTakeoff), AlongWay(WayLanding), 45.0f, 0.65f)), WayKind::Move,
        WayVerdict::Learned));

    // Down so far that it hurts, but for the height of the jump it would not.
    constexpr float HurtingDrop = 120.0f;
    constexpr float LeapHeight = 90.0f;
    constexpr float LeapSeconds = 0.3f;
    World deep(MapName);
    LoadFixture(BoxesMap(WayBoxes(HurtingDrop), {}, WaySpawn), deep);
    const Vec3 bottom = AlongWay(WayLanding, 0.0f, WayTop - HurtingDrop);
    CHECK(IsOnly(AuditThree(deep, Leap(AlongWay(WayTakeoff), bottom, LeapHeight, LeapSeconds)), WayKind::Fall,
        WayVerdict::Reported));

    // Off a box from which it hurts, and on which only ducking players fit.
    constexpr float HighTop = 212.0f;
    World high(MapName);
    LoadFixture(BoxesMap({ { 100.0f, 300.0f, 200.0f, 400.0f, HighTop } }), high);
    const auto fall = [&](float lift) {
        Trip trip = Pull({ Vec3(150.0f, 310.0f, HighTop), Vec3(150.0f, 270.0f, HighTop + lift),
                             Vec3(150.0f, 250.0f, 0.0f) },
            0.7f);
        for (Sample &sample : trip) {
            sample.origin.z -= StandingHalfHeight - DuckingHalfHeight;
            sample.flags |= BB_PLAYER_DUCKING;
        }

        return trip;
    };
    CHECK(IsOnly(AuditThree(high, fall(7.0f)), WayKind::Fall, WayVerdict::Reported));
    // The same, slowly over the very edge, where the graph has no ground.
    CHECK(IsOnly(AuditThree(high, fall(0.0f)), WayKind::Ground, WayVerdict::Reported));
}

// A wall across most of the room, with a long way around it.
TestBrush Wall(const std::string &className) {
    return { { -260.0f, -RoomHalfWidth, 0.0f }, { -240.0f, 380.0f, RoomHeight }, className,
        className == "func_breakable" ? "\"health\" \"20\"\n\"material\" \"0\"\n" : "" };
}

// People go where the map has brushes that were broken or stood elsewhere. What
// breaks is no news to the navigation, and neither is ground on top of it.
void TestBrushes() {
    const Trip through = Pull({ Vec3(-300.0f, -400.0f, 0.0f), Vec3(-200.0f, -400.0f, 0.0f) }, 0.4f);
    World solid(MapName);
    LoadFixture(BoxesMap({}, { Wall("func_wall") }), solid);
    CHECK(IsOnly(AuditThree(solid, through), WayKind::Through, WayVerdict::Reported));
    World window(MapName);
    LoadFixture(BoxesMap({}, { Wall("func_breakable") }), window);
    const Audited broken = AuditThree(window, through);
    CHECK(broken.findings.empty() && broken.stats.moves == 3);

    constexpr float CrateTop = 50.0f;
    const TestBrush crate { { 200.0f, 200.0f, 0.0f }, { 264.0f, 264.0f, CrateTop }, "func_breakable",
        "\"health\" \"20\"\n\"material\" \"1\"\n" };
    World store(MapName);
    LoadFixture(BoxesMap({}, { crate }), store);
    CHECK(store.Graph().Breakables().size() == 1);
    const Vec3 floor(170.0f, 232.0f, 0.0f);
    const Vec3 top(232.0f, 232.0f, CrateTop);
    const Vec3 above(0.0f, 0.0f, 60.0f);
    Trip visit = Pull({ floor, floor + above, top }, 0.5f);
    const Trip back = Pull({ top, Vec3(280.0f, 232.0f, CrateTop), Vec3(300.0f, 232.0f, 0.0f) }, 0.5f);
    visit.insert(visit.end(), back.begin(), back.end());
    const Audited visited = AuditThree(store, visit);
    CHECK(visited.findings.empty() && visited.stats.moves >= 6);
}

// Only the recorder is known to stand on the ground, and it takes some frames
// until others are known to duck.
void TestLateFlags() {
    constexpr std::size_t LateFrames = 2;
    World world(MapName);
    LoadFixture(BoxesMap(WayBoxes(), {}, WaySpawn), world);
    const Trip exact = GoOver(world.Map(), WayOver(0.0f, WayStyle::JumpDuck));
    CHECK(std::any_of(exact.begin(), exact.end(),
        [](const Sample &sample) { return (sample.flags & BB_PLAYER_DUCKING) != 0; }));
    Trip late = exact;
    for (std::size_t frame = 0; frame < late.size(); frame++) {
        const std::uint32_t told = exact[frame < LateFrames ? 0 : frame - LateFrames].flags;
        late[frame].flags = Plays | (told & BB_PLAYER_DUCKING);
    }

    const Audited audited = AuditThree(world, exact);
    CHECK(IsOnly(audited, WayKind::Move, WayVerdict::Learned));
    CHECK(SameFindings(audited, AuditThree(world, late)));
}

std::vector<std::uint8_t> BytesOf(const std::string &path) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    CHECK(ReadWholeFile(path, bytes, error));
    return bytes;
}

void TestRefusedRecordings() {
    World world(MapName);
    LoadFixture(BoxesMap(WayBoxes(), {}, WaySpawn), world);
    const Trip trip = GoOver(world.Map(), WayOver());
    const std::uint32_t crc = world.MapCrc();
    WayAudit audit(world);
    const auto takes = [&audit](const std::string &path) {
        SnapshotReader reader;
        std::string error;
        const bool taken = reader.Open(path, error) && audit.Add(reader, error);
        CHECK(taken == error.empty());
        return taken;
    };
    CHECK(!takes(Record("way_audit.bbsnap", { trip, trip }, crc + 1)));
    CHECK(!takes(Record("way_audit.bbsnap", { trip, trip }, 0)));
    CHECK(!takes(Record("way_audit.bbsnap", { trip, trip }, crc, "de_other")));
    const std::vector<std::uint8_t> whole = BytesOf(Record("way_audit.bbsnap", { trip, trip }, crc));
    WriteFile("way_audit.bbsnap", std::vector<std::uint8_t>(whole.begin(), whole.end() - 1));
    CHECK(!takes(g_scratch + "/way_audit.bbsnap"));
    CHECK(audit.Stats().recordings == 0 && audit.Stats().samples == 0 && audit.Stats().moves == 0);

    // The name's case does not matter. Of those refused nothing is left.
    CHECK(takes(Record("way_audit.bbsnap", { trip }, crc, "Way_Audit_MAP")));
    std::vector<WayFinding> findings;
    std::vector<NavWay> ways;
    audit.Finish(findings, ways);
    CHECK(audit.Stats().recordings == 1 && findings.empty() && ways.empty());
    std::remove((g_scratch + "/way_audit.bbsnap").c_str());

    // Without map data there is nothing to compare with.
    World bare(MapName);
    WayAudit none(bare);
    SnapshotReader reader;
    std::string error;
    CHECK(reader.Open(Record("way_audit.bbsnap", { trip }, 0), error) && !none.Add(reader, error));
    none.Finish(findings, ways);
    CHECK(findings.empty() && ways.empty());
    std::remove((g_scratch + "/way_audit.bbsnap").c_str());
}

int Run(std::vector<std::string> arguments) {
    std::vector<char *> values;
    arguments.insert(arguments.begin(), "navtool");
    for (std::string &argument : arguments) {
        values.push_back(argument.data());
    }

    return navtool::RunNavTool(static_cast<int>(values.size()), values.data());
}

void TestCommand() {
    const std::vector<std::uint8_t> bsp = BoxesMap(WayBoxes(), {}, WaySpawn);
    WriteFile(std::string(MapName) + ".bsp", bsp);
    WriteFile(std::string(MapName) + ".nav", MeshFor(bsp));
    World world(MapName);
    LoadFixture(bsp, world);
    const Trip trip = GoOver(world.Map(), WayOver());
    std::vector<std::string> names = { std::string(MapName) + ".bsp", std::string(MapName) + ".nav",
        "way_audit.txt", "way_audit.tsv", "way_audit.bbways", "way_audit.json", "way_audit_none.bbsnap" };
    std::string list;
    for (std::uint32_t index = 0; index < MinThreatRecordings; index++) {
        names.push_back("way_audit_" + std::to_string(index) + ".bbsnap");
        list += Record(names.back(), { trip }, world.MapCrc()) + (index % 2 == 0 ? "\r\n" : "\n");
    }

    const std::string other = Record("way_audit_none.bbsnap", { trip }, 0);
    const std::string ways = g_scratch + "/way_audit.bbways";
    const std::string report = g_scratch + "/way_audit.tsv";
    const std::string output = g_scratch + "/way_audit.json";
    const std::string listing = g_scratch + "/way_audit.txt";
    for (const std::string &path : { ways, report, output }) {
        std::remove(path.c_str());
    }

    const auto exists = [](const std::string &path) {
        std::FILE *file = std::fopen(path.c_str(), "rb");
        if (file != nullptr) {
            std::fclose(file);
        }

        return file != nullptr;
    };

    // One recording too few for a file, but not for a report.
    const std::string last = g_scratch + "/" + names.back();
    const std::string fewer = list.substr(0, list.rfind(last));
    WriteFile("way_audit.txt", std::vector<std::uint8_t>(fewer.begin(), fewer.end()));
    CHECK(Run({ "audit", g_scratch, MapName, "--list", listing, "--ways", ways, "--report", report }) == 1);
    CHECK(!exists(ways));
    CHECK(Run({ "audit", g_scratch, MapName, "--list", listing, other, "--ways", ways }) == 1);
    CHECK(!exists(ways));
    CHECK(Run({ "audit", g_scratch, MapName, "--list", listing, other }) == 0);
    CHECK(Run({ "audit", g_scratch, MapName, "--list", listing, other, last, "--ways", ways, "--report", report })
        == 0);
    const std::vector<std::uint8_t> bytes = BytesOf(ways);
    std::vector<NavWay> learned;
    std::string error;
    CHECK(LoadWays(bytes.data(), bytes.size(), world.MapCrc(), learned, error));
    CHECK(learned.size() == 1 && learned[0].people == MinThreatRecordings);
    std::vector<navtool::NavFinding> findings;
    CHECK(navtool::ReadAuditReport(report, MapName, world.MapCrc(), findings, error));
    CHECK(findings.size() == 1);
    if (findings.size() == 1) {
        CHECK(findings[0].kind == "move" && findings[0].verdict == "learned");
        CHECK(findings[0].people == static_cast<int>(MinThreatRecordings) && std::isinf(findings[0].graphSeconds));
    }

    // The way is in what is exported, and a route leads over it.
    CHECK(Run({ "export", g_scratch, MapName, output, "--ways", ways, "--audit", report }) == 0);
    const std::vector<std::uint8_t> json = BytesOf(output);
    const std::string text(json.begin(), json.end());
    CHECK(text.find("\"style\":\"jump\"") != std::string::npos && text.find("\"record\":0") != std::string::npos);
    std::remove(output.c_str());
    CHECK(Run({ "export", g_scratch, MapName, output, "--ways", report }) == 1 && !exists(output));

    // With the way known, nothing is left to learn; those it has stay.
    std::remove(report.c_str());
    const std::string kept = g_scratch + "/way_audit_kept.bbways";
    names.push_back("way_audit_kept.bbways");
    CHECK(Run({ "audit", g_scratch, MapName, "--list", listing, last, "--with", ways, "--ways", kept, "--report",
              report })
        == 0);
    CHECK(navtool::ReadAuditReport(report, MapName, world.MapCrc(), findings, error) && findings.empty());
    CHECK(BytesOf(kept) == bytes);

    CHECK(Run({ "audit", g_scratch, MapName }) == 1);
    CHECK(Run({ "audit", g_scratch }) == 1);
    CHECK(Run({ "audit", g_scratch, "no_such_map", last }) == 1);
    CHECK(Run({ "audit", g_scratch, MapName, other }) == 1);
    CHECK(Run({ "audit", g_scratch, MapName, last, "--with", report }) == 1);
    CHECK(Run({ "audit", g_scratch, MapName, last, "--list", g_scratch + "/no such file" }) == 1);
    CHECK(Run({ "audit", g_scratch, MapName, last, "--list" }) == 1);
    CHECK(Run({ "audit", g_scratch, MapName, last, "--people", "2" }) == 1);
    CHECK(Run({ "audit", g_scratch, MapName, last, "--report", g_scratch + "/no such folder/report" }) == 1);
    for (const std::string &name : names) {
        std::remove((g_scratch + "/" + name).c_str());
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: way_audit_tests <scratch directory>\n");
        return 2;
    }

    g_scratch = argv[1];
    TestLearned();
    TestNotLearned();
    TestNotWorthIt();
    TestFull();
    TestKinds();
    TestBrushes();
    TestLateFlags();
    TestRefusedRecordings();
    TestCommand();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d way audit check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("way audit: all checks passed");
    return 0;
}
