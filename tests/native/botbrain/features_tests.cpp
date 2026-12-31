// Observation and action encoding checks, on the synthetic room of
// map_fixture.h, and the training sample export from snapshot files.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "demo/replay.h"
#include "demo/snapshot_file.h"
#include "demo/threat_builder.h"
#include "demo/training_set.h"
#include "bot.h"
#include "features.h"
#include "half.h"
#include "intent.h"
#include "intent_fixture.h"
#include "lookcost.h"
#include "lookout.h"
#include "map_fixture.h"
#include "model.h"
#include "places.h"
#include "rollout.h"
#include "smoke.h"
#include "team.h"
#include "world.h"

namespace {

using namespace cse::botbrain;
using namespace cse::botbrain::demo;
using namespace botbrain_fixture;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "features_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool Near(float value, float expected, float tolerance = 0.01f) {
    return std::fabs(value - expected) <= tolerance;
}

int FeatureIndex(const std::string &name) {
    for (int index = 0; index < FeatureCount; index++) {
        if (name == FeatureName(index)) {
            return index;
        }
    }

    std::fprintf(stderr, "features_tests.cpp: no feature named %s\n", name.c_str());
    g_failures++;
    return 0;
}

float Feature(const Features &features, const std::string &name) {
    return features[static_cast<std::size_t>(FeatureIndex(name))];
}

constexpr std::uint16_t InAttack = 1u << 0;
constexpr std::uint16_t InJump = 1u << 1;
constexpr std::uint16_t InForward = 1u << 3;
constexpr std::uint16_t InMoveLeft = 1u << 9;
// Not an action button: never reaches the labels.
constexpr std::uint16_t InScore = 1u << 15;

void TestLayout() {
    std::set<std::string> names;
    for (int index = 0; index < FeatureCount; index++) {
        const std::string name = FeatureName(index);
        CHECK(!name.empty());
        names.insert(name);
    }

    CHECK(names.size() == static_cast<std::size_t>(FeatureCount));
    CHECK(std::string(FeatureName(FeatureCount)).empty());
    CHECK(std::string(FeatureName(-1)).empty());
    CHECK(std::string(FeatureName(RoundOffset)) == "round.bomb_planted");
    CHECK(std::string(FeatureName(PreviousActionOffset)) == "previous.known");
    CHECK(std::string(FeatureName(GeometryOffset)) == "ray.eye0");
    CHECK(std::string(FeatureName(NavigationOffset)) == "nav.on_area");
    CHECK(std::string(FeatureName(IntentOffset)) == "intent.in_region");
    CHECK(std::string(FeatureName(PlayerOffset)) == "enemy0.present");
    CHECK(std::string(FeatureName(ThreatOffset - 1)) == "mate3.weapon9");
    CHECK(std::string(FeatureName(ThreatOffset)) == "threat.rate");
    CHECK(std::string(FeatureName(FeatureCount - 1)) == "threat2.in_sight");
    CHECK(TrainingSampleBytes == 2 * static_cast<std::size_t>(FeatureCount) + TrainingLabelBytes);
}

void TestRateBins() {
    CHECK(RateBin(0.0f) == RateZeroBin);
    CHECK(RateBin(1.9f) == RateZeroBin);
    CHECK(RateBin(-1.9f) == RateZeroBin);
    CHECK(RateBin(std::nanf("")) == RateZeroBin);
    CHECK(RateBin(2.0f) == RateZeroBin + 1);
    CHECK(RateBin(-2.0f) == RateZeroBin - 1);
    CHECK(RateBin(100.0f) == RateZeroBin + 7);   // 80..110
    CHECK(RateBin(1.0e9f) == RateBinCount - 1);
    CHECK(RateBin(-1.0e9f) == 0);

    // Every bin's range maps back to the bin.
    for (int bin = 0; bin < RateBinCount; bin++) {
        float low = 0.0f;
        float high = 0.0f;
        RateBinRange(bin, low, high);
        CHECK(low < high);
        CHECK(RateBin(0.5f * (low + high)) == bin);
    }
}

bb_command Command(float pitch, float yaw, float forward, float side, std::uint16_t buttons) {
    bb_command command {};
    command.view_angles.x = pitch;
    command.view_angles.y = yaw;
    command.forward_move = forward;
    command.side_move = side;
    command.buttons = buttons;
    return command;
}

void TestActions() {
    constexpr float Seconds = 0.05f;
    // Turning left across the +-180 seam and looking up.
    const bb_command from = Command(10.0f, 170.0f, 0.0f, 0.0f, 0);
    const bb_command to = Command(5.0f, -170.0f, 250.0f, -250.0f, InJump);
    const Action action = ActionBetween(from, to, Seconds, ActionButtonsOf(to));
    CHECK(Near(action.yawRate, 400.0f));
    CHECK(Near(action.pitchRate, -100.0f));
    CHECK(action.forward == MoveNone + 1);
    CHECK(action.side == MoveNone - 1);
    CHECK(!action.walk);
    CHECK(action.buttons == (1u << ActionJump));
    CHECK(ActionButtonsOf(Command(0.0f, 0.0f, 0.0f, 0.0f, InScore)) == 0);

    const bb_command replay = CommandFor(action, from.view_angles, Seconds);
    CHECK(Near(replay.view_angles.x, 5.0f));
    CHECK(Near(replay.view_angles.y, -170.0f));
    // Forward and left keys are held too, for ladders.
    CHECK(replay.buttons == (InJump | InForward | InMoveLeft));
    CHECK(Near(replay.forward_move, 400.0f * 0.70710678f));
    CHECK(Near(replay.side_move, -400.0f * 0.70710678f));

    // A walking client sends 0.52 of its speed: 130 units forward.
    const Action walking = ActionBetween(from, Command(0.0f, 0.0f, 130.0f, 0.0f, 0), Seconds, 0);
    CHECK(walking.walk);
    CHECK(walking.forward == MoveNone + 1);
    CHECK(Near(CommandFor(walking, from.view_angles, Seconds).forward_move, 120.0f));
    CHECK(!ActionBetween(from, from, Seconds, 0).walk);

    // The pitch a bot sends stays inside what the game allows.
    Action down;
    down.pitchRate = 1000.0f;
    CHECK(Near(CommandFor(down, from.view_angles, 1.0f).view_angles.x, 89.0f));
}

void TestHalf() {
    CHECK(RoundToHalf(1.0f) == 1.0f);
    CHECK(RoundToHalf(0.1f) == 0.0999755859375f);
    CHECK(RoundToHalf(-2.5f) == -2.5f);
    CHECK(HalfToFloat(FloatToHalf(65504.0f)) == 65504.0f);
    CHECK(std::isinf(RoundToHalf(1.0e6f)));
}

// The room: the player spawns at the west end, the bomb target is east of the
// pillar and the navigation areas of map_fixture.h cover the floor.
const char *const RoomEntities =
    "{\n\"classname\" \"info_bomb_target\"\n\"origin\" \"400 0 36\"\n}\n"
    "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"-400 -50 36\"\n}\n";

constexpr int SelfEntity = 1;
constexpr int EnemyEntity = 2;
constexpr float PlayerZ = 36.0f;

bb_player_state Player(int entity, int team, float x, float y, std::uint32_t flags) {
    bb_player_state player {};
    player.entity_index = entity;
    player.team = team;
    player.flags = flags;
    player.origin = bb_vec3 { x, y, PlayerZ };
    player.health = 100.0f;
    player.weapon_id = 28;   // ak47
    player.weapon_clip = 15;
    return player;
}

bb_snapshot Snapshot(float time, const std::vector<bb_player_state> &players) {
    bb_snapshot snapshot {};
    snapshot.time = time;
    snapshot.players = players.data();
    snapshot.player_count = static_cast<std::uint32_t>(players.size());
    snapshot.self = 0;
    return snapshot;
}

void TestObserver() {
    World world("room");
    std::string error;
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<std::uint8_t> stale = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()) + 1);
    CHECK(!world.LoadMap(bsp.data(), bsp.size(), stale.data(), stale.size(), error));
    CHECK(!world.HasMapData());
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    CHECK(world.GoalAt(GoalFirstObjective).present);
    CHECK(!world.GoalAt(GoalSecondObjective).present);
    CHECK(world.GoalAt(GoalTerroristSpawn).present);
    CHECK(world.GoalAt(GoalCounterTerroristSpawn).present);

    // A sniper is given the east area's sniper spot; anyone else one of its
    // region's hiding spots, each area's at its centre.
    const Vec3 eastSpot(300.0f, 0.0f, 0.0f);
    const int eastRegion = world.RegionFor(eastSpot);
    Vec3 spot;
    CHECK(!world.HoldSpot(-1, false, 0, spot));
    CHECK(world.HoldSpot(eastRegion, true, 1, spot) && Near(spot.x, eastSpot.x) && Near(spot.y, eastSpot.y));
    for (std::uint32_t seed = 0; seed < 4; seed++) {
        CHECK(world.HoldSpot(eastRegion, false, seed, spot) && world.RegionFor(spot) == eastRegion);
    }

    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    const bb_player_state self = Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f, Alive);
    Observer observer;
    Features features {};
    Action previous;
    previous.yawRate = 90.0f;
    previous.forward = MoveNone + 1;

    // An enemy up and to the left, in the same visibility leaf and in view.
    std::vector<bb_player_state> players = { self, Player(EnemyEntity, BB_TEAM_CT, -200.0f, 200.0f, Alive) };
    constexpr float Start = 10.0f;
    CHECK(observer.Observe(world, Snapshot(Start, players), previous, true, features));
    CHECK(Feature(features, "self.team_t") == 1.0f);
    CHECK(Feature(features, "self.weapon28") == 1.0f);
    CHECK(Near(Feature(features, "self.clip"), 0.5f));
    CHECK(Feature(features, "self.yaw_cos") == 1.0f);
    // No decision before the first observation, whatever the caller says.
    CHECK(Feature(features, "previous.known") == 0.0f);
    CHECK(Feature(features, "previous.forward") == 0.0f);
    // Rays from x = -400: the pillar is 368 units ahead and the wall 112 behind.
    CHECK(Near(Feature(features, "ray.eye0"), 368.0f / 1024.0f, 0.002f));
    CHECK(Near(Feature(features, "ray.eye8"), 112.0f / 1024.0f, 0.002f));
    CHECK(Feature(features, "nav.on_area") == 1.0f);
    CHECK(Feature(features, "goal0.known") == 1.0f);
    CHECK(Feature(features, "goal0.goal_fwd") > 0.0f);
    CHECK(Feature(features, "enemy0.present") == 1.0f);
    CHECK(Feature(features, "enemy0.visible") == 1.0f);
    CHECK(Feature(features, "enemy0.in_view") == 1.0f);
    CHECK(Feature(features, "enemy0.left") > 0.0f);
    CHECK(Feature(features, "enemy0.weapon5") == 1.0f);   // a rifle
    CHECK(Feature(features, "enemy1.present") == 0.0f);
    CHECK(Feature(features, "mate0.present") == 0.0f);
    for (float value : features) {
        CHECK(value == RoundToHalf(value));
    }

    // Without a goal the intent features are zero.
    CHECK(Feature(features, "intent.in_region") == 0.0f);
    CHECK(Feature(features, "intent.known") == 0.0f);

    // A goal at the player's feet: the room is one region, so the player is
    // in the goal's region and has a route to its point.
    {
        CHECK(world.RegionCount() == 1);
        CHECK(world.RegionFor(Vec3(-400.0f, 0.0f, PlayerZ)) == 0);
        Observer planned;
        bb_snapshot snapshot = Snapshot(Start, players);
        snapshot.intent.flags = BB_INTENT_GOAL;
        snapshot.intent.goal = bb_vec3 { -400.0f, 0.0f, PlayerZ - 36.0f };
        CHECK(planned.Observe(world, snapshot, previous, false, features));
        CHECK(Feature(features, "intent.in_region") == 1.0f);
        CHECK(Feature(features, "intent.known") == 1.0f);
        CHECK(Feature(features, "intent.distance") >= 0.0f);

        // A goal that is not a finite position is refused by bots, and a
        // goal flag without map data leaves the features zero.
        World empty("empty");
        CHECK(planned.Observe(empty, snapshot, previous, false, features));
        CHECK(Feature(features, "intent.known") == 0.0f);
    }

    // Enemies in view come first, by aim error.
    {
        constexpr int SecondEnemy = EnemyEntity + 1;
        std::vector<bb_player_state> two = { self, Player(EnemyEntity, BB_TEAM_CT, -200.0f, 0.0f, Alive),
            Player(SecondEnemy, BB_TEAM_CT, -200.0f, 200.0f, Alive) };
        Observer ordering;
        bb_snapshot snapshot = Snapshot(Start, two);
        CHECK(ordering.Observe(world, snapshot, previous, false, features));
        CHECK(Near(Feature(features, "enemy0.fine_yaw"), 0.0f));
        CHECK(Feature(features, "enemy1.fine_yaw") > 0.5f);

        // Turned toward the second enemy, the bot still fights the first,
        // which stays first; a fresh look puts the second first.
        std::vector<bb_player_state> turned = two;
        turned[0].view_angles.y = 40.0f;
        CHECK(ordering.Observe(world, Snapshot(Start + 0.125f, turned), previous, false, features));
        CHECK(Feature(features, "enemy0.left") < 0.0f);
        CHECK(Feature(features, "enemy1.left") > 0.0f);
        Observer fresh;
        CHECK(fresh.Observe(world, Snapshot(Start + 0.125f, turned), previous, false, features));
        CHECK(Feature(features, "enemy0.left") > 0.0f);

        // The enemy straight ahead is aimed at; turned away, none is.
        const bb_snapshot ahead = Snapshot(Start, two);
        CHECK(AimedEnemy(world, ahead, 5.0f) == EnemyEntity);
        two[0].view_angles.y = 90.0f;
        const bb_snapshot away = Snapshot(Start, two);
        CHECK(AimedEnemy(world, away, 5.0f) == 0);
        CHECK(AimedEnemy(world, away, 50.0f) == SecondEnemy);
        CHECK(SeesPlayer(world, away, EnemyEntity));
        two[1].origin.x = 200.0f;   // behind the pillar
        const bb_snapshot hidden = Snapshot(Start, two);
        CHECK(!SeesPlayer(world, hidden, EnemyEntity));
        CHECK(!SeesPlayer(world, hidden, SecondEnemy + 1));
    }

    // The enemy moves east of the pillar, out of this leaf's sight: it is
    // remembered where it was last seen.
    constexpr float Step = 0.125f;
    players[1] = Player(EnemyEntity, BB_TEAM_CT, 200.0f, 0.0f, Alive);
    CHECK(observer.Observe(world, Snapshot(Start + Step, players), previous, true, features));
    CHECK(Feature(features, "previous.known") == 1.0f);
    CHECK(Near(Feature(features, "previous.gap"), Step / DecisionSeconds));
    CHECK(Near(Feature(features, "previous.yaw_rate"), 0.25f));
    CHECK(Feature(features, "previous.forward") == 1.0f);
    CHECK(Near(Feature(features, "previous.hold_forward"), Step));
    CHECK(Near(Feature(features, "previous.hold_turn"), Step));
    CHECK(Feature(features, "enemy0.present") == 1.0f);
    CHECK(Feature(features, "enemy0.visible") == 0.0f);
    CHECK(Near(Feature(features, "enemy0.age"), Step / 5.0f, 0.001f));
    CHECK(Feature(features, "enemy0.left") > 0.0f);

    // Dead players are forgotten. The keys held on are held longer; a key
    // pressed at the last decision has been held since then.
    players[1].flags = 0;
    Action strafing = previous;
    strafing.side = MoveNone + 1;
    CHECK(observer.Observe(world, Snapshot(Start + 2.0f * Step, players), strafing, true, features));
    CHECK(Feature(features, "enemy0.present") == 0.0f);
    CHECK(Near(Feature(features, "previous.hold_forward"), 2.0f * Step));
    CHECK(Near(Feature(features, "previous.hold_side"), Step));

    // After a gap the observer starts afresh.
    players[1] = Player(EnemyEntity, BB_TEAM_CT, -200.0f, 200.0f, Alive);
    CHECK(observer.Observe(world, Snapshot(Start + 2.0f * Step, players), previous, true, features));
    CHECK(Feature(features, "enemy0.present") == 1.0f);
    players[1] = Player(EnemyEntity, BB_TEAM_CT, 200.0f, 0.0f, Alive);
    CHECK(observer.Observe(world, Snapshot(Start + 1.0f, players), previous, true, features));
    CHECK(Feature(features, "previous.known") == 0.0f);
    CHECK(Feature(features, "enemy0.present") == 0.0f);

    // The dead and spectators have no features.
    players[0].flags = 0;
    CHECK(!observer.Observe(world, Snapshot(Start + 1.1f, players), previous, true, features));
    players[0] = self;
    players[0].team = BB_TEAM_SPECTATOR;
    CHECK(!observer.Observe(world, Snapshot(Start + 1.2f, players), previous, true, features));

    // Without map data, map features are zero and every other player counts as visible.
    World bare("room");
    Observer blind;
    players[0] = self;
    CHECK(blind.Observe(bare, Snapshot(Start, players), previous, false, features));
    CHECK(Feature(features, "ray.eye0") == 0.0f);
    CHECK(Feature(features, "goal0.known") == 0.0f);
    CHECK(Feature(features, "enemy0.visible") == 1.0f);
}

// The room's world, with its map and mesh loaded.
bool LoadRoom(World &world) {
    std::string error;
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    return world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error);
}

// The same over the C interface.
bb_world *CreateRoom(const std::vector<std::uint8_t> &threats = {}, const std::vector<TestArea> &areas = TestAreas) {
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<std::uint8_t> nav = NavFile(areas, static_cast<std::uint32_t>(bsp.size()));
    bb_world_desc desc {};
    desc.map_name = "room";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    desc.threat_data = threats.empty() ? nullptr : threats.data();
    desc.threat_size = static_cast<std::uint32_t>(threats.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    return world;
}

// A bot, an enemy ahead and to its left in open view, and a cloud as the game
// makes them on the floor half way between.
constexpr float SelfX = -400.0f;
constexpr float EnemyX = -200.0f;
constexpr float EnemyY = 200.0f;
constexpr float EyeHeight = 17.0f;
constexpr float CloudRadius = 115.0f;
constexpr bb_smoke CloudBetween = { { -300.0f, 100.0f, 0.0f }, CloudRadius };

void TestSmokeClouds() {
    // Lines along x past a cloud at the origin, with 0.7 of its radius, 80.5
    // units, between a line that is seen through and one that is not.
    struct Line {
        float fromX;
        float toX;
        float y;
        bool blocked;
    };
    constexpr Line Lines[] = {
        { -200.0f, 200.0f, 0.0f, true },       // 230 units in smoke
        { -200.0f, 200.0f, 107.0f, true },     // 84.3
        { -200.0f, 200.0f, 108.0f, false },    // 79.0
        { -200.0f, 200.0f, 116.0f, false },
        { -35.0f, 35.0f, 0.0f, false },        // 70, both ends inside
        { -45.0f, 45.0f, 0.0f, true },         // 90
        { 60.0f, 130.0f, 0.0f, true },         // half a chord more than the 55 in smoke: 98.1
        { 90.0f, 200.0f, 0.0f, false },        // 71.6
        { 116.0f, 300.0f, 0.0f, false },
        { 0.0f, 0.0f, 0.0f, false },
    };
    const bb_smoke cloud = { { 0.0f, 0.0f, 0.0f }, CloudRadius };
    SmokeClouds clouds;
    CHECK(!clouds.Blocks(Vec3(-200.0f, 0.0f, 0.0f), Vec3(200.0f, 0.0f, 0.0f)));
    CHECK(clouds.Set(&cloud, 1));
    for (const Line &line : Lines) {
        const Vec3 from(line.fromX, line.y, 0.0f);
        const Vec3 to(line.toX, line.y, 0.0f);
        CHECK(clouds.Blocks(from, to) == line.blocked);
        CHECK(clouds.Blocks(to, from) == line.blocked);
        // Whichever way the line runs.
        const Vec3 below(line.y, 0.0f, line.fromX);
        const Vec3 above(line.y, 0.0f, line.toX);
        CHECK(clouds.Blocks(below, above) == line.blocked);
    }

    // Two clouds grazed on the way hide together what neither hides alone.
    const Vec3 from(-500.0f, 108.0f, 0.0f);
    const Vec3 to(500.0f, 108.0f, 0.0f);
    const bb_smoke two[] = { { { -200.0f, 0.0f, 0.0f }, CloudRadius }, { { 200.0f, 0.0f, 0.0f }, CloudRadius } };
    CHECK(clouds.Set(&two[0], 1) && !clouds.Blocks(from, to));
    CHECK(clouds.Set(&two[1], 1) && !clouds.Blocks(from, to));
    CHECK(clouds.Set(two, 2) && clouds.Blocks(from, to) && clouds.Blocks(to, from));
    clouds.Clear();
    CHECK(!clouds.Blocks(from, to));

    // The last of the most clouds counts, and one more is refused.
    std::vector<bb_smoke> most(BB_MAX_SMOKES, bb_smoke { { 0.0f, 5000.0f, 0.0f }, CloudRadius });
    most.back() = cloud;
    CHECK(clouds.Set(most.data(), BB_MAX_SMOKES));
    CHECK(clouds.Blocks(Vec3(-200.0f, 0.0f, 0.0f), Vec3(200.0f, 0.0f, 0.0f)));
    most.push_back(cloud);
    CHECK(!clouds.Set(most.data(), BB_MAX_SMOKES + 1));

    // Places and clouds at the ends of the numbers hide nothing they should not.
    constexpr float Largest = std::numeric_limits<float>::max();
    const Vec3 corner(-Largest, -Largest, -Largest);
    CHECK(!clouds.Blocks(corner, corner));
    CHECK(!clouds.Blocks(corner, corner * 0.5f));
    const bb_smoke tiny = { { 0.0f, 0.0f, 0.0f }, std::numeric_limits<float>::denorm_min() };
    CHECK(clouds.Set(&tiny, 1));
    CHECK(!clouds.Blocks(Vec3(-200.0f, 0.0f, 0.0f), Vec3(200.0f, 0.0f, 0.0f)));
}

// One rule decides what a player sees: a flash has not blinded it, the map
// leaves the line free, and no smoke is in the way.
void TestSenses() {
    World world("room");
    CHECK(LoadRoom(world));
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    cells[0].rate = 4.0f;
    cells[0].places[0].share = 1.0f;
    cells[0].places[0].point = Vec3(EnemyX, EnemyY, PlayerZ + EyeHeight);
    std::string error;
    const std::vector<std::uint8_t> threats = ThreatMap::Serialize(world.MapCrc(), 1, cells);
    CHECK(world.LoadThreats(threats.data(), threats.size(), error));

    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    constexpr int MateEntity = EnemyEntity + 1;
    constexpr float Start = 10.0f;
    constexpr float Step = 0.125f;
    constexpr float AimDegrees = 60.0f;
    const std::vector<bb_player_state> open = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, Alive),
        Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, Alive),
        Player(MateEntity, BB_TEAM_TERRORIST, EnemyX - 20.0f, EnemyY, Alive) };
    std::vector<bb_player_state> flashed = open;
    flashed[0].flags |= BB_PLAYER_BLIND;
    Features clear {};
    Observer first;
    CHECK(first.Observe(world, Snapshot(Start, open), Action(), false, clear));
    CHECK(Feature(clear, "enemy0.visible") == 1.0f);
    CHECK(Feature(clear, "mate0.visible") == 1.0f);
    CHECK(Feature(clear, "threat0.in_sight") == 1.0f);

    for (const bool smoke : { true, false }) {
        const std::vector<bb_player_state> &hidden = smoke ? open : flashed;
        const auto hide = [&](bool on) {
            CHECK(world.Smoke().Set(&CloudBetween, smoke && on ? 1 : 0));
        };
        Features features {};
        hide(true);
        Observer unaware;
        CHECK(unaware.Observe(world, Snapshot(Start, hidden), Action(), false, features));
        CHECK(Feature(features, "enemy0.present") == 0.0f);
        CHECK(!unaware.SawEnemyWithin(Start, 1.0f));
        CHECK(Feature(features, "mate0.present") == 1.0f);
        CHECK(Feature(features, "mate0.visible") == 0.0f);
        CHECK(Feature(features, "mate0.in_view") == 0.0f);
        CHECK(Feature(features, "mate0.fwd") == Feature(clear, "mate0.fwd"));
        CHECK(Feature(features, "mate0.left") == Feature(clear, "mate0.left"));
        CHECK(Feature(features, "threat0.in_sight") == 0.0f);
        CHECK(Feature(features, "threat0.share") == Feature(clear, "threat0.share"));
        CHECK(Feature(features, "threat0.aim_yaw") == Feature(clear, "threat0.aim_yaw"));
        // Nothing else tells the policy: it knows the map as before.
        for (int index = 0; index < PlayerOffset; index++) {
            CHECK(features[static_cast<std::size_t>(index)] == clear[static_cast<std::size_t>(index)]);
        }

        CHECK(!SeesPlayer(world, Snapshot(Start, hidden), EnemyEntity));
        CHECK(AimedEnemy(world, Snapshot(Start, hidden), AimDegrees) == 0);

        // One it saw before stays where it was, longer and longer ago, while
        // it walks on; then the bot sees it again.
        Observer observer;
        hide(false);
        CHECK(SeesPlayer(world, Snapshot(Start, open), EnemyEntity));
        CHECK(AimedEnemy(world, Snapshot(Start, open), AimDegrees) == EnemyEntity);
        CHECK(observer.Observe(world, Snapshot(Start, open), Action(), false, features));
        const float left = Feature(features, "enemy0.left");
        hide(true);
        std::vector<bb_player_state> later = hidden;
        for (int step = 1; step <= 2; step++) {
            const float age = static_cast<float>(step) * Step;
            later[1].origin.y += 10.0f;
            CHECK(observer.Observe(world, Snapshot(Start + age, later), Action(), false, features));
            CHECK(Feature(features, "enemy0.present") == 1.0f);
            CHECK(Feature(features, "enemy0.visible") == 0.0f);
            CHECK(Feature(features, "enemy0.in_view") == 0.0f);
            CHECK(Near(Feature(features, "enemy0.age"), age / 5.0f, 0.001f));
            CHECK(Feature(features, "enemy0.left") == left);
            Vec3 head;
            float lostAge = 0.0f;
            CHECK(observer.LostEnemy(world, Start + age, 1.0f, head, lostAge));
        }

        hide(false);
        later[0].flags = Alive;
        CHECK(observer.Observe(world, Snapshot(Start + 3.0f * Step, later), Action(), false, features));
        CHECK(Feature(features, "enemy0.visible") == 1.0f);
        CHECK(Feature(features, "enemy0.age") == 0.0f);
        CHECK(Feature(features, "enemy0.left") > left);
    }

    // In the cloud, players see each other at arm's length only.
    CHECK(world.Smoke().Set(&CloudBetween, 1));
    for (const float apart : { 70.0f, 110.0f }) {
        const float half = 0.5f * apart;
        const std::vector<bb_player_state> close = {
            Player(SelfEntity, BB_TEAM_TERRORIST, CloudBetween.center.x - half, CloudBetween.center.y, Alive),
            Player(EnemyEntity, BB_TEAM_CT, CloudBetween.center.x + half, CloudBetween.center.y, Alive),
        };
        Observer observer;
        Features features {};
        CHECK(observer.Observe(world, Snapshot(Start, close), Action(), false, features));
        CHECK(Feature(features, "enemy0.visible") == (apart < 100.0f ? 1.0f : 0.0f));
    }

    // Smoke hides players from a world without map data too, and a blinded
    // enemy is seen like any other.
    World bare("room");
    Features features {};
    Observer mapless;
    CHECK(bare.Smoke().Set(&CloudBetween, 1));
    CHECK(mapless.Observe(bare, Snapshot(Start, open), Action(), false, features));
    CHECK(Feature(features, "enemy0.present") == 0.0f);
    world.Smoke().Clear();
    std::vector<bb_player_state> other = open;
    other[1].flags |= BB_PLAYER_BLIND;
    Observer seeing;
    CHECK(seeing.Observe(world, Snapshot(Start, other), Action(), false, features));
    CHECK(features == clear);

    // A world told that there is no smoke gives what one never told anything does.
    World untold("room");
    CHECK(LoadRoom(untold));
    CHECK(untold.LoadThreats(threats.data(), threats.size(), error));
    CHECK(world.Smoke().Set(nullptr, 0));
    Observer told;
    Observer plain;
    std::vector<bb_player_state> moving = open;
    for (int step = 0; step < 8; step++) {
        const float time = Start + static_cast<float>(step) * Step;
        moving[0].view_angles.y += 15.0f;
        moving[1].origin.x += 40.0f;
        moving[1].origin.y -= 25.0f;
        Features left {};
        Features right {};
        CHECK(told.Observe(world, Snapshot(time, moving), Action(), true, left));
        CHECK(plain.Observe(untold, Snapshot(time, moving), Action(), true, right));
        CHECK(left == right);
    }
}

// Snapshot frames of a recorder walking east at WalkSpeed and turning left at
// TurnRate for Frames frames of FrameSeconds, then again after a gap, with an
// enemy straight ahead at the start of each part.
constexpr float FrameSeconds = 0.01f;
constexpr float TurnRate = 100.0f;
constexpr float WalkSpeed = 100.0f;
constexpr int Frames = 20;
constexpr int AttackFrame = 6;
constexpr float GapSeconds = 1.0f;

bool WriteRecording(const std::string &path, std::string &error) {
    SnapshotFileHeader header;
    header.mapName = "room";
    header.gameDirectory = "cstrike";
    header.recorderEntity = SelfEntity;
    header.maxClients = 2;
    SnapshotWriter writer;
    if (!writer.Open(path, header, error)) {
        return false;
    }

    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f, BB_PLAYER_ALIVE),
        Player(EnemyEntity, BB_TEAM_CT, -200.0f, 0.0f, BB_PLAYER_ALIVE) };
    for (int part = 0; part < 2; part++) {
        const float start = part * GapSeconds;
        for (int frame = 0; frame < Frames; frame++) {
            const float time = start + static_cast<float>(frame) * FrameSeconds;
            const float walked = WalkSpeed * static_cast<float>(frame) * FrameSeconds;
            players[0].origin.x = -400.0f + walked;
            players[0].view_angles.y = TurnRate * time;
            SnapshotCommands commands;
            commands.hostFrame = static_cast<std::uint32_t>(part * Frames + frame);
            commands.previous.known = true;
            commands.previous.demoTime = time;
            commands.previous.command = Command(0.0f, TurnRate * time, 250.0f, 0.0f,
                static_cast<std::uint16_t>(frame == AttackFrame ? (InAttack | InScore) : 0));
            commands.response = commands.previous;
            commands.response.frameOffset = 1;
            commands.response.demoTime = time + FrameSeconds;
            if (!writer.Write(Snapshot(time, players), commands, error)) {
                return false;
            }
        }
    }

    return writer.Close(error);
}

std::vector<std::uint8_t> ReadFile(const std::string &path) {
    std::vector<std::uint8_t> bytes;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return bytes;
    }

    int value = 0;
    while ((value = std::fgetc(file)) != EOF) {
        bytes.push_back(static_cast<std::uint8_t>(value));
    }

    std::fclose(file);
    return bytes;
}

std::uint32_t U32(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
    std::uint32_t value = 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

float F32(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
    float value = 0.0f;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

void TestExport(const std::string &directory) {
    const std::string snapshotPath = directory + "/features_tests.bbsnap";
    const std::string trainingPath = directory + "/features_tests.bbtrain";
    std::string error;
    CHECK(WriteRecording(snapshotPath, error));

    // The room's map gives the goal its region.
    World world("room");
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    SnapshotReader reader;
    TrainingWriter writer;
    TrainingExporter exporter(world);
    ExportStats stats;
    CHECK(reader.Open(snapshotPath, error));
    CHECK(writer.Open(trainingPath, "room", error));
    CHECK(exporter.Run(reader, writer, stats, error));
    CHECK(writer.Close(error));
    if (!error.empty()) {
        std::fprintf(stderr, "features_tests.cpp: %s\n", error.c_str());
    }

    // Decisions fall on the frames nearest to every 1/32 s of each part: 0, 3,
    // 6, 9, 12, 16 and 19. The first decision of each episode and the last,
    // whose window never closes, have no label.
    constexpr int DecisionsPerPart = 7;
    constexpr int SamplesPerPart = DecisionsPerPart - 2;
    CHECK(stats.frames == 2 * Frames);
    CHECK(stats.episodes == 2);
    CHECK(stats.decisions == 2 * DecisionsPerPart);
    CHECK(stats.samples == 2 * SamplesPerPart);
    CHECK(stats.unlabelled == 4);

    const std::vector<std::uint8_t> bytes = ReadFile(trainingPath);
    CHECK(bytes.size() == TrainingHeaderBytes + stats.samples * TrainingSampleBytes);
    if (bytes.size() != TrainingHeaderBytes + stats.samples * TrainingSampleBytes) {
        return;
    }

    CHECK(std::memcmp(bytes.data(), "BBTRAIN", 8) == 0);
    CHECK(U32(bytes, 8) == TrainingFileVersion);
    CHECK(U32(bytes, 16) == FeatureVersion);
    CHECK(U32(bytes, 20) == static_cast<std::uint32_t>(FeatureCount));
    CHECK(U32(bytes, 24) == TrainingSampleBytes);
    CHECK(F32(bytes, 36) == DecisionSeconds);
    CHECK(std::string(reinterpret_cast<const char *>(bytes.data() + 48)) == "room");
    CHECK(F32(bytes, 112) == RateBinEdges[0]);
    // tools/botbrain_train.py checks these against the layout it mirrors.
    const std::size_t previousAt = 112 + sizeof(float) * RateBinEdgeCount;
    CHECK(U32(bytes, previousAt) == static_cast<std::uint32_t>(PreviousActionOffset));
    CHECK(U32(bytes, previousAt + 4) == static_cast<std::uint32_t>(PreviousActionFeatures));
    CHECK(PreviousActionOffset == 55 && PreviousActionFeatures == 18 && FeatureCount == 434);

    const std::size_t labels = 2 * static_cast<std::size_t>(FeatureCount);
    for (std::size_t index = 0; index < static_cast<std::size_t>(stats.samples); index++) {
        const std::size_t sample = TrainingHeaderBytes + index * TrainingSampleBytes;
        const std::size_t label = sample + labels;
        const bool first = index % SamplesPerPart == 0;
        CHECK(bytes[label] == RateBin(TurnRate));
        CHECK(bytes[label + 1] == RateZeroBin);
        CHECK(bytes[label + 2] == MoveNone + 1);
        CHECK(bytes[label + 4] == 0);
        // Frame 6's attack is told by the decision at frame 6, the second labelled
        // one of each part.
        CHECK(bytes[label + 5] == (index % SamplesPerPart == 1 ? (1u << ActionAttack) : 0u));
        CHECK(static_cast<unsigned>(bytes[label + 6] & TrainingHasPrevious) == (first ? 0u : TrainingHasPrevious));
        CHECK(Near(F32(bytes, label + 8), TurnRate, 0.5f));
        CHECK(U32(bytes, label + 16) == (index < SamplesPerPart ? 0u : 1u));
        const auto feature = [&](const std::string &name) {
            const std::size_t at = sample + 2 * static_cast<std::size_t>(FeatureIndex(name));
            return HalfToFloat(static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8)));
        };
        // The previous-decision feature holds the last label.
        CHECK(feature("previous.known") == (first ? 0.0f : 1.0f));

        // The goal is where the recorder stood six seconds later, or at the
        // end of its part: in the room's one region.
        CHECK(feature("intent.known") == 1.0f);
        CHECK(feature("intent.in_region") == 1.0f);
    }

    std::remove(snapshotPath.c_str());
    std::remove(trainingPath.c_str());
}

// One packet of a made-up recording and the command the recorder had last sent.
struct RecordedFrame {
    float time = 0.0f;
    bb_command command {};
    // The reply to the packet, for commands no later packet shows; 0 for none.
    float replyTime = 0.0f;
    bb_command reply {};
};

// Writes the frames as a recording of a player who stands still, exports it and
// reads the samples back.
std::vector<TrainingSample> Exported(const std::string &directory, const std::vector<RecordedFrame> &frames,
    ExportStats &stats) {
    const std::string snapshotPath = directory + "/features_tests_clock.bbsnap";
    const std::string trainingPath = directory + "/features_tests_clock.bbtrain";
    std::string error;
    SnapshotFileHeader header;
    header.mapName = "room";
    header.gameDirectory = "cstrike";
    header.recorderEntity = SelfEntity;
    header.maxClients = 1;
    SnapshotWriter snapshots;
    CHECK(snapshots.Open(snapshotPath, header, error));
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f, BB_PLAYER_ALIVE) };
    for (const RecordedFrame &frame : frames) {
        players[0].view_angles = frame.command.view_angles;
        SnapshotCommands commands;
        commands.previous.known = true;
        commands.previous.demoTime = frame.time;
        commands.previous.command = frame.command;
        commands.response.known = frame.replyTime > 0.0f;
        commands.response.frameOffset = 1;
        commands.response.demoTime = frame.replyTime;
        commands.response.command = frame.reply;
        CHECK(snapshots.Write(Snapshot(frame.time, players), commands, error));
    }

    CHECK(snapshots.Close(error));
    World world("room");
    SnapshotReader reader;
    TrainingWriter writer;
    TrainingExporter exporter(world);
    CHECK(reader.Open(snapshotPath, error));
    CHECK(writer.Open(trainingPath, "room", error));
    CHECK(exporter.Run(reader, writer, stats, error));
    CHECK(writer.Close(error));
    std::vector<TrainingSample> samples;
    TrainingReader training;
    TrainingSample sample;
    CHECK(training.Open(trainingPath, error));
    while (training.Next(sample, error)) {
        samples.push_back(sample);
    }

    CHECK(error.empty());
    std::remove(snapshotPath.c_str());
    std::remove(trainingPath.c_str());
    return samples;
}

// Frames spacing seconds apart from ClockStart on, turning left at TurnRate.
constexpr float ClockStart = 1.0f;

std::vector<RecordedFrame> TurningFrames(int count, float spacing) {
    std::vector<RecordedFrame> frames(static_cast<std::size_t>(count));
    for (int index = 0; index < count; index++) {
        RecordedFrame &frame = frames[static_cast<std::size_t>(index)];
        const float elapsed = static_cast<float>(index) * spacing;
        frame.time = ClockStart + elapsed;
        frame.command = Command(0.0f, TurnRate * elapsed, 0.0f, 0.0f, 0);
    }

    return frames;
}

// The decision at the frame of a time, or null when no sample has it.
const TrainingSample *SampleAt(const std::vector<TrainingSample> &samples, float time) {
    constexpr float SameFrame = 0.002f;
    for (const TrainingSample &sample : samples) {
        if (std::fabs(sample.time - time) < SameFrame) {
            return &sample;
        }
    }

    return nullptr;
}

bool Attacks(const TrainingSample *sample) {
    return sample != nullptr && (sample->action.buttons & (1u << ActionAttack)) != 0;
}

void TestExportClock(const std::string &directory) {
    // However far apart the packets, a second of play gives as many decisions
    // as a bot takes in one, and every turn is the one made in its own window.
    constexpr float Seconds = 2.0f;
    constexpr float Longest = 2.0f * DecisionSeconds;
    for (const float spacing : { 0.005f, 0.01f, 0.02f, 0.025f, 0.03f }) {
        ExportStats stats;
        const std::vector<TrainingSample> samples =
            Exported(directory, TurningFrames(static_cast<int>(Seconds / spacing) + 1, spacing), stats);
        const int expected = static_cast<int>(Seconds / DecisionSeconds) - 1;
        CHECK(std::abs(static_cast<int>(samples.size()) - expected) <= 1);
        CHECK(stats.episodes == 1 && stats.unlabelled == 2);
        for (std::size_t index = 0; index < samples.size(); index++) {
            CHECK(Near(samples[index].action.yawRate, TurnRate, 0.5f));
            CHECK(samples[index].hasPrevious == (index != 0));
            // On the clock's own ticks but for half a packet, not ever later.
            const float ticks = (samples[index].time - ClockStart) / DecisionSeconds;
            CHECK(std::fabs(ticks - static_cast<float>(index + 1)) * DecisionSeconds <= 0.5f * spacing + 0.001f);
            CHECK(index == 0 || samples[index].time - samples[index - 1].time < Longest);
        }
    }

    // Packets further apart than decisions: each is one, and none is made up.
    constexpr float Sparse = 0.04f;
    constexpr int SparseFrames = 51;
    ExportStats stats;
    const std::vector<TrainingSample> samples = Exported(directory, TurningFrames(SparseFrames, Sparse), stats);
    CHECK(stats.decisions == SparseFrames);
    CHECK(samples.size() == SparseFrames - 2);
}

void TestExportGaps(const std::string &directory) {
    // Packets 10 ms apart, but none for a tenth of a second, in which the
    // recorder turned round. No decision tells of that turn.
    constexpr int Before = 40;
    constexpr int Missing = 10;
    constexpr int Count = 100;
    std::vector<RecordedFrame> frames = TurningFrames(Count, FrameSeconds);
    for (std::size_t index = Before; index < frames.size(); index++) {
        frames[index].command.view_angles.y += 90.0f;
    }

    frames.erase(frames.begin() + Before, frames.begin() + Before + Missing - 1);
    ExportStats stats;
    std::vector<TrainingSample> samples = Exported(directory, frames, stats);
    CHECK(stats.episodes == 1);
    CHECK(stats.unlabelled == 3);
    const float last = ClockStart + static_cast<float>(Before - 1) * FrameSeconds;
    const float back = ClockStart + static_cast<float>(Before + Missing - 1) * FrameSeconds;
    int without = 0;
    for (const TrainingSample &sample : samples) {
        CHECK(Near(sample.action.yawRate, TurnRate, 0.5f));
        // The window open when the packets stopped has no sample.
        CHECK(sample.time < last - 0.5f * DecisionSeconds || sample.time > back - 0.001f);
        without += sample.hasPrevious ? 0 : 1;
    }

    // The first decision after the gap is at its first packet and has no
    // previous one, as the first of the episode; the clock starts there again.
    CHECK(without == 2);
    const TrainingSample *first = SampleAt(samples, back);
    CHECK(first != nullptr && !first->hasPrevious);
    CHECK(SampleAt(samples, back + 3.0f * FrameSeconds) != nullptr);

    // Longer than MaxObservationGap, it ends the episode.
    frames = TurningFrames(Count, FrameSeconds);
    for (std::size_t index = Before; index < frames.size(); index++) {
        frames[index].time += 2.0f * MaxObservationGap;
    }

    samples = Exported(directory, frames, stats);
    CHECK(stats.episodes == 2);
    CHECK(stats.unlabelled == 4);
    CHECK(!samples.empty() && samples.back().episode == 1);
}

void TestExportKeys(const std::string &directory) {
    // Packets 10 ms apart: decisions at frames 0, 3, 6, 9, 12, 16 and 19.
    constexpr int Count = 20;
    const auto at = [](int frame) {
        return ClockStart + static_cast<float>(frame) * FrameSeconds;
    };
    const auto press = [](std::vector<RecordedFrame> &frames, int from, int to, std::uint16_t button) {
        for (int frame = from; frame < to; frame++) {
            bb_command &command = frames[static_cast<std::size_t>(frame)].command;
            command.buttons = static_cast<std::uint16_t>(command.buttons | button);
        }
    };
    ExportStats stats;

    // Fire that begins at the end of the window from frame 6 to 9 is told by
    // the decision at 9, as is its end after 12; early in it, by the one at 6.
    std::vector<RecordedFrame> frames = TurningFrames(Count, FrameSeconds);
    press(frames, 9, 13, InAttack);
    std::vector<TrainingSample> samples = Exported(directory, frames, stats);
    CHECK(!Attacks(SampleAt(samples, at(6))));
    CHECK(Attacks(SampleAt(samples, at(9))));
    CHECK(!Attacks(SampleAt(samples, at(12))));
    frames = TurningFrames(Count, FrameSeconds);
    press(frames, 7, 12, InAttack);
    samples = Exported(directory, frames, stats);
    CHECK(!Attacks(SampleAt(samples, at(3))));
    CHECK(Attacks(SampleAt(samples, at(6))));
    CHECK(Attacks(SampleAt(samples, at(9))));
    CHECK(!Attacks(SampleAt(samples, at(12))));

    // A pause of one command between two shots keeps them apart.
    frames = TurningFrames(Count, FrameSeconds);
    press(frames, 4, 8, InAttack);
    press(frames, 9, 13, InAttack);
    samples = Exported(directory, frames, stats);
    CHECK(Attacks(SampleAt(samples, at(3))));
    CHECK(!Attacks(SampleAt(samples, at(6))));
    CHECK(Attacks(SampleAt(samples, at(9))));
    CHECK(!Attacks(SampleAt(samples, at(12))));

    // Pressed and let go between two packets 20 ms apart, in a command only the
    // reply to the first shows: told once.
    frames = TurningFrames(Count, 2.0f * FrameSeconds);
    RecordedFrame &replied = frames[8];
    replied.replyTime = replied.time + FrameSeconds;
    replied.reply = replied.command;
    replied.reply.buttons = InAttack;
    samples = Exported(directory, frames, stats);
    int shots = 0;
    for (const TrainingSample &sample : samples) {
        if (Attacks(&sample)) {
            CHECK(std::fabs(sample.time - replied.replyTime) <= DecisionSeconds);
            shots++;
        }
    }

    CHECK(shots == 1);

    // Movement keys go by the same rule: a step begun at the end of a window
    // is the next decision's.
    frames = TurningFrames(Count, FrameSeconds);
    for (int frame = 9; frame < Count; frame++) {
        frames[static_cast<std::size_t>(frame)].command.side_move = 250.0f;
    }

    samples = Exported(directory, frames, stats);
    const TrainingSample *still = SampleAt(samples, at(6));
    const TrainingSample *stepping = SampleAt(samples, at(9));
    CHECK(still != nullptr && still->action.side == MoveNone);
    CHECK(stepping != nullptr && stepping->action.side == MoveNone + 1);
}

void TestThreatFiles() {
    World world("room");
    CHECK(LoadRoom(world));
    const std::size_t areas = TestAreas.size();
    std::vector<ThreatCell> cells(areas * ThreatTeams);
    ThreatCell &cell = cells[0];   // terrorists in the first area
    cell.rate = 4.0f;
    cell.places[0].share = 0.75f;
    cell.places[0].point = Vec3(-200.0f, 200.0f, 53.0f);
    cell.places[1].share = 0.25f;
    cell.places[1].point = Vec3(200.0f, 0.0f, 53.0f);

    std::string error;
    const std::vector<std::uint8_t> file = ThreatMap::Serialize(world.MapCrc(), 1, cells);
    CHECK(file.size() == ThreatHeaderBytes + cells.size() * (1 + 4 * ThreatSlots) * sizeof(float));
    CHECK(std::memcmp(file.data(), "BBTHREAT", 8) == 0);
    CHECK(world.LoadThreats(file.data(), file.size(), error));
    CHECK(world.Threats().Loaded());
    const ThreatCell *loaded = world.Threats().CellFor(BB_TEAM_TERRORIST, 0);
    CHECK(loaded != nullptr && loaded->rate == 4.0f && loaded->places[0].share == 0.75f
        && loaded->places[1].point.x == 200.0f && loaded->places[2].share == 0.0f);
    CHECK(world.Threats().CellFor(BB_TEAM_CT, 0) != nullptr && world.Threats().CellFor(BB_TEAM_CT, 0)->rate == 0.0f);
    CHECK(world.Threats().CellFor(BB_TEAM_SPECTATOR, 0) == nullptr);
    CHECK(world.Threats().CellFor(BB_TEAM_TERRORIST, static_cast<int>(areas)) == nullptr);
    CHECK(world.Threats().CellFor(BB_TEAM_TERRORIST, -1) == nullptr);

    // Files for another map build or mesh, truncated or holding nonsense are
    // refused and leave the world without threats.
    const std::vector<std::uint8_t> otherMap = ThreatMap::Serialize(world.MapCrc() + 1, 1, cells);
    CHECK(!world.LoadThreats(otherMap.data(), otherMap.size(), error));
    CHECK(!world.Threats().Loaded());
    const std::vector<ThreatCell> fewer(cells.begin(), cells.end() - ThreatTeams);
    const std::vector<std::uint8_t> otherMesh = ThreatMap::Serialize(world.MapCrc(), 1, fewer);
    CHECK(!world.LoadThreats(otherMesh.data(), otherMesh.size(), error));
    CHECK(!world.LoadThreats(file.data(), file.size() - 1, error));
    CHECK(!world.LoadThreats(file.data(), ThreatHeaderBytes - 1, error));
    std::vector<ThreatCell> invalid = cells;
    invalid[0].places[0].share = 2.0f;
    const std::vector<std::uint8_t> nonsense = ThreatMap::Serialize(world.MapCrc(), 1, invalid);
    CHECK(!world.LoadThreats(nonsense.data(), nonsense.size(), error));
    std::vector<std::uint8_t> renamed = file;
    renamed[0] = 'X';
    CHECK(!world.LoadThreats(renamed.data(), renamed.size(), error));
    World bare("room");
    CHECK(!bare.LoadThreats(file.data(), file.size(), error));

    // A terrorist at x = -400 looking east: the first place is ahead and to
    // the left in sight, the second behind the pillar.
    CHECK(world.LoadThreats(file.data(), file.size(), error));
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    const std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f, Alive) };
    Observer observer;
    Features features {};
    CHECK(observer.Observe(world, Snapshot(1.0f, players), Action(), false, features));
    CHECK(Near(Feature(features, "threat.rate"), 0.4f));
    CHECK(Feature(features, "threat0.share") == 0.75f);
    CHECK(Near(Feature(features, "threat0.aim_yaw"), 45.0f / 180.0f));
    CHECK(Feature(features, "threat0.fine_yaw") == 1.0f);
    CHECK(Near(Feature(features, "threat0.distance"), std::sqrt(2.0f) * 200.0f / 1024.0f));
    CHECK(Feature(features, "threat0.in_sight") == 1.0f);
    CHECK(Feature(features, "threat1.share") == 0.25f);
    CHECK(Near(Feature(features, "threat1.aim_yaw"), 0.0f));
    CHECK(Feature(features, "threat1.in_sight") == 0.0f);
    CHECK(Feature(features, "threat2.share") == 0.0f);
    CHECK(Feature(features, "threat2.distance") == 0.0f);

    // Counter-terrorists there have no threats.
    std::vector<bb_player_state> ct = players;
    ct[0].team = BB_TEAM_CT;
    Observer other;
    CHECK(other.Observe(world, Snapshot(1.0f, ct), Action(), false, features));
    CHECK(Feature(features, "threat.rate") == 0.0f);
    CHECK(Feature(features, "threat0.share") == 0.0f);

    // Hosts read the rate where a player stands: 0 for the
    // counter-terrorists, who never saw an enemy there, and unknown without
    // threats.
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    bb_world_desc desc {};
    desc.map_name = "room";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *plain = nullptr;
    CHECK(bb_world_create(&desc, &plain) == BB_OK);
    CHECK(bb_world_threat_rate(plain, BB_TEAM_TERRORIST, players[0].origin) < 0.0f);
    bb_world_destroy(plain);
    desc.threat_data = file.data();
    desc.threat_size = static_cast<std::uint32_t>(file.size());
    bb_world *threatened = nullptr;
    CHECK(bb_world_create(&desc, &threatened) == BB_OK);
    CHECK(bb_world_threat_rate(threatened, BB_TEAM_TERRORIST, players[0].origin) == 4.0f);
    CHECK(bb_world_threat_rate(threatened, BB_TEAM_CT, players[0].origin) == 0.0f);
    CHECK(bb_world_threat_rate(nullptr, BB_TEAM_TERRORIST, players[0].origin) < 0.0f);

    // They read its places too, the likeliest first.
    bb_vec3 placePoint {};
    float placeShare = 0.0f;
    CHECK(bb_world_threat_place(threatened, BB_TEAM_TERRORIST, players[0].origin, 0, &placePoint, &placeShare) == 1);
    CHECK(placeShare == 0.75f);
    CHECK(bb_world_threat_place(threatened, BB_TEAM_TERRORIST, players[0].origin, 1, &placePoint, &placeShare) == 1);
    CHECK(placeShare == 0.25f);
    CHECK(bb_world_threat_place(threatened, BB_TEAM_TERRORIST, players[0].origin, 2, &placePoint, &placeShare) == 0);
    CHECK(placeShare == 0.25f);
    CHECK(bb_world_threat_place(threatened, BB_TEAM_TERRORIST, players[0].origin, BB_THREAT_PLACES, &placePoint,
              &placeShare) == 0);
    CHECK(bb_world_threat_place(threatened, BB_TEAM_CT, players[0].origin, 0, &placePoint, &placeShare) == 0);
    CHECK(bb_world_threat_place(nullptr, BB_TEAM_TERRORIST, players[0].origin, 0, &placePoint, &placeShare) == 0);

    // The terrorists spawn in the west: as a round starts none can be at heads
    // in the east, though one can in the corridor, and none can say who can be
    // where without a clock, a world or a place.
    constexpr float RoundUnderWay = 10.0f;
    const bb_vec3 east = { 400.0f, 80.0f, 53.0f };
    const bb_vec3 corridor = { 0.0f, 250.0f, 53.0f };
    const bb_vec3 nowhere = { std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f };
    CHECK(bb_world_enemy_can_reach(threatened, BB_TEAM_CT, east, 0.0f) == 0);
    CHECK(bb_world_enemy_can_reach(threatened, BB_TEAM_CT, east, RoundUnderWay) == 1);
    CHECK(bb_world_enemy_can_reach(threatened, BB_TEAM_CT, corridor, 0.0f) == 1);
    CHECK(bb_world_enemy_can_reach(threatened, BB_TEAM_CT, east, -1.0f) == 1);
    CHECK(bb_world_enemy_can_reach(threatened, BB_TEAM_CT, nowhere, 0.0f) == 1);
    CHECK(bb_world_enemy_can_reach(nullptr, BB_TEAM_CT, east, 0.0f) == 1);
    bb_world_destroy(threatened);

    // With the terrorists' spawn in the east only the counter-terrorists, from
    // the west, need time to be there.
    const std::vector<std::uint8_t> apart =
        RoomMap(NodeLinks::Tree, "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"400 50 36\"\n}\n");
    const std::vector<std::uint8_t> apartNav = NavFile(TestAreas, static_cast<std::uint32_t>(apart.size()));
    bb_world_desc apartDesc {};
    apartDesc.map_name = "room";
    apartDesc.bsp_data = apart.data();
    apartDesc.bsp_size = static_cast<std::uint32_t>(apart.size());
    apartDesc.nav_data = apartNav.data();
    apartDesc.nav_size = static_cast<std::uint32_t>(apartNav.size());
    bb_world *opposed = nullptr;
    CHECK(bb_world_create(&apartDesc, &opposed) == BB_OK);
    CHECK(bb_world_enemy_can_reach(opposed, BB_TEAM_CT, east, 0.0f) == 1);
    CHECK(bb_world_enemy_can_reach(opposed, BB_TEAM_TERRORIST, east, 0.0f) == 0);
    bb_world_destroy(opposed);
}

// A lookout checks the visible place where enemies show up, not the one the
// pillar hides; a teammate covering it, or holding it a while, leaves
// nothing worth turning for; a fresh callout comes first.
void TestLookout() {
    World world("room");
    CHECK(LoadRoom(world));
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    ThreatCell &west = cells[0];   // terrorists in the west area
    west.rate = 4.0f;
    const Vec3 hidden(200.0f, 0.0f, 53.0f);
    const Vec3 open(-200.0f, 250.0f, 53.0f);
    west.places[0].share = 0.75f;
    west.places[0].point = hidden;
    west.places[1].share = 0.25f;
    west.places[1].point = open;
    std::string error;
    const std::vector<std::uint8_t> file = ThreatMap::Serialize(world.MapCrc(), 1, cells);
    CHECK(world.LoadThreats(file.data(), file.size(), error));

    LookoutInput input;
    input.team = BB_TEAM_TERRORIST;
    input.eye = Vec3(-300.0f, 0.0f, 53.0f);
    Lookout lookout;
    Vec3 point;
    CHECK(lookout.Update(world, input, point) && Length(point - open) < 1.0f);

    // Standing, an angle is held 3 s, then counts as checked.
    constexpr float HoldingSeconds = 2.5f;
    constexpr float HeldSeconds = 3.1f;
    input.time = HoldingSeconds;
    CHECK(lookout.Update(world, input, point) && Length(point - open) < 1.0f);
    input.time = HeldSeconds;
    CHECK(!lookout.Update(world, input, point));

    Lookout covered;
    input.time = 0.0f;
    input.teammateEyes.push_back(Vec3(-200.0f, 150.0f, 53.0f));
    CHECK(!covered.Update(world, input, point));

    const Vec3 enemyFeet(-400.0f, 250.0f, 0.0f);
    input.callouts.push_back({ 2, enemyFeet, 0.0f });
    CHECK(covered.Update(world, input, point) && Length2D(point - enemyFeet) < 1.0f && point.z > enemyFeet.z);

    // Nothing behind smoke is worth turning for, and a teammate that has smoke
    // before it covers nothing.
    input.callouts.clear();
    input.teammateEyes.clear();
    const bb_smoke beforeBot = { { -250.0f, 125.0f, 0.0f }, CloudRadius };
    CHECK(world.Smoke().Set(&beforeBot, 1));
    Lookout smoked;
    CHECK(!smoked.Update(world, input, point));
    world.Smoke().Clear();
    CHECK(smoked.Update(world, input, point));

    input.teammateEyes.push_back(Vec3(0.0f, 250.0f, 53.0f));
    Lookout beside;
    CHECK(!beside.Update(world, input, point));
    const bb_smoke beforeMate = { { -60.0f, 250.0f, 0.0f }, CloudRadius };
    CHECK(world.Smoke().Set(&beforeMate, 1));
    CHECK(beside.Update(world, input, point) && Length(point - open) < 1.0f);
}

// Over the C interface a blinded bot checks nothing, and a blinded teammate
// covers nothing.
void TestBlindLookout() {
    World room("room");
    CHECK(LoadRoom(room));
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    cells[0].rate = 4.0f;
    // Little enough that a teammate who covers it makes it not worth a look.
    cells[0].places[0].share = 0.25f;
    cells[0].places[0].point = Vec3(-200.0f, 250.0f, 53.0f);
    const std::vector<std::uint8_t> threats = ThreatMap::Serialize(room.MapCrc(), 1, cells);
    bb_world *world = CreateRoom(threats);
    CHECK(bb_world_has_threats(world) == 1);
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -300.0f, 0.0f, BB_PLAYER_ALIVE),
        Player(EnemyEntity, BB_TEAM_TERRORIST, -200.0f, 150.0f, BB_PLAYER_ALIVE) };
    const auto looks = [&]() {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        bb_vec3 point {};
        const int found = bb_route_lookout(route, players.data(), static_cast<std::uint32_t>(players.size()), 0,
            nullptr, 1.0f, &point);
        bb_route_destroy(route);
        return found != 0;
    };
    CHECK(!looks());
    players[1].flags |= BB_PLAYER_BLIND;
    CHECK(looks());
    players[0].flags |= BB_PLAYER_BLIND;
    CHECK(!looks());

    // What a bot looked at as the flash hit it is worth a look again once it
    // sees, however long it was blind; what it had checked before stays checked.
    constexpr float LookTime = 1.0f;
    constexpr float FlashTime = 1.1f;
    constexpr float SightTime = 5.0f;
    constexpr float CheckedTime = 8.1f;
    constexpr float SecondFlashTime = 8.2f;
    constexpr float SecondSightTime = 9.0f;
    bb_route *route = nullptr;
    CHECK(bb_route_create(world, &route) == BB_OK);
    const auto looksAt = [&](float time, bool blind) {
        players[0].flags = BB_PLAYER_ALIVE;
        if (blind) {
            players[0].flags |= BB_PLAYER_BLIND;
        }

        bb_vec3 point {};
        return bb_route_lookout(route, players.data(), static_cast<std::uint32_t>(players.size()), 0, nullptr, time,
            &point) != 0;
    };
    CHECK(looksAt(LookTime, false));
    CHECK(!looksAt(FlashTime, true));
    CHECK(looksAt(SightTime, false));
    CHECK(!looksAt(CheckedTime, false));
    CHECK(!looksAt(SecondFlashTime, true));
    CHECK(!looksAt(SecondSightTime, false));
    bb_route_destroy(route);

    // Nor does a place count that the host did not turn the bot to, however
    // long ago it was picked.
    route = nullptr;
    CHECK(bb_route_create(world, &route) == BB_OK);
    CHECK(looksAt(LookTime, false));
    bb_route_rest_lookout(route);
    CHECK(looksAt(SightTime, false));
    CHECK(!looksAt(CheckedTime, false));
    bb_route_destroy(route);
    bb_route_rest_lookout(nullptr);
    bb_world_destroy(world);
}

// What a bot pays in self-play for how it looks around with no enemy in sight.
void TestLookCost() {
    constexpr float Tolerance = 0.0001f;
    constexpr float QuietPerDegree = 0.0015f;
    constexpr float KnownPerDegree = 0.00075f;
    constexpr float PitchDecision = 0.5f * DecisionSeconds;
    const std::size_t pitch = static_cast<std::size_t>(FeatureIndex("self.pitch"));
    const std::size_t ladder = static_cast<std::size_t>(FeatureIndex("self.on_ladder"));
    const std::size_t present = static_cast<std::size_t>(FeatureIndex("enemy0.present"));
    const std::size_t visible = static_cast<std::size_t>(FeatureIndex("enemy0.visible"));
    const std::size_t aimPitch = static_cast<std::size_t>(FeatureIndex("enemy0.aim_pitch"));
    constexpr float FullPitch = 90.0f;
    Features features {};

    // With no enemy known a turn costs from 60 degrees on, each degree once,
    // and looking up nothing.
    CHECK(LookCost(features, false, { 40.0f, 60.0f }) == 0.0f);
    CHECK(Near(LookCost(features, false, { 40.0f, 80.0f }), 20.0f * QuietPerDegree, Tolerance));
    CHECK(Near(LookCost(features, false, { 80.0f, 100.0f }), 20.0f * QuietPerDegree, Tolerance));
    // A turn that ended or went back.
    CHECK(LookCost(features, false, { 0.0f, 0.0f }) == 0.0f);
    features[pitch] = -60.0f / FullPitch;
    CHECK(LookCost(features, false, {}) == 0.0f);

    // Knowing of one it does not see it may turn 90, and look anywhere between
    // level and the enemy, or 20 degrees past that.
    features[present] = 1.0f;
    features[pitch] = 0.0f;
    CHECK(LookCost(features, false, { 40.0f, 90.0f }) == 0.0f);
    CHECK(Near(LookCost(features, false, { 85.0f, 110.0f }), 20.0f * KnownPerDegree, Tolerance));
    const auto looks = [&](float at, float enemy) {
        features[pitch] = at / FullPitch;
        features[aimPitch] = (enemy - at) / FullPitch;
        return LookCost(features, false, {});
    };
    CHECK(looks(-19.0f, 0.0f) == 0.0f);
    CHECK(Near(looks(-21.0f, 0.0f), PitchDecision, Tolerance));
    CHECK(Near(looks(21.0f, 0.0f), PitchDecision, Tolerance));
    CHECK(looks(-40.0f, -30.0f) == 0.0f);
    CHECK(looks(-10.0f, -40.0f) == 0.0f);
    CHECK(Near(looks(30.0f, -40.0f), PitchDecision, Tolerance));
    CHECK(Near(looks(-60.0f, -30.0f), PitchDecision, Tolerance));
    CHECK(Near(looks(-60.0f, 30.0f), PitchDecision, Tolerance));

    // Not on a ladder, with a grenade out or with the enemy in sight.
    features[ladder] = 1.0f;
    CHECK(LookCost(features, false, {}) == 0.0f);
    features[ladder] = 0.0f;
    CHECK(LookCost(features, true, {}) == 0.0f);
    features[visible] = 1.0f;
    CHECK(LookCost(features, false, { 100.0f, 300.0f }) == 0.0f);

    constexpr int Knife = 29;
    for (const int weapon : { 4, 9, 25 }) {
        CHECK(IsGrenade(weapon));
    }

    CHECK(!IsGrenade(Knife) && !IsGrenade(0) && !IsGrenade(-1) && !IsGrenade(WeaponIdCount));
}

// An enemy behind the pillar would come round its east side: a bot looks
// at the farthest point it sees along the walk there, at head height, and at
// the enemy's head when it sees it.
void TestAppearancePoint() {
    World world("room");
    CHECK(LoadRoom(world));
    world.BuildGraph();
    constexpr float EyeAboveFeet = 53.0f;
    const Vec3 feet(-300.0f, 0.0f, 0.0f);
    const Vec3 eye = feet + Vec3(0.0f, 0.0f, EyeAboveFeet);
    const Vec3 hiddenFeet(300.0f, 0.0f, 0.0f);
    CHECK(!world.Map().LineOfSight(eye, hiddenFeet + Vec3(0.0f, 0.0f, EyeAboveFeet)));
    Vec3 point;
    CHECK(AppearancePoint(world, eye, feet, hiddenFeet, point));
    constexpr float GroundTolerance = 1.0f;
    CHECK(point.x > 0.0f && std::fabs(point.z - EyeAboveFeet) < GroundTolerance);
    CHECK(world.Map().LineOfSight(eye, point));

    const Vec3 seenFeet(-400.0f, 50.0f, 0.0f);
    CHECK(AppearancePoint(world, eye, feet, seenFeet, point));
    CHECK(Length(point - (seenFeet + Vec3(0.0f, 0.0f, EyeAboveFeet))) < 1.0f);
}

// A bot watches the threat place nearest its crosshair that an enemy can be
// at: not one the enemy cannot have run to from its spawn yet, nor one a
// teammate covers; a place off the mesh is watched on the ground nearest it.
void TestThreatToWatch() {
    World world("room");
    CHECK(LoadRoom(world));
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    // Counter-terrorists in the east area; the terrorists spawn in the west.
    ThreatCell &east = cells[TestAreas.size() + 2];
    east.rate = 4.0f;
    const Vec3 far(400.0f, 80.0f, 53.0f);
    const Vec3 corridor(0.0f, 250.0f, 53.0f);
    east.places[0].share = 0.5f;
    east.places[0].point = far;
    east.places[1].share = 0.5f;
    east.places[1].point = corridor;
    std::string error;
    const std::vector<std::uint8_t> file = ThreatMap::Serialize(world.MapCrc(), 1, cells);
    CHECK(world.LoadThreats(file.data(), file.size(), error));

    const bb_player_state self = Player(SelfEntity, BB_TEAM_CT, 200.0f, -50.0f, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND);
    ThreatWatchInput input;
    input.team = BB_TEAM_CT;
    input.time = 10.0f;
    input.self = &self;
    Vec3 point;
    // Late in the round the place nearest the crosshair, looking east.
    input.roundStart = 0.0f;
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - far) < 1.0f);
    // Without a round clock nothing is ruled out.
    input.roundStart = -1.0f;
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - far) < 1.0f);
    // As the round starts, no terrorist can be in the east yet.
    input.roundStart = input.time;
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - corridor) < 1.0f);
    // A teammate south of the pillar sees the far place, not the corridor.
    input.roundStart = 0.0f;
    input.teammateEyes.push_back(Vec3(0.0f, -150.0f, 53.0f));
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - corridor) < 1.0f);
    input.teammateEyes.clear();
    // One with smoke before it covers nothing.
    const bb_smoke beforeMate = { { 60.0f, -120.0f, 0.0f }, CloudRadius };
    input.teammateEyes.push_back(Vec3(0.0f, -150.0f, 53.0f));
    CHECK(world.Smoke().Set(&beforeMate, 1));
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - far) < 1.0f);
    world.Smoke().Clear();
    input.teammateEyes.clear();
    // Places far off the crosshair are left alone when asked: the far place
    // is 33 degrees to the left, the corridor 124.
    constexpr float NarrowDegrees = 20.0f;
    input.maxDegrees = NarrowDegrees;
    CHECK(!ThreatToWatch(world, input, 0.15f, point));
    input.maxDegrees = 180.0f;

    // A mean head position north of the east area's edge, in mid-air.
    east.places[0].point = Vec3(400.0f, 150.0f, 120.0f);
    const std::vector<std::uint8_t> offMesh = ThreatMap::Serialize(world.MapCrc(), 1, cells);
    CHECK(world.LoadThreats(offMesh.data(), offMesh.size(), error));
    CHECK(ThreatToWatch(world, input, 0.15f, point));
    CHECK(Length(point - Vec3(400.0f, 100.0f, 53.0f)) < 1.0f);

    // Of a place 20 degrees off the crosshair and one 40 degrees off, the
    // second is watched while smoke hides the first, and the first again by a
    // blinded bot, which sees neither.
    const Vec3 nearer(400.0f, -27.0f, 53.0f);
    const Vec3 farther(400.0f, 68.0f, 53.0f);
    east.places[0].point = nearer;
    east.places[1].point = farther;
    const std::vector<std::uint8_t> two = ThreatMap::Serialize(world.MapCrc(), 1, cells);
    CHECK(world.LoadThreats(two.data(), two.size(), error));
    bb_player_state watcher = Player(SelfEntity, BB_TEAM_CT, 200.0f, -100.0f, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND);
    input.self = &watcher;
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - nearer) < 1.0f);
    const bb_smoke beforeNearer = { { 420.0f, -70.0f, 0.0f }, CloudRadius };
    CHECK(world.Smoke().Set(&beforeNearer, 1));
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - farther) < 1.0f);
    watcher.flags |= BB_PLAYER_BLIND;
    CHECK(ThreatToWatch(world, input, 0.15f, point) && Length(point - nearer) < 1.0f);
}

void TestThreatBuilder(const std::string &directory) {
    const std::string snapshotPath = directory + "/features_threats.bbsnap";
    std::string error;
    CHECK(WriteRecording(snapshotPath, error));
    World world("room");
    CHECK(LoadRoom(world));

    // The recorder sees the enemy ahead from the start of each of its two
    // lives: two first sightings in the first area, over seven decisions each.
    constexpr std::uint32_t Sightings = 2;
    constexpr int DecisionsPerLife = 7;
    ThreatBuilder builder(world, Sightings);
    SnapshotReader reader;
    CHECK(reader.Open(snapshotPath, error));
    CHECK(builder.Add(reader, error));
    CHECK(builder.Stats().recordings == 1);
    CHECK(builder.Stats().decisions == 2 * DecisionsPerLife);
    CHECK(builder.Stats().sightings == Sightings);

    const std::vector<std::uint8_t> file = builder.Finish();
    CHECK(world.LoadThreats(file.data(), file.size(), error));
    const float minutes = 2.0f * DecisionsPerLife * DecisionSeconds / 60.0f;
    const ThreatCell *cell = world.Threats().CellFor(BB_TEAM_TERRORIST, 0);
    CHECK(cell != nullptr && Near(cell->rate, static_cast<float>(Sightings) / minutes, 0.1f));
    CHECK(cell != nullptr && cell->places[0].share == 1.0f && cell->places[1].share == 0.0f);
    CHECK(cell != nullptr && Near(cell->places[0].point.x, -200.0f) && Near(cell->places[0].point.z, 53.0f));
    // The room is one region: every area takes it, while the other team saw nothing.
    const ThreatCell *balcony = world.Threats().CellFor(BB_TEAM_TERRORIST, 3);
    CHECK(balcony != nullptr && balcony->places[0].share == 1.0f);
    CHECK(world.Threats().CellFor(BB_TEAM_CT, 0)->places[0].share == 0.0f);

    // With a higher minimum the area and its region have too few.
    ThreatBuilder strict(world, Sightings + 1);
    SnapshotReader again;
    CHECK(again.Open(snapshotPath, error));
    CHECK(strict.Add(again, error));
    const std::vector<std::uint8_t> sparse = strict.Finish();
    CHECK(world.LoadThreats(sparse.data(), sparse.size(), error));
    CHECK(world.Threats().CellFor(BB_TEAM_TERRORIST, 0)->rate == 0.0f);
    std::remove(snapshotPath.c_str());
}

// A one-layer model whose outputs are its biases: it turns left at 80..110
// degrees per second, holds forward and attacks, whatever it sees.
constexpr int TurnBin = RateZeroBin + 7;
constexpr float Certain = 30.0f;

std::vector<std::uint8_t> ConstantModel(std::uint32_t featureVersion = FeatureVersion) {
    std::vector<std::uint8_t> file(ModelHeaderBytes, 0);
    std::memcpy(file.data(), "BBMODEL", 8);
    const auto setU32 = [&file](std::size_t offset, std::uint32_t value) {
        std::memcpy(file.data() + offset, &value, sizeof(value));
    };
    const auto setF32 = [&file](std::size_t offset, float value) {
        std::memcpy(file.data() + offset, &value, sizeof(value));
    };
    setU32(8, ModelFileVersion);
    setU32(12, ModelHeaderBytes);
    setU32(16, featureVersion);
    setU32(20, FeatureCount);
    setU32(24, RateBinCount);
    setU32(28, ActionButtonCount);
    setF32(32, DecisionSeconds);
    setU32(36, 1);
    setU32(40, OutputCount);
    setU32(44, RateBinEdgeCount);
    for (int edge = 0; edge < RateBinEdgeCount; edge++) {
        setF32(48 + 4 * static_cast<std::size_t>(edge), RateBinEdges[edge]);
    }

    std::vector<float> values(2 * FeatureCount, 0.0f);
    std::fill(values.begin() + FeatureCount, values.end(), 1.0f);
    const std::uint32_t sizes[2] = {
        static_cast<std::uint32_t>(FeatureCount),
        static_cast<std::uint32_t>(OutputCount),
    };
    std::vector<float> weights(static_cast<std::size_t>(FeatureCount) * OutputCount, 0.0f);
    std::vector<float> bias(OutputCount, -Certain);
    bias[OutputYaw + TurnBin] = Certain;
    bias[OutputPitch + RateZeroBin] = Certain;
    bias[OutputForward + MoveNone + 1] = Certain;
    bias[OutputSide + MoveNone] = Certain;
    bias[OutputButtons + ActionAttack] = Certain;
    const auto append = [&file](const void *data, std::size_t bytes) {
        const auto *begin = static_cast<const std::uint8_t *>(data);
        file.insert(file.end(), begin, begin + bytes);
    };
    append(values.data(), values.size() * sizeof(float));
    append(sizes, sizeof(sizes));
    append(weights.data(), weights.size() * sizeof(float));
    append(bias.data(), bias.size() * sizeof(float));
    return file;
}

void TestSeenPlayers() {
    // An enemy running +x at 1000 units a second, seen a tenth of a second late.
    constexpr float Interp = 0.1f;
    constexpr float Step = 0.05f;
    constexpr float Speed = 1000.0f;
    SeenPlayers seen(Interp);
    SnapshotFrame frame;
    const auto show = [&](float time, float enemyX, bool enemyPresent) {
        frame.players = { Player(SelfEntity, BB_TEAM_TERRORIST, 0.0f, 0.0f, BB_PLAYER_ALIVE) };
        if (enemyPresent) {
            frame.players.push_back(Player(EnemyEntity, BB_TEAM_CT, enemyX, 0.0f, BB_PLAYER_ALIVE));
        }

        frame.snapshot.time = time;
        frame.snapshot.self = 0;
        seen.Apply(frame);
        return enemyPresent ? frame.players[1].origin.x : 0.0f;
    };

    // Seen for less than the delay: drawn where first seen.
    CHECK(Near(show(1.0f, 0.0f, true), 0.0f));
    CHECK(Near(show(1.0f + Step, Speed * Step, true), 0.0f));
    // Then a tenth of a second behind, between packets too.
    CHECK(Near(show(1.0f + 2 * Step, 2 * Speed * Step, true), 0.0f));
    CHECK(Near(show(1.0f + 3 * Step, 3 * Speed * Step, true), Speed * Step));
    CHECK(Near(show(1.0f + 3.5f * Step, 3.5f * Speed * Step, true), 1.5f * Speed * Step));
    CHECK(Near(frame.players[0].origin.x, 0.0f));
    // A teleport shows the delay later, without sliding there.
    CHECK(Near(show(1.0f + 4 * Step, 5000.0f, true), 2 * Speed * Step));
    CHECK(Near(show(1.0f + 5.8f * Step, 5000.0f, true), 5000.0f));
    // Out of sight and back: drawn where seen again.
    show(1.0f + 7 * Step, 0.0f, false);
    CHECK(Near(show(1.0f + 8 * Step, -300.0f, true), -300.0f));
}

// Widths around the numbers of floats that vector registers hold, and those of
// real networks.
constexpr std::uint32_t LayerSizes[] = { 1, 15, 16, 17, 87, 434, 512 };

// Values as weights and activations have them: about half are 0 where asked
// for, a few of those negative.
std::vector<float> RandomValues(Random &random, std::size_t count, bool zeros) {
    constexpr float ZeroShare = 0.5f;
    constexpr float NegativeZeroShare = 0.05f;
    std::vector<float> values(count);
    for (float &value : values) {
        value = 2.0f * random.Uniform() - 1.0f;
        const float kind = random.Uniform();
        if (zeros && kind < ZeroShare) {
            value = kind < NegativeZeroShare ? -0.0f : 0.0f;
        }
    }

    return values;
}

bool SameBits(const std::vector<float> &left, const std::vector<float> &right) {
    return left.size() == right.size() && std::memcmp(left.data(), right.data(), left.size() * sizeof(float)) == 0;
}

// A layer the plain way, one output at a time, with its weights in a model
// file's order. A coordinator adds the inputs to the bias, a policy the bias
// to the inputs.
struct PlainLayer {
    std::uint32_t inputs = 0;
    std::uint32_t outputs = 0;
    std::vector<float> rows;
    std::vector<float> bias;

    PlainLayer(Random &random, std::uint32_t inputCount, std::uint32_t outputCount)
        : inputs(inputCount), outputs(outputCount),
          rows(RandomValues(random, static_cast<std::size_t>(inputCount) * outputCount, false)),
          bias(RandomValues(random, outputCount, false)) {
    }

    std::vector<float> Sums(const std::vector<float> &values, std::uint32_t first, std::vector<float> sums) const {
        for (std::size_t output = 0; output < outputs; output++) {
            for (std::size_t index = 0; index < values.size(); index++) {
                sums[output] += rows[output * inputs + first + index] * values[index];
            }
        }

        return sums;
    }

    void Append(std::vector<std::uint8_t> &file) const {
        botbrain_fixture::PutS32(file, static_cast<std::int32_t>(inputs));
        botbrain_fixture::PutS32(file, static_cast<std::int32_t>(outputs));
        for (const float weight : rows) {
            botbrain_fixture::PutF32(file, weight);
        }

        for (const float value : bias) {
            botbrain_fixture::PutF32(file, value);
        }
    }
};

void Rectify(std::vector<float> &values) {
    for (float &value : values) {
        value = std::max(value, 0.0f);
    }
}

// Layers give the plain sums to the last bit, so storing the weights by input
// and adding four inputs at a time changes no decision, whatever the widths and
// the compiler. The trainer's numpy adds in another order and differs by rounding.
void TestDenseLayer() {
    constexpr std::uint64_t Seed = 11;
    Random random(Seed);
    for (const std::uint32_t inputs : LayerSizes) {
        for (const std::uint32_t outputs : LayerSizes) {
            const PlainLayer plain(random, inputs, outputs);
            DenseLayer layer;
            layer.inputs = inputs;
            layer.outputs = outputs;
            layer.SetWeights(plain.rows);
            // All inputs, and those from the middle on, as the coordinator
            // adds a region's.
            for (const std::uint32_t first : { 0u, inputs / 2 }) {
                for (const bool zeros : { false, true }) {
                    const std::vector<float> values = RandomValues(random, inputs - first, zeros);
                    std::vector<float> sums = plain.bias;
                    layer.AddInputs(first, inputs - first, values.data(), sums.data());
                    CHECK(SameBits(sums, plain.Sums(values, first, plain.bias)));
                }
            }
        }
    }
}

void TestHiddenLayers() {
    constexpr std::size_t LayerCountOffset = 36;
    constexpr std::uint64_t Seed = 12;
    constexpr std::uint32_t Layers = 2;
    Random random(Seed);
    for (const std::uint32_t width : LayerSizes) {
        const PlainLayer hidden(random, FeatureCount, width);
        const PlainLayer last(random, width, OutputCount);
        const std::vector<float> mean = RandomValues(random, FeatureCount, false);
        const std::vector<float> scale = RandomValues(random, FeatureCount, true);
        std::vector<std::uint8_t> file = ConstantModel();
        file.resize(ModelHeaderBytes);
        std::memcpy(file.data() + LayerCountOffset, &Layers, sizeof(Layers));
        for (const std::vector<float> &values : { mean, scale }) {
            for (const float value : values) {
                botbrain_fixture::PutF32(file, value);
            }
        }

        hidden.Append(file);
        last.Append(file);
        Model model;
        std::string error;
        CHECK(model.Load(file.data(), file.size(), error));

        const std::vector<float> seen = RandomValues(random, FeatureCount, true);
        Features features {};
        std::copy(seen.begin(), seen.end(), features.begin());
        Outputs outputs {};
        model.Evaluate(features, outputs);

        std::vector<float> values(FeatureCount);
        for (std::size_t index = 0; index < values.size(); index++) {
            values[index] = (seen[index] - mean[index]) * scale[index];
        }

        for (const PlainLayer *layer : { &hidden, &last }) {
            values = layer->Sums(values, 0, std::vector<float>(layer->outputs, 0.0f));
            for (std::size_t index = 0; index < values.size(); index++) {
                values[index] += layer->bias[index];
            }

            if (layer != &last) {
                Rectify(values);
            }
        }

        CHECK(SameBits(std::vector<float>(outputs.begin(), outputs.end()), values));
    }
}

void TestModel() {
    Model model;
    std::string error;
    std::vector<std::uint8_t> file = ConstantModel();
    CHECK(model.LoadForEvaluate(file.data(), file.size(), error));
    CHECK(model.Loaded());
    Features features {};
    features.fill(3.0f);
    Outputs outputs {};
    model.Evaluate(features, outputs);
    CHECK(outputs[OutputYaw + TurnBin] == Certain);
    CHECK(outputs[OutputWalk] == -Certain);

    Random random(7);
    for (int draw = 0; draw < 20; draw++) {
        const Action action = SampleAction(outputs, random);
        CHECK(action.yawRate >= 80.0f && action.yawRate <= 110.0f);
        CHECK(action.pitchRate == 0.0f);
        CHECK(action.forward == MoveNone + 1);
        CHECK(action.side == MoveNone);
        CHECK(!action.walk);
        CHECK(action.buttons == (1u << ActionAttack));
    }

    // A low temperature turns a slight preference into a firm one: the
    // forward key, a little likelier than none, is always drawn.
    constexpr float SlightPreference = 0.5f;
    constexpr float LowTemperature = 0.05f;
    constexpr int Draws = 200;
    Outputs slight {};
    slight[OutputForward + MoveNone + 1] = SlightPreference;
    int forwardDraws = 0;
    int forwardDrawsCold = 0;
    for (int draw = 0; draw < Draws; draw++) {
        forwardDraws += SampleAction(slight, random).forward == MoveNone + 1 ? 1 : 0;
        forwardDrawsCold += SampleAction(slight, random, LowTemperature).forward == MoveNone + 1 ? 1 : 0;
    }

    CHECK(forwardDraws < Draws);
    CHECK(forwardDrawsCold == Draws);

    // Buttons ignore the temperature: a slightly unlikely press is still
    // drawn some of the time.
    Outputs rarePress {};
    rarePress[OutputButtons + ActionDuck] = -SlightPreference;
    int duckDrawsCold = 0;
    for (int draw = 0; draw < Draws; draw++) {
        duckDrawsCold += (SampleAction(rarePress, random, LowTemperature).buttons & (1u << ActionDuck)) != 0 ? 1 : 0;
    }

    CHECK(duckDrawsCold > 0);

    // After holding still, a low onset makes starting to turn or to press a
    // key rarer; after acting, or without a previous action, it changes
    // nothing. Even odds between still and the rest become 1 to 4 against.
    constexpr float LowOnset = 0.25f;
    constexpr int OnsetDraws = 2000;
    Outputs even {};
    even[OutputYaw + RateZeroBin] = std::log(static_cast<float>(RateBinCount - 1));
    const Action still;
    Action turning;
    turning.yawRate = 1.0f;
    turning.forward = MoveNone + 1;
    int startsAfterStill = 0;
    int startsAfterTurning = 0;
    int startsWithoutPrevious = 0;
    int keysAfterStill = 0;
    int keysAfterPressing = 0;
    Bias low;
    low.onset = LowOnset;
    low.yawOnset = LowOnset;
    low.forwardOnset = LowOnset;
    // The forward key takes its own onset: as learned, the low onset of the
    // other channels leaves it alone.
    Bias forwardAsLearned = low;
    forwardAsLearned.forwardOnset = ModelOnset;
    int forwardAsLearnedAfterStill = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        forwardAsLearnedAfterStill +=
            SampleAction(even, random, ModelTemperature, &still, forwardAsLearned).forward != MoveNone ? 1 : 0;
        const Action afterStill = SampleAction(even, random, ModelTemperature, &still, low);
        const Action afterTurning = SampleAction(even, random, ModelTemperature, &turning, low);
        startsAfterStill += afterStill.yawRate != 0.0f ? 1 : 0;
        startsAfterTurning += afterTurning.yawRate != 0.0f ? 1 : 0;
        startsWithoutPrevious += SampleAction(even, random, ModelTemperature, nullptr, low).yawRate != 0.0f ? 1 : 0;
        keysAfterStill += afterStill.forward != MoveNone ? 1 : 0;
        keysAfterPressing += afterTurning.forward != MoveNone ? 1 : 0;
    }

    // Expected shares: 1/5 after holding still, 1/2 otherwise; 1/3 and 2/3
    // for the movement key, whose two other classes start it.
    constexpr int Tolerance = OnsetDraws / 20;
    CHECK(std::abs(startsAfterStill - OnsetDraws / 5) < Tolerance);
    CHECK(std::abs(startsAfterTurning - OnsetDraws / 2) < Tolerance);
    CHECK(std::abs(startsWithoutPrevious - OnsetDraws / 2) < Tolerance);
    CHECK(std::abs(keysAfterStill - OnsetDraws / 3) < Tolerance);
    CHECK(std::abs(keysAfterPressing - OnsetDraws * 2 / 3) < Tolerance);
    CHECK(std::abs(forwardAsLearnedAfterStill - OnsetDraws * 2 / 3) < Tolerance);

    // A yaw onset above 1 starts turns sooner and leaves the keys as learned:
    // with a yaw onset of 4, turning is 4 to 1. A forward factor of 1/2 makes
    // forward half as likely as each other class: 1 in 5.
    constexpr float HighYawOnset = 4.0f;
    constexpr float HalfForward = 0.5f;
    Bias eagerBias;
    eagerBias.yawOnset = HighYawOnset;
    Bias reluctantBias;
    reluctantBias.forward = HalfForward;
    int turnsEager = 0;
    int keysEager = 0;
    int forwardReluctant = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        const Action eager = SampleAction(even, random, ModelTemperature, &still, eagerBias);
        turnsEager += eager.yawRate != 0.0f ? 1 : 0;
        keysEager += eager.forward != MoveNone ? 1 : 0;
        forwardReluctant += SampleAction(even, random, ModelTemperature, nullptr, reluctantBias).forward == MoveNone + 1
            ? 1 : 0;
    }

    CHECK(std::abs(turnsEager - OnsetDraws * 4 / 5) < Tolerance);
    CHECK(std::abs(keysEager - OnsetDraws * 2 / 3) < Tolerance);
    CHECK(std::abs(forwardReluctant - OnsetDraws / 5) < Tolerance);

    // An attack onset scales the odds of starting to fire, not of firing on:
    // at even odds, an onset of 1/4 makes it 1 in 5 after a decision that did
    // not fire, and leaves it 1 in 2 after one that did or without one.
    Bias steady;
    steady.attackOnset = LowOnset;
    Action firing;
    firing.buttons = 1u << ActionAttack;
    int firesAfterStill = 0;
    int firesAfterFiring = 0;
    int firesWithoutPrevious = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        const auto fires = [](const Action &action) {
            return (action.buttons & (1u << ActionAttack)) != 0 ? 1 : 0;
        };
        firesAfterStill += fires(SampleAction(even, random, ModelTemperature, &still, steady));
        firesAfterFiring += fires(SampleAction(even, random, ModelTemperature, &firing, steady));
        firesWithoutPrevious += fires(SampleAction(even, random, ModelTemperature, nullptr, steady));
    }

    CHECK(std::abs(firesAfterStill - OnsetDraws / 5) < Tolerance);
    CHECK(std::abs(firesAfterFiring - OnsetDraws / 2) < Tolerance);
    CHECK(std::abs(firesWithoutPrevious - OnsetDraws / 2) < Tolerance);

    // A forward release scales the odds of letting go of forward after a
    // decision that held it: with even odds over the three classes, a release
    // of 1/4 leaves forward held 4 times in 9 rather than 1 in 3.
    Outputs keys {};
    Bias holding;
    holding.forwardRelease = LowOnset;
    Action forward;
    forward.forward = MoveNone + 1;
    int releasesAfterForward = 0;
    int releasesAfterStill = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        releasesAfterForward += SampleAction(keys, random, ModelTemperature, &forward, holding).forward == MoveNone ? 1 : 0;
        releasesAfterStill += SampleAction(keys, random, ModelTemperature, &still, holding).forward == MoveNone ? 1 : 0;
    }

    CHECK(std::abs(releasesAfterForward - OnsetDraws / 9) < Tolerance);
    CHECK(std::abs(releasesAfterStill - OnsetDraws / 3) < Tolerance);

    // A look bias scales the odds of turning toward its point at rates that
    // do not pass it within DefaultLookSeconds against the other turns, and
    // leaves holding still as likely as it was: 20 degrees to the left
    // allows up to 80 degrees a second, the seven bins from 2 to 110. With
    // the yaw held still half the time and even odds among the 36 turns, a
    // look of 4 weighs those seven 28 against 29 for the other turns: 14 in
    // 57 of all draws. The pitch, with no point, stays as learned.
    constexpr float LookDegrees = 20.0f;
    constexpr float LookFactor = 4.0f;
    constexpr float SlowestPastLook = 110.0f;
    constexpr int TurnBins = RateBinCount - 1;
    Outputs halfStill {};
    halfStill[static_cast<std::size_t>(OutputYaw + RateZeroBin)] = std::log(static_cast<float>(TurnBins));
    Bias looking;
    looking.look = LookFactor;
    looking.lookYaw = LookDegrees;
    int turnsTowards = 0;
    int stills = 0;
    int pitchesUp = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        const Action action = SampleAction(halfStill, random, ModelTemperature, nullptr, looking);
        turnsTowards += action.yawRate > 0.0f && action.yawRate < SlowestPastLook ? 1 : 0;
        stills += action.yawRate == 0.0f ? 1 : 0;
        pitchesUp += action.pitchRate > 0.0f ? 1 : 0;
    }

    CHECK(std::abs(turnsTowards - OnsetDraws * 14 / 57) < Tolerance);
    CHECK(std::abs(stills - OnsetDraws / 2) < Tolerance);

    // A shorter look time allows faster turns: over a tenth of a second, 20
    // degrees allows up to 200 degrees a second, the ten bins from 2 to 270,
    // which a look of 4 weighs 40 against 26: 20 in 66 of all draws.
    constexpr float QuickLookSeconds = 0.1f;
    constexpr float SlowestPastQuickLook = 270.0f;
    looking.lookSeconds = QuickLookSeconds;
    int quickTowards = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        const float yawRate = SampleAction(halfStill, random, ModelTemperature, nullptr, looking).yawRate;
        quickTowards += yawRate > 0.0f && yawRate < SlowestPastQuickLook ? 1 : 0;
    }

    CHECK(std::abs(quickTowards - OnsetDraws * 20 / 66) < Tolerance);

    // A pitch hold scales the odds of holding the pitch still while there is
    // a point to pitch to: held still half the time, a hold of 1/2 leaves
    // it still 1 time in 3. With no point, it stays as learned.
    constexpr float PitchHold = 0.5f;
    Outputs pitchHalfStill {};
    pitchHalfStill[static_cast<std::size_t>(OutputPitch + RateZeroBin)] = std::log(static_cast<float>(TurnBins));
    Bias settling;
    settling.lookPitch = LookDegrees;
    settling.lookPitchHold = PitchHold;
    int pitchStills = 0;
    int pitchStillsWithoutPoint = 0;
    Bias pointless = settling;
    pointless.lookPitch = 0.0f;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        pitchStills += SampleAction(pitchHalfStill, random, ModelTemperature, nullptr, settling).pitchRate == 0.0f;
        pitchStillsWithoutPoint +=
            SampleAction(pitchHalfStill, random, ModelTemperature, nullptr, pointless).pitchRate == 0.0f;
    }

    CHECK(std::abs(pitchStills - OnsetDraws / 3) < Tolerance);
    CHECK(std::abs(pitchStillsWithoutPoint - OnsetDraws / 2) < Tolerance);

    // A spin bias scales the odds of every yaw rate one way: at even odds,
    // a spin of 1/4 to the right leaves 18 rates to the left, holding still
    // and 18 quarters to the right, turning right 4.5 in 23.5.
    constexpr float SpinFactor = 0.25f;
    constexpr float SpinRight = -1.0f;
    Bias spinning;
    spinning.spin = SpinFactor;
    spinning.spinYaw = SpinRight;
    int turnsRight = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        turnsRight += SampleAction(keys, random, ModelTemperature, nullptr, spinning).yawRate < 0.0f ? 1 : 0;
    }

    CHECK(std::abs(turnsRight * 47 - OnsetDraws * 9) < Tolerance * 47);

    // Quiet pitch: at even odds, every pitch rate but holding still at half
    // its odds and those of 110 degrees a second or more (11 bins a side) at
    // half that again leave holding still 2 in 27.
    constexpr float FastPitchRate = 110.0f;
    Bias quietPitch;
    quietPitch.pitchMove = 0.5f;
    quietPitch.fastPitch = 0.5f;
    quietPitch.fastPitchRate = FastPitchRate;
    int pitchHeld = 0;
    for (int draw = 0; draw < OnsetDraws; draw++) {
        pitchHeld += SampleAction(keys, random, ModelTemperature, nullptr, quietPitch).pitchRate == 0.0f ? 1 : 0;
    }

    CHECK(std::abs(pitchHeld * 27 - OnsetDraws * 2) < Tolerance * 27);

    // A rate drawn in the bin of the last one, 270 to 360 degrees a second,
    // stays within three tenths of the bin of it; others are drawn anywhere.
    constexpr float CarriedRate = 300.0f;
    constexpr float BinLow = 270.0f;
    constexpr float BinHigh = 360.0f;
    constexpr float Carry = 0.7f;
    Action turningOn;
    turningOn.yawRate = CarriedRate;
    int sameBin = 0;
    bool carried = true;
    for (int draw = 0; draw < OnsetDraws * 4; draw++) {
        const float rate = SampleAction(keys, random, ModelTemperature, &turningOn).yawRate;
        if (rate >= BinLow && rate < BinHigh) {
            sameBin++;
            carried = carried && rate >= Carry * CarriedRate + (1.0f - Carry) * BinLow - 0.01f
                && rate <= Carry * CarriedRate + (1.0f - Carry) * BinHigh + 0.01f;
        }
    }

    CHECK(sameBin > 0 && carried);
    CHECK(std::abs(pitchesUp - OnsetDraws * RateBinEdgeCount / RateBinCount) < Tolerance);

    // The situation helpers read the features they name.
    Features situation {};
    CHECK(!KnowsEnemy(situation));
    situation[static_cast<std::size_t>(FeatureIndex("enemy3.present"))] = 1.0f;
    CHECK(KnowsEnemy(situation));
    CHECK(!SeesEnemy(situation));
    constexpr float WallDistance = 80.0f;
    constexpr float HalfRay = 0.5f;
    CHECK(FacesWall(situation, WallDistance));
    situation[static_cast<std::size_t>(FeatureIndex("ray.eye0"))] = HalfRay;
    CHECK(!FacesWall(situation, WallDistance));

    // The remembered enemy was last seen 2.5 s ago.
    situation[static_cast<std::size_t>(FeatureIndex("enemy3.age"))] = 0.5f;
    constexpr float RecentSeconds = 0.5f;
    constexpr float LongerSeconds = 3.0f;
    CHECK(!SawEnemyWithin(situation, RecentSeconds));
    CHECK(SawEnemyWithin(situation, LongerSeconds));

    // A bot travels while it has a route to a goal region it is not in.
    CHECK(!Travelling(situation));
    situation[static_cast<std::size_t>(FeatureIndex("intent.known"))] = 1.0f;
    CHECK(Travelling(situation));
    situation[static_cast<std::size_t>(FeatureIndex("intent.in_region"))] = 1.0f;
    CHECK(!Travelling(situation));

    // The aim error is that of the nearest enemy in sight: 3-4-5 degrees for
    // the second enemy, while the first is remembered, not seen.
    CHECK(VisibleEnemyAimError(situation) < 0.0f);
    situation[static_cast<std::size_t>(FeatureIndex("enemy3.visible"))] = 1.0f;
    situation[static_cast<std::size_t>(FeatureIndex("enemy3.aim_yaw"))] = 3.0f / 180.0f;
    situation[static_cast<std::size_t>(FeatureIndex("enemy3.aim_pitch"))] = -4.0f / 90.0f;
    situation[static_cast<std::size_t>(FeatureIndex("enemy4.visible"))] = 1.0f;
    situation[static_cast<std::size_t>(FeatureIndex("enemy4.aim_yaw"))] = 0.5f;
    situation[static_cast<std::size_t>(FeatureIndex("enemy0.present"))] = 1.0f;
    CHECK(Near(VisibleEnemyAimError(situation), 5.0f));
    float enemyYaw = 0.0f;
    float enemyPitch = 0.0f;
    CHECK(VisibleEnemyAim(situation, enemyYaw, enemyPitch));
    CHECK(Near(enemyYaw, 3.0f) && Near(enemyPitch, -4.0f));

    // The same seed draws the same numbers.
    Random first(42);
    Random second(42);
    CHECK(first.Next() == second.Next());
    const float uniform = first.Uniform();
    CHECK(uniform >= 0.0f && uniform < 1.0f);

    // Models for other features, truncated or padded files and non-finite
    // weights are refused.
    const std::vector<std::uint8_t> other = ConstantModel(FeatureVersion + 1);
    CHECK(!model.Load(other.data(), other.size(), error));
    CHECK(!model.Loaded());
    CHECK(!model.Load(file.data(), file.size() - 1, error));
    file.push_back(0);
    CHECK(!model.Load(file.data(), file.size(), error));
    file.pop_back();
    const float infinity = INFINITY;
    std::memcpy(file.data() + file.size() - sizeof(float), &infinity, sizeof(infinity));
    CHECK(!model.Load(file.data(), file.size(), error));
    CHECK(!model.Load(nullptr, 0, error));
}

void TestLearnedBot(const std::string &directory) {
    const std::vector<std::uint8_t> modelFile = ConstantModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    const std::uint8_t garbage[] = { 0 };
    bb_model *broken = nullptr;
    CHECK(bb_model_create(garbage, sizeof(garbage), &broken) == BB_INVALID_MODEL);
    CHECK(broken == nullptr);

    // A learned bot needs map data and a model.
    bb_world_desc worldDesc {};
    worldDesc.map_name = "room";
    bb_world *bare = nullptr;
    CHECK(bb_world_create(&worldDesc, &bare) == BB_OK);
    bb_bot_desc botDesc {};
    botDesc.policy = BB_POLICY_LEARNED;
    botDesc.model = model;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(bare, &botDesc, &bot) == BB_INVALID_ARGUMENT);
    bb_world_destroy(bare);

    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    worldDesc.bsp_data = bsp.data();
    worldDesc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    worldDesc.nav_data = nav.data();
    worldDesc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&worldDesc, &world) == BB_OK);
    botDesc.model = nullptr;
    CHECK(bb_bot_create(world, &botDesc, &bot) == BB_INVALID_ARGUMENT);
    botDesc.model = model;
    const std::string rolloutPath = directory + "/features_tests.bbroll";
    bb_recorder *recorder = nullptr;
    CHECK(bb_recorder_create((directory + "/missing/features_tests.bbroll").c_str(), &recorder)
        == BB_INVALID_ARGUMENT);
    CHECK(bb_recorder_create(rolloutPath.c_str(), &recorder) == BB_OK);
    botDesc.recorder = recorder;
    CHECK(bb_bot_create(world, &botDesc, &bot) == BB_OK);
    CHECK(bb_bot_policy(bot) == BB_POLICY_LEARNED);
    // Nothing to credit before the first decision.
    constexpr float EarlyReward = 5.0f;
    bb_bot_reward(bot, EarlyReward);

    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f,
        BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND) };
    players[0].view_angles = bb_vec3 { 10.0f, 90.0f, 0.0f };
    bb_snapshot snapshot = Snapshot(1.0f, players);
    snapshot.fallback.msec = 10;
    snapshot.fallback.side_move = 123.0f;
    bb_command command {};
    CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
    CHECK(command.view_angles.y >= 90.8f && command.view_angles.y <= 91.1f);
    CHECK(Near(command.view_angles.x, 10.0f));
    CHECK(Near(command.forward_move, 400.0f));
    CHECK(command.side_move == 0.0f);
    // The model always fires, but a bot holds fire with no enemy in sight.
    CHECK(command.buttons == InForward);
    CHECK(command.msec == 10);
    constexpr float FirstReward = 2.0f;
    bb_bot_reward(bot, FirstReward / 2.0f);
    bb_bot_reward(bot, FirstReward / 2.0f);
    bb_bot_overrule(bot, BB_PART_MOVE);

    // An enemy up and to the left, in the same visibility leaf.
    constexpr float EnemySightTime = 1.05f;
    players.push_back(Player(EnemyEntity, BB_TEAM_CT, -200.0f, 200.0f, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND));
    snapshot = Snapshot(EnemySightTime, players);
    snapshot.fallback.msec = 10;
    CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
    CHECK(command.buttons == (InAttack | InForward));
    players.pop_back();
    constexpr float SecondReward = -1.0f;
    bb_bot_reward(bot, SecondReward);

    // A teleported bot starts afresh: its episode ends and it decides again
    // at once, though a decision would not be due for a while.
    bb_bot_forget(bot);
    bb_bot_forget(nullptr);
    constexpr float TeleportedTime = 1.06f;
    snapshot = Snapshot(TeleportedTime, players);
    snapshot.fallback.msec = 10;
    CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);

    // The dead run the host's command.
    players[0].flags = 0;
    snapshot = Snapshot(1.1f, players);
    snapshot.fallback.side_move = 123.0f;
    CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
    CHECK(command.side_move == 123.0f);

    bb_bot_destroy(bot);
    bb_recorder_destroy(recorder);
    bb_recorder_destroy(nullptr);

    // Two decisions of one life, the second its last as the bot was
    // teleported, and the one decision of the next; the first drew fire with
    // no enemy in sight, and the host moved the bot meanwhile.
    constexpr std::size_t RecordCount = 3;
    const std::vector<std::uint8_t> rollout = ReadFile(rolloutPath);
    CHECK(rollout.size() == RolloutHeaderBytes + RecordCount * RolloutRecordBytes);
    if (rollout.size() == RolloutHeaderBytes + RecordCount * RolloutRecordBytes) {
        CHECK(std::memcmp(rollout.data(), "BBROLL", 6) == 0);
        CHECK(U32(rollout, 8) == RolloutFileVersion);
        CHECK(U32(rollout, 24) == static_cast<std::uint32_t>(OutputCount));
        CHECK(U32(rollout, 28) == RolloutRecordBytes);
        constexpr std::size_t RewardOffset = 8;
        constexpr std::size_t ButtonsOffset = 21;
        constexpr std::size_t FlagsOffset = 22;
        constexpr std::size_t OverruledOffset = 23;
        const std::size_t first = RolloutHeaderBytes;
        const std::size_t second = first + RolloutRecordBytes;
        const std::size_t third = second + RolloutRecordBytes;
        CHECK(U32(rollout, first) == U32(rollout, second));
        CHECK(F32(rollout, first + RewardOffset) == FirstReward);
        CHECK(F32(rollout, second + RewardOffset) == SecondReward);
        CHECK((rollout[first + ButtonsOffset] & (1u << ActionAttack)) != 0);
        CHECK(rollout[first + FlagsOffset] == RolloutFireHeld);
        CHECK(rollout[second + FlagsOffset] == RolloutEnd);
        CHECK(F32(rollout, third + RewardOffset) == 0.0f);
        CHECK((rollout[third + FlagsOffset] & RolloutEnd) != 0);
        CHECK(rollout[first + OverruledOffset] == BB_PART_MOVE);
        CHECK(rollout[second + OverruledOffset] == 0);
    }

    std::remove(rolloutPath.c_str());
    bb_world_destroy(world);
    bb_model_destroy(model);
    bb_model_destroy(nullptr);
}

// Whether a new bot whose model always fires attacks at each decision from
// Start on, its crosshair where an enemy stood at first. The enemy is there
// for Seen seconds; then hide changes the bot, the enemy or the world.
template <typename Hide>
std::vector<bool> Attacks(bb_world *world, const bb_model *model, int decisions, int seen, Hide hide) {
    constexpr float Start = 1.0f;
    constexpr float FirstEnemyYaw = 45.0f;
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = model;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, Alive),
        Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, Alive) };
    std::vector<bool> attacks;
    for (int decision = 0; decision < decisions; decision++) {
        if (decision == seen) {
            hide(players);
        }

        players[0].view_angles.y = FirstEnemyYaw;
        const bb_snapshot snapshot = Snapshot(Start + static_cast<float>(decision) * DecisionSeconds, players);
        bb_command command {};
        CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
        attacks.push_back((command.buttons & InAttack) != 0);
    }

    bb_bot_destroy(bot);
    return attacks;
}

// Over a second of commands every 10 ms a bot makes the 32 decisions of a second. The
// dead and the bots of the other policy make none.
void TestDecisionCount() {
    constexpr int Commands = 100;
    constexpr int DecisionsASecond = 32;
    constexpr float CommandSeconds = 0.01f;
    constexpr float Start = 100.0f;
    const std::vector<std::uint8_t> modelFile = ConstantModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    bb_world *world = CreateRoom();
    for (const bb_policy policy : { BB_POLICY_LEARNED, BB_POLICY_PASSTHROUGH }) {
        bb_bot_desc desc {};
        desc.policy = policy;
        desc.model = policy == BB_POLICY_LEARNED ? model : nullptr;
        bb_bot *bot = nullptr;
        CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
        CHECK(bb_bot_decisions(bot) == 0);
        for (const std::uint32_t flags : { static_cast<std::uint32_t>(BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND), 0u }) {
            const std::uint32_t before = bb_bot_decisions(bot);
            const std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f,
                flags) };
            for (int command = 0; command < Commands; command++) {
                bb_snapshot snapshot = Snapshot(Start + static_cast<float>(command) * CommandSeconds, players);
                snapshot.fallback.msec = 10;
                bb_command output {};
                CHECK(bb_bot_think(bot, &snapshot, &output) == BB_OK);
            }

            const int made = static_cast<int>(bb_bot_decisions(bot) - before);
            CHECK(made == (policy == BB_POLICY_LEARNED && flags != 0 ? DecisionsASecond : 0));
        }

        bb_bot_destroy(bot);
    }

    CHECK(bb_bot_decisions(nullptr) == 0);
    bb_world_destroy(world);
    bb_model_destroy(model);
}

// A bot does not fire at an enemy that it does not see for smoke or a flash. It
// goes on for half a second when it loses one, but not through the smoke for
// as long as it fires through a wall.
void TestHeldFire() {
    const std::vector<std::uint8_t> modelFile = ConstantModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    bb_world *world = CreateRoom();
    constexpr int Decisions = 64;
    constexpr int Seen = 4;
    constexpr int RecentSight = 16;    // half a second
    constexpr int Wallbang = 32;       // a second
    using Players = std::vector<bb_player_state>;
    const auto stay = [](Players &) {
    };
    const auto smoke = [world](Players &) {
        CHECK(bb_world_set_smoke(world, &CloudBetween, 1) == BB_OK);
    };
    const auto blind = [](Players &players) {
        players[0].flags |= BB_PLAYER_BLIND;
    };
    // Behind the pillar; the wallbang is at where it was, which is open.
    const auto leave = [](Players &players) {
        players[1].origin.x = 200.0f;
        players[1].origin.y = 0.0f;
    };
    // As above, with another enemy that smoke hides on the bot's other side.
    const auto leaveWithOther = [&](Players &players) {
        leave(players);
        players.push_back(Player(EnemyEntity + 1, BB_TEAM_CT, EnemyX, -EnemyY, BB_PLAYER_ALIVE));
        const bb_smoke cloud = { { CloudBetween.center.x, -CloudBetween.center.y, 0.0f }, CloudRadius };
        CHECK(bb_world_set_smoke(world, &cloud, 1) == BB_OK);
    };
    const auto count = [](const std::vector<bool> &attacks) {
        return static_cast<int>(std::count(attacks.begin(), attacks.end(), true));
    };
    // How many decisions the bot still fires after it last saw the enemy.
    const auto after = [&](const std::vector<bool> &attacks) {
        const auto last = std::find(attacks.rbegin(), attacks.rend(), true);
        return static_cast<int>(attacks.rend() - last) - Seen;
    };

    CHECK(count(Attacks(world, model, Decisions, Seen, stay)) == Decisions);
    CHECK(count(Attacks(world, model, Decisions, 0, blind)) == 0);
    CHECK(after(Attacks(world, model, Decisions, Seen, blind)) == RecentSight);
    CHECK(after(Attacks(world, model, Decisions, Seen, leave)) == Wallbang);
    CHECK(after(Attacks(world, model, Decisions, Seen, leaveWithOther)) == Wallbang);
    bb_world_new_round(world);
    CHECK(count(Attacks(world, model, Decisions, 0, smoke)) == 0);
    bb_world_new_round(world);
    CHECK(after(Attacks(world, model, Decisions, Seen, smoke)) == RecentSight);

    bb_world_destroy(world);
    bb_model_destroy(model);
}

// What a bot's choice of where to look adds to its model's odds, for a bot
// with a threat place ahead and to the left and a teammate beside that place.
std::vector<std::uint8_t> LookOffsets(bb_world *world, const bb_model *model, const std::string &path,
    std::uint32_t mateFlags) {
    bb_recorder *recorder = nullptr;
    CHECK(bb_recorder_create(path.c_str(), &recorder) == BB_OK);
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = model;
    desc.recorder = recorder;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    const std::vector<bb_player_state> players = {
        Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND),
        Player(EnemyEntity, BB_TEAM_TERRORIST, SelfX, EnemyY, mateFlags),
    };
    const bb_snapshot snapshot = Snapshot(1.0f, players);
    bb_command command {};
    CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
    bb_bot_destroy(bot);
    bb_recorder_destroy(recorder);
    const std::vector<std::uint8_t> file = ReadFile(path);
    std::remove(path.c_str());
    CHECK(file.size() == RolloutHeaderBytes + RolloutRecordBytes);
    return std::vector<std::uint8_t>(file.end() - 2 * OutputCount, file.end());
}

// A bot watches a place that a teammate covers no less when a flash has
// blinded that teammate.
void TestBlindCover(const std::string &directory) {
    const std::vector<std::uint8_t> modelFile = ConstantModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    World room("room");
    CHECK(LoadRoom(room));
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    cells[0].rate = 4.0f;
    cells[0].places[0].share = 1.0f;
    cells[0].places[0].point = Vec3(-150.0f, 80.0f, 53.0f);
    bb_world *world = CreateRoom(ThreatMap::Serialize(room.MapCrc(), 1, cells));
    const std::string path = directory + "/features_cover.bbroll";
    const std::vector<std::uint8_t> alone = LookOffsets(world, model, path, 0);
    CHECK(LookOffsets(world, model, path, BB_PLAYER_ALIVE) != alone);
    CHECK(LookOffsets(world, model, path, BB_PLAYER_ALIVE | BB_PLAYER_BLIND) == alone);
    bb_world_destroy(world);
    bb_model_destroy(model);
}

// The constant model but for its turns: every yaw and pitch rate bin has even odds.
std::vector<std::uint8_t> EvenTurnModel() {
    std::vector<std::uint8_t> file = ConstantModel();
    static_assert(OutputPitch == OutputYaw + RateBinCount);
    const auto turns = file.end() - static_cast<std::ptrdiff_t>((OutputCount - OutputYaw) * sizeof(float));
    std::fill(turns, turns + static_cast<std::ptrdiff_t>(2 * RateBinCount * sizeof(float)), std::uint8_t { 0 });
    return file;
}

// Between two decisions the view's speed goes evenly from the last one's rate to the new one's.
void TestTurnGlide() {
    constexpr float Slow = 100.0f;
    constexpr float Fast = 300.0f;
    constexpr float Pitch = -40.0f;
    constexpr int Parts = 4;
    constexpr float Part = DecisionSeconds / static_cast<float>(Parts);
    TurnGlide glide;
    // Nothing to glide from: the first decision turns at its own rate at once.
    glide.Start({ Slow, 0.0f }, true);
    CHECK(Near(glide.Advance(DecisionSeconds).yaw, Slow));
    // A step's mean speed lies midway between both rates, however many commands it has.
    glide.Start({ Fast, Pitch }, true);
    float last = Slow;
    float turned = 0.0f;
    for (int part = 0; part < Parts; part++) {
        const TurnRates rates = glide.Advance(Part);
        CHECK(rates.yaw > last && rates.yaw < Fast);
        last = rates.yaw;
        turned += rates.yaw * Part;
    }

    CHECK(Near(turned, 0.5f * (Slow + Fast) * DecisionSeconds));
    // Past the step the view keeps the decision's rate, and a command may span the end.
    CHECK(Near(glide.Advance(Part).yaw, Fast));
    CHECK(Near(glide.Advance(Part).pitch, Pitch));
    glide.Start({ Slow, Pitch }, true);
    CHECK(Near(glide.Advance(2.0f * DecisionSeconds).yaw, 0.25f * Fast + 0.75f * Slow));
    // A decision that comes early goes on from the speed the view has by then.
    glide.Start({ Fast, Pitch }, true);
    glide.Advance(0.5f * DecisionSeconds);
    glide.Start({ 0.0f, Pitch }, true);
    CHECK(Near(glide.Advance(DecisionSeconds).yaw, 0.25f * (Slow + Fast)));
    // Without gliding, and after a reset, a decision's rate counts at once.
    glide.Start({ Slow, Pitch }, false);
    CHECK(Near(glide.Advance(Part).yaw, Slow));
    glide.Reset();
    glide.Start({ Fast, Pitch }, true);
    CHECK(Near(glide.Advance(Part).yaw, Fast));
}

// A decision of known mean rates turns the view by just as much, its speed going from the one it had to the one asked
// for without a jump.
void TestTurnGlideFollows() {
    constexpr float Slow = 100.0f;
    constexpr float Fast = 300.0f;
    constexpr float Between = 150.0f;
    constexpr int Parts = 100;
    constexpr float Part = DecisionSeconds / static_cast<float>(Parts);
    constexpr float LargestStep = 15.0f;
    TurnGlide glide;
    float last = 0.0f;
    const auto turned = [&](const TurnRates &mean, const TurnRates &end) {
        glide.Follow(mean, end);
        float yaw = 0.0f;
        for (int part = 0; part < Parts; part++) {
            const TurnRates rates = glide.Advance(Part);
            CHECK(std::fabs(rates.yaw - last) < LargestStep && rates.yaw >= 0.0f);
            last = rates.yaw;
            yaw += rates.yaw * Part;
        }

        return yaw / DecisionSeconds;
    };
    constexpr float Precision = 0.1f;
    // From rest, faster, and to rest again.
    CHECK(std::fabs(turned({ Slow, 0.0f }, { Between, 0.0f }) - Slow) < Precision);
    CHECK(std::fabs(last - Between) < LargestStep && Near(glide.Speed().yaw, Between));
    CHECK(std::fabs(turned({ Fast, 0.0f }, { Between, 0.0f }) - Fast) < Precision);
    CHECK(std::fabs(turned({ Slow, 0.0f }, {}) - Slow) < Precision);
    // One command for the whole decision turns by the mean, and none after it by more than the end's speed.
    glide.Follow({ Slow, -Slow }, { Between, 0.0f });
    CHECK(Near(glide.Advance(DecisionSeconds).pitch, -Slow));
    CHECK(Near(glide.Advance(DecisionSeconds).yaw, Between));
    // A decision that comes early and has the view rest does not turn it back.
    glide.Reset();
    glide.Follow({ Slow, 0.0f }, {});
    last = glide.Advance(0.96f * DecisionSeconds).yaw;
    glide.Follow({}, {});
    for (int part = 0; part < Parts; part++) {
        CHECK(glide.Advance(Part).yaw >= 0.0f);
    }

    // The policy's turns glide on from the speed within such a decision.
    glide.Reset();
    glide.Follow({ Slow, 0.0f }, {});
    glide.Advance(0.5f * DecisionSeconds);
    glide.Start({ 0.0f, 0.0f }, true);
    CHECK(std::fabs(glide.Advance(Part).yaw - 1.5f * Slow) < LargestStep);
    // What such a decision turned faster than evenly is over once the policy turns the view, or something else did.
    glide.Reset();
    glide.Follow({ Slow, -Slow }, {});
    glide.Advance(Part);
    glide.Start({ Fast, Fast }, false);
    for (int part = 0; part < Parts; part++) {
        const TurnRates rates = glide.Advance(Part);
        CHECK(Near(rates.yaw, Fast) && Near(rates.pitch, Fast));
    }

    glide.Follow({ Slow, -Slow }, { Between, -Between });
    glide.Advance(Part);
    glide.Reset();
    for (int part = 0; part < Parts; part++) {
        const TurnRates rates = glide.Advance(Part);
        CHECK(Near(rates.yaw, Between) && Near(rates.pitch, -Between));
    }
}

enum class GlideCase { Quiet, EnemyInSight, ViewReplaced, MovementReplaced, Forgotten, Paused };

// How many commands between decisions turn a bot at another speed than the command before.
int SpeedChangesBetweenDecisions(GlideCase kind) {
    constexpr float Start = 10.0f;
    constexpr float CommandSeconds = 0.01f;
    constexpr int Commands = 400;
    constexpr float SameSpeed = 1.0f;
    // A paused bot is asked for the commands of one decision at a time, and one
    // that is made to forget keeps no decision for longer.
    constexpr int CommandsAtATime = 3;
    constexpr float PauseSeconds = 0.1f;
    const bool paused = kind == GlideCase::Paused;
    const std::vector<std::uint8_t> modelFile = EvenTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    bb_world *world = CreateRoom();
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = model;
    desc.seed = 1;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    std::vector<bb_player_state> players = {
        Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND),
    };
    if (kind == GlideCase::EnemyInSight) {
        players.push_back(Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND));
    }

    int changes = 0;
    float lastSpeed = 0.0f;
    for (int index = 0; index < Commands; index++) {
        const float pauses = paused ? static_cast<float>(index / CommandsAtATime) * PauseSeconds : 0.0f;
        bb_snapshot snapshot = Snapshot(Start + static_cast<float>(index) * CommandSeconds + pauses, players);
        snapshot.fallback.msec = 10;
        bb_command command {};
        const std::uint32_t before = bb_bot_decisions(bot);
        CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
        const float speed =
            std::remainder(command.view_angles.y - players[0].view_angles.y, 360.0f) / CommandSeconds;
        // The first command after a pause spans it.
        const bool decided = bb_bot_decisions(bot) != before || (paused && index % CommandsAtATime < 2);
        changes += !decided && std::fabs(speed - lastSpeed) > SameSpeed ? 1 : 0;
        lastSpeed = speed;
        if (kind == GlideCase::ViewReplaced) {
            bb_bot_overrule(bot, BB_PART_VIEW);
        } else if (kind == GlideCase::MovementReplaced) {
            bb_bot_overrule(bot, BB_PART_MOVE);
        } else if (kind == GlideCase::Forgotten && index % CommandsAtATime == CommandsAtATime - 1) {
            bb_bot_forget(bot);
        }
    }

    bb_bot_destroy(bot);
    bb_world_destroy(world);
    bb_model_destroy(model);
    return changes;
}

// With no enemy in sight a bot's view glides from one decision's speed to the next one's. In a
// fight, after the host turned the view itself, as it starts afresh and after a pause, in which
// the view stood still, each decision's own speed counts at once.
void TestGlidingView() {
    constexpr int Many = 100;
    CHECK(SpeedChangesBetweenDecisions(GlideCase::Quiet) > Many);
    CHECK(SpeedChangesBetweenDecisions(GlideCase::EnemyInSight) == 0);
    CHECK(SpeedChangesBetweenDecisions(GlideCase::MovementReplaced) > Many);
    CHECK(SpeedChangesBetweenDecisions(GlideCase::ViewReplaced) == 0);
    CHECK(SpeedChangesBetweenDecisions(GlideCase::Forgotten) == 0);
    CHECK(SpeedChangesBetweenDecisions(GlideCase::Paused) == 0);
}

// The constant model but for its yaw: like the shipped policy it turns toward the first enemy,
// the surer and faster the farther off that is, and prefers fast turns to slow ones.
std::vector<std::uint8_t> FastTurnModel() {
    // For the feature, which is the angle over 180 degrees.
    constexpr float SlowHoming = 120.0f;
    constexpr float FastHoming = 135.0f;
    constexpr float FastOdds = 2.0f;
    constexpr float SlowestFast = 55.0f;
    constexpr float FastestFast = 640.0f;
    constexpr float StillOdds = 5.0f;
    std::vector<std::uint8_t> file = ConstantModel();
    const std::size_t biases = file.size() - static_cast<std::size_t>(OutputCount) * sizeof(float);
    const std::size_t weights = biases - static_cast<std::size_t>(OutputCount) * FeatureCount * sizeof(float);
    const std::size_t enemyYaw = static_cast<std::size_t>(FeatureIndex("enemy0.aim_yaw"));
    const auto set = [&file](std::size_t offset, float value) {
        std::memcpy(file.data() + offset, &value, sizeof(value));
    };
    for (int bin = 0; bin < RateBinCount; bin++) {
        float low = 0.0f;
        float high = 0.0f;
        RateBinRange(bin, low, high);
        const float slowest = std::min(std::fabs(low), std::fabs(high));
        float bias = slowest >= SlowestFast ? std::log(FastOdds) : 0.0f;
        bias = slowest >= FastestFast ? -Certain : bias;
        bias = bin == RateZeroBin ? std::log(StillOdds) : bias;
        const auto output = static_cast<std::size_t>(OutputYaw + bin);
        set(biases + output * sizeof(float), bias);
        if (bin != RateZeroBin) {
            const float homing = slowest >= SlowestFast ? FastHoming : SlowHoming;
            set(weights + (output * FeatureCount + enemyYaw) * sizeof(float), bin > RateZeroBin ? homing : -homing);
        }
    }

    return file;
}

// A bot, and an enemy or a place where enemies show up at the height of its
// eyes, this many degrees to the left of its crosshair. At 30 degrees the rates that
// reach a lost or known enemy in its time, 200 and 150, would be edges of rate bins.
constexpr float SideDegrees = 31.0f;
constexpr float SideX = -250.0f;
const float SideY = (SideX - SelfX) * std::tan(SideDegrees * 3.14159265f / 180.0f);

// The rules' factors on the odds of turning toward what a bot sees, lost, knows
// of or expects, and the seconds within which such a turn does not pass it, at a skill of zero.
constexpr float FightLook = 8.0f;
constexpr float FightSeconds = 0.1f;
constexpr float LostLook = 4.0f;
constexpr float LostSeconds = 0.15f;
constexpr float KnownLook = 6.0f;
constexpr float KnownSeconds = 0.2f;
constexpr float ThreatLook = 4.0f;
constexpr float ThreatSeconds = DefaultLookSeconds;
// The factor on the odds of holding the pitch still while it is off a corner or place it faces.
constexpr float PitchHold = 0.5f;
constexpr float SlowSettle = 0.3f;

// The room with one place where terrorists in its west first see enemies, off to the side.
bb_world *CreateThreatRoom() {
    World room("room");
    CHECK(LoadRoom(room));
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    cells[0].rate = 4.0f;
    cells[0].places[0].share = 1.0f;
    cells[0].places[0].point = Vec3(SideX, SideY, PlayerZ + EyeHeight);
    return CreateRoom(ThreatMap::Serialize(room.MapCrc(), 1, cells));
}

// What a bot's rules have to go by in a decision.
enum class Sight {
    Nothing,
    ThreatPlace,
    Enemy,
    // The same enemy, a decision later.
    EnemyStill,
    LostEnemy,
    KnownEnemy,
};

// What a bot drew, and what its rules added to its model's odds before.
struct Drawn {
    int yawBin = RateZeroBin;
    Features features {};
    std::vector<float> offsets = std::vector<float>(OutputCount, 0.0f);
};

// The decisions of count new bots with seeds of their own, whose view is this
// far down and to the left: the first with what sight says. For an enemy lost or
// known they saw it first. oddsOff are the rules left out.
std::vector<Drawn> SkilledDraws(const bb_model *model, const std::string &path, const bb_skill &skill, Sight sight,
    std::uint32_t count, const bb_vec3 &view = {}, std::uint32_t oddsOff = 0) {
    constexpr float Start = 10.0f;
    // The enemy counts as lost for 1.5 s, then as known.
    constexpr int KnownAfter = 60;
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    int hiddenDecisions = 0;
    std::uint32_t basis = 0;
    if (sight == Sight::ThreatPlace) {
        basis = BB_BASIS_THREAT_PLACE;
    } else if (sight == Sight::Enemy) {
        basis = BB_BASIS_ENEMY_IN_SIGHT;
    } else if (sight == Sight::EnemyStill) {
        basis = BB_BASIS_ENEMY_IN_SIGHT;
        hiddenDecisions = 1;
    } else if (sight == Sight::LostEnemy) {
        basis = BB_BASIS_ENEMY_LOST;
        hiddenDecisions = 1;
    } else if (sight == Sight::KnownEnemy) {
        basis = BB_BASIS_ENEMY_KNOWN;
        hiddenDecisions = KnownAfter;
    }

    // Without these rules nothing asks for the place.
    const bool placeUnasked = (sight == Sight::ThreatPlace && (oddsOff & BB_ODDS_THREAT) != 0)
        || (sight == Sight::KnownEnemy && (oddsOff & BB_ODDS_CORNER) != 0);
    basis = placeUnasked ? 0 : basis;

    bb_world *world = sight == Sight::ThreatPlace ? CreateThreatRoom() : CreateRoom();
    bb_recorder *recorder = nullptr;
    CHECK(bb_recorder_create(path.c_str(), &recorder) == BB_OK);
    std::vector<bb_player_state> seen = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, Alive) };
    seen[0].view_angles = view;
    const bool enemy = sight != Sight::Nothing && sight != Sight::ThreatPlace;
    if (enemy) {
        seen.push_back(Player(EnemyEntity, BB_TEAM_CT, SideX, SideY, Alive));
    }

    // Behind the pillar.
    std::vector<bb_player_state> hidden = seen;
    if (enemy && sight != Sight::EnemyStill) {
        hidden[1].origin = bb_vec3 { -EnemyX, 0.0f, PlayerZ };
    }

    for (std::uint32_t seed = 0; seed < count; seed++) {
        bb_bot_desc desc {};
        desc.policy = BB_POLICY_LEARNED;
        desc.model = model;
        desc.seed = seed;
        desc.recorder = recorder;
        desc.skill = skill;
        desc.odds_off = oddsOff;
        bb_bot *bot = nullptr;
        CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
        // A new round changes nothing about how good a bot is.
        bb_bot_forget(bot);
        for (int decision = 0; decision <= hiddenDecisions; decision++) {
            const float time = Start + static_cast<float>(decision) * DecisionSeconds;
            const bb_snapshot snapshot = Snapshot(time, decision == 0 ? seen : hidden);
            bb_command command {};
            CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
        }

        CHECK(bb_bot_decision_basis(bot) == basis);
        bb_bot_destroy(bot);
    }

    bb_recorder_destroy(recorder);
    bb_world_destroy(world);
    const std::vector<std::uint8_t> file = ReadFile(path);
    std::remove(path.c_str());
    const std::size_t recordsPerBot = static_cast<std::size_t>(hiddenDecisions) + 1;
    const bool whole = file.size() == RolloutHeaderBytes + count * recordsPerBot * RolloutRecordBytes;
    CHECK(whole);
    std::vector<Drawn> draws(count);
    for (std::size_t index = 0; whole && index < draws.size(); index++) {
        constexpr std::size_t YawBinOffset = 16;
        const std::size_t end = RolloutHeaderBytes + (index + 1) * recordsPerBot * RolloutRecordBytes;
        draws[index].yawBin = file[end - RolloutRecordBytes + YawBinOffset];
        const auto valueAt = [&file](std::size_t offset) {
            std::uint16_t half = 0;
            std::memcpy(&half, &file[offset], sizeof(half));
            return HalfToFloat(half);
        };
        std::size_t offset = end - (FeatureCount + OutputCount) * sizeof(std::uint16_t);
        for (float &feature : draws[index].features) {
            feature = valueAt(offset);
            offset += sizeof(std::uint16_t);
        }

        for (float &added : draws[index].offsets) {
            added = valueAt(offset);
            offset += sizeof(std::uint16_t);
        }
    }

    return draws;
}

// Of the bots that turned to the left, the share that did so faster than this.
constexpr float FastTurn = 110.0f;

float FastShare(const std::vector<Drawn> &draws) {
    int turns = 0;
    int fast = 0;
    for (const Drawn &drawn : draws) {
        turns += drawn.yawBin > RateZeroBin ? 1 : 0;
        fast += drawn.yawBin >= RateBin(FastTurn) ? 1 : 0;
    }

    CHECK(turns > 0);
    return turns > 0 ? static_cast<float>(fast) / static_cast<float>(turns) : 0.0f;
}

// The share of the bots that turned to the left.
float LeftShare(const std::vector<Drawn> &draws) {
    const auto left = std::count_if(draws.begin(), draws.end(), [](const Drawn &drawn) {
        return drawn.yawBin > RateZeroBin;
    });
    return static_cast<float>(left) / static_cast<float>(draws.size());
}

// How a rule changes the odds of the turns toward a point.
struct Pull {
    float degrees;    // to the point, positive to the left or down
    float factor;     // on the odds of turns that do not pass it
    float own;        // the seconds within which those do not, at a skill of zero
    float used;       // those seconds at the bot's skill
};

// Whether offsets change the odds of the yaw or pitch rates from start on as
// pull says: turns toward the point that would not pass it by its factor,
// those as fast as would pass it, toward it or away from it, by the square of
// how much longer it takes than at a skill of zero, holding still so that it
// keeps its share, and nothing else. For a bot that takes longer the slowest turn is
// never that fast. At a skill of zero the match must be exact.
bool Pulls(const std::vector<float> &offsets, int start, const Pull &pull) {
    const float tolerance = pull.used == pull.own ? 0.0f : 0.01f;
    const float passing = (pull.own / pull.used) * (pull.own / pull.used);
    constexpr float Turns = static_cast<float>(RateBinCount - 1);
    float scaledTurns = Turns;
    bool matches = true;
    for (int bin = 0; bin < RateBinCount; bin++) {
        if (bin == RateZeroBin) {
            continue;
        }

        float low = 0.0f;
        float high = 0.0f;
        RateBinRange(bin, low, high);
        const bool toward = pull.degrees > 0.0f ? bin > RateZeroBin : bin < RateZeroBin;
        const bool never = pull.used > pull.own && std::abs(bin - RateZeroBin) == 1;
        const float slowest = std::min(std::fabs(low), std::fabs(high));
        float factor = 1.0f;
        if (!never && slowest > std::fabs(pull.degrees) / pull.used) {
            factor = passing;
        } else if (toward) {
            factor = pull.factor;
        }

        scaledTurns += factor - 1.0f;
        matches = matches
            && Near(offsets[static_cast<std::size_t>(start + bin)], RoundToHalf(std::log(factor)), tolerance);
    }

    return matches && Near(offsets[static_cast<std::size_t>(start + RateZeroBin)],
        RoundToHalf(std::log(scaledTurns / Turns)), tolerance);
}

// What a bot would draw for its yaw.
struct YawOdds {
    float meanRate = 0.0f;      // positive to the left
    float rightShare = 0.0f;    // the odds of turning to the right
};

YawOdds OddsOfYaw(const Model &model, const Drawn &drawn) {
    Outputs outputs {};
    model.Evaluate(drawn.features, outputs);
    float sum = 0.0f;
    YawOdds odds;
    for (int bin = 0; bin < RateBinCount; bin++) {
        const auto output = static_cast<std::size_t>(OutputYaw + bin);
        const float weight = std::exp(outputs[output] + drawn.offsets[output]);
        float low = 0.0f;
        float high = 0.0f;
        RateBinRange(bin, low, high);
        sum += weight;
        odds.meanRate += bin == RateZeroBin ? 0.0f : weight * 0.5f * (low + high);
        odds.rightShare += bin < RateZeroBin ? weight : 0.0f;
    }

    odds.meanRate /= sum;
    odds.rightShare /= sum;
    return odds;
}

// Skills out of range are refused, by a new bot and by one that plays.
void TestSkillRange() {
    const std::vector<std::uint8_t> modelFile = EvenTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    bb_world *world = CreateRoom();
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = model;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    const auto check = [&](const bb_skill &skill, bb_result expected) {
        bb_bot_desc skilled = desc;
        skilled.skill = skill;
        bb_bot *created = nullptr;
        CHECK(bb_bot_create(world, &skilled, &created) == expected);
        CHECK((created != nullptr) == (expected == BB_OK));
        bb_bot_destroy(created);
        CHECK(bb_bot_set_skill(bot, &skill) == expected);
    };

    for (float bb_skill::*field : { &bb_skill::reaction, &bb_skill::settle, &bb_skill::preaim_cut }) {
        for (const float value : { -0.1f, 1.1f, std::numeric_limits<float>::quiet_NaN(),
                 std::numeric_limits<float>::infinity() }) {
            bb_skill skill {};
            skill.*field = value;
            check(skill, BB_INVALID_ARGUMENT);
        }

        for (const float value : { 0.0f, 0.1f, 1.0f }) {
            bb_skill skill {};
            skill.*field = value;
            check(skill, BB_OK);
        }
    }

    constexpr float ShortSettle = 0.05f;
    bb_skill skill {};
    skill.settle = ShortSettle;
    check(skill, BB_INVALID_ARGUMENT);
    CHECK(bb_bot_set_skill(nullptr, &desc.skill) == BB_INVALID_ARGUMENT);
    CHECK(bb_bot_set_skill(bot, nullptr) == BB_INVALID_ARGUMENT);
    bb_bot_destroy(bot);
    bb_world_destroy(world);
    bb_model_destroy(model);
}

// How long a bot takes to bring its view onto an enemy it sees, lost or knows of.
void TestSettle(const std::string &directory) {
    const std::vector<std::uint8_t> modelFile = EvenTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    const std::string path = directory + "/features_settle.bbroll";
    // Of the 18 bins to the left 11 have FightLook times the odds of the
    // others, 4 of them and the 7 others faster than FastTurn. Settling in
    // SlowSettle 7 have, and only the 11 others are faster, at a ninth of their odds.
    constexpr std::uint32_t Bots = 2000;
    constexpr float QuickFastShare = (4.0f * FightLook + 7.0f) / (11.0f * FightLook + 7.0f);
    constexpr float SlowFastShare = (11.0f / 9.0f) / (7.0f * FightLook + 11.0f / 9.0f);
    constexpr float Spread = 0.05f;
    CHECK(Near(FastShare(SkilledDraws(model, path, {}, Sight::Enemy, Bots)), QuickFastShare, Spread));
    CHECK(Near(FastShare(SkilledDraws(model, path, { 0.0f, SlowSettle, 0.0f }, Sight::Enemy, Bots)), SlowFastShare,
        Spread));

    // Which turns are likelier or less likely, and by how much. An enemy lost
    // or known has a time of its own that settling faster does not shorten; a
    // threat place's stays.
    constexpr float MiddleSettle = 0.18f;
    constexpr float LongSettle = 1.0f;
    for (const float settle : { 0.0f, FightSeconds, MiddleSettle, SlowSettle, LongSettle }) {
        // So near that no turn would leave it unpassed for LongSettle.
        constexpr float NearDegrees = 1.4f;
        for (const float degrees : { SideDegrees, -SideDegrees, NearDegrees }) {
            const auto pulls = [&](Sight sight, float factor, float own, float used) {
                const bb_vec3 view = { 0.0f, SideDegrees - degrees, 0.0f };
                const std::vector<Drawn> draws =
                    SkilledDraws(model, path, { 0.0f, settle, 0.0f }, sight, 1, view);
                return Pulls(draws[0].offsets, OutputYaw, { degrees, factor, own, used });
            };
            CHECK(pulls(Sight::Enemy, FightLook, FightSeconds, std::max(settle, FightSeconds)));
            CHECK(pulls(Sight::LostEnemy, LostLook, LostSeconds, std::max(settle, LostSeconds)));
            // Nearer than 5 degrees a corner or a place is looked at.
            if (degrees == SideDegrees) {
                CHECK(pulls(Sight::KnownEnemy, KnownLook, KnownSeconds, std::max(settle, KnownSeconds)));
                CHECK(pulls(Sight::ThreatPlace, ThreatLook, ThreatSeconds, ThreatSeconds));
            }
        }

        // The pitch settles alike: here the enemy is above the crosshair.
        constexpr float DownDegrees = 12.0f;
        const std::vector<Drawn> above =
            SkilledDraws(model, path, { 0.0f, settle, 0.0f }, Sight::Enemy, 1, { DownDegrees, SideDegrees, 0.0f });
        CHECK(Pulls(above[0].offsets, OutputPitch,
            { -DownDegrees, FightLook, FightSeconds, std::max(settle, FightSeconds) }));
    }

    bb_model_destroy(model);
}

// A bot whose model prefers fast turns to both sides, as the shipped policy
// does, turns the more slowly the longer it takes to settle, not more often away
// from the enemy or back and forth, and still gets there.
void TestSettleSlows(const std::string &directory) {
    const std::vector<std::uint8_t> modelFile = FastTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    Model evaluated;
    std::string error;
    CHECK(evaluated.Load(modelFile.data(), modelFile.size(), error));
    const std::string path = directory + "/features_slows.bbroll";
    constexpr float Settles[] = { 0.0f, 0.2f, SlowSettle, 1.0f };
    // So close that the model is not certain to which side to turn.
    constexpr float CloseDegrees = 3.0f;
    for (const float degrees : { CloseDegrees, 8.0f, 20.0f }) {
        const bb_vec3 view = { 0.0f, SideDegrees - degrees, 0.0f };
        for (const Sight sight : { Sight::Enemy, Sight::LostEnemy, Sight::KnownEnemy }) {
            // So close it looks at the corner of a known enemy.
            if (sight == Sight::KnownEnemy && degrees == CloseDegrees) {
                continue;
            }

            float faster = MaxRate;
            float oftener = 1.0f;
            for (const float settle : Settles) {
                // Settling in the known enemy's own time changes nothing.
                if (sight == Sight::KnownEnemy && settle == KnownSeconds) {
                    continue;
                }

                const bb_skill skill = { 0.0f, settle, 0.0f };
                const YawOdds odds = OddsOfYaw(evaluated, SkilledDraws(model, path, skill, sight, 1, view)[0]);
                CHECK(odds.meanRate > 0.0f && odds.meanRate < faster);
                CHECK(degrees != CloseDegrees || odds.rightShare < oftener);
                faster = odds.meanRate;
                oftener = odds.rightShare;
            }
        }
    }

    // From SideDegrees aside to within ArrivedDegrees of an enemy that stands still.
    constexpr float ArrivedDegrees = 2.0f;
    constexpr int MaxDecisions = 640;
    constexpr std::uint32_t Bots = 400;
    constexpr float Start = 10.0f;
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    // The mean number of times a bot turns back on the way is about 1, with a
    // standard error of 0.07: five times that of a difference of two.
    constexpr float ReversalMargin = 0.5f;
    bb_world *world = CreateRoom();
    float quicker = 0.0f;
    float reversalsToday = 0.0f;
    for (const float settle : Settles) {
        int decisions = 0;
        int reversals = 0;
        for (std::uint32_t seed = 0; seed < Bots; seed++) {
            bb_bot_desc desc {};
            desc.policy = BB_POLICY_LEARNED;
            desc.model = model;
            desc.seed = seed;
            desc.skill.settle = settle;
            bb_bot *bot = nullptr;
            CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
            std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, Alive),
                Player(EnemyEntity, BB_TEAM_CT, SideX, SideY, Alive) };
            bool arrived = false;
            float lastTurn = 0.0f;
            for (int decision = 0; !arrived && decision < MaxDecisions; decision++) {
                const float time = Start + static_cast<float>(decision) * DecisionSeconds;
                const bb_snapshot snapshot = Snapshot(time, players);
                bb_command command {};
                CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
                const float turn = command.view_angles.y - players[0].view_angles.y;
                if (turn != 0.0f) {
                    reversals += turn * lastTurn < 0.0f ? 1 : 0;
                    lastTurn = turn;
                }

                players[0].view_angles = command.view_angles;
                arrived = std::fabs(command.view_angles.y - SideDegrees) < ArrivedDegrees;
                decisions++;
            }

            CHECK(arrived);
            bb_bot_destroy(bot);
        }

        const float seconds = static_cast<float>(decisions) * DecisionSeconds / static_cast<float>(Bots);
        CHECK(seconds > quicker);
        quicker = seconds;
        const float meanReversals = static_cast<float>(reversals) / static_cast<float>(Bots);
        reversalsToday = settle == 0.0f ? meanReversals : reversalsToday;
        CHECK(meanReversals < reversalsToday + ReversalMargin);
    }

    bb_world_destroy(world);
    bb_model_destroy(model);
}

// How much more often than its model a bot looks where enemies show up.
void TestPreaim(const std::string &directory) {
    const std::vector<std::uint8_t> modelFile = EvenTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    const std::string path = directory + "/features_preaim.bbroll";
    constexpr std::uint32_t Bots = 2000;
    constexpr float ClearlyMore = 0.1f;
    constexpr float Same = 0.03f;
    constexpr bb_skill NoPreaim = { 0.0f, 0.0f, 1.0f };
    const float today = LeftShare(SkilledDraws(model, path, {}, Sight::ThreatPlace, Bots));
    const float cut = LeftShare(SkilledDraws(model, path, NoPreaim, Sight::ThreatPlace, Bots));
    const float without = LeftShare(SkilledDraws(model, path, {}, Sight::Nothing, Bots));
    CHECK(today > cut + ClearlyMore);
    CHECK(Near(cut, without, Same));

    // The factors of a threat place and a known enemy shrink toward 1 with
    // the cut; those of an enemy in sight or just lost stay. A bot facing the
    // first two with its pitch a little off holds that pitch less often, on top
    // of the share that the likelier turns leave it: those of three bins,
    // four for an enemy in sight, would not pass the point.
    constexpr bb_vec3 Facing = { 2.8f, SideDegrees, 0.0f };
    constexpr float FarTurns = 3.0f;
    constexpr float FightTurns = 4.0f;
    constexpr float Tolerance = 0.01f;
    for (const float preaimCut : { 0.0f, 0.25f, 1.0f }) {
        const bb_skill skill = { 0.0f, 0.0f, preaimCut };
        const auto raises = [&](Sight sight, float factor, float seconds) {
            const std::vector<Drawn> draws = SkilledDraws(model, path, skill, sight, 1);
            return Pulls(draws[0].offsets, OutputYaw, { SideDegrees, factor, seconds, seconds });
        };
        const float left = 1.0f - preaimCut;
        CHECK(raises(Sight::Enemy, FightLook, FightSeconds));
        CHECK(raises(Sight::LostEnemy, LostLook, LostSeconds));
        CHECK(raises(Sight::KnownEnemy, 1.0f + (KnownLook - 1.0f) * left, KnownSeconds));
        CHECK(raises(Sight::ThreatPlace, 1.0f + (ThreatLook - 1.0f) * left, ThreatSeconds));

        const auto holds = [&](Sight sight, float factor, float raised, float hold) {
            constexpr float Turns = static_cast<float>(RateBinCount - 1);
            const float still = (Turns + raised * (factor - 1.0f)) / Turns;
            const std::vector<Drawn> draws = SkilledDraws(model, path, skill, sight, 1, Facing);
            return Near(draws[0].offsets[OutputPitch + RateZeroBin], std::log(still * hold), Tolerance);
        };
        const float hold = 1.0f - (1.0f - PitchHold) * left;
        CHECK(holds(Sight::Enemy, FightLook, FightTurns, 1.0f));
        CHECK(holds(Sight::LostEnemy, LostLook, FarTurns, 1.0f));
        CHECK(holds(Sight::KnownEnemy, 1.0f + (KnownLook - 1.0f) * left, FarTurns, hold));
        CHECK(holds(Sight::ThreatPlace, 1.0f + (ThreatLook - 1.0f) * left, FarTurns, hold));
    }

    bb_model_destroy(model);
}

// What a bot did over two minutes in which an enemy comes and goes, to the last bit.
struct Played {
    std::vector<std::uint8_t> commands;
    // What it drew and what its rules added to its model's odds, as recorded.
    std::vector<std::uint8_t> decisions;
    // How many decisions it had each of these to go by.
    int threatPlaces = 0;
    int enemiesInSight = 0;
    int enemiesLost = 0;
    int enemiesKnown = 0;

    bool operator==(const Played &other) const {
        return commands == other.commands && decisions == other.decisions;
    }
};

// Calls change with the bot before each decision.
template <typename Change>
Played PlaySkilled(const bb_model *model, const std::string &path, const bb_skill &skill, Change change) {
    constexpr float Start = 10.0f;
    constexpr int Decisions = 4000;
    // An enemy in sight for a second, then behind the pillar until the bot has forgotten it.
    constexpr int Cycle = 480;
    constexpr int SeenDecisions = 32;
    // Turns at even odds end anywhere: the view is put back this often.
    constexpr int ViewDecisions = 8;
    constexpr std::uint32_t Seed = 7;
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    bb_world *world = CreateThreatRoom();
    bb_recorder *recorder = nullptr;
    CHECK(bb_recorder_create(path.c_str(), &recorder) == BB_OK);
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = model;
    desc.seed = Seed;
    desc.recorder = recorder;
    desc.skill = skill;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, Alive),
        Player(EnemyEntity, BB_TEAM_CT, SideX, SideY, Alive) };
    Played played;
    for (int decision = 0; decision < Decisions; decision++) {
        const bool seen = decision % Cycle < SeenDecisions;
        players[1].origin = seen ? bb_vec3 { SideX, SideY, PlayerZ } : bb_vec3 { -EnemyX, 0.0f, PlayerZ };
        if (decision % ViewDecisions == 0) {
            players[0].view_angles = bb_vec3 {};
        }

        change(bot);
        const bb_snapshot snapshot = Snapshot(Start + static_cast<float>(decision) * DecisionSeconds, players);
        bb_command command {};
        CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
        players[0].view_angles = command.view_angles;
        const auto *bytes = reinterpret_cast<const std::uint8_t *>(&command);
        played.commands.insert(played.commands.end(), bytes, bytes + sizeof(command));
        const std::uint32_t basis = bb_bot_decision_basis(bot);
        played.threatPlaces += (basis & BB_BASIS_THREAT_PLACE) != 0 ? 1 : 0;
        played.enemiesInSight += (basis & BB_BASIS_ENEMY_IN_SIGHT) != 0 ? 1 : 0;
        played.enemiesLost += (basis & BB_BASIS_ENEMY_LOST) != 0 ? 1 : 0;
        played.enemiesKnown += (basis & BB_BASIS_ENEMY_KNOWN) != 0 ? 1 : 0;
    }

    CHECK(bb_bot_decisions(bot) == Decisions);
    bb_bot_destroy(bot);
    bb_recorder_destroy(recorder);
    bb_world_destroy(world);
    played.decisions = ReadFile(path);
    std::remove(path.c_str());
    return played;
}

// The best level settles in 0.1 s, which is what a skill of zero means, and a
// bot told its skill while it plays keeps what it saw, drew and timed.
void TestSkillWhilePlaying(const std::string &directory) {
    const std::vector<std::uint8_t> modelFile = EvenTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    const std::string path = directory + "/features_skill.bbroll";
    const auto leave = [](bb_bot *) {
    };
    const Played today = PlaySkilled(model, path, {}, leave);
    constexpr int Many = 200;
    CHECK(today.threatPlaces > Many && today.enemiesInSight > Many);
    CHECK(today.enemiesLost > Many && today.enemiesKnown > Many);
    CHECK(PlaySkilled(model, path, { 0.0f, FightSeconds, 0.0f }, leave) == today);
    CHECK(PlaySkilled(model, path, {}, [](bb_bot *bot) {
        const bb_skill same {};
        CHECK(bb_bot_set_skill(bot, &same) == BB_OK);
    }) == today);

    // Told before it plays, it plays as one made that way; a refused skill changes nothing.
    constexpr bb_skill Worse = { 0.0f, SlowSettle, 0.5f };
    const Played worse = PlaySkilled(model, path, Worse, leave);
    CHECK(!(worse == today));
    CHECK(PlaySkilled(model, path, {}, [&](bb_bot *bot) {
        CHECK(bb_bot_set_skill(bot, &Worse) == BB_OK);
    }) == worse);
    CHECK(PlaySkilled(model, path, Worse, [](bb_bot *bot) {
        constexpr bb_skill Refused = { 0.0f, 1.0f, 2.0f };
        CHECK(bb_bot_set_skill(bot, &Refused) == BB_INVALID_ARGUMENT);
    }) == worse);

    bb_model_destroy(model);
}

// Where an enemy of a bot at SelfX that looks along x stands: in view, there on the
// other side, behind the pillar, and behind the bot with nothing between them.
constexpr bb_vec3 EnemyInView = { EnemyX, EnemyY, PlayerZ };
constexpr bb_vec3 EnemyAcross = { EnemyX, -EnemyY, PlayerZ };
constexpr bb_vec3 EnemyHidden = { -EnemyX, 0.0f, PlayerZ };
constexpr bb_vec3 EnemyBehind = { SelfX - 80.0f, 0.0f, PlayerZ };
constexpr float Reaction = 0.3f;
// A bot with it notices an enemy at this decision, the first in sight counting as 0.
constexpr int ReactionDecisions = 10;
static_assert((ReactionDecisions - 1) * DecisionSeconds < Reaction && ReactionDecisions * DecisionSeconds >= Reaction,
    "the enemy is noticed at the first decision after the reaction");
// Decisions that take less than the reaction, but not twice.
constexpr int GlimpseDecisions = 8;

constexpr std::uint32_t BitOf(int entity) {
    return 1u << (entity - 1);
}

// The bot, a teammate behind it, whom it always knows of, and an enemy.
std::vector<bb_player_state> SceneWith(const bb_vec3 &enemy, int entity = EnemyEntity) {
    constexpr int MateEntity = 9;
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, Alive),
        Player(MateEntity, BB_TEAM_TERRORIST, SelfX - 60.0f, 40.0f, Alive),
        Player(entity, BB_TEAM_CT, enemy.x, enemy.y, Alive) };
    return players;
}

std::vector<bb_player_state> SceneWithout() {
    std::vector<bb_player_state> players = SceneWith(EnemyHidden);
    players.pop_back();
    return players;
}

// Where the feet of a standing player with its origin there are, as callouts have them.
Vec3 FeetOf(const bb_vec3 &origin) {
    return Vec3(origin.x, origin.y, origin.z - StandingHalfHeight);
}

// An observer that sees one decision after another.
struct Watcher {
    Watcher(const World &seenWorld, float reaction, float stepSeconds = DecisionSeconds)
        : world(seenWorld), step(stepSeconds) {
        observer.SetReaction(reaction);
    }

    const Features &See(const std::vector<bb_player_state> &players, const std::vector<Callout> *callouts = nullptr) {
        time += step;
        CHECK(observer.Observe(world, Snapshot(time, players), Action(), true, features, callouts));
        return features;
    }

    // How many decisions the enemies of players are not visible, up to limit.
    int DecisionsUnseen(const std::vector<bb_player_state> &players, int limit = 64) {
        int unseen = 0;
        while (unseen < limit && !SeesEnemy(See(players))) {
            unseen++;
        }

        return unseen;
    }

    std::vector<bb_known_enemy> Known() const {
        std::vector<bb_known_enemy> known(observer.KnownEnemies(nullptr, 0));
        CHECK(observer.KnownEnemies(known.data(), static_cast<std::uint32_t>(known.size())) == known.size());
        return known;
    }

    const World &world;
    float step;
    float time = 1000.0f;
    Observer observer;
    Features features {};
};

// An enemy that steps out does not exist for a bot until it was in sight for the
// bot's reaction, however its decisions are spaced; then it is as at once with none.
void TestReaction() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int HiddenDecisions = 5;
    constexpr int SeenDecisions = 40;
    constexpr float EnemySpeed = 100.0f;
    // The second is that of a server whose frames are 40 ms.
    for (const float step : { DecisionSeconds, 0.04f }) {
        for (const int entity : { EnemyEntity, 32 }) {
            Watcher slow(world, Reaction, step);
            Watcher quick(world, 0.0f, step);
            Watcher alone(world, Reaction, step);
            for (int decision = 0; decision < HiddenDecisions; decision++) {
                const std::vector<bb_player_state> players = SceneWith(EnemyHidden, entity);
                CHECK(slow.See(players) == alone.See(SceneWithout()));
                CHECK(quick.See(players) == alone.features);
                CHECK(slow.observer.Pending() == 0);
            }

            int unseen = 0;
            for (int decision = 0; decision < SeenDecisions; decision++) {
                const float inSight = static_cast<float>(decision) * step;
                std::vector<bb_player_state> players = SceneWith(EnemyInView, entity);
                players.back().origin.x += inSight * EnemySpeed;
                slow.See(players);
                quick.See(players);
                alone.See(SceneWithout());
                CHECK(SeesEnemy(quick.features) && quick.observer.Pending() == 0);
                if (inSight < Reaction) {
                    CHECK(slow.features == alone.features);
                    CHECK(slow.observer.Pending() == BitOf(entity));
                    CHECK(!slow.observer.SawEnemyWithin(slow.time, 1.0f));
                    unseen++;
                } else {
                    CHECK(slow.features == quick.features);
                    CHECK(slow.observer.Pending() == 0);
                    CHECK(slow.observer.SawEnemyWithin(slow.time, 0.0f));
                }
            }

            CHECK(unseen == static_cast<int>(std::ceil(Reaction / step)));
        }
    }

    // The bot itself may have the last entity, and an enemy the first.
    Watcher last(world, Reaction);
    std::vector<bb_player_state> players = SceneWith(EnemyInView, 1);
    players[0].entity_index = 32;
    last.See(players);
    CHECK(last.observer.Pending() == BitOf(1));

    // Each enemy takes its own time: another that comes later is not there yet
    // while the bot fights the first, and leaves it the place it has.
    Watcher two(world, Reaction);
    Watcher one(world, Reaction);
    CHECK(two.DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
    CHECK(one.DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
    std::vector<bb_player_state> both = SceneWith(EnemyInView);
    both.push_back(SceneWith(EnemyAcross, EnemyEntity + 1).back());
    for (int decision = 0; decision < ReactionDecisions; decision++) {
        CHECK(two.See(both) == one.See(SceneWith(EnemyInView)));
        CHECK(two.observer.Pending() == BitOf(EnemyEntity + 1));
    }

    CHECK(Feature(two.See(both), "enemy1.visible") == 1.0f);
    CHECK(two.observer.Pending() == 0);
}

// Time in sight adds up over breaks shorter than half a second, whatever hides the enemy.
void TestReactionAddsUp() {
    constexpr int ShortBreak = 12;      // 0.4 s
    constexpr int LongestBreak = 14;    // back in sight 0.47 s after it was
    constexpr int HalfSecond = 15;      // ... 0.5 s
    constexpr int LongBreak = 19;       // 0.6 s
    // Of its decisions in sight, the first of each spell adds no time.
    constexpr int Left = ReactionDecisions - (GlimpseDecisions - 1);
    static_assert(Left > 0 && Left < ReactionDecisions, "a glimpse is part of the reaction");
    enum class Cover {
        Wall,
        Smoke,
        Flash,
    };
    for (const Cover cover : { Cover::Wall, Cover::Smoke, Cover::Flash }) {
        World world("room");
        CHECK(LoadRoom(world));
        const std::vector<bb_player_state> open = SceneWith(EnemyInView);
        std::vector<bb_player_state> covered = SceneWith(cover == Cover::Wall ? EnemyHidden : EnemyInView);
        covered[0].flags |= cover == Cover::Flash ? BB_PLAYER_BLIND : 0u;
        // How many decisions an enemy the bot saw for so many is unseen after so many covered.
        const auto unseenAfter = [&](int seenDecisions, int coveredDecisions) {
            Watcher watcher(world, Reaction);
            CHECK(watcher.DecisionsUnseen(open, seenDecisions) == std::min(seenDecisions, ReactionDecisions));
            CHECK(world.Smoke().Set(&CloudBetween, cover == Cover::Smoke ? 1 : 0));
            for (int decision = 0; decision < coveredDecisions; decision++) {
                CHECK(!SeesEnemy(watcher.See(covered)));
                CHECK(KnowsEnemy(watcher.features) == (seenDecisions > ReactionDecisions));
                CHECK(watcher.observer.Pending() == 0);
            }

            CHECK(world.Smoke().Set(nullptr, 0));
            return watcher.DecisionsUnseen(open);
        };

        CHECK(unseenAfter(GlimpseDecisions, ShortBreak) == Left);
        CHECK(unseenAfter(GlimpseDecisions, LongestBreak) == Left);
        CHECK(unseenAfter(GlimpseDecisions, HalfSecond) == ReactionDecisions);
        CHECK(unseenAfter(GlimpseDecisions, LongBreak) == ReactionDecisions);
        // Covered from the start, however long, it uses up nothing.
        CHECK(unseenAfter(0, 2 * ReactionDecisions) == ReactionDecisions);
        // One noticed is not new after a short break, but is after a longer one.
        CHECK(unseenAfter(ReactionDecisions + 1, ShortBreak) == 0);
        CHECK(unseenAfter(ReactionDecisions + 1, LongBreak) == ReactionDecisions);
    }
}

// An enemy behind the bot uses up no time, and with a reaction is not there.
void TestReactionBehind() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int BehindDecisions = 64;
    constexpr float Around = 180.0f;
    Watcher slow(world, Reaction);
    Watcher quick(world, 0.0f);
    Watcher alone(world, Reaction);
    for (int decision = 0; decision < BehindDecisions; decision++) {
        CHECK(slow.See(SceneWith(EnemyBehind)) == alone.See(SceneWithout()));
        CHECK(slow.observer.Pending() == 0);
        CHECK(SeesEnemy(quick.See(SceneWith(EnemyBehind))));
        CHECK(quick.observer.Pending() == 0);
    }

    std::vector<bb_player_state> turned = SceneWith(EnemyBehind);
    turned[0].view_angles.y = Around;
    CHECK(slow.DecisionsUnseen(turned) == ReactionDecisions);

    // Turned away again the bot remembers it, and knows it at once on turning back.
    const float lastSeen = slow.time;
    slow.See(SceneWith(EnemyBehind));
    CHECK(!SeesEnemy(slow.features) && KnowsEnemy(slow.features));
    CHECK(slow.observer.SawEnemyWithin(lastSeen, 0.0f) && !slow.observer.SawEnemyWithin(slow.time, 0.0f));
    CHECK(slow.DecisionsUnseen(turned) == 0);
}

// EnemyAcross as another player would be: with another weapon, ducking, and on the move
// from one decision to the next.
std::vector<bb_player_state> SceneWithStranger(int decision) {
    constexpr int Awp = 18;
    constexpr float UnitsPerDecision = 4.0f;
    std::vector<bb_player_state> players = SceneWith(EnemyAcross);
    players.back().weapon_id = Awp;
    players.back().flags |= BB_PLAYER_DUCKING;
    players.back().origin.x += UnitsPerDecision * static_cast<float>(decision);
    return players;
}

// An enemy pending again changes nothing of what the bot remembers of it.
void TestReactionKeepsMemory() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int HiddenDecisions = 64;
    constexpr float Long = 5.0f;
    Watcher watcher(world, Reaction);
    Watcher hidden(world, Reaction);
    for (Watcher *each : { &watcher, &hidden }) {
        CHECK(each->DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
        for (int decision = 0; decision < HiddenDecisions; decision++) {
            CHECK(!SeesEnemy(each->See(SceneWith(EnemyHidden))));
        }
    }

    const Vec3 origin(SelfX, 0.0f, PlayerZ);
    for (int decision = 0; decision < ReactionDecisions; decision++) {
        CHECK(watcher.See(SceneWithStranger(decision)) == hidden.See(SceneWith(EnemyHidden)));
        CHECK(watcher.observer.Pending() == BitOf(EnemyEntity) && hidden.observer.Pending() == 0);
        Vec3 feet;
        Vec3 head;
        float knownAge = 0.0f;
        float lostAge = 0.0f;
        CHECK(watcher.observer.KnownEnemy(origin, watcher.time, Long, feet, knownAge));
        CHECK(Near(feet.x, EnemyX) && Near(feet.y, EnemyY));
        CHECK(watcher.observer.LostEnemy(world, watcher.time, Long, head, lostAge));
        CHECK(Near(head.x, EnemyX) && Near(head.y, EnemyY));
        const float expectedAge = static_cast<float>(HiddenDecisions + decision + 1) * DecisionSeconds;
        CHECK(Near(knownAge, expectedAge) && Near(lostAge, expectedAge));
        CHECK(!watcher.observer.SawEnemyWithin(watcher.time, 1.0f));
    }

    CHECK(SeesEnemy(watcher.See(SceneWith(EnemyAcross))));
    CHECK(Feature(watcher.features, "enemy0.left") < 0.0f);
    CHECK(Feature(watcher.features, "enemy1.present") == 0.0f);

    // One the bot only heard of stays one it did not see itself.
    Watcher told(world, Reaction);
    const std::vector<Callout> callouts = { { EnemyEntity, FeetOf(EnemyHidden), told.time } };
    told.See(SceneWith(EnemyHidden), &callouts);
    CHECK(KnowsEnemy(told.features));
    for (int decision = 0; decision < ReactionDecisions; decision++) {
        told.See(SceneWithStranger(decision));
        CHECK(told.observer.Pending() == BitOf(EnemyEntity));
        CHECK(!told.observer.SawEnemyWithin(told.time, Long));
    }

    told.See(SceneWithStranger(ReactionDecisions));
    CHECK(told.observer.SawEnemyWithin(told.time, 0.0f));
}

// Decisions too far apart start a glimpse afresh, as they do everything else.
void TestReactionOverGap() {
    World world("room");
    CHECK(LoadRoom(world));
    Watcher watcher(world, Reaction);
    CHECK(watcher.DecisionsUnseen(SceneWith(EnemyInView), GlimpseDecisions) == GlimpseDecisions);
    watcher.time += 2.0f * MaxObservationGap;
    CHECK(watcher.DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
}

// Where a bot looks that has its crosshair on EnemyInView.
constexpr float EnemyYaw = 45.0f;

// A learned bot whose model always fires, its crosshair where the enemy steps out.
struct Shooter {
    // With an onset of 0, the model's, and a recording it writes its decisions there.
    explicit Shooter(float reaction, float onset = 0.0f, const std::string &recording = {}) {
        const std::vector<std::uint8_t> modelFile = ConstantModel();
        CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
        world = CreateRoom();
        bb_bot_desc desc {};
        desc.policy = BB_POLICY_LEARNED;
        desc.model = model;
        desc.onset = onset;
        desc.skill.reaction = reaction;
        if (!recording.empty()) {
            CHECK(bb_recorder_create(recording.c_str(), &recorder) == BB_OK);
        }

        desc.recorder = recorder;
        CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    }

    Shooter(const Shooter &) = delete;
    Shooter &operator=(const Shooter &) = delete;

    ~Shooter() {
        bb_bot_destroy(bot);
        bb_recorder_destroy(recorder);
        bb_world_destroy(world);
        bb_model_destroy(model);
    }

    // Whether it fires at its next decision, or with fewer seconds its next command.
    bool Fires(std::vector<bb_player_state> players, float viewYaw = EnemyYaw, float seconds = DecisionSeconds) {
        time += seconds;
        players[0].view_angles.y = viewYaw;
        bb_snapshot snapshot = Snapshot(time, players);
        snapshot.team = team;
        bb_command command {};
        CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
        return (command.buttons & InAttack) != 0;
    }

    bool Sees() const {
        return (bb_bot_decision_basis(bot) & BB_BASIS_ENEMY_IN_SIGHT) != 0;
    }

    // How many decisions it holds its fire at the enemy in view, up to limit.
    int DecisionsHeld(int limit = 64) {
        int held = 0;
        while (held < limit && !Fires(SceneWith(EnemyInView))) {
            CHECK(bb_bot_decision_basis(bot) == 0);
            held++;
        }

        CHECK(held == limit || Sees());
        return held;
    }

    bb_result SetReaction(float reaction) {
        const bb_skill skill = { reaction, 0.0f, 0.0f };
        return bb_bot_set_skill(bot, &skill);
    }

    // The enemies it knows, asked for with room to spare.
    std::vector<bb_known_enemy> Known() const {
        constexpr std::size_t Room = 4;
        std::vector<bb_known_enemy> known(Room);
        const std::uint32_t count = bb_bot_known_enemies(bot, known.data(), static_cast<std::uint32_t>(Room));
        CHECK(count <= Room);
        known.resize(std::min<std::size_t>(count, Room));
        return known;
    }

    bb_model *model = nullptr;
    bb_world *world = nullptr;
    bb_recorder *recorder = nullptr;
    bb_bot *bot = nullptr;
    const bb_coordinator *team = nullptr;
    float time = 1.0f;
};

// An enemy that dies, or whose entity another player takes, is new to the bot, whether
// it was noticed or not. So is everyone once the bot itself has died.
void TestReactionNextLife() {
    World world("room");
    CHECK(LoadRoom(world));
    std::vector<bb_player_state> dead = SceneWith(EnemyInView);
    dead.back().flags = 0;
    std::vector<bb_player_state> watching = SceneWith(EnemyInView);
    watching.back().team = BB_TEAM_SPECTATOR;
    for (const std::vector<bb_player_state> &between : { dead, watching, SceneWithout() }) {
        for (const int decisions : { GlimpseDecisions, ReactionDecisions + 1 }) {
            Watcher watcher(world, Reaction);
            CHECK(watcher.DecisionsUnseen(SceneWith(EnemyInView), decisions)
                == std::min(decisions, ReactionDecisions));
            CHECK(!SeesEnemy(watcher.See(between)));
            CHECK(watcher.observer.Pending() == 0);
            CHECK(watcher.DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
        }
    }

    // The bot's own death, which it finds out by itself: at a decision, or at a
    // command between two that it is alive again before the next.
    std::vector<bb_player_state> selfDead = SceneWith(EnemyInView);
    selfDead[0].flags = 0;
    constexpr float BetweenDecisions = 0.01f;
    static_assert(BetweenDecisions < DecisionSeconds, "a command that carries a decision on");
    for (const float after : { DecisionSeconds, BetweenDecisions }) {
        for (const int decisions : { GlimpseDecisions, ReactionDecisions + 1 }) {
            Shooter shooter(Reaction);
            CHECK(shooter.DecisionsHeld(decisions) == std::min(decisions, ReactionDecisions));
            const std::uint32_t before = bb_bot_decisions(shooter.bot);
            CHECK(!shooter.Fires(selfDead, EnemyYaw, after));
            CHECK(bb_bot_decisions(shooter.bot) == before);
            CHECK(shooter.DecisionsHeld() == ReactionDecisions);
        }
    }

    // An enemy killed while pending, by way of the bot.
    Shooter shooter(Reaction);
    CHECK(shooter.DecisionsHeld(GlimpseDecisions) == GlimpseDecisions);
    CHECK(!shooter.Fires(dead));
    CHECK(shooter.DecisionsHeld() == ReactionDecisions);
}

// A bot holds its fire at an enemy it has not noticed, also in a new round.
void TestReactionFire() {
    Shooter today(0.0f);
    CHECK(today.DecisionsHeld() == 0);
    Shooter shooter(Reaction);
    CHECK(shooter.DecisionsHeld() == ReactionDecisions);
    bb_bot_forget(shooter.bot);
    CHECK(shooter.DecisionsHeld() == ReactionDecisions);
}

// Each rule on the odds can be left out alone, and without them the model draws as it learned.
void TestOddsOff(const std::string &directory) {
    // Never fires: the rule on opening fire leaves a bot that fires already alone.
    constexpr float Never = -20.0f;
    std::vector<std::uint8_t> modelFile = ConstantModel();
    const std::size_t outputsLeft = static_cast<std::size_t>(OutputCount - OutputButtons - ActionAttack);
    std::memcpy(&modelFile[modelFile.size() - outputsLeft * sizeof(Never)], &Never, sizeof(Never));
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    const std::string path = directory + "/features_odds.bbroll";
    const std::vector<float> asLearned(OutputCount, 0.0f);
    const auto offsets = [&](Sight sight, std::uint32_t oddsOff) {
        return SkilledDraws(model, path, {}, sight, 1, {}, oddsOff)[0].offsets;
    };
    constexpr struct {
        Sight sight;
        bb_odds odds;
    } Cases[] = {
        { Sight::Nothing, BB_ODDS_QUIET_PITCH },
        { Sight::ThreatPlace, BB_ODDS_THREAT },
        { Sight::EnemyStill, BB_ODDS_LOOSE_FIRE },
        { Sight::Enemy, BB_ODDS_FIGHT },
        { Sight::LostEnemy, BB_ODDS_LOST },
        { Sight::KnownEnemy, BB_ODDS_CORNER },
    };
    for (const auto &test : Cases) {
        const std::vector<float> withAll = offsets(test.sight, 0);
        CHECK(withAll != asLearned);
        CHECK(offsets(test.sight, test.odds) != withAll);
        CHECK(offsets(test.sight, BB_ODDS_ALL & ~test.odds) != asLearned);
        CHECK(offsets(test.sight, BB_ODDS_ALL) == asLearned);
    }

    bb_model_destroy(model);
}

// The degrees a turn at an edge between rate bins takes the view in a decision tell which turns
// leave a look: those away from it, those that pass it by more than 3 degrees and, within 4 degrees of
// it, those that end farther off than that. Holding still and turning toward it never do.
void TestRein() {
    constexpr float Rein = 0.3f;
    constexpr float None = 1e6f;
    // The slowest rate that is reined in toward the look and away from it.
    constexpr struct {
        float degrees;
        float toward;
        float away;
    } Cases[] = {
        { 30.0f, 1150.0f, 2.0f },
        { 12.0f, 640.0f, 2.0f },
        { 5.0f, 270.0f, 2.0f },
        { 2.0f, 200.0f, 80.0f },
        { 0.0f, 150.0f, 150.0f },
        { 100.0f, None, 2.0f },
    };
    for (const auto &test : Cases) {
        for (const float side : { 1.0f, -1.0f }) {
            Bias bias;
            bias.goalYaw = side * test.degrees;
            bias.goalPitch = -side * test.degrees;
            bias.rein = Rein;
            const Outputs outputs {};
            Random random(1);
            Draw draw;
            SampleAction(outputs, random, ModelTemperature, nullptr, bias, &draw);
            for (int output = 0; output < OutputCount; output++) {
                float expected = 0.0f;
                if (output < OutputForward && output % RateBinCount != RateZeroBin) {
                    const int bin = output % RateBinCount;
                    const float way = (bin > RateZeroBin ? 1.0f : -1.0f) * (output < OutputPitch ? side : -side);
                    float low = 0.0f;
                    float high = 0.0f;
                    RateBinRange(bin, low, high);
                    const float slowest = std::min(std::fabs(low), std::fabs(high));
                    expected = slowest >= (way > 0.0f ? test.toward : test.away) ? std::log(Rein) : 0.0f;
                }

                CHECK(draw.logits[static_cast<std::size_t>(output)] == expected);
            }
        }
    }
}

constexpr int LookLogRateNever = -12;
// Bins of 10 degrees of yaw from the view, and of pitch: 90 to 100 degrees to the left and 6 to 10 down.
constexpr int LeftYawBin = 27;
constexpr int DownPitchBin = 10;
constexpr float LookTurnSeconds = 0.4f;

// The input that is 1 for a bot that looks in the public style, and else 0.
constexpr int PublicInput = FeatureCount + 3 + LookPastCount;
constexpr int NoInput = -1;
// At which the input self.armor is 1.
constexpr float FullArmor = 100.0f;

// Where made-up looks go and how long a turn takes there.
struct LookPlan {
    int place = LeftYawBin;
    int pitchBin = DownPitchBin;
    float turnSeconds = LookTurnSeconds;
    // The input that has to be 1 for a look to be left, or NoInput.
    int leaveInput = NoInput;
    // Whether the file has this hand.
    bool hand = false;
    IntentHand rates;
    LookUse use;
};

constexpr int HandRateBin = RateZeroBin + 6;

// The inputs that hold the tanh of the way over 8 and over 50 degrees.
constexpr std::size_t MiddleWay = 1;
constexpr std::size_t LongWay = 2;

// How a SteadyHand turns, and the input of the way below which it rests.
struct Steadiness {
    int rateBin = HandRateBin;
    std::size_t way = MiddleWay;
    float restsWithin = 0.5f;
};

// A hand that turns to the side, up and down at the rates of a bin toward a look that is farther off than some
// degrees, 4.4 unless told otherwise, and else holds still.
IntentHand SteadyHand(const Steadiness &how = {}) {
    constexpr float Steep = 4000.0f;
    const int leftBin = how.rateBin;
    const int rightBin = 2 * RateZeroBin - how.rateBin;
    IntentHand hand;
    for (std::size_t axis = 0; axis < hand.size(); axis++) {
        const std::size_t inputs = static_cast<std::size_t>(HandInputCount) + axis * RateBinCount;
        std::vector<float> odds(RateBinCount, -Steep);
        odds[static_cast<std::size_t>(leftBin)] = 0.0f;
        odds[static_cast<std::size_t>(rightBin)] = 0.0f;
        odds[RateZeroBin] = Steep * how.restsWithin;
        hand[axis] = ConstantNetwork(inputs, odds);
        const std::size_t way = axis * HandWayScales + how.way;
        hand[axis].layers[0].weights[static_cast<std::size_t>(leftBin) * inputs + way] = Steep;
        hand[axis].layers[0].weights[static_cast<std::size_t>(rightBin) * inputs + way] = -Steep;
    }

    return hand;
}

constexpr float RunSpeed = 250.0f;

// What a hand is told, as inputs of its networks.
constexpr int HandLastYawInput = 2 * HandWayScales;
constexpr int HandTurnsInput = 2 * HandWayScales + 2 * HandPastRates + 2;
constexpr int HandUntilInput = HandTurnsInput + 1;
constexpr int HandSizeInput = HandTurnsInput + 4;
constexpr int HandSpeedInput = HandSizeInput + 1;
constexpr int HandForwardInput = HandSpeedInput + 1;
constexpr int HandLeftInput = HandForwardInput + 1;
// The logarithm of 1 and the seconds without yaw.
constexpr int HandYawRestInput = HandLeftInput + 4;
constexpr int HandBusyInput = HandInputCount - 2 * HandBusySpans;

// The size of a turn as a hand is told it.
float ToldSize(float degrees) {
    constexpr float SizeScale = 5.0f;
    return std::log1p(degrees) / SizeScale;
}

enum class Turns { Above, Below };

// A hand that turns to the left at the rates of a bin while this input is above, or below, some limit, and else
// holds still.
IntentHand TellingHand(int input, float limit, Turns turns = Turns::Above, int rateBin = HandRateBin) {
    constexpr float Steep = 10000.0f;
    const float slope = turns == Turns::Above ? Steep : -Steep;
    std::vector<float> odds(RateBinCount, -10.0f * Steep);
    odds[RateZeroBin] = 0.0f;
    IntentHand hand;
    hand[1] = ConstantNetwork(HandInputCount + RateBinCount, odds);
    odds[static_cast<std::size_t>(rateBin)] = -slope * limit;
    hand[0] = ConstantNetwork(HandInputCount, odds);
    hand[0].layers[0].weights[static_cast<std::size_t>(rateBin * HandInputCount + input)] = slope;
    return hand;
}

// Looks that all go as plan says, left by this chance a second (its logarithm).
bb_looks *CreateLooks(float leave, const LookPlan &plan = {}) {
    std::vector<float> outputs(IntentOutputCount, 0.0f);
    outputs[static_cast<std::size_t>(plan.place)] = Certain;
    outputs[static_cast<std::size_t>(IntentOutputPitch + plan.pitchBin)] = Certain;
    outputs[IntentOutputLeave] = leave;
    IntentNetwork looker = ConstantIntent(outputs);
    if (plan.leaveInput != NoInput) {
        looker.layers[0].bias[IntentOutputLeave] = static_cast<float>(LookLogRateNever);
        looker.layers[0].weights[static_cast<std::size_t>(IntentOutputLeave * IntentInputCount + plan.leaveInput)] =
            leave - static_cast<float>(LookLogRateNever);
    }

    IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    law[2] = std::log(plan.turnSeconds);
    const std::vector<std::uint8_t> file =
        IntentFile(law, looker, ConstantIntent(std::vector<float>(IntentOutputCount, 0.0f)), plan.use,
            plan.hand ? FirstHandFileVersion : FirstUseFileVersion, plan.rates);
    bb_looks *looks = nullptr;
    CHECK(bb_looks_create(file.data(), static_cast<std::uint32_t>(file.size()), &looks) == BB_OK);
    return looks;
}

// A bot in the room, its view going where it turns it.
class LookingBot {
public:
    LookingBot(bb_world *world, const bb_model *model, const bb_looks *looks, std::uint32_t mode,
        std::uint32_t seed = 1, const std::string &path = "", std::uint32_t oddsOff = 0, float rein = 0.0f) {
        if (!path.empty()) {
            CHECK(bb_recorder_create(path.c_str(), &m_recorder) == BB_OK);
        }

        bb_bot_desc desc {};
        desc.policy = BB_POLICY_LEARNED;
        desc.model = model;
        desc.seed = seed;
        desc.recorder = m_recorder;
        desc.odds_off = oddsOff;
        desc.looks = looks;
        desc.looks_mode = mode;
        desc.looks_rein = rein;
        CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
        players = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND) };
    }

    LookingBot(const LookingBot &) = delete;
    LookingBot &operator=(const LookingBot &) = delete;

    ~LookingBot() {
        bb_bot_destroy(bot);
        bb_recorder_destroy(m_recorder);
    }

    bb_command Command() {
        constexpr float MillisecondsPerSecond = 1000.0f;
        bb_snapshot snapshot = Snapshot(time, players);
        snapshot.fallback.msec = static_cast<std::uint8_t>(std::lround(commandSeconds * MillisecondsPerSecond));
        bb_command command {};
        CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
        yawSpeed = std::remainder(command.view_angles.y - players[0].view_angles.y, 360.0f) / commandSeconds;
        pitchSpeed = (command.view_angles.x - players[0].view_angles.x) / commandSeconds;
        players[0].view_angles = command.view_angles;
        commands++;
        time = Start + static_cast<float>(commands) * commandSeconds;
        return command;
    }

    bool Looks() const {
        return (bb_bot_decision_basis(bot) & BB_BASIS_LOOK) != 0;
    }

    static constexpr float Start = 10.0f;
    static constexpr float CommandSeconds = 0.01f;
    float commandSeconds = CommandSeconds;
    bb_bot *bot = nullptr;
    std::vector<bb_player_state> players;
    float time = Start;
    int commands = 0;
    float yawSpeed = 0.0f;
    float pitchSpeed = 0.0f;

private:
    bb_recorder *m_recorder = nullptr;
};

// A model and a world for bots with looks.
struct LookStage {
    explicit LookStage(const std::vector<std::uint8_t> &modelFile = EvenTurnModel(),
        bb_world *room = CreateThreatRoom())
        : world(room) {
        CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    }

    LookStage(const LookStage &) = delete;
    LookStage &operator=(const LookStage &) = delete;

    ~LookStage() {
        bb_world_destroy(world);
        bb_model_destroy(model);
        bb_looks_destroy(looks);
    }

    bb_world *world;
    bb_model *model = nullptr;
    bb_looks *looks = nullptr;
};

// What the rules added to the odds of the turns of the last decision a rollout file holds.
std::vector<float> TurnOffsets(const std::vector<std::uint8_t> &file) {
    std::vector<float> offsets(2 * RateBinCount);
    const bool recorded = file.size() >= RolloutHeaderBytes + RolloutRecordBytes;
    CHECK(recorded);
    for (std::size_t index = 0; recorded && index < offsets.size(); index++) {
        std::uint16_t half = 0;
        std::memcpy(&half, &file[file.size() - (OutputCount - index) * sizeof(half)], sizeof(half));
        offsets[index] = HalfToFloat(half);
    }

    return offsets;
}

void TestLooksRange() {
    LookStage stage;
    const std::uint8_t garbage[] = { 'B', 'B', 'I', 'N', 'T', 'E', 'N', 'T', 1 };
    bb_looks *looks = nullptr;
    CHECK(bb_looks_create(garbage, sizeof(garbage), &looks) == BB_INVALID_MODEL && looks == nullptr);
    CHECK(bb_looks_create(nullptr, 0, &looks) == BB_INVALID_ARGUMENT);
    CHECK(bb_looks_create(garbage, sizeof(garbage), nullptr) == BB_INVALID_ARGUMENT);
    bb_looks_destroy(nullptr);
    looks = CreateLooks(0.0f);
    const auto creates = [&](const bb_looks *used, std::uint32_t mode, float rein) {
        bb_bot_desc desc {};
        desc.policy = BB_POLICY_LEARNED;
        desc.model = stage.model;
        desc.looks = used;
        desc.looks_mode = mode;
        desc.looks_rein = rein;
        bb_bot *bot = nullptr;
        const bb_result result = bb_bot_create(stage.world, &desc, &bot);
        bb_bot_destroy(bot);
        return result == BB_OK;
    };
    for (const std::uint32_t mode : { BB_LOOKS_OFF, BB_LOOKS_REIN, BB_LOOKS_STEER }) {
        CHECK(creates(looks, mode, 0.0f) && creates(looks, mode, 1.0f));
        CHECK(!creates(looks, mode, -0.1f) && !creates(looks, mode, 1.1f) && !creates(looks, mode, std::nanf("")));
        CHECK(creates(nullptr, mode, 0.0f) == (mode == BB_LOOKS_OFF));
    }

    CHECK(!creates(looks, BB_LOOKS_STEER + 1u, 0.0f));
    bb_looks_destroy(looks);
}

// The commands of a bot and the rollout it recorded, an enemy being in sight from one command to another.
std::vector<std::uint8_t> PlayWithLooks(const LookStage &stage, const bb_looks *looks, std::uint32_t mode,
    std::uint32_t seed, const std::string &path, int enemyFrom, int enemyTo) {
    constexpr int Commands = 600;
    std::vector<std::uint8_t> played;
    {
        LookingBot bot(stage.world, stage.model, looks, mode, seed, path);
        for (int index = 0; index < Commands; index++) {
            bot.players.resize(1);
            if (index >= enemyFrom && index < enemyTo) {
                bot.players.push_back(
                    Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND));
            }

            const bb_command command = bot.Command();
            for (const float value : { command.view_angles.x, command.view_angles.y, command.forward_move,
                     command.side_move, static_cast<float>(command.buttons) }) {
                std::uint8_t bytes[sizeof(value)];
                std::memcpy(bytes, &value, sizeof(value));
                played.insert(played.end(), bytes, bytes + sizeof(value));
            }
        }
    }

    const std::vector<std::uint8_t> rollout = ReadFile(path);
    std::remove(path.c_str());
    played.insert(played.end(), rollout.begin(), rollout.end());
    return played;
}

// With looks off a bot plays and records to the last bit as one that knows of none, and so does one with
// looks on as long as it has none: they draw from a generator of their own.
void TestLooksOff(const std::string &directory) {
    constexpr float Often = 1.0f;
    constexpr int Always = 1000;
    LookStage stage;
    stage.looks = CreateLooks(Often);
    const std::string path = directory + "/features_looks.bbroll";
    for (std::uint32_t seed = 0; seed < 4; seed++) {
        const std::vector<std::uint8_t> before =
            PlayWithLooks(stage, nullptr, BB_LOOKS_OFF, seed, path, 200, 400);
        CHECK(PlayWithLooks(stage, stage.looks, BB_LOOKS_OFF, seed, path, 200, 400) == before);
        CHECK(PlayWithLooks(stage, stage.looks, BB_LOOKS_REIN, seed, path, 200, 400) != before);
        CHECK(PlayWithLooks(stage, stage.looks, BB_LOOKS_STEER, seed, path, 200, 400) != before);
        const std::vector<std::uint8_t> fights = PlayWithLooks(stage, nullptr, BB_LOOKS_OFF, seed, path, 0, Always);
        CHECK(PlayWithLooks(stage, stage.looks, BB_LOOKS_REIN, seed, path, 0, Always) == fights);
        CHECK(PlayWithLooks(stage, stage.looks, BB_LOOKS_STEER, seed, path, 0, Always) == fights);
    }
}

// A hand turns the view only where looks steer it: otherwise bots play to the last bit as with a file without one.
void TestHandOnlySteers(const std::string &directory) {
    constexpr float Often = 1.0f;
    LookPlan withHand;
    withHand.hand = true;
    withHand.rates = SteadyHand();
    LookStage stage;
    stage.looks = CreateLooks(Often);
    bb_looks *hand = CreateLooks(Often, withHand);
    const std::string path = directory + "/features_hand.bbroll";
    for (const std::uint32_t mode : { BB_LOOKS_OFF, BB_LOOKS_REIN, BB_LOOKS_STEER }) {
        const bool same = PlayWithLooks(stage, stage.looks, mode, 1, path, 200, 400)
            == PlayWithLooks(stage, hand, mode, 1, path, 200, 400);
        CHECK(same == (mode != BB_LOOKS_STEER));
    }

    bb_looks_destroy(hand);
}

// What a rollout file says of each decision: what it was paid, and whether looks turned the view.
struct PaidDecision {
    float reward = 0.0f;
    bool steered = false;
};

std::vector<PaidDecision> PaidDecisions(const std::string &path) {
    constexpr std::size_t RewardOffset = 8;
    constexpr std::size_t OverruledOffset = 23;
    const std::vector<std::uint8_t> file = ReadFile(path);
    std::remove(path.c_str());
    std::vector<PaidDecision> decisions;
    for (std::size_t record = RolloutHeaderBytes; record + RolloutRecordBytes <= file.size();
         record += RolloutRecordBytes) {
        decisions.push_back({ F32(file, record + RewardOffset), (file[record + OverruledOffset] & BB_PART_VIEW) != 0 });
    }

    return decisions;
}

// Learning from its play, a bot pays for how the policy turns its view, never for how looks do: that would be
// charged to the keys, all that is learned of such a decision. A turn of the policy that goes on from one of
// theirs counts from where the policy took over.
void TestLooksAreNotCharged(const std::string &directory) {
    constexpr float Often = 1.0f;
    constexpr float LongTurn = 75.0f;
    constexpr int MostCommands = 3000;
    constexpr int LooksPauseCommands = 140;
    // The policy turns by some 3 degrees in a decision, always to the left, and pays past 60.
    constexpr std::size_t FreeDecisions = 15;
    constexpr std::size_t ChargedDecisions = 40;
    const std::string path = directory + "/features_charge.bbroll";
    LookPlan plan;
    plan.hand = true;
    plan.rates = SteadyHand();
    LookStage stage(ConstantModel());
    stage.looks = CreateLooks(Often, plan);
    {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, 1, path);
        float turned = 0.0f;
        for (int index = 0; index < MostCommands && turned < LongTurn; index++) {
            bot.Command();
            turned = bot.yawSpeed > 0.0f ? turned + bot.yawSpeed * LookingBot::CommandSeconds : 0.0f;
        }

        CHECK(turned >= LongTurn);
        bb_bot_hurt(bot.bot, 0);
        for (int index = 0; index < LooksPauseCommands; index++) {
            bot.Command();
        }
    }

    const std::vector<PaidDecision> decisions = PaidDecisions(path);
    std::size_t steered = 0;
    while (steered < decisions.size() && decisions[steered].steered) {
        CHECK(decisions[steered].reward == 0.0f);
        steered++;
    }

    CHECK(steered > 0 && decisions.size() > steered + ChargedDecisions);
    for (std::size_t index = steered; index < decisions.size(); index++) {
        const std::size_t own = index - steered;
        CHECK(!decisions[index].steered);
        CHECK(own >= FreeDecisions || decisions[index].reward == 0.0f);
        CHECK(own < ChargedDecisions || decisions[index].reward < 0.0f);
    }

    // The same turns are the policy's to pay for where it steers itself.
    {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_OFF, 1, path);
        for (int index = 0; index < LooksPauseCommands; index++) {
            bot.Command();
        }
    }

    const std::vector<PaidDecision> own = PaidDecisions(path);
    CHECK(own.size() > ChargedDecisions && own.back().reward < 0.0f && !own.back().steered);
}

// Knowing of an enemy behind the pillar and looking at the floor, a bot pays for it only once the policy has the view.
void TestLooksPayNoHeight(const std::string &directory) {
    // Behind the pillar the enemy counts as lost for 1.5 s and then as known.
    constexpr int Seen = 10;
    constexpr int Hidden = 200;
    constexpr int Known = 40;
    constexpr float FloorPitch = 60.0f;
    const std::string path = directory + "/features_height.bbroll";
    LookStage stage;
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever));
    const auto play = [&](std::uint32_t mode) {
        {
            LookingBot bot(stage.world, stage.model, stage.looks, mode, 1, path);
            bot.players.push_back(
                Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND));
            for (int index = 0; index < Seen + Hidden + Known; index++) {
                bot.players[1].origin.x = index < Seen ? EnemyX : -EnemyX;
                bot.players[1].origin.y = index < Seen ? EnemyY : 0.0f;
                if (index >= Seen + Hidden) {
                    bot.players[0].view_angles.x = FloorPitch;
                }

                bot.Command();
            }
        }

        return PaidDecisions(path);
    };
    const std::vector<PaidDecision> own = play(BB_LOOKS_OFF);
    CHECK(!own.empty() && !own.back().steered && own.back().reward < 0.0f);
    const std::vector<PaidDecision> steered = play(BB_LOOKS_STEER);
    CHECK(!steered.empty() && steered.back().steered);
    for (const PaidDecision &decision : steered) {
        CHECK(!decision.steered || decision.reward == 0.0f);
    }
}

// What the host pays for where the view was goes to the policy only where it turned it: not while looks steer, nor
// in the first decision after, whose view is still theirs. Whatever else it pays always counts.
void TestLooksAreNotPaidForTheView(const std::string &directory) {
    constexpr float Often = 1.0f;
    constexpr float Always = 1.0f;
    constexpr float View = 4.0f;
    constexpr int DecisionCommands = 4;
    const std::string path = directory + "/features_paid.bbroll";
    LookStage stage;
    stage.looks = CreateLooks(Often);
    for (const std::uint32_t mode : { BB_LOOKS_OFF, BB_LOOKS_REIN, BB_LOOKS_STEER }) {
        {
            LookingBot bot(stage.world, stage.model, stage.looks, mode, 1, path);
            for (int index = 0; index < 6 * DecisionCommands; index++) {
                if (index == 3 * DecisionCommands) {
                    bb_bot_hurt(bot.bot, 0);
                }

                const std::uint32_t before = bb_bot_decisions(bot.bot);
                bot.Command();
                if (bb_bot_decisions(bot.bot) != before) {
                    bb_bot_reward(bot.bot, Always);
                    bb_bot_reward_view(bot.bot, View);
                }
            }
        }

        const std::vector<PaidDecision> decisions = PaidDecisions(path);
        CHECK(decisions.size() > 5 && decisions.front().steered == (mode == BB_LOOKS_STEER));
        CHECK(!decisions.back().steered);
        for (std::size_t index = 0; index < decisions.size(); index++) {
            const bool theirs = decisions[index].steered || (index > 0 && decisions[index - 1].steered);
            CHECK(Near(decisions[index].reward, theirs ? Always : Always + View));
        }
    }

    bb_bot_reward_view(nullptr, View);
}

// A hand's turn goes to the look at the rates drawn, to the degree and without a jump of the view's speed, and rests
// there. After a fight, or once the host turned the view, it begins anew.
void TestHandSteers() {
    constexpr int Commands = 1500;
    constexpr float LogRate = -1.0f;
    // In a command of 10 ms: a single decision's turn goes from rest to one and a half times its rate in 16 ms.
    constexpr float StepShare = 1.4f;
    constexpr float RestsWithin = 6.0f;
    float low = 0.0f;
    float high = 0.0f;
    RateBinRange(HandRateBin, low, high);
    LookPlan plan;
    plan.hand = true;
    plan.rates = SteadyHand();
    LookStage stage;
    stage.looks = CreateLooks(LogRate, plan);
    for (const std::uint32_t seed : { 1u, 2u, 3u }) {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        float last = 0.0f;
        float turned = 0.0f;
        int turns = 0;
        int rests = 0;
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            CHECK(bot.yawSpeed >= -0.1f && bot.yawSpeed <= 1.5f * high + 0.1f);
            CHECK(std::fabs(bot.yawSpeed - last) <= StepShare * high);
            turned += bot.yawSpeed * LookingBot::CommandSeconds;
            const bool still = bot.yawSpeed == 0.0f && bot.pitchSpeed == 0.0f;
            rests += still ? 1 : 0;
            if (still && turned > 0.0f) {
                // Looks are 90 to 100 degrees apart, from where the view rests.
                const float together = std::ceil(turned / (100.0f + RestsWithin));
                CHECK(turned > together * (90.0f - RestsWithin));
                turned = 0.0f;
                turns++;
            }

            last = bot.yawSpeed;
        }

        CHECK(turns >= 2 && rests > Commands / 4);
        // The host's view is where the bot looks on from.
        constexpr int SomeTurns = 1000;
        for (int index = 0; index < SomeTurns && bot.yawSpeed < low; index++) {
            bot.Command();
        }

        CHECK(bot.yawSpeed >= low);
        bot.players[0].view_angles = {};
        bb_bot_overrule(bot.bot, BB_PART_VIEW);
        // The decision under way goes on, but not the turn it was part of.
        constexpr int DecisionCommands = 4;
        for (int index = 0; index < 3 * DecisionCommands; index++) {
            bot.Command();
            CHECK(index < DecisionCommands || (bot.yawSpeed == 0.0f && bot.pitchSpeed == 0.0f));
        }
    }
}

// A hand is told of the bot's speed, whether a turn should still go on, and how busy the hand was while the policy
// turned the view, but not of an earlier life.
void TestHandIsTold() {
    constexpr int SomeCommands = 20;
    const auto turnsIn = [](LookingBot &bot, int commands) {
        int turning = 0;
        for (int index = 0; index < commands; index++) {
            bot.Command();
            turning += bot.yawSpeed > 0.0f ? 1 : 0;
        }

        return turning;
    };
    LookPlan plan;
    plan.hand = true;
    constexpr struct {
        int input;
        bb_vec3 velocity;
    } Moves[] = {
        { HandSpeedInput, { -RunSpeed, 0.0f, 0.0f } },
        { HandForwardInput, { RunSpeed, 0.0f, 0.0f } },
        { HandLeftInput, { 0.0f, RunSpeed, 0.0f } },
    };
    for (const auto &move : Moves) {
        constexpr float Moving = 0.5f;
        plan.rates = TellingHand(move.input, Moving);
        LookStage stage;
        stage.looks = CreateLooks(static_cast<float>(LookLogRateNever), plan);
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
        CHECK(turnsIn(bot, SomeCommands) == 0);
        bot.players[0].velocity = move.velocity;
        CHECK(turnsIn(bot, SomeCommands) > 0);
    }

    {
        constexpr float AtOnce = 4.0f;
        constexpr int Slack = 8;
        LookPlan once = plan;
        once.rates = TellingHand(HandTurnsInput, 0.5f);
        once.leaveInput = FeatureIndex("self.armor");
        LookStage stage;
        stage.looks = CreateLooks(AtOnce, once);
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
        CHECK(turnsIn(bot, SomeCommands) == 0);
        bot.players[0].armor = FullArmor;
        while (bot.yawSpeed == 0.0f && bot.commands < 50 * SomeCommands) {
            bot.Command();
        }

        bot.players[0].armor = 0.0f;
        const int turned = turnsIn(bot, 10 * SomeCommands);
        CHECK(std::fabs(static_cast<float>(turned) * LookingBot::CommandSeconds - LookTurnSeconds)
            <= static_cast<float>(Slack) * LookingBot::CommandSeconds);
    }

    constexpr float Busy = 0.2f;
    constexpr int PauseCommands = 150;
    plan.rates = TellingHand(HandBusyInput, Busy);
    LookStage stage;
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever), plan);
    LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
    CHECK(turnsIn(bot, SomeCommands) == 0);
    bb_bot_hurt(bot.bot, 0);
    turnsIn(bot, PauseCommands + SomeCommands);
    CHECK(bot.Looks());
    CHECK(turnsIn(bot, SomeCommands) == SomeCommands);
    bb_bot_forget(bot.bot);
    CHECK(turnsIn(bot, SomeCommands) == 0);
}

// The rein is in what a rollout records as added to the model's odds, and the rules that say where to
// look add nothing meanwhile. A new bot's look is where its view is.
void TestLooksRein(const std::string &directory) {
    LookStage stage;
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever));
    const std::string path = directory + "/features_rein.bbroll";
    const auto recorded = [&](std::uint32_t mode, std::uint32_t oddsOff) {
        {
            LookingBot bot(stage.world, stage.model, stage.looks, mode, 1, path, oddsOff);
            bot.Command();
            CHECK(bot.Looks() == (mode != BB_LOOKS_OFF));
        }

        std::vector<std::uint8_t> file = ReadFile(path);
        std::remove(path.c_str());
        CHECK(file.size() == RolloutHeaderBytes + RolloutRecordBytes);
        return file;
    };
    constexpr float SlowestReined = 150.0f;
    std::vector<float> reined(2 * RateBinCount, 0.0f);
    for (std::size_t index = 0; index < reined.size(); index++) {
        float low = 0.0f;
        float high = 0.0f;
        RateBinRange(static_cast<int>(index) % RateBinCount, low, high);
        const bool fast = std::min(std::fabs(low), std::fabs(high)) >= SlowestReined;
        reined[index] = fast ? RoundToHalf(std::log(LooksRein)) : 0.0f;
    }

    constexpr std::size_t Overruled = RolloutHeaderBytes + 23;
    const std::vector<float> none(2 * RateBinCount, 0.0f);
    // The threat place turns a bot without looks.
    CHECK(TurnOffsets(recorded(BB_LOOKS_OFF, BB_ODDS_QUIET_PITCH)) != none);
    const std::vector<std::uint8_t> rein = recorded(BB_LOOKS_REIN, BB_ODDS_QUIET_PITCH);
    CHECK(TurnOffsets(rein) == reined);
    CHECK(rein[Overruled] == 0);
    const std::vector<std::uint8_t> steer = recorded(BB_LOOKS_STEER, BB_ODDS_QUIET_PITCH);
    CHECK(TurnOffsets(steer) == none);
    CHECK(steer[Overruled] == BB_PART_VIEW);
    // Every other rule stays.
    CHECK(TurnOffsets(recorded(BB_LOOKS_STEER, 0)) != none);
}

// In a turn that takes its time the rein counts from the look's end, up to 100 degrees to the left and
// 10 down, and not from where the view should be by then: every turn to the right or up is reined in, and no turn to
// the left, however fast. The factor is the one the host asked for.
void TestLooksGoal(const std::string &directory) {
    constexpr float AtOnce = 4.0f;
    constexpr float Rein = 0.5f;
    constexpr int Commands = 60;
    // The view would pass the look's end, 6 to 10 degrees down, by 3 degrees in one decision at 288 to 416 degrees a
    // second.
    constexpr float SlowestPassing = 280.0f;
    constexpr float SurelyPassing = 420.0f;
    LookPlan slow;
    slow.turnSeconds = 10.0f;
    LookStage stage;
    stage.looks = CreateLooks(AtOnce, slow);
    const std::string path = directory + "/features_goal.bbroll";
    {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_REIN, 1, path, BB_ODDS_QUIET_PITCH, Rein);
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            bot.players[0].view_angles = {};
        }
    }

    const std::vector<float> offsets = TurnOffsets(ReadFile(path));
    std::remove(path.c_str());
    const float reined = RoundToHalf(std::log(Rein));
    for (int bin = 0; bin < RateBinCount; bin++) {
        CHECK(offsets[static_cast<std::size_t>(OutputYaw + bin)] == (bin < RateZeroBin ? reined : 0.0f));
        float low = 0.0f;
        float high = 0.0f;
        RateBinRange(bin, low, high);
        const float slowest = std::min(std::fabs(low), std::fabs(high));
        const float pitchOffset = offsets[static_cast<std::size_t>(OutputPitch + bin)];
        if (bin < RateZeroBin || (bin > RateZeroBin && slowest >= SurelyPassing)) {
            CHECK(pitchOffset == reined);
        } else if (slowest <= SlowestPassing) {
            CHECK(pitchOffset == 0.0f);
        }
    }
}

// The policy, whose turns have even odds, follows looks that always go on to the left and a little down once
// other turns are reined in hard.
void TestLooksPull() {
    constexpr float LogRate = 0.0f;
    constexpr float Rein = 0.05f;
    constexpr int Commands = 6000;
    // Over a minute, at some 30 looks of 95 degrees.
    constexpr float LeastTurned = 1000.0f;
    constexpr float LeastPitch = 3.0f;
    constexpr float MostPitch = 12.0f;
    LookStage stage;
    stage.looks = CreateLooks(LogRate);
    for (const std::uint32_t seed : { 1u, 2u, 3u }) {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_REIN, seed, "", BB_ODDS_QUIET_PITCH, Rein);
        float turned = 0.0f;
        float pitch = 0.0f;
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            turned += bot.yawSpeed * LookingBot::CommandSeconds;
            pitch += bot.players[0].view_angles.x / static_cast<float>(Commands);
        }

        CHECK(turned > LeastTurned);
        CHECK(pitch > LeastPitch && pitch < MostPitch);
    }
}

// The rules on the corner of a known enemy and on turning round and round say nothing while a bot has a
// look, and apply again as soon as it has none.
void TestLooksRules(const std::string &directory) {
    const std::string path = directory + "/features_rules.bbroll";
    const std::vector<float> none(2 * RateBinCount, 0.0f);
    const auto offsetsNow = [&path]() {
        const std::vector<float> offsets = TurnOffsets(ReadFile(path));
        std::remove(path.c_str());
        return offsets;
    };
    // An enemy hides behind the pillar. It counts as lost for 1.5 s and then as known.
    constexpr int Seen = 10;
    constexpr int Hidden = 200;
    // Long enough for the next decision, and too short for the pause after a hit to end.
    constexpr int Few = 5;
    LookStage stage;
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever));
    for (const bool hurt : { false, true }) {
        for (const std::uint32_t mode : { BB_LOOKS_OFF, BB_LOOKS_STEER }) {
            const bool looking = mode == BB_LOOKS_STEER && !hurt;
            {
                LookingBot bot(stage.world, stage.model, stage.looks, mode, 1, path, BB_ODDS_QUIET_PITCH);
                bot.players.push_back(
                    Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND));
                for (int index = 0; index < Seen + Hidden; index++) {
                    bot.players[1].origin.x = index < Seen ? EnemyX : -EnemyX;
                    bot.players[1].origin.y = index < Seen ? EnemyY : 0.0f;
                    bot.Command();
                }

                if (hurt) {
                    bb_bot_hurt(bot.bot, 0);
                }

                for (int index = 0; index < Few; index++) {
                    bot.players[0].view_angles = {};
                    bot.Command();
                }

                const std::uint32_t basis = bb_bot_decision_basis(bot.bot);
                CHECK(((basis & BB_BASIS_LOOK) != 0) == looking);
                CHECK(((basis & BB_BASIS_ENEMY_KNOWN) != 0) == !looking);
            }

            CHECK((offsetsNow() == none) == looking);
        }
    }

    // A look half way round, 170 to 180 degrees to the left.
    constexpr float AtOnce = 4.0f;
    constexpr int HalfTurnBin = LookYawBinCount - 1;
    constexpr int TurnCommands = 70;
    constexpr float SpinDegrees = 150.0f;
    LookPlan halfTurn;
    halfTurn.place = HalfTurnBin;
    halfTurn.leaveInput = FeatureIndex("self.armor");
    LookStage turning;
    turning.looks = CreateLooks(AtOnce, halfTurn);
    for (const bool hurt : { false, true }) {
        {
            LookingBot bot(turning.world, turning.model, turning.looks, BB_LOOKS_STEER, 1, path,
                BB_ODDS_QUIET_PITCH | BB_ODDS_THREAT);
            bot.players[0].armor = FullArmor;
            float turned = 0.0f;
            for (int index = 0; index < TurnCommands; index++) {
                bot.Command();
                turned += bot.yawSpeed * LookingBot::CommandSeconds;
                bot.players[0].armor = turned > 0.0f ? 0.0f : bot.players[0].armor;
            }

            CHECK(turned > SpinDegrees);
            if (hurt) {
                bb_bot_hurt(bot.bot, 0);
            }

            for (int index = 0; index < Few; index++) {
                bot.Command();
            }

            CHECK(bot.Looks() == !hurt);
        }

        const std::vector<float> offsets = offsetsNow();
        for (int bin = 0; bin < RateBinCount; bin++) {
            const bool less = hurt && bin > RateZeroBin;
            CHECK((offsets[static_cast<std::size_t>(OutputYaw + bin)] < 0.0f) == less);
        }
    }
}

// A look that turns the view does so in one go: its speed rises and falls evenly, never turns back, and
// then the view rests. The policy keeps the keys.
void TestLooksSteer() {
    constexpr float LogRate = 0.0f;
    constexpr int Commands = 3000;
    // The fastest a turn of 100 degrees in 0.7 of the usual time picks up speed, 5.8 * 100 / 0.28^2
    // degrees a second each second, is 74 in a command.
    constexpr float LargestStep = 90.0f;
    constexpr float FirstDegrees = 90.0f;
    constexpr float LastDegrees = 100.0f;
    // A turn may end this far off, and the next makes up for it.
    constexpr float OffDegrees = 1.0f;
    LookStage stage;
    stage.looks = CreateLooks(LogRate);
    LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
    LookingBot without(stage.world, stage.model, nullptr, BB_LOOKS_OFF);
    int turns = 0;
    int rests = 0;
    float turned = 0.0f;
    float lastYaw = 0.0f;
    float lastPitch = 0.0f;
    bool backwards = false;
    bool even = true;
    bool sameKeys = true;
    bool wholeTurns = true;
    for (int index = 0; index < Commands; index++) {
        const bb_command command = bot.Command();
        const bb_command alone = without.Command();
        sameKeys = sameKeys && command.forward_move == alone.forward_move && command.side_move == alone.side_move;
        backwards = backwards || bot.yawSpeed < -0.1f;
        even = even && std::fabs(bot.yawSpeed - lastYaw) < LargestStep
            && std::fabs(bot.pitchSpeed - lastPitch) < LargestStep;
        turned += bot.yawSpeed * LookingBot::CommandSeconds;
        const bool still = bot.yawSpeed == 0.0f && bot.pitchSpeed == 0.0f;
        rests += still ? 1 : 0;
        if (still && turned != 0.0f) {
            // Now and then the next look begins as a turn ends, and the view goes on.
            const float together = std::ceil((turned - OffDegrees) / LastDegrees);
            wholeTurns = wholeTurns && together >= 1.0f && turned > together * (FirstDegrees - OffDegrees);
            turned = 0.0f;
            turns += static_cast<int>(together);
        }

        lastYaw = bot.yawSpeed;
        lastPitch = bot.pitchSpeed;
    }

    CHECK(sameKeys);
    CHECK(!backwards);
    CHECK(even);
    CHECK(wholeTurns);
    // Once a second at rest, in 30 seconds.
    CHECK(turns >= 10 && turns <= 30);
    CHECK(rests > Commands / 3);
    // The pitch of the last look.
    CHECK(bot.players[0].view_angles.x > 5.5f && bot.players[0].view_angles.x < 10.5f);
}

// A bot that fights or was just hurt has no look, and gets one again 1.5 s later. One whose view the host
// turned, or that is put elsewhere or was held still, looks on from where its view is.
void TestLooksEnd() {
    constexpr int PauseCommands = 150;
    constexpr int Slack = 8;
    LookStage stage(ConstantModel());
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever));
    LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
    const auto until = [&bot](bool looking) {
        constexpr int Most = 1000;
        int commands = 0;
        while (bot.Looks() != looking && commands < Most) {
            bot.Command();
            commands++;
        }

        return commands;
    };
    bot.Command();
    CHECK(bot.Looks());
    const bb_player_state enemy =
        Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND);
    bot.players.push_back(enemy);
    CHECK(until(false) <= Slack);
    // Behind the pillar, where it is still known.
    bot.players[1].origin = bb_vec3 { -EnemyX, 0.0f, PlayerZ };
    const int lost = until(true);
    CHECK(lost > PauseCommands - Slack && lost < PauseCommands + Slack);
    CHECK(bot.yawSpeed >= 0.0f);
    bot.players.pop_back();
    bot.Command();
    bb_bot_hurt(bot.bot, EnemyEntity);
    CHECK(until(false) <= Slack);
    const int hurt = until(true);
    CHECK(hurt > PauseCommands - Slack && hurt < PauseCommands + Slack);

    // The policy turned the view until now: the turn runs out within a decision and is not taken back.
    const auto rests = [&bot]() {
        constexpr int Commands = 50;
        bool back = false;
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            back = back || bot.yawSpeed < 0.0f;
        }

        return !back && bot.yawSpeed == 0.0f && bot.pitchSpeed == 0.0f;
    };
    CHECK(rests());
    constexpr float Elsewhere = 120.0f;
    bot.players[0].view_angles.y = Elsewhere;
    bb_bot_overrule(bot.bot, BB_PART_VIEW);
    CHECK(rests() && Near(bot.players[0].view_angles.y, Elsewhere));
    bot.players[0].view_angles.y = -Elsewhere;
    bb_bot_forget(bot.bot);
    CHECK(rests() && Near(bot.players[0].view_angles.y, -Elsewhere));
    bot.players[0].view_angles.y = Elsewhere;
    bot.commands += 100;
    bot.time += 1.0f;
    CHECK(rests() && Near(bot.players[0].view_angles.y, Elsewhere));
}

// Decisions fall between the commands of a slow server, and a turn runs past its end there; it does so by
// little, and turns as far as it should. At 100 commands a second it does not.
void TestLooksSlowServer() {
    constexpr float LogRate = 0.0f;
    constexpr float Seconds = 60.0f;
    constexpr float FastTurnSeconds = 0.3f;
    constexpr float FirstDegrees = 90.0f;
    // Over six bots of a minute each the most was 0.85 degrees at 60 commands a second and 3.25 at 43.
    // At 15 every decision comes late, and the look goes on by the time that really passed.
    constexpr struct {
        float commands;
        float mostBack;
    } Cases[] = { { 100.0f, 0.01f }, { 60.0f, 1.2f }, { 43.0f, 4.0f }, { 15.0f, 0.01f } };
    LookPlan fast;
    fast.turnSeconds = FastTurnSeconds;
    LookStage stage;
    stage.looks = CreateLooks(LogRate, fast);
    for (const auto &test : Cases) {
        for (const std::uint32_t seed : { 1u, 2u, 3u }) {
            LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
            bot.commandSeconds = 1.0f / test.commands;
            const int commands = static_cast<int>(Seconds * test.commands);
            float yaw = 0.0f;
            float farthest = 0.0f;
            float back = 0.0f;
            for (int index = 0; index < commands; index++) {
                bot.Command();
                yaw += bot.yawSpeed * bot.commandSeconds;
                farthest = std::max(farthest, yaw);
                back = std::max(back, farthest - yaw);
            }

            CHECK(back <= test.mostBack);
            CHECK(yaw > 10.0f * FirstDegrees);
        }
    }
}

// A turn too fast for the view goes at the fastest rate there is and is finished all the same.
void TestLooksFastest() {
    constexpr float AtOnce = 4.0f;
    constexpr int Commands = 60;
    // Half way round in one decision would be 5440 to 5760 degrees a second.
    constexpr int HalfTurnBin = LookYawBinCount - 1;
    constexpr float FirstDegrees = 170.0f;
    constexpr float LastDegrees = 180.0f;
    constexpr float OffDegrees = 1.0f;
    LookPlan sudden;
    sudden.place = HalfTurnBin;
    sudden.turnSeconds = 0.01f;
    sudden.leaveInput = FeatureIndex("self.armor");
    LookStage stage;
    stage.looks = CreateLooks(AtOnce, sudden);
    for (std::uint32_t seed = 1; seed <= 20; seed++) {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        bot.players[0].armor = FullArmor;
        float turned = 0.0f;
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            CHECK(std::fabs(bot.yawSpeed) <= MaxRate + 1.0f);
            turned += bot.yawSpeed * LookingBot::CommandSeconds;
            bot.players[0].armor = turned > 0.0f ? 0.0f : bot.players[0].armor;
        }

        CHECK(turned > FirstDegrees - OffDegrees && turned < LastDegrees + OffDegrees);
    }
}

// The room with places, each this far from the border between two areas and in a direction from it, that a
// bot sees from the area before the border and from the one behind it.
constexpr float BorderX = -300.0f;

bb_world *CreateBorderRoom(float distance, float degreesBefore, float degreesBehind) {
    World room("room");
    CHECK(LoadRoom(room));
    std::vector<TestArea> areas = TestAreas;
    areas[0] = { 1, -500.0f, -100.0f, BorderX, 100.0f, 0.0f, { 2 } };
    areas[1] = { 2, BorderX, -100.0f, 100.0f, 100.0f, 0.0f, { 1, 3 } };
    std::vector<ThreatCell> cells(areas.size() * ThreatTeams);
    const float directions[] = { degreesBefore, degreesBehind };
    for (std::size_t area = 0; area < std::size(directions); area++) {
        const float radians = directions[area] * 3.14159265f / 180.0f;
        cells[area].rate = 4.0f;
        cells[area].places[0].share = 1.0f;
        cells[area].places[0].point =
            Vec3(BorderX + distance * std::cos(radians), distance * std::sin(radians), PlayerZ + EyeHeight);
    }

    return CreateRoom(ThreatMap::Serialize(room.MapCrc(), 1, cells), areas);
}

// Looks near one candidate, left while a bot has armor.
bb_looks *CreatePlaceLooks(LookCandidate candidate) {
    constexpr float AtOnce = 4.0f;
    LookPlan plan;
    plan.place = LookYawBinCount + LookCandidateCount + candidate;
    plan.leaveInput = FeatureIndex("self.armor");
    return CreateLooks(AtOnce, plan);
}

void Walk(LookingBot &bot) {
    bot.players[0].velocity.x = RunSpeed;
    bot.players[0].origin.x += RunSpeed * LookingBot::CommandSeconds;
    bot.Command();
}

// A look at a place keeps to it while the bot runs past, also through the turn there: the view's own
// speed does not count as the place's.
void TestLooksFollow() {
    constexpr float Distance = 500.0f;
    constexpr float PlaceDegrees = 70.0f;
    constexpr float FromX = -480.0f;
    constexpr int TurnCommands = 50;
    constexpr int Commands = 100;
    // What is not made up for at rest.
    constexpr float KeptDegrees = 1.0f;
    LookStage stage(EvenTurnModel(), CreateBorderRoom(Distance, PlaceDegrees, PlaceDegrees));
    stage.looks = CreatePlaceLooks(LookThreat);
    const float radians = PlaceDegrees * 3.14159265f / 180.0f;
    const float placeX = BorderX + Distance * std::cos(radians);
    const float placeY = Distance * std::sin(radians);
    for (std::uint32_t seed = 1; seed <= 20; seed++) {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        bot.players[0].origin.x = FromX;
        bot.players[0].armor = FullArmor;
        const auto off = [&bot, placeX, placeY]() {
            const float yaw = std::atan2(placeY, placeX - bot.players[0].origin.x) * 180.0f / 3.14159265f;
            return std::remainder(yaw - bot.players[0].view_angles.y, 360.0f);
        };
        float offAfterTurn = 0.0f;
        for (int index = 0; index < Commands; index++) {
            Walk(bot);
            CHECK(bot.yawSpeed >= 0.0f);
            bot.players[0].armor = bot.yawSpeed > 0.0f ? 0.0f : bot.players[0].armor;
            offAfterTurn = index == TurnCommands ? off() : offAfterTurn;
        }

        // The look goes near the place, within a normal distribution 2 degrees wide.
        constexpr float NearDegrees = 8.0f;
        CHECK(std::fabs(offAfterTurn) < NearDegrees);
        CHECK(std::fabs(off() - offAfterTurn) < KeptDegrees);
    }
}

// A made-up look at the threat place of CreateBorderRoom(), hit exactly to the side, 45 degrees up or down.
constexpr int HighestPitchBin = 0;
constexpr int LowestPitchBin = LookPitchBinCount - 1;
constexpr float SteepestLook = 45.0f;
constexpr float HandPlaceDegrees = 70.0f;

LookPlan HandPlacePlan(const IntentHand &rates, int pitchBin) {
    LookPlan plan;
    plan.place = LookYawBinCount + LookCandidateCount + LookThreat;
    plan.pitchBin = pitchBin;
    plan.leaveInput = FeatureIndex("self.armor");
    plan.hand = true;
    plan.rates = rates;
    plan.use.spread = 0.0f;
    return plan;
}

bb_world *CreateHandPlaceRoom() {
    constexpr float Distance = 500.0f;
    return CreateBorderRoom(Distance, HandPlaceDegrees, HandPlaceDegrees);
}

// Looks are left at once while a bot has armor.
constexpr float LeavesAtOnce = 4.0f;
// Where SteadyHand() stops: 8 times the inverse hyperbolic tangent of a half.
constexpr float HandStopsWithin = 4.394f;

// The hand draws a decision ahead from where the view will be then: it stops with the step that brings it within
// some 4.4 degrees of the look, and not one step later, to the side as well as up and down. So it does when decisions
// come late, at 10 commands a second: the view then turns on for longer than a decision.
void TestHandLooksAhead() {
    constexpr int Commands = 200;
    constexpr float LateSeconds = 0.1f;
    constexpr float Slack = 0.05f;
    float low = 0.0f;
    float high = 0.0f;
    RateBinRange(HandRateBin, low, high);
    for (const int pitchBin : { HighestPitchBin, LowestPitchBin }) {
        LookStage stage(EvenTurnModel(), CreateHandPlaceRoom());
        stage.looks = CreateLooks(LeavesAtOnce, HandPlacePlan(SteadyHand(), pitchBin));
        const float height = pitchBin == HighestPitchBin ? -SteepestLook : SteepestLook;
        for (const float commandSeconds : { DecisionSeconds, LateSeconds }) {
            for (std::uint32_t seed = 1; seed <= 20; seed++) {
                LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
                bot.commandSeconds = commandSeconds;
                bot.players[0].origin.x = BorderX;
                bot.players[0].armor = FullArmor;
                for (int index = 0; index < Commands; index++) {
                    bot.Command();
                    CHECK(bot.yawSpeed >= 0.0f && bot.pitchSpeed * height >= 0.0f);
                    bot.players[0].armor = bot.yawSpeed != 0.0f ? 0.0f : bot.players[0].armor;
                }

                const float aside = HandPlaceDegrees - bot.players[0].view_angles.y;
                const float above = std::fabs(height) - std::fabs(bot.players[0].view_angles.x);
                for (const float off : { aside, above }) {
                    CHECK(off <= HandStopsWithin + Slack && off >= HandStopsWithin - high * DecisionSeconds - Slack);
                }
            }
        }
    }
}

// Looks that all go where rings of a map's sights expect an enemy, and are left at once.
bb_looks *CreateSightLooks(const std::vector<int> &rings, const IntentMapSights &map) {
    // 110 to 150 degrees a second.
    constexpr int FastBin = RateZeroBin + 8;
    constexpr float Steep = 200.0f;
    constexpr int Inputs = IntentInputCount + SightInputCount;
    IntentSights sights;
    sights.use.share = 1.0f;
    sights.watcher = ConstantNetwork(Inputs, std::vector<float>(SightBinCount, 0.0f));
    for (int bin = 0; bin < SightBinCount; bin++) {
        for (const int ring : rings) {
            const int input = IntentInputCount + ring * SightRingInputs + bin;
            sights.watcher.layers[0].weights[static_cast<std::size_t>(bin * Inputs + input)] = Steep;
        }
    }

    sights.maps.push_back(map);
    std::vector<float> outputs(IntentOutputCount, 0.0f);
    outputs[IntentOutputLeave] = LeavesAtOnce;
    // To the right of the view for looks that do not go by the rings.
    constexpr int RightYawBin = LookYawBinCount / 4;
    outputs[RightYawBin] = Certain;
    IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    law[2] = std::log(LookTurnSeconds);
    const std::vector<std::uint8_t> file =
        IntentFile(law, ConstantIntent(outputs), ConstantIntent(std::vector<float>(IntentOutputCount, 0.0f)),
            LookUse(), IntentFileVersion, SteadyHand({ FastBin }), sights);
    bb_looks *looks = nullptr;
    CHECK(bb_looks_create(file.data(), static_cast<std::uint32_t>(file.size()), &looks) == BB_OK);
    return looks;
}

// On a map whose sights the file holds, a bot looks where enemies came into sight before; on another it knows
// nothing of them.
void TestBotKnowsWhereEnemiesComeIntoSight() {
    constexpr std::uint8_t Often = 200;
    constexpr int SightBin = 55;
    constexpr float SightYaw = (static_cast<float>(SightBin) + 0.5f) * SightBinDegrees - 180.0f;
    constexpr int Commands = 300;
    for (const bool known : { true, false }) {
        LookStage stage;
        IntentMapSights map;
        map.crc = bb_world_map_crc(stage.world) + (known ? 0 : 1);
        // Only terrorists, as the bot is one, know anything.
        map.teams[0].cells = { static_cast<int>(std::floor(SelfX / 96.0f)), 0, 0 };
        map.teams[0].counts.assign(SightSources * SightBinCount, 0);
        map.teams[0].counts[SightBin] = Often;
        stage.looks = CreateSightLooks({ SightPeople }, map);
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
        int there = 0;
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            there += std::fabs(bot.players[0].view_angles.y - SightYaw) < 2.0f * SightBinDegrees ? 1 : 0;
        }

        CHECK(known ? there > Commands / 2 : there < Commands / 4);
    }
}

// What a bot knows of where enemies come into sight is that of where it is: as it walks on, with its looks never broken
// off, it looks where they came into sight from there.
void TestBotKnowsSightsOfWhereItWalks() {
    constexpr std::uint8_t Often = 200;
    constexpr float CellWidth = 96.0f;
    // Farther from the first place than the cells beside its own, which count as well.
    constexpr float OtherX = -150.0f;
    constexpr std::array<int, 2> Bins = { 55, 20 };
    constexpr int Commands = 200;
    LookStage stage;
    IntentMapSights map;
    map.crc = bb_world_map_crc(stage.world);
    IntentTeamSights &known = map.teams[0];
    known.counts.assign(Bins.size() * SightSources * SightBinCount, 0);
    for (std::size_t place = 0; place < Bins.size(); place++) {
        const float x = place == 0 ? SelfX : OtherX;
        known.cells.insert(known.cells.end(), { static_cast<int>(std::floor(x / CellWidth)), 0, 0 });
        known.counts[place * SightSources * SightBinCount + static_cast<std::size_t>(Bins[place])] = Often;
    }

    stage.looks = CreateSightLooks({ SightPeople }, map);
    LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
    for (const int bin : Bins) {
        const float yaw = (static_cast<float>(bin) + 0.5f) * SightBinDegrees - 180.0f;
        int there = 0;
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            CHECK(bot.Looks());
            there += std::fabs(bot.players[0].view_angles.y - yaw) < 2.0f * SightBinDegrees ? 1 : 0;
        }

        CHECK(there > Commands / 2);
        while (bot.players[0].origin.x < OtherX) {
            bot.Command();
            bot.players[0].origin.x += RunSpeed * bot.commandSeconds;
        }
    }
}

// A room with a wall along the west side of the pillar that a standing player's eye sees over and its middle does not.
bb_world *CreateLowWallRoom() {
    constexpr float LowWallTop = 42.0f;
    const TestBrush lowWall { { -76.0f, -RoomHalfWidth, 0.0f }, { -68.0f, RoomHalfWidth, LowWallTop }, "func_wall",
        "" };
    const std::vector<std::uint8_t> bsp = BoxesMap({}, { lowWall });
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    bb_world_desc desc {};
    desc.map_name = "room";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    return world;
}

// A bot that walks toward a corner has its view on a place behind it as that opens, as it knows where its own step
// takes its eye: when looks turn the view as well as when they rein in the policy's turns.
void TestBotLooksWhereItsStepOpens() {
    constexpr float WalkX = -96.0f;
    constexpr float WalkFrom = 32.0f;
    // East of the pillar, which hides it until about here.
    constexpr float PlaceX = 68.0f;
    constexpr float PlaceZ = 60.0f;
    constexpr float OpensAtY = 152.0f;
    // 43 degrees to the right; the view begins ahead of it, to the east, half a second before.
    const float placeYaw = std::atan2(-OpensAtY, PlaceX - WalkX) * 180.0f / 3.14159265f;
    constexpr float NearDegrees = 12.0f;
    constexpr float Rein = 0.01f;
    constexpr int Seeds = 20;
    LookStage stage(EvenTurnModel(), CreateLowWallRoom());
    IntentMapSights map;
    map.crc = bb_world_map_crc(stage.world);
    map.teams[0].points = { PlaceX, 0.0f, PlaceZ, 1.0f };
    stage.looks = CreateSightLooks({ SightOpensSoon, SightOpensLater }, map);
    for (const std::uint32_t mode : { BB_LOOKS_REIN, BB_LOOKS_STEER }) {
        for (std::uint32_t seed = 1; seed <= Seeds; seed++) {
            LookingBot bot(stage.world, stage.model, stage.looks, mode, seed, "", BB_ODDS_QUIET_PITCH, Rein);
            bot.players[0].origin.x = WalkX;
            bot.players[0].origin.y = WalkFrom;
            bot.players[0].velocity = { 0.0f, RunSpeed, 0.0f };
            while (bot.players[0].origin.y < OpensAtY) {
                bot.Command();
                bot.players[0].origin.y += RunSpeed * bot.commandSeconds;
            }

            CHECK(std::fabs(bot.players[0].view_angles.y - placeYaw) < NearDegrees);
        }
    }
}

// A hand is told the way round the side on which its look began, also once the view is more than half a turn past the
// end: told of the shorter way it went on and on round. From LongestWay on, and for a new look, it is the shorter one.
void TestHandIsToldTheSide() {
    static constexpr int Commands = 200;
    constexpr float WayScale = 50.0f;
    // So steep that a hand knows a few degrees apart where the hyperbolic tangent is nearly 1.
    constexpr float Steeper = 1000.0f;
    constexpr float PastHalfATurn = 200.0f;
    constexpr float PastLongestWay = 290.0f;
    constexpr float Slack = 0.5f;
    float low = 0.0f;
    float high = 0.0f;
    RateBinRange(HandRateBin, low, high);
    const float step = high * DecisionSeconds;
    for (const float stopsPast : { PastHalfATurn, PastLongestWay }) {
        // Turns to the left until it is told that the end lies this far to the right.
        IntentHand hand = TellingHand(static_cast<int>(LongWay), -std::tanh(stopsPast / WayScale));
        for (std::vector<float> *values : { &hand[0].layers[0].weights, &hand[0].layers[0].bias }) {
            for (float &value : *values) {
                value *= Steeper;
            }
        }

        LookStage stage(EvenTurnModel(), CreateHandPlaceRoom());
        stage.looks = CreateLooks(LeavesAtOnce, HandPlacePlan(hand, LowestPitchBin));
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
        bot.commandSeconds = DecisionSeconds;
        bot.players[0].origin.x = BorderX;
        bot.players[0].armor = FullArmor;
        float turned = 0.0f;
        const auto play = [&bot, &turned] {
            for (int index = 0; index < Commands; index++) {
                bot.Command();
                turned += bot.yawSpeed * DecisionSeconds;
                bot.players[0].armor = bot.yawSpeed != 0.0f ? 0.0f : bot.players[0].armor;
            }

            return bot.yawSpeed == 0.0f;
        };
        const bool stops = play();
        CHECK(stops == (stopsPast < PastLongestWay));
        if (stops) {
            const float past = turned - HandPlaceDegrees;
            CHECK(past >= stopsPast - Slack && past <= stopsPast + step + Slack);
            // The next look at the place is the shorter way round to the left again.
            turned = 0.0f;
            bot.players[0].armor = FullArmor;
            CHECK(play());
            CHECK(turned >= 360.0f - step - Slack && turned <= 360.0f + step + Slack);
        }
    }
}

// A look that is left while the view turns goes to the place seen from the view as it is, not as it will be by the
// next decision.
void TestHandLeavesTurning() {
    constexpr int Commands = 100;
    constexpr int FastBin = RateZeroBin + 10;
    constexpr float Slack = 0.05f;
    // Turns fast while there is no turn to a look, which has a size of over 20 degrees, and then to the look.
    constexpr float Restless = 5000.0f;
    constexpr float Size = 20.0f;
    IntentHand hand = SteadyHand();
    hand[0].layers[0].bias[FastBin] = Restless;
    hand[0].layers[0].weights[static_cast<std::size_t>(FastBin * HandInputCount + HandSizeInput)] =
        -2.0f * Restless / ToldSize(Size);
    float low = 0.0f;
    float high = 0.0f;
    RateBinRange(HandRateBin, low, high);
    LookStage stage(EvenTurnModel(), CreateHandPlaceRoom());
    stage.looks = CreateLooks(LeavesAtOnce, HandPlacePlan(hand, LowestPitchBin));
    for (std::uint32_t seed = 1; seed <= 20; seed++) {
        constexpr int TurnsBefore = 3;
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        bot.commandSeconds = DecisionSeconds;
        bot.players[0].origin.x = BorderX;
        for (int index = 0; index < Commands; index++) {
            const bool turnsFast = bot.yawSpeed > high + 1.0f;
            CHECK(index == 0 || index > TurnsBefore || turnsFast);
            bot.players[0].armor = index >= TurnsBefore && turnsFast ? FullArmor : 0.0f;
            bot.Command();
        }

        const float off = HandPlaceDegrees - bot.players[0].view_angles.y;
        CHECK(off <= HandStopsWithin + Slack && off >= HandStopsWithin - high * DecisionSeconds - Slack);
    }
}

// A hand is told how large a turn is, aside and in height together, from where the view is as the turn begins,
// and that stays as the view turns.
void TestHandIsToldTheSize() {
    constexpr int Before = 20;
    constexpr int Leaving = 20;
    constexpr int After = 100;
    constexpr int AheadYawBin = LookYawBinCount / 2;
    constexpr int LevelPitchBin = 7;
    constexpr float FromYaw = 40.0f;
    // Turns of 90 to 100 degrees aside, and of 45 down and up to 10 aside.
    constexpr struct {
        int yawBin;
        int pitchBin;
        float limit;
        bool turns;
    } Cases[] = {
        { LeftYawBin, LevelPitchBin, 80.0f, true },
        { LeftYawBin, LevelPitchBin, 110.0f, false },
        { AheadYawBin, LowestPitchBin, 35.0f, true },
        { AheadYawBin, LowestPitchBin, 55.0f, false },
    };
    for (const auto &test : Cases) {
        LookPlan plan;
        plan.place = test.yawBin;
        plan.pitchBin = test.pitchBin;
        plan.leaveInput = FeatureIndex("self.armor");
        plan.hand = true;
        plan.rates = TellingHand(HandSizeInput, ToldSize(test.limit));
        LookStage stage;
        stage.looks = CreateLooks(LeavesAtOnce, plan);
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
        bot.players[0].view_angles.y = FromYaw;
        for (int index = 0; index < Before + Leaving + After; index++) {
            bot.players[0].armor = index >= Before && index < Before + Leaving ? FullArmor : 0.0f;
            bot.Command();
            const bool turning = bot.yawSpeed > 0.0f;
            CHECK(index >= Before || !turning);
            CHECK(index < Before + Leaving || turning == test.turns);
        }
    }

    // Of a look left while the view turns, the turn begins where the view will be when the hand can answer.
    constexpr int FastBin = RateZeroBin + 10;
    constexpr float Limit = 40.0f;
    constexpr float Unsure = 0.1f;
    constexpr int Few = 3;
    LookStage stage(EvenTurnModel(), CreateHandPlaceRoom());
    stage.looks = CreateLooks(LeavesAtOnce,
        HandPlacePlan(TellingHand(HandSizeInput, ToldSize(Limit), Turns::Below, FastBin), LevelPitchBin));
    int stopped = 0;
    int crossed = 0;
    for (std::uint32_t seed = 1; seed <= 60; seed++) {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        bot.commandSeconds = DecisionSeconds;
        bot.players[0].origin.x = BorderX;
        const std::uint32_t commandsBefore = 2 + seed % 5;
        for (std::uint32_t index = 0; index < commandsBefore; index++) {
            bot.Command();
        }

        const float before = HandPlaceDegrees - bot.players[0].view_angles.y;
        bot.players[0].armor = FullArmor;
        bot.Command();
        bot.players[0].armor = 0.0f;
        const float size = HandPlaceDegrees - bot.players[0].view_angles.y;
        bot.Command();
        const bool turning = bot.yawSpeed > 0.0f;
        CHECK(turning || size > Limit - Unsure);
        stopped += turning ? 0 : 1;
        crossed += before > Limit + Unsure && size < Limit - Unsure ? 1 : 0;
    }

    CHECK(stopped >= Few && crossed >= Few);
}

// A hand knows of its own turns, the one it is just carrying out included: how long it has rested, and its last rate.
void TestHandKnowsItsTurns() {
    constexpr int Rests = 11;
    constexpr int Commands = 10 * (Rests + 1);
    LookPlan plan;
    plan.hand = true;
    {
        plan.rates = TellingHand(HandYawRestInput, std::log1p((static_cast<float>(Rests) - 0.5f) * DecisionSeconds));
        LookStage stage;
        stage.looks = CreateLooks(static_cast<float>(LookLogRateNever), plan);
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
        bot.commandSeconds = DecisionSeconds;
        for (int index = 0; index < Commands; index++) {
            bot.Command();
            CHECK((bot.yawSpeed > 0.0f) == (index % (Rests + 1) == Rests));
        }
    }

    constexpr float SomeRate = 0.1f;
    // The first command, of whole milliseconds, ends a little before its decision.
    constexpr float LeftOver = 5.0f;
    plan.rates = TellingHand(HandLastYawInput, SomeRate, Turns::Below);
    LookStage stage;
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever), plan);
    LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
    bot.commandSeconds = DecisionSeconds;
    for (int index = 0; index < Commands; index++) {
        bot.Command();
        CHECK((bot.yawSpeed > LeftOver) == (index % 2 == 0));
    }
}

// A hand is told of at most a second left for a turn, and the view it looks ahead to is no steeper than a view can be.
void TestHandCaps() {
    static constexpr float LongTurn = 2.0f;
    constexpr float SomeLeft = 0.75f;
    constexpr float Slack = 0.08f;
    constexpr int Seeds = 9;
    // The seconds a hand turns that does so while the time left is over a limit.
    const auto turnedFor = [](float limit, std::uint32_t seed) {
        constexpr int Commands = 300;
        LookPlan plan;
        plan.hand = true;
        plan.turnSeconds = LongTurn;
        plan.leaveInput = FeatureIndex("self.armor");
        plan.rates = TellingHand(HandUntilInput, limit);
        LookStage stage;
        stage.looks = CreateLooks(LeavesAtOnce, plan);
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        int turning = 0;
        for (int index = 0; index < Commands; index++) {
            constexpr int Leaving = 20;
            bot.players[0].armor = index < Leaving ? FullArmor : 0.0f;
            bot.Command();
            turning += bot.yawSpeed > 0.0f ? 1 : 0;
        }

        return static_cast<float>(turning) * LookingBot::CommandSeconds;
    };
    std::array<float, Seeds> turned {};
    for (int index = 0; index < Seeds; index++) {
        constexpr float OverTheCap = 1.05f;
        const auto seed = static_cast<std::uint32_t>(index + 1);
        turned[static_cast<std::size_t>(index)] = turnedFor(SomeLeft, seed);
        CHECK(turnedFor(OverTheCap, seed) == 0.0f);
    }

    // A tenth of the turns are quicker and a tenth slower than the plan says.
    std::sort(turned.begin(), turned.end());
    CHECK(std::fabs(turned[Seeds / 2] - (LongTurn - SomeLeft)) < Slack);

    // It rests within 46 degrees of a look 45 down. From 2 up it goes 75 to 100 down in a decision, and the view stops
    // at 89, 44 from the look.
    constexpr int Commands = 30;
    constexpr float RestsWithin = 46.0f;
    constexpr float LongWayDegrees = 50.0f;
    constexpr float FromPitch = -2.0f;
    constexpr float SteepestView = 89.0f;
    constexpr int Few = 3;
    LookStage stage(EvenTurnModel(), CreateHandPlaceRoom());
    const Steadiness sudden { RateBinCount - 1, LongWay, std::tanh(RestsWithin / LongWayDegrees) };
    stage.looks = CreateLooks(LeavesAtOnce, HandPlacePlan(SteadyHand(sudden), LowestPitchBin));
    int steepest = 0;
    for (std::uint32_t seed = 1; seed <= 40; seed++) {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        bot.commandSeconds = DecisionSeconds;
        bot.players[0].origin.x = BorderX;
        bot.players[0].view_angles.x = FromPitch;
        for (int index = 0; index < Commands; index++) {
            bot.players[0].armor = bot.players[0].view_angles.x == FromPitch ? FullArmor : 0.0f;
            bot.Command();
            CHECK(bot.pitchSpeed >= 0.0f);
        }

        steepest += bot.players[0].view_angles.x == SteepestView ? 1 : 0;
    }

    CHECK(steepest >= Few);
}

// Once an enemy is in sight, or the host turned the view, nothing is left of how the hand's speed rose and fell
// within a decision: until the next decision the view turns evenly.
void TestHandEndsEvenly() {
    constexpr int HandCommands = 51;
    constexpr int Commands = 60;
    // Of the yaw: the pitch ends at straight up and down.
    constexpr float SameSpeed = 1.0f;
    LookPlan plan;
    plan.hand = true;
    // Turns always.
    plan.rates = TellingHand(HandSizeInput, -1.0f);
    LookStage stage;
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever), plan);
    int compared = 0;
    for (std::uint32_t seed = 1; seed <= 20; seed++) {
        LookingBot fighter(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        LookingBot turned(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        for (std::uint32_t index = 0; index < HandCommands + seed % 3; index++) {
            fighter.Command();
            turned.Command();
        }

        CHECK(fighter.yawSpeed > 0.0f && fighter.Looks());
        fighter.players.push_back(
            Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND));
        for (int index = 0; index < Commands; index++) {
            const std::uint32_t decisions = bb_bot_decisions(fighter.bot);
            const bool fought = !fighter.Looks();
            const float speed = fighter.yawSpeed;
            fighter.Command();
            CHECK(!fought || bb_bot_decisions(fighter.bot) != decisions
                || std::fabs(fighter.yawSpeed - speed) < SameSpeed);
        }

        CHECK(!fighter.Looks());
        bb_bot_overrule(turned.bot, BB_PART_VIEW);
        const std::uint32_t decisions = bb_bot_decisions(turned.bot);
        turned.Command();
        const float speed = turned.yawSpeed;
        while (bb_bot_decisions(turned.bot) == decisions) {
            turned.Command();
            if (bb_bot_decisions(turned.bot) == decisions) {
                CHECK(std::fabs(turned.yawSpeed - speed) < SameSpeed);
                compared++;
            }
        }
    }

    CHECK(compared > 0);
}

// A look where the bot runs stays there as the bot turns another way: a bot that runs where it looks would else
// turn round and round.
void TestLooksOwnWay() {
    constexpr float FirstDegrees = 60.0f;
    constexpr float DegreesPerCommand = 0.3f;
    constexpr int TurnCommands = 100;
    constexpr int Commands = 100;
    LookStage stage;
    stage.looks = CreatePlaceLooks(LookVelocity);
    LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
    const auto runTo = [&bot](float degrees) {
        const float radians = degrees * 3.14159265f / 180.0f;
        bot.players[0].velocity = bb_vec3 { RunSpeed * std::cos(radians), RunSpeed * std::sin(radians), 0.0f };
        bot.Command();
    };
    bot.players[0].armor = FullArmor;
    for (int index = 0; index < TurnCommands; index++) {
        runTo(FirstDegrees);
        bot.players[0].armor = bot.yawSpeed != 0.0f ? 0.0f : bot.players[0].armor;
    }

    CHECK(Near(bot.players[0].view_angles.y, FirstDegrees, 8.0f));
    for (int index = 0; index < Commands; index++) {
        runTo(FirstDegrees + static_cast<float>(index) * DegreesPerCommand);
        CHECK(bot.yawSpeed == 0.0f);
    }
}

// Places are stored per area, so they jump as a bot walks into the next one. A view on such a place
// stays where it was rather than jump along, or go back to it later.
void TestLooksBorder() {
    constexpr float Distance = 600.0f;
    constexpr float Before = 40.0f;
    constexpr float FromX = BorderX - 120.0f;
    constexpr int StandingCommands = 100;
    // Long enough for the place that jumps to the right to pass the direction the view was left in.
    constexpr int Commands = 120;
    // The place passes by at 13 to 15 degrees a second. Followed over the border the view turned at 210,
    // and back at 50.
    constexpr float FastestDegrees = 25.0f;
    constexpr float LeastTurned = 3.0f;
    for (const float jump : { 6.0f, -6.0f }) {
        LookStage stage(EvenTurnModel(), CreateBorderRoom(Distance, Before, Before + jump));
        stage.looks = CreatePlaceLooks(LookThreat);
        for (std::uint32_t seed = 1; seed <= 10; seed++) {
            LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
            bot.players[0].origin.x = FromX;
            bot.players[0].armor = FullArmor;
            for (int index = 0; index < StandingCommands; index++) {
                bot.Command();
                bot.players[0].armor = bot.yawSpeed != 0.0f ? 0.0f : bot.players[0].armor;
            }

            CHECK(bot.yawSpeed == 0.0f);
            float turned = 0.0f;
            for (int index = 0; index < Commands; index++) {
                Walk(bot);
                CHECK(bot.yawSpeed >= 0.0f && bot.yawSpeed < FastestDegrees);
                turned += bot.yawSpeed * LookingBot::CommandSeconds;
            }

            CHECK(bot.players[0].origin.x > BorderX && turned > LeastTurned);
        }
    }
}

// A bot that was hurt or saw an enemy just before it died has a look from its first decision in the next life.
void TestLooksForget() {
    LookStage stage;
    stage.looks = CreateLooks(static_cast<float>(LookLogRateNever));
    LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER);
    bot.Command();
    bb_bot_hurt(bot.bot, 0);
    bb_bot_forget(bot.bot);
    bot.Command();
    CHECK(bot.Looks());
    bot.players.push_back(Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND));
    constexpr int Few = 5;
    for (int index = 0; index < Few; index++) {
        bot.Command();
    }

    CHECK(!bot.Looks());
    bot.players.pop_back();
    bb_bot_forget(bot.bot);
    bot.Command();
    CHECK(bot.Looks());
}

// Half of the bots look in the public style, and each keeps its own.
void TestLookStyles() {
    constexpr float AtOnce = 4.0f;
    constexpr std::uint32_t Bots = 200;
    static constexpr int Commands = 100;
    LookStage stage;
    LookPlan onlyPublic;
    onlyPublic.leaveInput = PublicInput;
    stage.looks = CreateLooks(AtOnce, onlyPublic);
    std::uint32_t publicBots = 0;
    for (std::uint32_t seed = 1; seed <= Bots; seed++) {
        LookingBot bot(stage.world, stage.model, stage.looks, BB_LOOKS_STEER, seed);
        const auto turns = [&bot]() {
            const float before = bot.players[0].view_angles.x;
            for (int index = 0; index < Commands; index++) {
                bot.Command();
            }

            return bot.players[0].view_angles.x != before;
        };
        const bool turned = turns();
        publicBots += turned ? 1 : 0;
        bb_bot_forget(bot.bot);
        bot.players[0].view_angles.x = 0.0f;
        CHECK(turns() == turned);
    }

    CHECK(publicBots > Bots * 2 / 5 && publicBots < Bots * 3 / 5);
}

bool SamePlace(const bb_vec3 &left, const bb_vec3 &right) {
    return left.x == right.x && left.y == right.y && left.z == right.z;
}

// What a bot's rules add to its model's odds in every decision, with the onset servers
// use: a bot that sees nobody starts to act less often. Without a reaction they turn on
// what stands in a clear line, wherever the bot looks, as they always have; with one on whom it
// has noticed, and a pending enemy leaves no trace in what it sees or draws.
void TestReactionOdds(const std::string &directory) {
    constexpr float LooseAimFireOnset = 0.45f;
    constexpr float QuietPitchMove = 0.85f;
    constexpr float QuietFastPitch = 0.6f;
    constexpr float QuietFastRate = 110.0f;
    constexpr float Tolerance = 0.001f;
    // What the rules know of enemies.
    enum class About {
        Nobody,
        Sees,
        Lost,
    };
    struct Spell {
        bb_vec3 enemy;
        int decisions;
        About today;
    };
    // The crosshair is on the enemy in view and stays where it was, so no rule turns it.
    constexpr int Short = 5;
    constexpr Spell Spells[] = {
        { EnemyHidden, Short, About::Nobody },
        { EnemyBehind, Short, About::Sees },
        { EnemyHidden, Short, About::Nobody },
        { EnemyInView, ReactionDecisions + Short, About::Sees },
        { EnemyHidden, Short, About::Lost },
    };
    // Below 1, so that starting to turn or to press a key has other odds with an enemy in sight.
    constexpr float Onset = 0.6f;
    // The constant model turns, runs and fires, and holds its pitch and the keys to the side still.
    const auto expected = [&](About about) {
        std::vector<float> offsets(OutputCount, 0.0f);
        const float start = about == About::Sees ? 0.0f : std::log(Onset);
        offsets[OutputSide + MoveNone - 1] = start;
        offsets[OutputSide + MoveNone + 1] = start;
        for (int bin = 0; bin < RateBinCount; bin++) {
            float low = 0.0f;
            float high = 0.0f;
            RateBinRange(bin, low, high);
            const bool fast = std::min(std::fabs(low), std::fabs(high)) >= QuietFastRate;
            const float quiet = std::log(QuietPitchMove) + (fast ? std::log(QuietFastPitch) : 0.0f);
            offsets[static_cast<std::size_t>(OutputPitch + bin)] =
                bin == RateZeroBin ? 0.0f : start + (about == About::Nobody ? quiet : 0.0f);
        }

        return offsets;
    };

    const std::string path = directory + "/features_reaction.bbroll";
    // The records of a bot through all spells; without an enemy it plays them alone.
    const auto play = [&](float reaction, bool enemy) {
        {
            Shooter shooter(reaction, Onset, path);
            for (const Spell &spell : Spells) {
                for (int decision = 0; decision < spell.decisions; decision++) {
                    shooter.Fires(enemy ? SceneWith(spell.enemy) : SceneWithout());
                }
            }
        }

        std::vector<std::vector<std::uint8_t>> records;
        const std::vector<std::uint8_t> file = ReadFile(path);
        std::remove(path.c_str());
        for (std::size_t start = RolloutHeaderBytes; start + RolloutRecordBytes <= file.size();
             start += RolloutRecordBytes) {
            const auto first = file.begin() + static_cast<std::ptrdiff_t>(start);
            records.emplace_back(first, first + static_cast<std::ptrdiff_t>(RolloutRecordBytes));
        }

        return records;
    };

    // The index-th of the features, or after them of the offsets, of a record.
    const auto value = [](const std::vector<std::uint8_t> &record, int index) {
        std::uint16_t half = 0;
        const std::size_t end = static_cast<std::size_t>(FeatureCount + OutputCount - index) * sizeof(half);
        std::memcpy(&half, &record[record.size() - end], sizeof(half));
        return HalfToFloat(half);
    };
    const int present = PlayerOffset + PlayerPresentFeature;
    const int visible = PlayerOffset + PlayerVisibleFeature;
    const int inView = PlayerOffset + PlayerInViewFeature;

    const std::vector<std::vector<std::uint8_t>> alone = play(Reaction, false);
    for (const float reaction : { 0.0f, Reaction }) {
        const std::vector<std::vector<std::uint8_t>> records = play(reaction, true);
        std::size_t index = 0;
        // Until something differs a bot is the one that is alone, to the last bit.
        bool apart = false;
        for (const Spell &spell : Spells) {
            for (int decision = 0; decision < spell.decisions; decision++, index++) {
                About about = spell.today;
                const bool faces = SamePlace(spell.enemy, EnemyInView);
                if (reaction > 0.0f && about == About::Sees && (!faces || decision < ReactionDecisions)) {
                    about = About::Nobody;
                }

                apart = apart || about != About::Nobody;
                CHECK(index < records.size() && index < alone.size());
                if (index >= records.size() || index >= alone.size()) {
                    return;
                }

                const std::vector<std::uint8_t> &record = records[index];
                CHECK((record == alone[index]) == !apart);
                CHECK(value(record, present) == (about == About::Nobody ? 0.0f : 1.0f));
                CHECK(value(record, visible) == (about == About::Sees ? 1.0f : 0.0f));
                CHECK(value(record, inView) == (about == About::Sees && faces ? 1.0f : 0.0f));
                // The first decision continues none.
                std::vector<float> offsets = expected(about);
                // It opens fire less often on one off its crosshair, and held its fire before.
                if (about == About::Sees && !faces && decision == 0) {
                    offsets[OutputButtons + ActionAttack] = std::log(LooseAimFireOnset);
                }

                for (int output = 0; index > 0 && output < OutputCount; output++) {
                    CHECK(Near(value(record, FeatureCount + output), offsets[static_cast<std::size_t>(output)],
                        Tolerance));
                }
            }
        }

        CHECK(apart && index == records.size());
    }
}

// A reaction told while the bot plays holds at once. What the bot noticed stays
// noticed, and the time an enemy was in sight before counts.
void TestReactionWhilePlaying() {
    Shooter shooter(0.0f);
    CHECK(shooter.Fires(SceneWith(EnemyInView)));
    CHECK(shooter.SetReaction(Reaction) == BB_OK);
    for (int decision = 0; decision < ReactionDecisions; decision++) {
        CHECK(shooter.Fires(SceneWith(EnemyInView)) && shooter.Sees());
    }

    // The next enemy takes its time, unless the reaction is cut short.
    bb_bot_forget(shooter.bot);
    CHECK(shooter.SetReaction(1.0f) == BB_OK);
    CHECK(shooter.DecisionsHeld(GlimpseDecisions) == GlimpseDecisions);
    CHECK(shooter.SetReaction(2.0f) == BB_INVALID_ARGUMENT);
    CHECK(shooter.DecisionsHeld(1) == 1);
    CHECK(shooter.SetReaction(Reaction) == BB_OK);
    CHECK(shooter.DecisionsHeld() == ReactionDecisions - (GlimpseDecisions + 1));

    // One seen through the back of the head was not noticed.
    Shooter turned(0.0f);
    constexpr float Ahead = 0.0f;
    turned.Fires(SceneWith(EnemyBehind), Ahead);
    CHECK(turned.Sees());
    CHECK(turned.SetReaction(Reaction) == BB_OK);
    turned.Fires(SceneWith(EnemyBehind), Ahead);
    CHECK(!turned.Sees());
}

// Whether known holds just this enemy. noticedTime below 0 stands for never.
bool KnowsJust(const std::vector<bb_known_enemy> &known, bool noticed, bool pending, float noticedTime,
    const bb_vec3 &position) {
    return known.size() == 1 && known[0].entity_index == EnemyEntity && known[0].noticed == (noticed ? 1 : 0)
        && known[0].pending == (pending ? 1 : 0) && SamePlace(known[0].position, position)
        && (noticedTime < 0.0f ? known[0].noticed_time < 0.0f : known[0].noticed_time == noticedTime);
}

void TestKnownEnemies() {
    constexpr float Never = -1.0f;
    constexpr bb_vec3 Nowhere = {};
    constexpr int MemoryDecisions = 160;    // 5 s
    Shooter shooter(Reaction);
    CHECK(shooter.Known().empty());
    shooter.Fires(SceneWith(EnemyHidden));
    CHECK(shooter.Known().empty());

    // New to the bot: it tells who, not where.
    for (int decision = 0; decision < ReactionDecisions; decision++) {
        shooter.Fires(SceneWith(EnemyInView));
        CHECK(KnowsJust(shooter.Known(), false, true, Never, Nowhere));
    }

    // Noticed, then lost, then pending elsewhere, and noticed there.
    shooter.Fires(SceneWith(EnemyInView));
    CHECK(KnowsJust(shooter.Known(), true, false, shooter.time, EnemyInView));
    shooter.Fires(SceneWith(EnemyInView));
    const float lastNoticed = shooter.time;
    CHECK(KnowsJust(shooter.Known(), true, false, lastNoticed, EnemyInView));
    constexpr int HiddenDecisions = 64;
    for (int decision = 0; decision < HiddenDecisions; decision++) {
        shooter.Fires(SceneWith(EnemyHidden));
        CHECK(KnowsJust(shooter.Known(), false, false, lastNoticed, EnemyInView));
    }

    constexpr float Ahead = 0.0f;
    for (int decision = 0; decision < ReactionDecisions; decision++) {
        shooter.Fires(SceneWith(EnemyAcross), Ahead);
        CHECK(KnowsJust(shooter.Known(), false, true, lastNoticed, EnemyInView));
    }

    shooter.Fires(SceneWith(EnemyAcross), Ahead);
    CHECK(KnowsJust(shooter.Known(), true, false, shooter.time, EnemyAcross));

    // With less room than enemies only that much is written, and none without any.
    std::vector<bb_player_state> both = SceneWith(EnemyAcross);
    both.push_back(SceneWith(EnemyInView, EnemyEntity + 1).back());
    shooter.Fires(both, Ahead);
    constexpr int Untouched = 77;
    bb_known_enemy written[2] = {};
    written[0].entity_index = Untouched;
    written[1].entity_index = Untouched;
    CHECK(bb_bot_known_enemies(shooter.bot, nullptr, 0) == 2);
    CHECK(bb_bot_known_enemies(shooter.bot, nullptr, 2) == 2);
    CHECK(bb_bot_known_enemies(shooter.bot, written, 0) == 2);
    CHECK(written[0].entity_index == Untouched);
    CHECK(bb_bot_known_enemies(shooter.bot, written, 1) == 2);
    CHECK(written[0].entity_index == EnemyEntity && written[0].noticed == 1);
    CHECK(written[1].entity_index == Untouched);
    CHECK(bb_bot_known_enemies(shooter.bot, written, 2) == 2);
    CHECK(written[1].entity_index == EnemyEntity + 1 && written[1].pending == 1);

    // One that is gone is known like one out of sight, for 5 seconds.
    shooter.Fires(SceneWith(EnemyAcross), Ahead);
    const float lastThere = shooter.time;
    for (int decision = 0; decision < MemoryDecisions; decision++) {
        shooter.Fires(SceneWithout(), Ahead);
        CHECK(KnowsJust(shooter.Known(), false, false, lastThere, EnemyAcross));
    }

    shooter.Fires(SceneWithout(), Ahead);
    CHECK(shooter.Known().empty());

    // One that is dead is not known, and new when it lives again.
    CHECK(shooter.DecisionsHeld() == ReactionDecisions);
    std::vector<bb_player_state> dead = SceneWith(EnemyInView);
    dead.back().flags = 0;
    shooter.Fires(dead);
    CHECK(shooter.Known().empty());
    shooter.Fires(SceneWith(EnemyInView));
    CHECK(KnowsJust(shooter.Known(), false, true, Never, Nowhere));

    // A bot that forgets or is dead knows nobody.
    bb_bot_forget(shooter.bot);
    CHECK(shooter.Known().empty());
    shooter.Fires(SceneWith(EnemyInView));
    CHECK(shooter.Known().size() == 1);
    std::vector<bb_player_state> selfDead = SceneWith(EnemyInView);
    selfDead[0].flags = 0;
    shooter.Fires(selfDead);
    CHECK(shooter.Known().empty());

    // Without a reaction nobody is ever pending. One seen through the back of the
    // head is not noticed and not known; one seen before is where it was then.
    Shooter today(0.0f);
    today.Fires(SceneWith(EnemyBehind), Ahead);
    CHECK(today.Sees() && today.Known().empty());
    today.Fires(SceneWith(EnemyInView));
    CHECK(KnowsJust(today.Known(), true, false, today.time, EnemyInView));
    const float seenAhead = today.time;
    today.Fires(SceneWith(EnemyBehind), Ahead);
    CHECK(today.Sees() && KnowsJust(today.Known(), false, false, seenAhead, EnemyInView));

    // One a teammate called out is known in the middle of the area named, without having been
    // noticed, and called out after it was noticed still tells when that was.
    World world("room");
    CHECK(LoadRoom(world));
    Watcher watcher(world, Reaction);
    const auto calledOut = [&]() {
        return std::vector<Callout> { { EnemyEntity, Vec3(-EnemyX, 0.0f, 0.0f), watcher.time + DecisionSeconds } };
    };
    const Vec3 center = world.Navigation().Areas()[static_cast<std::size_t>(world.AreaFor(
        Vec3(-EnemyX, 0.0f, 0.0f)))].center;
    const bb_vec3 middle = { center.x, center.y, center.z + PlayerZ };
    std::vector<Callout> callouts = calledOut();
    watcher.See(SceneWith(EnemyHidden), &callouts);
    CHECK(KnowsJust(watcher.Known(), false, false, Never, middle));
    CHECK(watcher.DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
    const float noticed = watcher.time;
    for (int decision = 0; decision < HiddenDecisions; decision++) {
        callouts = calledOut();
        watcher.See(SceneWith(EnemyHidden), &callouts);
    }

    CHECK(KnowsJust(watcher.Known(), false, false, noticed, middle));

    // Nobody to ask.
    CHECK(bb_bot_known_enemies(nullptr, written, 2) == 0);
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_PASSTHROUGH;
    desc.skill.reaction = Reaction;
    bb_bot *follower = nullptr;
    CHECK(bb_bot_create(shooter.world, &desc, &follower) == BB_OK);
    const std::vector<bb_player_state> players = SceneWith(EnemyInView);
    const bb_snapshot snapshot = Snapshot(shooter.time, players);
    bb_command command {};
    CHECK(bb_bot_think(follower, &snapshot, &command) == BB_OK);
    CHECK(bb_bot_known_enemies(follower, written, 2) == 0);
    bb_bot_destroy(follower);
}

// A file of places with a single cell, where people look everywhere alike.
std::vector<std::uint8_t> OnePlaceFile(std::uint32_t mapCrc) {
    constexpr char Magic[8] = { 'B', 'B', 'P', 'L', 'A', 'C', 'E', 'S' };
    std::vector<std::uint8_t> file(Magic, Magic + sizeof(Magic));
    for (const std::uint32_t value : { PlaceFileVersion, mapCrc, 1u, static_cast<std::uint32_t>(PlaceTeams * PlaceRows),
             static_cast<std::uint32_t>(PlaceBins), static_cast<std::uint32_t>(PlaceCellUnits),
             static_cast<std::uint32_t>(PlaceCellHeight), 0u, 0u, 0u, 1u, 1u, 1u, 0u, 0u }) {
        botbrain_fixture::PutS32(file, static_cast<std::int32_t>(value));
    }

    file.resize(file.size() + PlaceCellBytes, 1);
    return file;
}

// A coordinator file: one layer of zeros, every region as likely.
std::vector<std::uint8_t> TeamModelFile(std::uint32_t featureVersion = TeamFeatureVersion) {
    constexpr char Magic[8] = { 'B', 'B', 'T', 'E', 'A', 'M', '\0', '\0' };
    constexpr std::uint32_t Layers = 1;
    constexpr std::uint32_t Inputs = TeamInputFeatures;
    std::vector<std::uint8_t> file(Magic, Magic + sizeof(Magic));
    for (const std::uint32_t value : { TeamModelFileVersion, static_cast<std::uint32_t>(TeamModelHeaderBytes),
             featureVersion, static_cast<std::uint32_t>(TeamGlobalFeatures),
             static_cast<std::uint32_t>(TeamRegionFeatures), Layers }) {
        botbrain_fixture::PutS32(file, static_cast<std::int32_t>(value));
    }

    botbrain_fixture::PutF32(file, TeamStaySeconds);
    botbrain_fixture::PutF32(file, TeamDecisionSeconds);
    file.resize(TeamModelHeaderBytes, 0);
    for (std::uint32_t index = 0; index < 2 * Inputs; index++) {
        botbrain_fixture::PutF32(file, 0.0f);
    }

    botbrain_fixture::PutS32(file, static_cast<std::int32_t>(Inputs));
    botbrain_fixture::PutS32(file, 1);
    for (std::uint32_t index = 0; index < Inputs + 1; index++) {
        botbrain_fixture::PutF32(file, 0.0f);
    }

    return file;
}

// The coordinator's network too gives the plain sums to the last bit.
void TestTeamHiddenLayers() {
    constexpr std::size_t LayerCountOffset = 28;
    constexpr std::uint64_t Seed = 13;
    constexpr std::uint32_t Layers = 2;
    constexpr int Regions = 3;
    Random random(Seed);
    for (const std::uint32_t width : LayerSizes) {
        const PlainLayer hidden(random, TeamInputFeatures, width);
        const PlainLayer last(random, width, 1);
        const std::vector<float> mean = RandomValues(random, TeamInputFeatures, false);
        const std::vector<float> scale = RandomValues(random, TeamInputFeatures, true);
        std::vector<std::uint8_t> file = TeamModelFile();
        file.resize(TeamModelHeaderBytes);
        std::memcpy(file.data() + LayerCountOffset, &Layers, sizeof(Layers));
        for (const std::vector<float> &values : { mean, scale }) {
            for (const float value : values) {
                botbrain_fixture::PutF32(file, value);
            }
        }

        hidden.Append(file);
        last.Append(file);
        TeamModel model;
        std::string error;
        CHECK(model.Load(file.data(), file.size(), error));

        const std::vector<float> global = RandomValues(random, TeamGlobalFeatures, true);
        const std::vector<float> regions = RandomValues(random, static_cast<std::size_t>(Regions) * TeamRegionFeatures,
            true);
        std::vector<float> logits(Regions);
        model.Evaluate(global.data(), regions.data(), Regions, logits.data());

        std::vector<float> shared = hidden.bias;
        for (std::size_t output = 0; output < shared.size(); output++) {
            for (std::size_t input = 0; input < global.size(); input++) {
                shared[output] += hidden.rows[output * TeamInputFeatures + input] * (global[input] - mean[input])
                    * scale[input];
            }
        }

        std::vector<float> expected;
        for (std::size_t region = 0; region < logits.size(); region++) {
            std::vector<float> values(TeamRegionFeatures);
            for (std::size_t index = 0; index < values.size(); index++) {
                const std::size_t input = TeamGlobalFeatures + index;
                values[index] = (regions[region * TeamRegionFeatures + index] - mean[input]) * scale[input];
            }

            values = hidden.Sums(values, TeamGlobalFeatures, shared);
            Rectify(values);
            expected.push_back(last.Sums(values, 0, last.bias).front());
        }

        CHECK(SameBits(logits, expected));
    }
}

void TestTeam() {
    World world("room");
    CHECK(LoadRoom(world));
    CHECK(world.RegionCount() == 1);

    // Coordinator files must have this build's features; they fit any map.
    std::string error;
    TeamModel model;
    const std::vector<std::uint8_t> file = TeamModelFile();
    CHECK(model.Load(file.data(), file.size(), error));
    TeamModel refused;
    const std::vector<std::uint8_t> stale = TeamModelFile(TeamFeatureVersion + 1);
    CHECK(!refused.Load(stale.data(), stale.size(), error));
    const std::vector<std::uint8_t> cut(file.begin(), file.end() - sizeof(float));
    CHECK(!refused.Load(cut.data(), cut.size(), error));
    CHECK(!refused.Loaded());

    // A terrorist looking along +x at a counter-terrorist, the pillar out of
    // the way, and a teammate behind it.
    constexpr float Lane = 300.0f;
    constexpr float Apart = 200.0f;
    constexpr int TeammateEntity = SelfEntity + 2;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -Apart, Lane, BB_PLAYER_ALIVE),
        Player(SelfEntity + 1, BB_TEAM_CT, Apart, Lane, BB_PLAYER_ALIVE),
        Player(TeammateEntity, BB_TEAM_TERRORIST, -Apart, -Lane, BB_PLAYER_ALIVE) };
    const auto count = static_cast<std::uint32_t>(players.size());

    // A round starts when its timer is set back, as spectators see it.
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    TeamMemory memory(BB_TEAM_TERRORIST);
    bb_round_state round {};
    round.time_remaining = FreezeLeft;
    memory.Update(world, players.data(), count, round, 1.0f);
    CHECK(!memory.RoundLive());
    round.time_remaining = RoundLeft;
    memory.Update(world, players.data(), count, round, 2.0f);
    CHECK(memory.RoundLive());
    CHECK(memory.RoundStart() == 2.0f);

    // What one player sees the whole team knows; teammates already sent
    // somewhere count where they were sent.
    // In the room's one region, things in it weigh fully, and as near as
    // their walk to it.
    std::vector<float> global(TeamGlobalFeatures);
    std::vector<float> values(TeamRegionFeatures);
    std::vector<int> assigned = { -1, -1, 0 };
    memory.Describe(world, players.data(), count, 0, assigned.data(), 2.0f, global.data(), values.data());
    CHECK(global[0] == 1.0f);
    CHECK(global[static_cast<std::size_t>(TeamRoundFeatures + 5)] == 1.0f);   // a rifle
    CHECK(values[TeamRegionSelf] == 1.0f);
    CHECK(values[TeamRegionDistance] == 0.0f);
    CHECK(Near(values[TeamRegionEnemies], 1.0f));
    CHECK(Near(values[TeamRegionTeammates], 0.2f));
    CHECK(Near(values[TeamRegionAssigned], 0.2f));
    CHECK(Near(values[TeamRegionEnemiesNear], 1.0f));
    CHECK(Near(values[TeamRegionTeammatesNear], 0.2f));

    // Looking away, the sighting fades: by a factor of e in ten seconds.
    constexpr float LaterSeconds = 10.0f;
    players[0].view_angles.y = 180.0f;
    memory.Update(world, players.data(), count, round, 2.0f + LaterSeconds);
    memory.Describe(world, players.data(), count, 0, assigned.data(), 2.0f + LaterSeconds, global.data(),
        values.data());
    CHECK(Near(values[TeamRegionEnemies], std::exp(-1.0f)));

    // The last enemy dies: the team notes where, and the round is over.
    players[1].flags = 0;
    memory.Update(world, players.data(), count, round, 13.0f);
    CHECK(!memory.RoundLive());
    memory.Describe(world, players.data(), count, 0, assigned.data(), 13.0f, global.data(), values.data());
    CHECK(Near(values[TeamRegionEnemyDeaths], 1.0f));
    CHECK(values[TeamRegionEnemies] == 0.0f);

    // The coordinator sends its own team's live players, and only in a live
    // round: bots where it draws, people where they likely head. With one
    // region, even a bot's spawn's region is the only place to go.
    players[1].flags = BB_PLAYER_ALIVE;
    players[2].flags |= BB_PLAYER_BOT;
    Coordinator coordinator(BB_TEAM_TERRORIST, 1);
    round.time_remaining = FreezeLeft;
    coordinator.Update(world, model, players.data(), count, round, 20.0f);
    CHECK(coordinator.Destination(SelfEntity) == -1);
    round.time_remaining = RoundLeft;
    coordinator.Update(world, model, players.data(), count, round, 21.0f);
    CHECK(coordinator.Destination(SelfEntity) == 0);
    CHECK(coordinator.Destination(TeammateEntity) == 0);
    CHECK(coordinator.Destination(SelfEntity + 1) == -1);
    CHECK(coordinator.Destination(0) == -1);

    bb_coordinator *handle = nullptr;
    CHECK(bb_coordinator_create(nullptr, file.data(), static_cast<std::uint32_t>(file.size()), BB_TEAM_TERRORIST, 0,
              &handle)
        == BB_INVALID_ARGUMENT);
    CHECK(handle == nullptr);
    CHECK(bb_coordinator_destination(nullptr, SelfEntity, nullptr) == -1);
}

// A recording for a replay, FrameSeconds a frame: the recorder looks at a place
// where enemies show up, an enemy steps out from behind the pillar and goes
// back, a teammate falls, the recorder is put elsewhere, and at last he dies and leaves the list of players.
constexpr int ReplaySeenFrame = 53;
constexpr int ReplayHiddenFrame = 100;
constexpr int ReplayTeammateFrame = 300;
constexpr int ReplayFallFrame = 320;
constexpr int ReplayMovedFrame = 340;
constexpr int ReplayDeadFrame = 350;
constexpr int ReplayGoneFrame = 360;
constexpr int ReplayFrames = 370;
constexpr float ReplayStart = 10.0f;
constexpr float DeadSideMove = 123.0f;

bool WriteReplayRecording(const std::string &path, std::uint32_t mapCrc, float viewYaw, std::string &error) {
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    constexpr int AbsentFrame = 10;
    constexpr int LiveFrame = 20;
    constexpr int CommandMsec = 10;
    // Farther than a player gets in a frame.
    constexpr float MovedDistance = 100.0f;
    // Farther from the bot than a teammate it need not go to.
    constexpr float TeammateX = -150.0f;
    SnapshotFileHeader header;
    header.mapName = "room";
    header.gameDirectory = "cstrike";
    header.recorderEntity = SelfEntity;
    header.maxClients = 2;
    header.mapCrc = mapCrc;
    SnapshotWriter writer;
    if (!writer.Open(path, header, error)) {
        return false;
    }

    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    for (int frame = 0; frame < ReplayFrames; frame++) {
        std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, Alive) };
        players[0].view_angles.y = viewYaw;
        if (frame >= ReplayMovedFrame) {
            players[0].origin.x += MovedDistance;
        }

        if (frame >= ReplayDeadFrame) {
            players[0].flags = 0;
        }

        // As the round starts the enemy is out of the recorder's potential sight.
        const bool seen = frame >= ReplaySeenFrame && frame < ReplayHiddenFrame;
        if (frame < AbsentFrame || frame >= ReplaySeenFrame) {
            players.push_back(Player(EnemyEntity, BB_TEAM_CT, seen ? EnemyX : -EnemyX, 0.0f, Alive));
        }

        if (frame >= ReplayTeammateFrame) {
            players.push_back(Player(EnemyEntity + 1, BB_TEAM_TERRORIST, TeammateX, 0.0f,
                frame < ReplayFallFrame ? Alive : 0u));
        }

        bb_snapshot snapshot = Snapshot(ReplayStart + static_cast<float>(frame) * FrameSeconds, players);
        snapshot.self = frame < ReplayGoneFrame ? 0 : SnapshotNoSelf;
        snapshot.round.time_remaining = frame < LiveFrame ? FreezeLeft : RoundLeft;
        SnapshotCommands commands;
        commands.hostFrame = static_cast<std::uint32_t>(frame);
        commands.previous.known = true;
        commands.previous.demoTime = snapshot.time;
        commands.previous.command = Command(0.0f, viewYaw, 0.0f, DeadSideMove, InJump);
        commands.previous.command.msec = CommandMsec;
        if (!writer.Write(snapshot, commands, error)) {
            return false;
        }
    }

    return writer.Close(error);
}

bool WriteFile(const std::string &path, const std::vector<std::uint8_t> &bytes) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }

    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return std::fclose(file) == 0 && written;
}

std::vector<std::string> ReadLines(const std::string &path) {
    std::vector<std::string> lines;
    std::string line;
    for (const std::uint8_t letter : ReadFile(path)) {
        if (letter == '\n') {
            lines.push_back(line);
            line.clear();
        } else {
            line.push_back(static_cast<char>(letter));
        }
    }

    // A line cut short counts too.
    if (!line.empty()) {
        lines.push_back(line);
    }

    return lines;
}

// A learned bot in a recorder's place plays the same each time, and what it
// does and looks at is in the file to the last bit.
void TestReplay(const std::string &directory) {
    // The model of a policy finds its coordinator beside it, by name.
    const std::string mapBase = directory + "/room";
    const std::string teamPath = directory + "/coordinator.bbteam";
    const std::string looksPath = directory + "/looks.bbintent";
    const std::string snapshotPath = directory + "/features_replay.bbsnap";
    const std::string firstPath = directory + "/features_replay_1.txt";
    const std::string secondPath = directory + "/features_replay_2.txt";
    World room("room");
    CHECK(LoadRoom(room));
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    cells[0].rate = 4.0f;
    cells[0].places[0].share = 0.5f;
    cells[0].places[0].point = Vec3(-200.0f, 250.0f, 53.0f);
    const std::vector<std::uint8_t> threats = ThreatMap::Serialize(room.MapCrc(), 1, cells);
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    CHECK(WriteFile(mapBase + ".bsp", bsp));
    CHECK(WriteFile(mapBase + ".nav", NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()))));
    CHECK(WriteFile(mapBase + ".bbthreat", threats));
    CHECK(WriteFile(teamPath, TeamModelFile()));

    ReplayInput input;
    input.modelPath = directory + "/features_replay.bbmodel";
    input.snapshotPath = snapshotPath;
    input.mapsDirectory = directory;
    CHECK(WriteFile(input.modelPath, ConstantModel()));
    std::string error;
    CHECK(WriteReplayRecording(snapshotPath, room.MapCrc(), 0.0f, error));
    ReplayStats stats;
    input.rolloutPath = directory + "/features_replay_1.bbroll";
    CHECK(ReplayRecording(input, firstPath, stats, error));
    CHECK(error.empty());
    CHECK(stats.hasThreats && stats.hasCoordinatorModel);
    CHECK(stats.frames == ReplayFrames);
    // The recorder lives for 3.5 s, at 32 decisions a second.
    constexpr int LifeDecisions = 112;
    CHECK(std::abs(static_cast<int>(stats.decisions) - LifeDecisions) <= 1);
    // An enemy is in sight for 0.47 s, then lost for 1.5 s and known after that;
    // before it came there was a place to watch.
    const auto seconds = [](std::uint64_t decisions) { return static_cast<float>(decisions) * DecisionSeconds; };
    constexpr float Tolerance = 0.1f;
    CHECK(Near(seconds(stats.threatPlaces), 0.53f, Tolerance));
    CHECK(Near(seconds(stats.enemiesInSight), 0.47f, Tolerance));
    CHECK(Near(seconds(stats.enemiesLost), 1.5f, Tolerance));
    CHECK(Near(seconds(stats.enemiesKnown), 0.94f, Tolerance));
    CHECK(stats.lookouts > 0 && stats.lookouts <= stats.decisions);
    // The coordinator sends the bot once the round is on, 0.2 s in.
    CHECK(Near(seconds(stats.led), 3.3f, Tolerance));
    CHECK(stats.supports > 0 && stats.rotations == 0);

    // The rollout has a record for every decision. The bot has the onset
    // servers give it, 1: after a decision without a key to the side, pressing
    // one has the odds of the model.
    const std::string firstRollout = input.rolloutPath;
    const std::string secondRollout = directory + "/features_replay_2.bbroll";
    const std::vector<std::uint8_t> rollout = ReadFile(firstRollout);
    CHECK(rollout.size() == RolloutHeaderBytes + stats.decisions * RolloutRecordBytes);
    if (rollout.size() == RolloutHeaderBytes + stats.decisions * RolloutRecordBytes) {
        constexpr std::size_t TemperatureAt = 12;
        constexpr std::size_t FeaturesAt = 24;
        constexpr std::size_t SideKeyAt = FeaturesAt
            + sizeof(std::uint16_t) * (static_cast<std::size_t>(FeatureCount) + OutputSide + MoveNone + 1);
        const auto record = [](std::size_t index) { return RolloutHeaderBytes + index * RolloutRecordBytes; };
        const auto sideKeyOffset = [&](std::size_t index) {
            const std::size_t at = record(index) + SideKeyAt;
            return HalfToFloat(static_cast<std::uint16_t>(rollout[at] | (rollout[at + 1] << 8)));
        };
        constexpr std::size_t SeenDecision = 24;
        CHECK(F32(rollout, record(1) + TemperatureAt) == 1.0f);
        CHECK(sideKeyOffset(1) == 0.0f);
        CHECK(sideKeyOffset(SeenDecision) == 0.0f);
    }

    // The same again gives the same files, another seed other ones.
    ReplayStats again;
    input.rolloutPath = secondRollout;
    CHECK(ReplayRecording(input, secondPath, again, error));
    const std::vector<std::uint8_t> first = ReadFile(firstPath);
    CHECK(!first.empty() && first == ReadFile(secondPath));
    CHECK(rollout == ReadFile(secondRollout));
    CHECK(again.decisions == stats.decisions && again.lookouts == stats.lookouts);
    input.seed = 2;
    CHECK(ReplayRecording(input, secondPath, again, error));
    CHECK(first != ReadFile(secondPath));
    CHECK(rollout != ReadFile(secondRollout));
    input.seed = ReplayInput().seed;

    // A rollout that cannot be written leaves nothing, and recording one
    // changes nothing of what the bot does.
    input.rolloutPath = directory + "/missing/features_replay.bbroll";
    CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
    CHECK(ReadFile(secondPath).empty());
    input.rolloutPath.clear();
    CHECK(ReplayRecording(input, secondPath, again, error));
    CHECK(first == ReadFile(secondPath));

    // One line a frame. The dead run the recorder's command, field by field:
    // the angles, the moves, the buttons, the impulse and the milliseconds. A
    // frame without the recorder has none.
    const std::vector<std::string> lines = ReadLines(firstPath);
    CHECK(lines.size() == ReplayFrames);
    if (lines.size() == ReplayFrames) {
        constexpr int UpdateFrames = 11;
        const std::string dead =
            " - 00000000 00000000 00000000 00000000 42f60000 00000000 0002 00 0a look - support - rotate -";
        CHECK(lines[0].compare(0, 13, "0 41200000 d ") == 0);
        CHECK(lines[1].compare(0, 2, "1 ") == 0 && lines[1].find(" - ") != std::string::npos);
        CHECK(lines[ReplayDeadFrame].size() > dead.size()
            && lines[ReplayDeadFrame].substr(lines[ReplayDeadFrame].size() - dead.size()) == dead);
        // Put elsewhere it starts afresh: it decides again 0.02 s after a decision.
        CHECK(lines[ReplayMovedFrame - 2].find(" d ") != std::string::npos);
        CHECK(lines[ReplayMovedFrame].find(" d ") != std::string::npos);
        const std::string gone = " - none look - support - rotate -";
        CHECK(lines[ReplayGoneFrame].size() > gone.size()
            && lines[ReplayGoneFrame].substr(lines[ReplayGoneFrame].size() - gone.size()) == gone);

        // The coordinator sends the bot to where its teammate fell.
        const std::string fallen = " support c3160000 00000000 00000000 rotate -";
        CHECK(lines[ReplayFallFrame - 1].find(" support - ") != std::string::npos);
        CHECK(lines[ReplayFallFrame + UpdateFrames - 1].find(fallen) != std::string::npos);

        // The lookout hears of the enemy from the coordinator, which takes
        // note of it every tenth of a second: not yet as it comes, but soon.
        const std::string enemyHead = " look c3480000 00000000 42540000";
        CHECK(lines[ReplaySeenFrame].find(enemyHead) == std::string::npos);
        CHECK(lines[ReplaySeenFrame + UpdateFrames].find(enemyHead) != std::string::npos);
    }

    // A view the least bit aside changes the file.
    CHECK(WriteReplayRecording(snapshotPath, room.MapCrc(), 1.0e-6f, error));
    CHECK(ReplayRecording(input, secondPath, again, error));
    CHECK(first != ReadFile(secondPath));

    // Looks beside the policy steer the view, as on servers; a broken file of them is refused.
    CHECK(!stats.hasLooks);
    const IntentTurnLaw law(static_cast<std::size_t>(LookTurnBinCount) + 2, 0.1f);
    const IntentNetwork still = ConstantIntent(std::vector<float>(IntentOutputCount, 0.0f));
    CHECK(WriteReplayRecording(snapshotPath, room.MapCrc(), 0.0f, error));
    CHECK(WriteFile(looksPath, IntentFile(law, still, still)));
    CHECK(ReplayRecording(input, secondPath, again, error));
    CHECK(again.hasLooks && first != ReadFile(secondPath));
    CHECK(WriteFile(looksPath, std::vector<std::uint8_t>(8, 0)));
    CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
    std::remove(looksPath.c_str());

    // Without threats and a coordinator's model it plays on and says so.
    std::remove((mapBase + ".bbthreat").c_str());
    std::remove(teamPath.c_str());
    CHECK(ReplayRecording(input, secondPath, again, error));
    CHECK(!again.hasThreats && !again.hasCoordinatorModel);
    CHECK(again.threatPlaces == 0 && again.led == 0 && again.enemiesInSight == stats.enemiesInSight);

    // Damaged ones, another version of the map and a missing model are
    // refused, and leave no file. Nor does a recording cut short.
    const std::vector<std::uint8_t> garbage(8, 0);
    std::vector<std::uint8_t> cut = ReadFile(snapshotPath);
    cut.pop_back();
    CHECK(WriteFile(snapshotPath, cut));
    CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
    CHECK(ReadFile(secondPath).empty());
    CHECK(WriteReplayRecording(snapshotPath, room.MapCrc(), 0.0f, error));
    // Not even one of an earlier replay.
    CHECK(WriteFile(secondPath, garbage));
    CHECK(WriteFile(secondRollout, garbage));
    input.rolloutPath = secondRollout;
    CHECK(WriteFile(mapBase + ".bbthreat", garbage));
    CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
    CHECK(ReadFile(secondPath).empty() && ReadFile(secondRollout).empty());
    std::remove((mapBase + ".bbthreat").c_str());
    // A table of places is nothing to a model that is not told of them, right or wrong.
    CHECK(ReplayRecording(input, secondPath, again, error));
    const std::vector<std::uint8_t> placeless = ReadFile(secondPath);
    for (const std::uint32_t crc : { room.MapCrc(), room.MapCrc() + 1 }) {
        CHECK(WriteFile(mapBase + ".bbplaces", OnePlaceFile(crc)));
        CHECK(ReplayRecording(input, secondPath, again, error) && error.empty());
        CHECK(!again.knowsPlaces && !again.hasPlaces && placeless == ReadFile(secondPath));
    }

    std::remove((mapBase + ".bbplaces").c_str());
    // Where bots stop is told by a file of the map and one beside the policy.
    CHECK(again.stops == 0);
    for (const std::string &stopsPath : { mapBase + ".bbopen", directory + "/stops.bbstops" }) {
        CHECK(WriteFile(stopsPath, garbage));
        CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
        std::remove(stopsPath.c_str());
    }

    CHECK(WriteFile(teamPath, garbage));
    CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
    std::remove(teamPath.c_str());
    CHECK(WriteReplayRecording(snapshotPath, room.MapCrc() + 1, 0.0f, error));
    CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
    std::remove(input.modelPath.c_str());
    CHECK(!ReplayRecording(input, secondPath, again, error) && !error.empty());
    CHECK(ReadFile(secondPath).empty());

    for (const std::string &path : { mapBase + ".bsp", mapBase + ".nav", snapshotPath, firstPath, firstRollout }) {
        std::remove(path.c_str());
    }
}

// A replay whose output or rollout is a file it reads, or the other output, is
// refused before it touches anything.
void TestReplayKeepsInputs(const std::string &parent) {
    namespace fs = std::filesystem;
    const std::string directory = parent + "/features_replay_inputs";
    std::error_code failure;
    fs::remove_all(directory, failure);
    fs::create_directories(directory + "/maps", failure);
    const std::string mapBase = directory + "/maps/room";
    ReplayInput input;
    input.modelPath = directory + "/policy.bbmodel";
    input.snapshotPath = directory + "/match.bbsnap";
    input.mapsDirectory = directory + "/maps";
    const std::string teamPath = directory + "/coordinator.bbteam";
    const std::string looksPath = directory + "/looks.bbintent";
    const std::string textPath = directory + "/result.txt";
    const std::string rolloutPath = directory + "/result.bbroll";
    World room("room");
    CHECK(LoadRoom(room));
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    const IntentTurnLaw law(static_cast<std::size_t>(LookTurnBinCount) + 2, 0.1f);
    const IntentNetwork still = ConstantIntent(std::vector<float>(IntentOutputCount, 0.0f));
    std::string error;
    CHECK(WriteFile(mapBase + ".bsp", bsp));
    CHECK(WriteFile(mapBase + ".nav", NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()))));
    CHECK(WriteFile(mapBase + ".bbthreat", ThreatMap::Serialize(room.MapCrc(), 1, cells)));
    CHECK(WriteFile(mapBase + ".bbplaces", OnePlaceFile(room.MapCrc())));
    CHECK(WriteFile(input.modelPath, ConstantModel()));
    CHECK(WriteFile(teamPath, TeamModelFile()));
    CHECK(WriteFile(looksPath, IntentFile(law, still, still)));
    CHECK(WriteReplayRecording(input.snapshotPath, room.MapCrc(), 0.0f, error));

    const std::vector<std::string> files = { input.modelPath, input.snapshotPath, teamPath, looksPath,
        mapBase + ".bsp", mapBase + ".nav", mapBase + ".bbthreat", mapBase + ".bbplaces" };
    std::vector<std::vector<std::uint8_t>> contents;
    for (const std::string &path : files) {
        contents.push_back(ReadFile(path));
        CHECK(!contents.back().empty());
    }

    // What an earlier replay wrote stays too: this one never started.
    const std::vector<std::uint8_t> earlier(8, 1);
    const auto refused = [&](const std::string &output, const std::string &rollout) {
        CHECK(WriteFile(textPath, earlier));
        CHECK(WriteFile(rolloutPath, earlier));
        input.rolloutPath = rollout;
        ReplayStats stats;
        error.clear();
        const bool untouched = !ReplayRecording(input, output, stats, error) && !error.empty() && stats.frames == 0
            && ReadFile(textPath) == earlier && ReadFile(rolloutPath) == earlier;
        bool kept = true;
        for (std::size_t index = 0; index < files.size(); index++) {
            if (ReadFile(files[index]) != contents[index]) {
                std::fprintf(stderr, "features_tests.cpp: output %s, rollout %s: %s is lost\n", output.c_str(),
                    rollout.c_str(), files[index].c_str());
                kept = false;
                // For the cases after this one; a link may stand in its place.
                std::error_code ignored;
                fs::remove(files[index], ignored);
                CHECK(WriteFile(files[index], contents[index]));
            }
        }

        return untouched && kept;
    };
    for (const std::string &path : files) {
        CHECK(refused(path, ""));
        CHECK(refused(path, rolloutPath));
        CHECK(refused(textPath, path));
        const std::size_t slash = path.find_last_of('/');
        const std::string spelled = path.substr(0, slash) + "/." + path.substr(slash);
        CHECK(refused(spelled, ""));
        CHECK(refused(textPath, fs::absolute(spelled, failure).string()));

        const std::string hard = directory + "/hard";
        fs::create_hard_link(path, hard, failure);
        CHECK(!failure);
        CHECK(refused(hard, ""));
        CHECK(refused(textPath, hard));
        fs::remove(hard, failure);
        const std::string soft = directory + "/soft";
        fs::create_symlink(fs::absolute(path, failure), soft, failure);
        // Windows lets not every account make them.
        if (!failure) {
            CHECK(refused(soft, ""));
            CHECK(refused(textPath, soft));
            fs::remove(soft, failure);
        }
    }

    const std::string upperMap = directory + "/maps/ROOM.BSP";
    if (fs::exists(upperMap, failure)) {
        CHECK(refused(upperMap, ""));
        CHECK(refused(textPath, upperMap));
    }

    CHECK(refused(textPath, textPath));
    CHECK(refused(textPath, directory + "/./result.txt"));

    // A map named by mistake is kept also when no recording can be read to tell which map it is of, or that it is
    // read at all. The other output is an earlier replay's and goes.
    const std::string snapshotPath = input.snapshotPath;
    input.snapshotPath = directory + "/missing.bbsnap";
    ReplayStats stats;
    for (const char *extension : { ".bsp", ".nav", ".bbthreat", ".bbplaces" }) {
        const std::vector<std::uint8_t> before = ReadFile(mapBase + extension);
        CHECK(WriteFile(rolloutPath, earlier));
        input.rolloutPath = rolloutPath;
        CHECK(!ReplayRecording(input, mapBase + extension, stats, error) && !error.empty());
        CHECK(!before.empty() && ReadFile(mapBase + extension) == before);
        CHECK(!fs::exists(rolloutPath, failure));
        CHECK(WriteFile(mapBase + extension, before));
    }

    // An earlier replay's outputs still go when there is no such recording.
    CHECK(WriteFile(textPath, earlier));
    CHECK(WriteFile(rolloutPath, earlier));
    CHECK(!ReplayRecording(input, textPath, stats, error) && !error.empty());
    CHECK(!fs::exists(textPath, failure) && !fs::exists(rolloutPath, failure));

    // Its own names, over those of an earlier replay, are fine.
    input.snapshotPath = snapshotPath;
    CHECK(WriteFile(textPath, earlier));
    CHECK(WriteFile(rolloutPath, earlier));
    CHECK(ReplayRecording(input, textPath, stats, error) && error.empty());
    CHECK(stats.frames == ReplayFrames && stats.hasThreats && stats.hasLooks && stats.hasCoordinatorModel);
    CHECK(ReadLines(textPath).size() == ReplayFrames);
    CHECK(ReadFile(rolloutPath).size() == RolloutHeaderBytes + stats.decisions * RolloutRecordBytes);
    fs::remove_all(directory, failure);
}

void TestCallouts() {
    World world("room");
    CHECK(LoadRoom(world));

    // A terrorist looking away from a counter-terrorist that fires, and a
    // teammate in the far corner.
    constexpr float FacingAway = 180.0f;
    constexpr float Corner = 450.0f;
    constexpr int TeammateEntity = EnemyEntity + 1;
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -200.0f, 300.0f, BB_PLAYER_ALIVE),
        Player(EnemyEntity, BB_TEAM_CT, Corner, Corner, BB_PLAYER_ALIVE | BB_PLAYER_FIRING),
        Player(TeammateEntity, BB_TEAM_TERRORIST, -Corner, -Corner, BB_PLAYER_ALIVE) };
    players[0].view_angles.y = FacingAway;
    const auto count = static_cast<std::uint32_t>(players.size());
    bb_round_state round {};
    round.time_remaining = FreezeLeft;

    // No callouts outside a live round; inside one the firing enemy is
    // heard by the player near it, at its feet.
    TeamMemory memory(BB_TEAM_TERRORIST);
    std::vector<Callout> callouts;
    memory.Update(world, players.data(), count, round, 1.0f);
    memory.Callouts(callouts);
    CHECK(callouts.empty());
    round.time_remaining = RoundLeft;
    memory.Update(world, players.data(), count, round, 2.0f);
    memory.Callouts(callouts);
    CHECK(callouts.size() == 1);
    CHECK(callouts[0].entity == EnemyEntity);
    CHECK(callouts[0].time == 2.0f);
    CHECK(Near(callouts[0].position.z, PlayerZ - StandingHalfHeight));

    // Only the teammate in the far corner would hear it from here: too far.
    {
        std::vector<bb_player_state> far = players;
        far[0].flags = 0;
        far[2].view_angles.y = FacingAway;
        TeamMemory distant(BB_TEAM_TERRORIST);
        round.time_remaining = FreezeLeft;
        distant.Update(world, far.data(), count, round, 1.0f);
        round.time_remaining = RoundLeft;
        distant.Update(world, far.data(), count, round, 2.0f);
        distant.Callouts(callouts);
        CHECK(callouts.empty());
        memory.Callouts(callouts);
    }

    // The bot hears the callout: an enemy it remembers but does not see,
    // which it may not fire at.
    Observer observer;
    Features features {};
    Action previous;
    CHECK(observer.Observe(world, Snapshot(2.0f, players), previous, false, features, &callouts));
    CHECK(Feature(features, "enemy0.present") == 1.0f);
    CHECK(Feature(features, "enemy0.visible") == 0.0f);
    CHECK(!observer.SawEnemyWithin(2.0f, 1.0f));
    Vec3 head;
    float age = 0.0f;
    CHECK(!observer.LostEnemy(world, 2.0f, 1.0f, head, age));

    // Dead enemies are not called out.
    players[1].flags = 0;
    memory.Update(world, players.data(), count, round, 3.0f);
    memory.Callouts(callouts);
    CHECK(callouts.empty());
}

// What a team knows after one look at players, in a round that has just begun.
std::vector<Callout> CalloutsOf(const World &world, const std::vector<bb_player_state> &players) {
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    const auto count = static_cast<std::uint32_t>(players.size());
    TeamMemory memory(BB_TEAM_TERRORIST);
    bb_round_state round {};
    round.time_remaining = FreezeLeft;
    memory.Update(world, players.data(), 0, round, 1.0f);
    round.time_remaining = RoundLeft;
    memory.Update(world, players.data(), count, round, 2.0f);
    std::vector<Callout> callouts;
    memory.Callouts(callouts);
    return callouts;
}

// A player calls out no enemy that it does not see for smoke or a flash; it
// still hears one fire.
void TestCalloutsUnseen() {
    World world("room");
    CHECK(LoadRoom(world));
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, SelfX, 0.0f, BB_PLAYER_ALIVE),
        Player(EnemyEntity, BB_TEAM_CT, EnemyX, EnemyY, BB_PLAYER_ALIVE) };
    CHECK(CalloutsOf(world, players).size() == 1);

    CHECK(world.Smoke().Set(&CloudBetween, 1));
    CHECK(CalloutsOf(world, players).empty());
    // A teammate on the enemy's side of the cloud sees it.
    std::vector<bb_player_state> three = players;
    three.push_back(Player(EnemyEntity + 1, BB_TEAM_TERRORIST, EnemyX - 100.0f, EnemyY + 100.0f, BB_PLAYER_ALIVE));
    three[2].view_angles.y = -45.0f;
    CHECK(CalloutsOf(world, three).size() == 1);
    three[2].flags |= BB_PLAYER_BLIND;
    CHECK(CalloutsOf(world, three).empty());

    world.Smoke().Clear();
    players[0].flags |= BB_PLAYER_BLIND;
    CHECK(CalloutsOf(world, players).empty());
    // Nor one whose middle is where its eyes are.
    std::vector<bb_player_state> touching = players;
    touching[1].origin = touching[0].origin;
    touching[1].origin.z += EyeHeight;
    CHECK(CalloutsOf(world, touching).empty());
    players[1].flags |= BB_PLAYER_FIRING;
    CHECK(CalloutsOf(world, players).size() == 1);
}

// The round's timer as it is in the freeze period, and once the round has begun.
constexpr float TimerFrozen = 5.0f;
constexpr float TimerLive = 115.0f;
constexpr float TellSeconds = 0.1f;

// The terrorists' memory, told ten times a second where everyone is, from the freeze
// period on.
struct Team {
    explicit Team(const World &seenWorld) : world(seenWorld) {
        Update(SceneWith(EnemyHidden), true);
    }

    void Update(const std::vector<bb_player_state> &players, bool frozen = false) {
        time += TellSeconds;
        bb_round_state round {};
        round.flags = frozen ? BB_ROUND_FREEZE_PERIOD : 0u;
        round.time_remaining = frozen ? TimerFrozen : TimerLive;
        memory.Update(world, players.data(), static_cast<std::uint32_t>(players.size()), round, time);
    }

    std::vector<Callout> Known() const {
        std::vector<Callout> callouts;
        memory.Callouts(callouts);
        return callouts;
    }

    // Whether players has an enemy called out as seen just now.
    bool CallsOut(const std::vector<bb_player_state> &players) {
        Update(players);
        const std::vector<Callout> callouts = Known();
        return callouts.size() == 1 && !callouts[0].heard && callouts[0].time == time;
    }

    const World &world;
    float time = 1.0f;
    TeamMemory memory { BB_TEAM_TERRORIST };
};

// The scene with the teammate looking the other way, so only the bot can see the enemy.
constexpr std::size_t MatePlace = 1;
std::vector<bb_player_state> SceneAlone(const bb_vec3 &enemy, int entity = EnemyEntity) {
    constexpr float FacingAway = 180.0f;
    std::vector<bb_player_state> players = SceneWith(enemy, entity);
    players[MatePlace].view_angles.y = FacingAway;
    return players;
}

// A team knows of an enemy as long after one was seen or heard as it is asked for, but no longer once that one is
// dead or the round is over.
void TestTeamKnowsEnemy() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr float Seconds = 5.0f;
    constexpr int Updates = static_cast<int>(Seconds / TellSeconds);
    const std::vector<bb_player_state> quiet = SceneAlone(EnemyHidden);
    for (const bool hears : { false, true }) {
        std::vector<bb_player_state> noticed = hears ? quiet : SceneAlone(EnemyInView);
        noticed.back().flags |= hears ? BB_PLAYER_FIRING : 0u;
        Team team(world);
        const auto knows = [&team](float seconds) {
            return team.memory.KnowsEnemy(seconds, team.time);
        };
        team.Update(quiet);
        CHECK(!knows(Seconds));
        team.Update(noticed);
        CHECK(knows(0.0f) && knows(Seconds));
        for (int update = 1; update < Updates; update++) {
            team.Update(quiet);
            CHECK(knows(Seconds));
        }

        // Two more, as a sum of tenths is not exact.
        team.Update(quiet);
        team.Update(quiet);
        CHECK(!knows(Seconds) && knows(2.0f * Seconds));

        team.Update(noticed);
        std::vector<bb_player_state> dead = quiet;
        dead.back().flags = 0;
        team.Update(dead);
        CHECK(!knows(Seconds));

        Team over(world);
        over.Update(noticed);
        CHECK(over.memory.KnowsEnemy(Seconds, over.time));
        over.Update(noticed, true);
        CHECK(!over.memory.KnowsEnemy(Seconds, over.time));
    }
}

// A player told to notice late calls out only whom it has noticed, and of them only whom
// it sees; everybody else calls out whom they see at once.
void TestCalloutOut() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr std::uint32_t Everyone = ~0u;
    const std::vector<bb_player_state> open = SceneAlone(EnemyInView);
    Team team(world);
    CHECK(team.CallsOut(open));

    Team slow(world);
    slow.memory.SetNoticed(SelfEntity, 0);
    for (int update = 0; update < 5; update++) {
        slow.Update(open);
        CHECK(slow.Known().empty());
    }

    // Noticing another says nothing of this one. From the next update on it is called out.
    slow.memory.SetNoticed(SelfEntity, ~BitOf(EnemyEntity));
    slow.Update(open);
    CHECK(slow.Known().empty());
    slow.memory.SetNoticed(SelfEntity, BitOf(EnemyEntity));
    CHECK(slow.Known().empty());
    CHECK(slow.CallsOut(open));
    CHECK(Length(slow.Known()[0].position - FeetOf(EnemyInView)) < 1.0f);
    CHECK(slow.CallsOut(open));

    // The team remembers, but hears nothing new of one no longer noticed.
    slow.memory.SetNoticed(SelfEntity, 0);
    const float last = slow.time;
    slow.Update(open);
    CHECK(slow.Known().size() == 1 && slow.Known()[0].time == last);

    // Nobody calls out what they cannot see, whatever they are said to have noticed.
    Team eager(world);
    eager.memory.SetNoticed(SelfEntity, Everyone);
    CHECK(eager.CallsOut(open));
    Team blocked(world);
    blocked.memory.SetNoticed(SelfEntity, Everyone);
    blocked.Update(SceneAlone(EnemyHidden));
    blocked.Update(SceneAlone(EnemyBehind));
    std::vector<bb_player_state> selfDead = open;
    selfDead[0].flags = 0;
    blocked.Update(selfDead);
    CHECK(blocked.Known().empty());

    // A second spotter, of whom nothing was said, is not held up by the first.
    Team mixed(world);
    mixed.memory.SetNoticed(SelfEntity, 0);
    CHECK(mixed.CallsOut(SceneWith(EnemyInView)));

    // Cleared, a player is as everybody else again: a person in a bot's place.
    Team cleared(world);
    cleared.memory.SetNoticed(SelfEntity, 0);
    cleared.Update(open);
    CHECK(cleared.Known().empty());
    cleared.memory.ClearNoticed(SelfEntity);
    CHECK(cleared.CallsOut(open));

    // Each spotter has a mask of its own: neither what is said of another nor clearing
    // another, or a place that nobody has, changes it.
    constexpr int NobodyEntity = 32;
    constexpr int OtherEnemy = EnemyEntity + 1;
    constexpr float FacingAway = 180.0f;
    const auto calledOut = [&](Team &told, bool selfLooks, bool mateLooks) {
        std::vector<bb_player_state> players = SceneWith(EnemyInView);
        players.push_back(SceneWith(EnemyAcross, OtherEnemy).back());
        players[0].view_angles.y = selfLooks ? players[0].view_angles.y : FacingAway;
        players[MatePlace].view_angles.y = mateLooks ? players[MatePlace].view_angles.y : FacingAway;
        told.Update(players);
        std::uint32_t enemies = 0;
        for (const Callout &callout : told.Known()) {
            enemies |= callout.time == told.time ? BitOf(callout.entity) : 0u;
        }

        return enemies;
    };
    constexpr std::uint32_t Both = BitOf(EnemyEntity) | BitOf(OtherEnemy);
    const int mateEntity = open[MatePlace].entity_index;
    Team masked(world);
    CHECK(calledOut(masked, true, false) == Both && calledOut(masked, false, true) == Both);
    masked.memory.SetNoticed(SelfEntity, BitOf(EnemyEntity));
    masked.memory.SetNoticed(mateEntity, BitOf(OtherEnemy));
    CHECK(calledOut(masked, true, false) == BitOf(EnemyEntity));
    CHECK(calledOut(masked, false, true) == BitOf(OtherEnemy));
    CHECK(calledOut(masked, true, true) == Both);
    masked.memory.ClearNoticed(NobodyEntity);
    CHECK(calledOut(masked, true, false) == BitOf(EnemyEntity));
    CHECK(calledOut(masked, false, true) == BitOf(OtherEnemy));
    // Nor what is said of those next to it in the game's list.
    for (const int neighbour : { mateEntity - 1, mateEntity + 1 }) {
        masked.memory.SetNoticed(neighbour, 0);
        CHECK(calledOut(masked, false, true) == BitOf(OtherEnemy));
        masked.memory.ClearNoticed(neighbour);
        CHECK(calledOut(masked, false, true) == BitOf(OtherEnemy));
    }

    masked.memory.ClearNoticed(mateEntity);
    CHECK(calledOut(masked, true, false) == BitOf(EnemyEntity));
    CHECK(calledOut(masked, false, true) == Both);

    // What was said before the round began, or before time went back, still holds.
    // Outside a round nothing is called out, noticed or not.
    Team waiting(world);
    waiting.memory.SetNoticed(SelfEntity, Everyone);
    waiting.Update(open, true);
    CHECK(waiting.Known().empty());
    waiting.memory.SetNoticed(SelfEntity, 0);
    waiting.Update(open, true);
    waiting.Update(open);
    CHECK(waiting.memory.RoundLive() && waiting.Known().empty());
    waiting.time -= 1.0f;
    waiting.Update(open, true);
    waiting.Update(open);
    CHECK(waiting.memory.RoundLive() && waiting.Known().empty());

    // The first and the last entity, and none at all.
    std::vector<bb_player_state> ends = SceneAlone(EnemyInView, 1);
    ends[0].entity_index = 32;
    Team edge(world);
    edge.memory.SetNoticed(32, ~BitOf(1));
    edge.Update(ends);
    CHECK(edge.Known().empty());
    edge.memory.SetNoticed(32, BitOf(1));
    CHECK(edge.CallsOut(ends));
    for (const int nobody : { -1, 0, 33 }) {
        Team odd(world);
        odd.memory.SetNoticed(nobody, 0);
        odd.memory.ClearNoticed(nobody);
        CHECK(odd.CallsOut(open));
    }
}

// A callout says whether an enemy was seen or heard, the newer of the two, and with a
// sighting where it was heard. Hearing needs nobody to have noticed it.
void TestCalloutKinds() {
    World world("room");
    CHECK(LoadRoom(world));
    const auto firing = [](std::vector<bb_player_state> players) {
        players.back().flags |= BB_PLAYER_FIRING;
        return players;
    };
    Team team(world);
    team.Update(SceneAlone(EnemyInView));
    std::vector<Callout> known = team.Known();
    CHECK(known.size() == 1 && !known[0].heard && !known[0].alsoHeard);

    // Seen and heard at once.
    team.Update(firing(SceneAlone(EnemyInView)));
    known = team.Known();
    CHECK(known.size() == 1 && !known[0].heard && known[0].alsoHeard && known[0].time == team.time);
    CHECK(known[0].heardTime == team.time && Length(known[0].heardPosition - known[0].position) == 0.0f);

    // Heard later, elsewhere.
    team.Update(firing(SceneAlone(EnemyHidden)));
    const float heardTime = team.time;
    known = team.Known();
    CHECK(known.size() == 1 && known[0].heard && !known[0].alsoHeard && known[0].time == heardTime);
    CHECK(Length(known[0].position - FeetOf(EnemyHidden)) < 1.0f);

    // Seen again after that: both, each with its own place and time.
    team.Update(SceneAlone(EnemyAcross));
    known = team.Known();
    CHECK(known.size() == 1 && !known[0].heard && known[0].alsoHeard && known[0].time == team.time);
    CHECK(Length(known[0].position - FeetOf(EnemyAcross)) < 1.0f);
    CHECK(known[0].heardTime == heardTime && Length(known[0].heardPosition - FeetOf(EnemyHidden)) < 1.0f);

    // The dead are not called out, and a new round knows nothing of the last.
    std::vector<bb_player_state> dead = SceneAlone(EnemyAcross);
    dead.back().flags = 0;
    dead.push_back(SceneWith(EnemyHidden, EnemyEntity + 1).back());
    team.Update(dead);
    CHECK(team.memory.RoundLive() && team.Known().empty());
    team.Update(firing(SceneAlone(EnemyInView)));
    CHECK(team.Known().size() == 1);
    team.Update(firing(SceneAlone(EnemyInView)), true);
    CHECK(team.Known().empty());
    CHECK(team.CallsOut(SceneAlone(EnemyInView)) && !team.Known()[0].alsoHeard);

    // A bot that has not noticed the enemy hears it, with nobody else about.
    std::vector<bb_player_state> nobodyElse = firing(SceneAlone(EnemyInView));
    nobodyElse.erase(nobodyElse.begin() + static_cast<std::ptrdiff_t>(MatePlace));
    Team slow(world);
    slow.memory.SetNoticed(SelfEntity, 0);
    slow.Update(nobodyElse);
    known = slow.Known();
    CHECK(known.size() == 1 && known[0].heard && !known[0].alsoHeard);
}

// What a team called out of an enemy: that it saw it, or saw and heard it, or heard it.
Callout Seen(const bb_vec3 &origin, float time, int entity = EnemyEntity) {
    Callout callout;
    callout.entity = entity;
    callout.position = FeetOf(origin);
    callout.time = time;
    return callout;
}

Callout SeenAndHeard(const bb_vec3 &origin, float time, const bb_vec3 &heardOrigin, float heardTime) {
    Callout callout = Seen(origin, time);
    callout.alsoHeard = true;
    callout.heardPosition = FeetOf(heardOrigin);
    callout.heardTime = heardTime;
    return callout;
}

Callout Heard(const bb_vec3 &origin, float time) {
    Callout callout = Seen(origin, time);
    callout.heard = true;
    return callout;
}

// Teammates do not tell a bot of the enemy before its eyes; of others they do.
void TestCalloutIn() {
    World world("room");
    CHECK(LoadRoom(world));
    Watcher told(world, Reaction);
    Watcher alone(world, Reaction);
    // Called out at every decision, the enemy is noticed neither sooner nor later.
    for (int decision = 0; decision < ReactionDecisions; decision++) {
        const std::vector<Callout> callouts = { Seen(EnemyInView, told.time + told.step) };
        CHECK(told.See(SceneWith(EnemyInView), &callouts) == alone.See(SceneWithout()));
        CHECK(KnowsJust(told.Known(), false, true, -1.0f, bb_vec3 {}));
    }

    std::vector<Callout> callouts = { Seen(EnemyInView, told.time + told.step) };
    CHECK(SeesEnemy(told.See(SceneWith(EnemyInView), &callouts)));

    // Of one behind the pillar a bot hears as one without a reaction does; behind the
    // bot, which the latter has in its features, as of one behind the pillar.
    Watcher slow(world, Reaction);
    Watcher quick(world, 0.0f);
    Watcher turned(world, Reaction);
    for (int decision = 0; decision < GlimpseDecisions; decision++) {
        callouts = { Seen(EnemyHidden, slow.time + slow.step) };
        slow.See(SceneWith(EnemyHidden), &callouts);
        CHECK(KnowsEnemy(slow.features) && !SeesEnemy(slow.features));
        CHECK(slow.features == quick.See(SceneWith(EnemyHidden), &callouts));
        CHECK(slow.features == turned.See(SceneWith(EnemyBehind), &callouts));
    }

    // What it heard of an enemy before that steps out it still knows, growing older.
    const float before = slow.time;
    const Vec3 origin(SelfX, 0.0f, PlayerZ);
    for (int decision = 0; decision < GlimpseDecisions; decision++) {
        callouts = { Seen(EnemyInView, slow.time + slow.step) };
        slow.See(SceneWith(EnemyInView), &callouts);
        CHECK(slow.observer.Pending() == BitOf(EnemyEntity));
        Vec3 feet;
        float age = 0.0f;
        constexpr float Long = 5.0f;
        constexpr float CalloutAge = 0.5f;
        CHECK(slow.observer.KnownEnemy(origin, slow.time, Long, feet, age));
        CHECK(Length(feet - NamedPlace(world, FeetOf(EnemyHidden))) < 1.0f);
        CHECK(Near(age, slow.time - before + CalloutAge, 0.001f));
    }

    // Another enemy's callout counts while the first is pending, and the first's own again
    // once it is out of sight, noticed or not.
    const bb_player_state other = SceneWith(EnemyHidden, EnemyEntity + 1).back();
    std::vector<bb_player_state> both = SceneWith(EnemyAcross);
    both.push_back(other);
    std::vector<bb_player_state> justOther = SceneWithout();
    justOther.push_back(other);
    Watcher two(world, Reaction);
    Watcher one(world, Reaction);
    const Callout otherSeen = Seen(EnemyHidden, two.time + two.step, EnemyEntity + 1);
    const std::vector<Callout> bothSeen = { Seen(EnemyAcross, two.time + two.step), otherSeen };
    const std::vector<Callout> otherAlone = { otherSeen };
    CHECK(two.See(both, &bothSeen) == one.See(justOther, &otherAlone));
    CHECK(KnowsEnemy(two.features) && two.observer.Pending() == BitOf(EnemyEntity));
    both[both.size() - 2] = SceneWith(EnemyHidden).back();
    two.See(both, &bothSeen);
    CHECK(two.Known().size() == 2);
}

// Gunfire is heard at once, also of a pending enemy: the bot knows the middle of the area it
// came from, as it does of one it does not see, and nothing of where the enemy was seen.
void TestCalloutHeard() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr float HeardBefore = 0.2f;
    constexpr float Never = -1.0f;
    const Vec3 middle = NamedPlace(world, FeetOf(EnemyHidden));
    CHECK(Length(middle - NamedPlace(world, FeetOf(EnemyInView))) > 100.0f);
    const bb_vec3 heardPlace = { middle.x, middle.y, middle.z + StandingHalfHeight };
    for (const bool alsoSeen : { false, true }) {
        Watcher pending(world, Reaction);
        Watcher hidden(world, Reaction);
        pending.See(SceneWith(EnemyInView));
        hidden.See(SceneWith(EnemyHidden));
        const float now = pending.time + pending.step;
        const Callout heard = Heard(EnemyHidden, now - HeardBefore);
        const Callout called = alsoSeen ? SeenAndHeard(EnemyInView, now, EnemyHidden, now - HeardBefore) : heard;
        const std::vector<Callout> toPending = { called };
        const std::vector<Callout> toHidden = { heard };
        CHECK(pending.See(SceneWith(EnemyInView), &toPending) == hidden.See(SceneWith(EnemyHidden), &toHidden));
        CHECK(KnowsEnemy(pending.features) && !SeesEnemy(pending.features));
        CHECK(KnowsJust(pending.Known(), false, true, Never, heardPlace));
        CHECK(!pending.observer.SawEnemyWithin(pending.time, 1.0f));
    }

    // One that fires all along is noticed when it would be without a sound.
    for (const bool alsoSeen : { false, true }) {
        Watcher loud(world, Reaction);
        std::vector<bb_player_state> players = SceneWith(EnemyInView);
        players.back().flags |= BB_PLAYER_FIRING;
        for (int decision = 0; decision <= ReactionDecisions; decision++) {
            const float now = loud.time + loud.step;
            const std::vector<Callout> shot = {
                alsoSeen ? SeenAndHeard(EnemyInView, now, EnemyInView, now) : Heard(EnemyInView, now) };
            CHECK(SeesEnemy(loud.See(players, &shot)) == (decision == ReactionDecisions));
            CHECK(KnowsEnemy(loud.features));
        }
    }

    // Heard in a short break of sight, it goes on where it was: noticed at once, or after
    // the rest of the reaction, of which the first decision of each spell uses up nothing.
    constexpr int ShortBreak = 12;    // 0.4 s
    constexpr int Left = ReactionDecisions - (GlimpseDecisions - 1);
    for (const bool wasNoticed : { false, true }) {
        Watcher broken(world, Reaction);
        const int seen = wasNoticed ? ReactionDecisions + 1 : GlimpseDecisions;
        broken.DecisionsUnseen(SceneWith(EnemyInView), seen);
        CHECK(SeesEnemy(broken.features) == wasNoticed);
        for (int decision = 0; decision < ShortBreak; decision++) {
            const std::vector<Callout> shot = { Heard(EnemyHidden, broken.time + broken.step) };
            CHECK(!SeesEnemy(broken.See(SceneWith(EnemyHidden), &shot)));
            CHECK(KnowsEnemy(broken.features));
        }

        CHECK(broken.DecisionsUnseen(SceneWith(EnemyInView)) == (wasNoticed ? 0 : Left));
    }

    // Heard before the bot last saw it, it is where the bot saw it.
    Watcher watcher(world, Reaction);
    const float early = watcher.time;
    CHECK(watcher.DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
    const float noticed = watcher.time;
    constexpr int LongBreak = 19;    // 0.6 s
    for (int decision = 0; decision < LongBreak; decision++) {
        watcher.See(SceneWith(EnemyHidden));
    }

    const std::vector<Callout> old = { SeenAndHeard(EnemyAcross, watcher.time, EnemyHidden, early) };
    watcher.See(SceneWith(EnemyAcross), &old);
    CHECK(KnowsJust(watcher.Known(), false, true, noticed, EnemyInView));

    // Of one out of sight the bot takes the newer: where it was seen.
    Watcher hidden(world, Reaction);
    const std::vector<Callout> newer = { SeenAndHeard(EnemyInView, hidden.time, EnemyHidden, early) };
    hidden.See(SceneWith(EnemyBehind), &newer);
    const Vec3 seenMiddle = NamedPlace(world, FeetOf(EnemyInView));
    const bb_vec3 seenPlace = { seenMiddle.x, seenMiddle.y, seenMiddle.z + StandingHalfHeight };
    CHECK(KnowsJust(hidden.Known(), false, false, Never, seenPlace));

    // One in sight and noticed is where it is, whatever is heard.
    Watcher quick(world, 0.0f);
    const std::vector<Callout> loud = { SeenAndHeard(EnemyInView, quick.time, EnemyHidden, quick.time) };
    quick.See(SceneWith(EnemyInView), &loud);
    CHECK(KnowsJust(quick.Known(), true, false, quick.time, EnemyInView));
}

// Tells a coordinator where everyone is, the round begun or not.
void Tell(bb_coordinator *team, const std::vector<bb_player_state> &players, float time, float timeLeft = TimerLive) {
    bb_round_state round {};
    round.time_remaining = timeLeft;
    bb_coordinator_update(team, players.data(), static_cast<std::uint32_t>(players.size()), &round, time);
}

// The terrorists' coordinator without a model, which only shares what the team knows.
bb_coordinator *CreateTeam(bb_world *world) {
    bb_coordinator *team = nullptr;
    CHECK(bb_coordinator_create(world, nullptr, 0, BB_TEAM_TERRORIST, 0, &team) == BB_OK);
    return team;
}

// A route's lookout does not turn its player onto an enemy it has yet to notice, but does
// to the area where one was heard, and to the enemy once it is not pending.
void TestLookoutPending() {
    bb_world *world = CreateRoom();
    bb_coordinator *team = CreateTeam(world);
    // In an area whose middle is another place, both in sight of the bot.
    constexpr bb_vec3 EnemyAside = { -80.0f, 130.0f, PlayerZ };
    constexpr float FacingAway = 180.0f;
    std::vector<bb_player_state> players = SceneAlone(EnemyAside);
    bb_coordinator_set_noticed(team, SelfEntity, 0);
    Tell(team, players, 1.0f, TimerFrozen);
    Tell(team, players, 1.1f);
    bb_route *route = nullptr;
    bb_route *other = nullptr;
    CHECK(bb_route_create(world, &route) == BB_OK);
    CHECK(bb_route_create(world, &other) == BB_OK);
    const auto looksAt = [&](bb_route *by, float time, const Vec3 &place) {
        bb_vec3 point {};
        const int found = bb_route_lookout(by, players.data(), static_cast<std::uint32_t>(players.size()), 0, team,
            time, &point);
        return found != 0 && Length2D(ToVec3(point) - place) < 1.0f;
    };
    const auto looks = [&](float time) {
        bb_vec3 point {};
        return bb_route_lookout(route, players.data(), static_cast<std::uint32_t>(players.size()), 0, team, time,
            &point) != 0;
    };
    const Vec3 aside = ToVec3(EnemyAside);
    CHECK(!looks(1.1f));
    bb_coordinator_clear_noticed(team, SelfEntity);
    Tell(team, players, 1.1f);
    CHECK(looksAt(route, 1.1f, aside));

    // Also a place it was looking at already, and whether or not that look was ended.
    bb_route_set_pending(route, BitOf(EnemyEntity));
    CHECK(!looks(1.1f));
    CHECK(looksAt(other, 1.1f, aside));
    bb_route_rest_lookout(route);
    CHECK(!looks(1.2f));
    bb_route_set_pending(route, BitOf(EnemyEntity + 1));
    CHECK(looksAt(route, 1.2f, aside));
    bb_route_set_pending(route, BitOf(EnemyEntity));
    CHECK(!looks(1.3f));
    bb_route_set_pending(route, 0);
    CHECK(looksAt(route, 1.3f, aside));

    // It fires, seen and heard at once, then only heard: the middle of the area while it
    // is pending, the very place when it is not.
    World room("room");
    CHECK(LoadRoom(room));
    const Vec3 middle = NamedPlace(room, FeetOf(EnemyAside));
    CHECK(Length2D(middle - aside) > 50.0f);
    players.back().flags |= BB_PLAYER_FIRING;
    for (const float time : { 1.4f, 1.5f }) {
        Tell(team, players, time);
        bb_route_set_pending(route, BitOf(EnemyEntity));
        CHECK(looksAt(route, time, middle));
        bb_route_set_pending(route, 0);
        // A place as near as the middle is the same angle to a lookout under way.
        bb_route_rest_lookout(route);
        CHECK(looksAt(route, time, aside));
        // For the second time nobody looks its way.
        players[0].view_angles.y = FacingAway;
    }

    bb_route_set_pending(nullptr, 0);
    bb_coordinator_set_noticed(nullptr, SelfEntity, 0);
    bb_coordinator_clear_noticed(nullptr, SelfEntity);
    bb_route_destroy(route);
    bb_route_destroy(other);
    bb_coordinator_destroy(team);
    bb_world_destroy(world);
}

// Telling a route before every lookout of the same pending enemies leaves its look alone,
// and a new one among them ends it.
void TestLookoutToldAgain() {
    World room("room");
    CHECK(LoadRoom(room));
    const Vec3 first(-200.0f, 250.0f, 53.0f);
    const Vec3 second(-200.0f, -200.0f, 53.0f);
    std::vector<ThreatCell> cells(TestAreas.size() * ThreatTeams);
    cells[0].rate = 4.0f;
    cells[0].places[0].share = 0.75f;
    cells[0].places[0].point = first;
    cells[0].places[1].share = 0.25f;
    cells[0].places[1].point = second;
    bb_world *world = CreateRoom(ThreatMap::Serialize(room.MapCrc(), 1, cells));
    CHECK(bb_world_has_threats(world) == 1);
    const std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -300.0f, 0.0f,
        BB_PLAYER_ALIVE) };
    // A place looked at for 3 s is checked. Nobody has the second and third entity.
    constexpr int Lookouts = 40;
    constexpr int ChangeAt = 25;
    constexpr float LookSeconds = 0.1f;
    constexpr float CheckSeconds = 3.0f;
    constexpr std::uint32_t One = BitOf(EnemyEntity);
    constexpr std::uint32_t Next = BitOf(EnemyEntity + 1);
    constexpr std::uint32_t Two = One | Next;
    const struct {
        std::uint32_t before;
        std::uint32_t after;
        bool ends;
    } Cases[] = { { 0, 0, false }, { One, One, false }, { Two, One, false }, { 0, One, true }, { One, Two, true },
        { One, Next, true }, { Next, One, true } };
    for (const auto &told : Cases) {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        for (int look = 0; look < Lookouts; look++) {
            bb_route_set_pending(route, look < ChangeAt ? told.before : told.after);
            bb_vec3 point {};
            CHECK(bb_route_lookout(route, players.data(), 1, 0, nullptr, 1.0f + static_cast<float>(look) * LookSeconds,
                      &point) != 0);
            // Not at the very moment, for the times are sums.
            const float looked = static_cast<float>(look) * LookSeconds;
            if (std::fabs(looked - CheckSeconds) > 0.5f * LookSeconds) {
                const bool movesOn = looked > CheckSeconds && !told.ends;
                CHECK(Length(ToVec3(point) - (movesOn ? second : first)) < 1.0f);
            }
        }

        bb_route_destroy(route);
    }

    bb_world_destroy(world);

    // A pending enemy does not hide another that is listed after it, and what was heard of
    // it long ago says nothing, however lately it was seen.
    constexpr float Now = 20.0f;
    constexpr float LongAgo = Now - 15.0f;
    LookoutInput input;
    input.team = BB_TEAM_TERRORIST;
    input.time = Now;
    input.eye = Vec3(SelfX, 0.0f, 53.0f);
    input.pending = One;
    input.callouts = { Seen(EnemyInView, Now), Seen(EnemyAcross, Now, EnemyEntity + 1) };
    Vec3 point;
    Lookout other;
    CHECK(other.Update(room, input, point) && Length2D(point - FeetOf(EnemyAcross)) < 1.0f);
    input.callouts = { SeenAndHeard(EnemyInView, Now, EnemyInView, LongAgo) };
    Lookout stale;
    CHECK(!stale.Update(room, input, point));
    input.pending = 0;
    CHECK(stale.Update(room, input, point) && Length2D(point - FeetOf(EnemyInView)) < 1.0f);
}

// A bot and its team as a server runs them: every third decision the coordinator hears
// what the bot has noticed and where everyone is.
struct TeamGame {
    explicit TeamGame(float reaction) : shooter(reaction), team(CreateTeam(shooter.world)) {
        shooter.team = team;
        // The mate, who hears what the team knows.
        bb_bot_desc desc {};
        desc.policy = BB_POLICY_LEARNED;
        desc.model = shooter.model;
        // Without one it would see the enemy through the back of its head.
        desc.skill.reaction = Reaction;
        CHECK(bb_bot_create(shooter.world, &desc, &mate) == BB_OK);
        Tell(team, SceneAlone(EnemyHidden), shooter.time, TimerFrozen);
    }

    TeamGame(const TeamGame &) = delete;
    TeamGame &operator=(const TeamGame &) = delete;

    ~TeamGame() {
        bb_bot_destroy(mate);
        bb_coordinator_destroy(team);
    }

    // One decision of both. Returns whether the bot fires.
    bool Decide(const std::vector<bb_player_state> &players) {
        constexpr int DecisionsPerUpdate = 3;
        if (decisions % DecisionsPerUpdate == 0) {
            std::uint32_t noticed = 0;
            for (const bb_known_enemy &enemy : shooter.Known()) {
                noticed |= enemy.noticed != 0 ? BitOf(enemy.entity_index) : 0u;
            }

            bb_coordinator_set_noticed(team, players[0].entity_index, noticed);
            Tell(team, players, shooter.time);
        }

        decisions++;
        const bool fires = shooter.Fires(players);
        bb_snapshot snapshot = Snapshot(shooter.time, players);
        snapshot.self = static_cast<std::uint32_t>(MatePlace);
        snapshot.team = team;
        bb_command command {};
        CHECK(bb_bot_think(mate, &snapshot, &command) == BB_OK);
        return fires;
    }

    // How many decisions the bot holds its fire at the enemy of players.
    int DecisionsHeld(const std::vector<bb_player_state> &players) {
        constexpr int Limit = 64;
        int held = 0;
        while (held < Limit && !Decide(players)) {
            held++;
        }

        return held;
    }

    bool MateKnows() const {
        return bb_bot_known_enemies(mate, nullptr, 0) != 0;
    }

    Shooter shooter;
    bb_coordinator *team;
    bb_bot *mate = nullptr;
    int decisions = 0;
};

// Through its team a bot notices nobody sooner: neither by its own callout nor by that of a
// teammate who sees the enemy all along. Nor does its team learn of the enemy before.
void TestReactionInTeam() {
    TeamGame alone(Reaction);
    CHECK(alone.DecisionsHeld(SceneAlone(EnemyInView)) == ReactionDecisions);
    CHECK(!alone.MateKnows());
    alone.decisions = 0;
    CHECK(alone.DecisionsHeld(SceneAlone(EnemyInView)) == 0);
    CHECK(alone.MateKnows());

    TeamGame together(Reaction);
    std::vector<bb_player_state> players = SceneWith(EnemyInView);
    CHECK(together.DecisionsHeld(players) == ReactionDecisions);
}

// Where the bot of these scenes takes an enemy to stand that hurt it from there, a player's
// origin: there if it is near, and otherwise in the middle of its area.
bb_vec3 HurtFrom(const World &world, const bb_vec3 &origin) {
    constexpr float NearUnits = 300.0f;
    if (std::hypot(origin.x - SelfX, origin.y) < NearUnits) {
        return origin;
    }

    const Vec3 middle = NamedPlace(world, FeetOf(origin));
    return { middle.x, middle.y, middle.z + StandingHalfHeight };
}

constexpr int HurtBots = 20;

const std::vector<TestArea> HurtCorners = {
    { 1, -500.0f, -500.0f, -300.0f, -400.0f, 0.0f, {} },
    { 2, -500.0f, 400.0f, -300.0f, 500.0f, 0.0f, {} },
    { 3, 400.0f, 250.0f, 500.0f, 400.0f, 0.0f, {} },
};

// Of the HurtBots that stand with their backs to an enemy in clear line, how many turn to
// it within 2.6 s while it hits them every 0.4 s. Told, they learn of every hit.
int TurnedWhenHurt(const bb_model *model, const bb_skill &skill, const bb_vec3 &place, const bb_vec3 &enemy, bool fires,
    bool told, const std::vector<TestArea> &areas = HurtCorners) {
    constexpr int DecisionsPerHit = 13;
    constexpr int Decisions = 83;
    constexpr int DecisionsPerUpdate = 3;
    constexpr float FacingDegrees = 30.0f;
    constexpr float HalfTurn = 180.0f;
    constexpr float DegreesPerRadian = 57.2957795f;
    constexpr float Start = 10.0f;
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    bb_world *world = CreateRoom({}, areas);
    const float toEnemy = std::atan2(enemy.y - place.y, enemy.x - place.x) * DegreesPerRadian;
    int turned = 0;
    for (int seed = 0; seed < HurtBots; seed++) {
        bb_coordinator *team = CreateTeam(world);
        bb_bot_desc desc {};
        desc.policy = BB_POLICY_LEARNED;
        desc.model = model;
        desc.seed = static_cast<std::uint32_t>(seed);
        desc.skill = skill;
        bb_bot *bot = nullptr;
        CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
        std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, place.x, place.y, Alive),
            Player(EnemyEntity, BB_TEAM_CT, enemy.x, enemy.y, Alive | (fires ? BB_PLAYER_FIRING : 0u)) };
        players[0].view_angles.y = toEnemy + HalfTurn;
        Tell(team, players, Start - DecisionSeconds, TimerFrozen);
        bool faced = false;
        for (int decision = 0; !faced && decision <= Decisions; decision++) {
            const float time = Start + static_cast<float>(decision) * DecisionSeconds;
            if (decision % DecisionsPerUpdate == 0) {
                bb_coordinator_set_noticed(team, SelfEntity, 0);
                Tell(team, players, time);
            }

            bb_snapshot snapshot = Snapshot(time, players);
            snapshot.team = team;
            bb_command command {};
            CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
            players[0].view_angles = command.view_angles;
            faced = std::fabs(std::remainder(command.view_angles.y - toEnemy, 2.0f * HalfTurn)) < FacingDegrees;
            if (told && decision % DecisionsPerHit == 0) {
                bb_bot_hurt(bot, EnemyEntity);
            }
        }

        turned += faced ? 1 : 0;
        bb_bot_destroy(bot);
        bb_coordinator_destroy(team);
    }

    bb_world_destroy(world);
    return turned;
}

constexpr bb_skill LowerLevels[] = { { 0.08f, 0.14f, 0.25f }, { 0.17f, 0.2f, 0.5f }, { 0.3f, 0.3f, 0.75f } };

// A bot of every level below the best turns round when it is shot in the back, though
// neither it nor its team hears the shot: a silenced gun, or one more than 1250 units away.
void TestHurtTurns() {
    constexpr bb_vec3 Corner = { -480.0f, -480.0f, PlayerZ };
    constexpr bb_vec3 Along = { -480.0f, 480.0f, PlayerZ };      // 960 units
    constexpr bb_vec3 Across = { 490.0f, 340.0f, PlayerZ };      // 1270 units
    const std::vector<std::uint8_t> modelFile = FastTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    for (const bb_skill &level : LowerLevels) {
        for (const bool far : { false, true }) {
            const bb_vec3 &enemy = far ? Across : Along;
            CHECK(TurnedWhenHurt(model, level, Corner, enemy, far, false) < HurtBots / 2);
            CHECK(TurnedWhenHurt(model, level, Corner, enemy, far, true) == HurtBots);
        }
    }

    bb_model_destroy(model);
}

// It turns to one that stabs it too, though the middle of the area they stand in lies the other way.
void TestHurtFromNear() {
    const std::vector<TestArea> strip = { { 1, -500.0f, -500.0f, -300.0f, 500.0f, 0.0f, {} } };
    constexpr bb_vec3 Place = { -450.0f, -300.0f, PlayerZ };
    const std::vector<std::uint8_t> modelFile = FastTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    for (const bb_skill &level : LowerLevels) {
        for (const float distance : { 36.0f, 50.0f, 64.0f }) {
            const bb_vec3 enemy = { Place.x, Place.y - distance, PlayerZ };
            CHECK(TurnedWhenHurt(model, level, Place, enemy, false, false, strip) < HurtBots / 2);
            CHECK(TurnedWhenHurt(model, level, Place, enemy, false, true, strip) == HurtBots);
        }
    }

    bb_model_destroy(model);
}

// A hit does not make a bot fire at an enemy it has not noticed, however near, nor sooner at one in view.
void TestHurtHoldsFire() {
    constexpr bb_vec3 NearBehind = { SelfX - 50.0f, 0.0f, PlayerZ };
    constexpr bb_vec3 NearInView = { SelfX + 35.0f, 35.0f, PlayerZ };
    constexpr int Decisions = 64;
    Shooter shooter(Reaction);
    for (int decision = 0; decision < Decisions; decision++) {
        CHECK(!shooter.Fires(SceneWith(NearBehind)));
        bb_bot_hurt(shooter.bot, EnemyEntity);
    }

    CHECK(KnowsJust(shooter.Known(), false, false, -1.0f, NearBehind));
    for (int decision = 0; decision <= ReactionDecisions; decision++) {
        CHECK(shooter.Fires(SceneWith(NearInView)) == (decision == ReactionDecisions));
        bb_bot_hurt(shooter.bot, EnemyEntity);
    }
}

// A bot that loses the enemy it fights goes on firing, blinded for half a second and after one
// in cover for a second, whether that enemy hits it or not. So it does when the enemy hides and
// comes back hitting it, while it has yet to notice it again.
void TestHurtFiresOn() {
    constexpr int BlindedFire = 16;
    constexpr int CoverFire = 32;
    static constexpr int Decisions = 40;
    constexpr int HiddenDecisions = 19;    // 0.6 s
    const auto fires = [](const std::vector<bb_player_state> &lost, int lostDecisions, bool hit) {
        Shooter shooter(Reaction);
        CHECK(shooter.DecisionsHeld() == ReactionDecisions);
        const std::vector<bb_player_state> back = SceneWith(EnemyInView);
        int fired = 0;
        for (int decision = 0; decision < Decisions; decision++) {
            const bool isBack = decision >= lostDecisions;
            if (hit && (isBack || lostDecisions == Decisions)) {
                bb_bot_hurt(shooter.bot, EnemyEntity);
            }

            fired += shooter.Fires(isBack ? back : lost) ? 1 : 0;
        }

        return fired;
    };
    std::vector<bb_player_state> blinded = SceneWith(EnemyInView);
    blinded[0].flags |= BB_PLAYER_BLIND;
    for (const bool hit : { false, true }) {
        CHECK(fires(blinded, Decisions, hit) == BlindedFire);
        CHECK(fires(SceneWith(EnemyHidden), Decisions, hit) == CoverFire);
        CHECK(fires(SceneWith(EnemyHidden), HiddenDecisions, hit) == Decisions);
    }
}

// What a hurt bot knows: the enemy where HurtFrom has it, as if heard now. That
// makes it notice the enemy no sooner, and changes nothing about one it has noticed.
void TestHurtKnows() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr float Never = -1.0f;
    constexpr bb_vec3 JustNear = { SelfX, -299.0f, PlayerZ };
    constexpr bb_vec3 JustFar = { SelfX, -301.0f, PlayerZ };
    CHECK(!SamePlace(HurtFrom(world, JustFar), JustFar));
    for (const bb_vec3 &place : { EnemyBehind, EnemyHidden, EnemyInView, JustNear, JustFar }) {
        Watcher watcher(world, Reaction);
        watcher.See(SceneWith(place));
        watcher.observer.Hurt(EnemyEntity);
        const bool pending = SamePlace(place, EnemyInView);
        CHECK(watcher.Known().size() == (pending ? 1u : 0u));
        watcher.See(SceneWith(place));
        CHECK(KnowsEnemy(watcher.features) && !SeesEnemy(watcher.features));
        CHECK(Feature(watcher.features, "enemy0.age") == 0.0f);
        CHECK(KnowsJust(watcher.Known(), false, pending, Never, HurtFrom(world, place)));
        CHECK(!watcher.observer.SawEnemyWithin(watcher.time, 1.0f));
        const int spent = pending ? 2 : 0;
        CHECK(watcher.DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions - spent);
    }

    // Hit at every decision it notices the enemy no later either.
    Watcher often(world, Reaction);
    for (int decision = 0; decision <= ReactionDecisions; decision++) {
        CHECK(SeesEnemy(often.See(SceneWith(EnemyInView))) == (decision == ReactionDecisions));
        often.observer.Hurt(EnemyEntity);
    }

    // One it has noticed stays where the bot saw it, also when it is gone at the next decision.
    Watcher hurt(world, Reaction);
    Watcher unhurt(world, Reaction);
    for (Watcher *each : { &hurt, &unhurt }) {
        CHECK(each->DecisionsUnseen(SceneWith(EnemyInView)) == ReactionDecisions);
    }

    hurt.observer.Hurt(EnemyEntity);
    CHECK(hurt.See(SceneWith(EnemyHidden)) == unhurt.See(SceneWith(EnemyHidden)));

    // Out of sight it was hurt by it, but sees it again at the next decision: the newer counts.
    hurt.observer.Hurt(EnemyEntity);
    CHECK(hurt.See(SceneWith(EnemyInView)) == unhurt.See(SceneWith(EnemyInView)));
    CHECK(KnowsJust(hurt.Known(), true, false, hurt.time, EnemyInView));

    // For a second out of sight what the bot saw itself is better than a hit, then a hit is news.
    constexpr int RecentSight = 32;
    const float noticed = hurt.time;
    for (int decision = 0; decision < RecentSight; decision++) {
        hurt.observer.Hurt(EnemyEntity);
        CHECK(hurt.See(SceneWith(EnemyHidden)) == unhurt.See(SceneWith(EnemyHidden)));
        CHECK(KnowsJust(hurt.Known(), false, false, noticed, EnemyInView));
    }

    hurt.observer.Hurt(EnemyEntity);
    hurt.See(SceneWith(EnemyHidden));
    CHECK(KnowsJust(hurt.Known(), false, false, noticed, HurtFrom(world, EnemyHidden)));

    // A place it only heard gives way to a hit at once.
    hurt.observer.Hurt(EnemyEntity);
    hurt.See(SceneWith(EnemyBehind));
    CHECK(KnowsJust(hurt.Known(), false, false, noticed, HurtFrom(world, EnemyBehind)));
}

// Two enemies that hit the bot between two decisions are both known.
void TestHurtByTwo() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int Last = 32;
    std::vector<bb_player_state> players = SceneWith(EnemyBehind);
    players.push_back(SceneWith(EnemyHidden, Last).back());
    Watcher watcher(world, Reaction);
    watcher.See(players);
    watcher.observer.Hurt(Last);
    watcher.observer.Hurt(EnemyEntity);
    watcher.See(players);
    const std::vector<bb_known_enemy> known = watcher.Known();
    CHECK(known.size() == 2 && known[0].entity_index == EnemyEntity && known[1].entity_index == Last);
}

// Without a reaction a bot plays the same to the last bit, hurt or not.
void TestHurtAtTheBest(const std::string &directory) {
    const std::vector<std::uint8_t> modelFile = EvenTurnModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(modelFile.data(), static_cast<std::uint32_t>(modelFile.size()), &model) == BB_OK);
    const std::string path = directory + "/features_hurt.bbroll";
    const auto leave = [](bb_bot *) {
    };
    const auto hurt = [](bb_bot *bot) {
        bb_bot_hurt(bot, EnemyEntity);
    };
    for (const bb_skill &skill : { bb_skill {}, bb_skill { 0.0f, FightSeconds, 0.0f } }) {
        CHECK(PlaySkilled(model, path, skill, hurt) == PlaySkilled(model, path, skill, leave));
    }

    constexpr bb_skill Slow = { Reaction, 0.0f, 0.0f };
    CHECK(!(PlaySkilled(model, path, Slow, hurt) == PlaySkilled(model, path, Slow, leave)));
    bb_model_destroy(model);
}

// A teammate of a hurt bot learns nothing of it, nor does their coordinator.
void TestHurtInTeam() {
    TeamGame game(Reaction);
    const std::vector<bb_player_state> players = SceneAlone(EnemyBehind);
    constexpr int Decisions = 32;
    for (int decision = 0; decision < Decisions; decision++) {
        bb_bot_hurt(game.shooter.bot, EnemyEntity);
        game.Decide(players);
        CHECK(game.shooter.Known().size() == (decision == 0 ? 0u : 1u));
        CHECK(!game.MateKnows());
    }

    // Whoever joins the team hears nothing either.
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = game.shooter.model;
    desc.skill.reaction = Reaction;
    bb_bot *joined = nullptr;
    CHECK(bb_bot_create(game.shooter.world, &desc, &joined) == BB_OK);
    bb_snapshot snapshot = Snapshot(game.shooter.time, players);
    snapshot.team = game.team;
    bb_command command {};
    CHECK(bb_bot_think(joined, &snapshot, &command) == BB_OK);
    CHECK(bb_bot_known_enemies(joined, nullptr, 0) == 0);
    bb_bot_destroy(joined);
}

// Whoever cannot have hurt the bot, and a bot that is dead or has not decided yet.
void TestHurtByNobody() {
    constexpr int Absent = 5;
    constexpr int MateEntity = 9;
    constexpr int PastLast = 33;
    const std::vector<bb_player_state> players = SceneWith(EnemyBehind);
    Shooter shooter(Reaction);
    shooter.Fires(players);
    for (const int entity : { std::numeric_limits<int>::min(), -1, 0, SelfEntity, MateEntity, Absent, 32, PastLast,
             std::numeric_limits<int>::max() }) {
        bb_bot_hurt(shooter.bot, entity);
        shooter.Fires(players);
        CHECK(shooter.Known().empty());
    }

    // An enemy that is dead, or gone, at the next decision; it is not kept for a later one.
    std::vector<bb_player_state> dead = players;
    dead.back().flags = 0;
    for (const std::vector<bb_player_state> &next : { dead, SceneWithout() }) {
        bb_bot_hurt(shooter.bot, EnemyEntity);
        shooter.Fires(next);
        CHECK(shooter.Known().empty());
        shooter.Fires(players);
        CHECK(shooter.Known().empty());
    }

    // A snapshot that is no numbers is refused, and the hit counts at the next one.
    std::vector<bb_player_state> broken = players;
    broken.back().origin.x = std::numeric_limits<float>::quiet_NaN();
    bb_bot_hurt(shooter.bot, EnemyEntity);
    const bb_snapshot refused = Snapshot(shooter.time + DecisionSeconds, broken);
    bb_command command {};
    CHECK(bb_bot_think(shooter.bot, &refused, &command) == BB_INVALID_ARGUMENT);
    CHECK(shooter.Known().empty());
    shooter.Fires(players);
    CHECK(shooter.Known().size() == 1);

    // Nothing of it is left in the next life, nor after the bot was put elsewhere.
    std::vector<bb_player_state> selfDead = players;
    selfDead[0].flags = 0;
    bb_bot_hurt(shooter.bot, EnemyEntity);
    shooter.Fires(selfDead);
    bb_bot_hurt(shooter.bot, EnemyEntity);
    shooter.Fires(players);
    CHECK(shooter.Known().empty());
    bb_bot_hurt(shooter.bot, EnemyEntity);
    bb_bot_forget(shooter.bot);
    bb_bot_hurt(shooter.bot, EnemyEntity);
    shooter.Fires(players);
    CHECK(shooter.Known().empty());

    // A new bot, one that follows the host, and none.
    Shooter fresh(Reaction);
    bb_bot_hurt(fresh.bot, EnemyEntity);
    fresh.Fires(players);
    CHECK(fresh.Known().empty());
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_PASSTHROUGH;
    bb_bot *follower = nullptr;
    CHECK(bb_bot_create(shooter.world, &desc, &follower) == BB_OK);
    bb_bot_hurt(follower, EnemyEntity);
    const bb_snapshot snapshot = Snapshot(shooter.time, players);
    CHECK(bb_bot_think(follower, &snapshot, &command) == BB_OK);
    CHECK(bb_bot_known_enemies(follower, nullptr, 0) == 0);
    bb_bot_destroy(follower);
    bb_bot_hurt(nullptr, EnemyEntity);
}

// Whom the counter-terrorists rotate for goes by the newer of where an enemy was seen and
// heard, and by nobody whom only a bot sees that has not noticed him.
void TestRotateKinds() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int SecondEnemyEntity = EnemyEntity + 1;
    constexpr int NearEntity = EnemyEntity + 2;
    constexpr int FarEntity = EnemyEntity + 3;
    constexpr float FarX = -1600.0f;
    constexpr std::uint32_t Live = BB_PLAYER_ALIVE | BB_PLAYER_BOT;
    const TeamModel model;
    // The enemies at the site in sight of the near player, or far from it and firing.
    const auto scene = [&](bool atSite) {
        const std::uint32_t flags = atSite ? Live : Live | BB_PLAYER_FIRING;
        std::vector<bb_player_state> players = {
            Player(EnemyEntity, BB_TEAM_TERRORIST, atSite ? EnemyX : FarX, EnemyY, flags),
            Player(SecondEnemyEntity, BB_TEAM_TERRORIST, atSite ? EnemyX - 60.0f : FarX, EnemyY, flags),
            Player(NearEntity, BB_TEAM_CT, SelfX, 0.0f, Live), Player(FarEntity, BB_TEAM_CT, FarX, -EnemyY, Live) };
        players[2].view_angles.y = EnemyYaw;
        players[3].view_angles.y = -90.0f;
        return players;
    };
    const auto rotates = [&](const std::vector<bool> &atSite, bool noticed) {
        Coordinator counters(BB_TEAM_CT);
        if (!noticed) {
            counters.SetNoticed(NearEntity, 0);
        }

        float time = 1.0f;
        bb_round_state round {};
        round.time_remaining = TimerFrozen;
        std::vector<bb_player_state> players = scene(false);
        const auto count = static_cast<std::uint32_t>(players.size());
        counters.Update(world, model, players.data(), count, round, time);
        round.time_remaining = TimerLive;
        for (const bool there : atSite) {
            time += TellSeconds;
            players = scene(there);
            counters.Update(world, model, players.data(), count, round, time);
        }

        Vec3 site;
        return counters.Rotate(FarEntity, site);
    };
    CHECK(!rotates({ false }, true));
    CHECK(rotates({ true }, true));
    CHECK(rotates({ false, true }, true));
    CHECK(!rotates({ false, true }, false));
    CHECK(!rotates({ true }, false));
}

// A teammate in a fight (the counter-terrorist keeps the round going) draws
// the nearest bots that are not there already;
// once the fight is over they are no longer needed, and a teammate's death
// draws them again.
void TestSupport() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int NearBotEntity = EnemyEntity + 1;
    constexpr int CounterEntity = EnemyEntity + 2;
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    constexpr std::uint32_t Bot = BB_PLAYER_ALIVE | BB_PLAYER_BOT;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, 300.0f, 0.0f, Bot),
        Player(EnemyEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_FIRING),
        Player(NearBotEntity, BB_TEAM_TERRORIST, -300.0f, 50.0f, Bot),
        Player(CounterEntity, BB_TEAM_CT, 450.0f, 450.0f, BB_PLAYER_ALIVE) };
    const auto count = static_cast<std::uint32_t>(players.size());
    bb_round_state round {};
    round.time_remaining = FreezeLeft;
    Coordinator coordinator(BB_TEAM_TERRORIST);
    const TeamModel model;
    coordinator.Update(world, model, players.data(), count, round, 1.0f);
    Vec3 feet;
    CHECK(!coordinator.Support(SelfEntity, feet));
    round.time_remaining = RoundLeft;
    coordinator.Update(world, model, players.data(), count, round, 2.0f);
    CHECK(coordinator.Support(SelfEntity, feet) && Near(feet.x, -400.0f) && Near(feet.y, 0.0f));
    CHECK(!coordinator.Support(NearBotEntity, feet));

    constexpr float AfterFight = 7.0f;
    players[1].flags = BB_PLAYER_ALIVE;
    coordinator.Update(world, model, players.data(), count, round, AfterFight);
    CHECK(!coordinator.Support(SelfEntity, feet));
    players[1].flags = 0;
    coordinator.Update(world, model, players.data(), count, round, AfterFight + 1.0f);
    CHECK(coordinator.Support(SelfEntity, feet) && Near(feet.x, -400.0f));
}

// A person who shoots, a bot of its team that could help it, and two enemies: one the shooter looks at when it
// looks along x and one behind the bot, so that the round goes on when the first one falls.
struct ShooterRound {
    static constexpr int HelperEntity = SelfEntity;
    static constexpr int EnemyAheadEntity = EnemyEntity;
    static constexpr int ShooterEntity = 3;
    static constexpr int OtherEnemyEntity = 4;
    static constexpr float Toward = 0.0f;
    static constexpr float Away = 180.0f;
    static constexpr std::size_t Helper = 0;
    static constexpr std::size_t EnemyAhead = 1;
    static constexpr std::size_t Shooter = 2;

    explicit ShooterRound(const World &map) : world(map) {
        constexpr float FreezeLeft = 5.0f;
        constexpr float RoundLeft = 115.0f;
        constexpr std::uint32_t Bot = BB_PLAYER_ALIVE | BB_PLAYER_BOT;
        // The helper looks away from both enemies: what it sees must not count for the shooter.
        players = { Player(HelperEntity, BB_TEAM_TERRORIST, 100.0f, -400.0f, Bot),
            Player(EnemyAheadEntity, BB_TEAM_CT, 400.0f, 300.0f, BB_PLAYER_ALIVE),
            Player(ShooterEntity, BB_TEAM_TERRORIST, -400.0f, 300.0f, BB_PLAYER_ALIVE),
            Player(OtherEnemyEntity, BB_TEAM_CT, 450.0f, -400.0f, BB_PLAYER_ALIVE) };
        players[Helper].view_angles.y = Away;
        players[Shooter].view_angles.y = Away;
        round.time_remaining = FreezeLeft;
        Update();
        round.time_remaining = RoundLeft;
        Update();
    }

    // The next update of the coordinator, a tenth of a second on.
    void Update(int times = 1) {
        for (int index = 0; index < times; index++) {
            time += 0.1f;
            coordinator.Update(world, model, players.data(), static_cast<std::uint32_t>(players.size()), round, time);
        }
    }

    void Look(float yaw) {
        players[Shooter].view_angles.y = yaw;
    }

    // Whether the bot is sent to the shooter once that one has fired.
    bool CalledByShot() {
        players[Shooter].flags |= BB_PLAYER_FIRING;
        Update();
        players[Shooter].flags &= ~static_cast<std::uint32_t>(BB_PLAYER_FIRING);
        return Called();
    }

    bool Called() const {
        Vec3 feet;
        return coordinator.Support(HelperEntity, feet) && Near(feet.x, players[Shooter].origin.x);
    }

    const World &world;
    Coordinator coordinator { BB_TEAM_TERRORIST };
    const TeamModel model;
    std::vector<bb_player_state> players;
    bb_round_state round {};
    float time = 1.0f;
};

// A shot calls teammates only if the one who fired saw an enemy within the last second.
void TestShotsAtNothing() {
    World world("room");
    CHECK(LoadRoom(world));

    // With the enemies behind it a shot is at nothing, with one in sight it is a fight.
    {
        ShooterRound game(world);
        CHECK(!game.CalledByShot());
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot());
    }

    // It counts whom it saw before it fired, for a second.
    for (const int updates : { 8, 12 }) {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        game.Update();
        CHECK(!game.Called());
        game.Look(ShooterRound::Away);
        game.Update(updates - 1);
        CHECK(game.CalledByShot() == (updates < 10));
    }

    // The enemy it has just killed was one it saw.
    {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        game.Update();
        game.players[ShooterRound::EnemyAhead].flags = 0;
        CHECK(game.CalledByShot());
    }

    // What a teammate sees is not what the shooter saw, though the team knows of it.
    {
        ShooterRound game(world);
        game.players[ShooterRound::Helper].view_angles.y = 0.0f;
        CHECK(!game.CalledByShot());
        constexpr float Reach = 50.0f;
        constexpr float Lately = 1.0f;
        const bb_vec3 &enemy = game.players.back().origin;
        CHECK(game.coordinator.Memory().SawEnemyNear(Vec3(enemy.x, enemy.y, 0.0f), Reach, Lately, game.time));
    }

    // Nor does one see that a flash has blinded.
    {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        game.players[ShooterRound::Shooter].flags |= BB_PLAYER_BLIND;
        CHECK(!game.CalledByShot());
    }

    // A bot with a reaction has seen whom it has noticed; of a person nobody tells that.
    for (const bool noticed : { false, true }) {
        ShooterRound game(world);
        game.players[ShooterRound::Shooter].flags |= BB_PLAYER_BOT;
        const std::uint32_t enemies = noticed ? 1u << (ShooterRound::EnemyAheadEntity - 1) : 0u;
        game.coordinator.SetNoticed(ShooterRound::ShooterEntity, enemies);
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot() == noticed);
    }

    // Two who see the same enemy are both in a fight.
    {
        ShooterRound game(world);
        game.players[ShooterRound::Helper].origin.y = 100.0f;
        game.players[ShooterRound::Helper].view_angles.y = 0.0f;
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot());
    }

    // A death calls whatever the fallen saw.
    {
        ShooterRound game(world);
        CHECK(!game.CalledByShot());
        game.players[ShooterRound::Shooter].flags = 0;
        game.Update();
        CHECK(game.Called());
    }

    // A new round forgets who saw whom.
    {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        game.Update();
        game.Look(ShooterRound::Away);
        const float left = game.round.time_remaining;
        game.round.flags = BB_ROUND_FREEZE_PERIOD;
        game.Update();
        game.round.flags = 0;
        game.round.time_remaining = left;
        CHECK(!game.CalledByShot());
    }
}

// A bot sent to a teammate stays with him: neither the pauses of its own fight nor a nearer teammate move its goal
// to and fro. Calls end with the round.
void TestSteadyHelpers() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int SecondUpdates = 10;
    // Calls last longer than this and shorter than twice it.
    constexpr int CallUpdates = 2 * SecondUpdates;
    constexpr std::uint32_t Firing = BB_PLAYER_FIRING;

    // Bursts of three shots with a pause of half a second, in sight of an enemy, while the other one fights too:
    // the helper is in its own fight from the first shot until a second after the last, and is then sent once.
    {
        ShooterRound game(world);
        bb_player_state &helper = game.players[ShooterRound::Helper];
        game.Look(ShooterRound::Toward);
        helper.view_angles.y = ShooterRound::Toward;
        CHECK(game.CalledByShot());
        game.players[ShooterRound::Shooter].flags |= Firing;
        constexpr int Updates = 80;
        constexpr int LastShot = 42;
        constexpr int BurstUpdates = 8;
        constexpr int BurstShots = 3;
        int changes = 0;
        bool called = true;
        for (int update = 0; update < Updates; update++) {
            const bool shoots = update <= LastShot && update % BurstUpdates < BurstShots;
            helper.flags = shoots ? helper.flags | Firing : helper.flags & ~Firing;
            game.Update();
            changes += game.Called() != called ? 1 : 0;
            called = game.Called();
            CHECK(update > LastShot || !called);
        }

        CHECK(called && changes == 2);
    }

    // A second teammate fights nearer to the helper than the first. It goes to him only when the first call is over.
    {
        ShooterRound game(world);
        constexpr int NearShooterEntity = 5;
        game.players.push_back(
            Player(NearShooterEntity, BB_TEAM_TERRORIST, -200.0f, -200.0f, BB_PLAYER_ALIVE));
        game.players.back().view_angles.y = ShooterRound::Away;
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot());
        game.players[ShooterRound::Shooter].flags |= Firing;
        game.players.back().flags |= Firing;
        game.players.back().view_angles.y = -45.0f;
        for (int update = 0; update < 2 * CallUpdates; update++) {
            game.Update();
            CHECK(game.Called());
        }

        Vec3 feet;
        game.players[ShooterRound::Shooter].flags &= ~Firing;
        game.Update(2 * CallUpdates);
        CHECK(game.coordinator.Support(ShooterRound::HelperEntity, feet) == NearShooterEntity && Near(feet.x, -200.0f));
    }

    // He falls: the helper goes on to where he fell, and not for ever.
    {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot());
        game.Update(CallUpdates);
        CHECK(game.Called());
        game.players[ShooterRound::Shooter].flags = 0;
        game.Update(CallUpdates);
        CHECK(game.Called());
        game.Update(CallUpdates);
        CHECK(!game.Called());
    }

    // A round that starts by its timer alone, without a freeze period, begins without calls, and with new ones.
    {
        ShooterRound game(world);
        constexpr float LateLeft = 20.0f;
        const float left = game.round.time_remaining;
        game.round.time_remaining = LateLeft;
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot());
        game.round.time_remaining = left;
        game.Look(ShooterRound::Away);
        game.Update();
        CHECK(!game.Called());
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot());
    }
}

// A helper is left out only while it is in a fight of its own, by the test that a call goes by.
void TestHelpersThatFire() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr float TowardOtherEnemy = 0.0f;
    constexpr int FightUpdates = 40;
    // How often the helper fires, and for how long.
    constexpr int ShotsApart = 8;
    constexpr int ShotUpdates = 3;

    // The teammate fights all the time. The helper sees no enemy and fires at a wall now and then: it keeps its
    // errand throughout, and the place it is sent to.
    {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        game.players[ShooterRound::Shooter].flags |= BB_PLAYER_FIRING;
        int sent = 0;
        for (int update = 0; update < FightUpdates; update++) {
            std::uint32_t &flags = game.players[ShooterRound::Helper].flags;
            flags &= ~static_cast<std::uint32_t>(BB_PLAYER_FIRING);
            if (update % ShotsApart < ShotUpdates) {
                flags |= BB_PLAYER_FIRING;
            }

            game.Update();
            sent += game.Called() ? 1 : 0;
        }

        CHECK(sent == FightUpdates);
    }

    // With an enemy in its own sight the same shot is a fight. Its shots count for a second after it lost sight of
    // him, and it stays out until a second after the last that did.
    {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        CHECK(game.CalledByShot());
        game.players[ShooterRound::Helper].view_angles.y = TowardOtherEnemy;
        game.players[ShooterRound::Helper].flags |= BB_PLAYER_FIRING;
        CHECK(!game.CalledByShot());
        game.players[ShooterRound::Helper].view_angles.y = ShooterRound::Away;
        game.Update(8);
        CHECK(!game.CalledByShot());
        game.Update(8);
        CHECK(!game.CalledByShot());
        game.Update(2);
        CHECK(game.CalledByShot());
    }

    // To see one without firing is no fight.
    {
        ShooterRound game(world);
        game.Look(ShooterRound::Toward);
        game.players[ShooterRound::Helper].view_angles.y = TowardOtherEnemy;
        CHECK(game.CalledByShot());
    }
}

// With 45 s left, the bomb not down and a terrorist carrying it, the
// terrorists take the bomb site; not earlier, not without a carrier, not
// once it is planted, and never the counter-terrorists.
void TestExecute() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    constexpr float LateLeft = 40.0f;
    constexpr std::uint32_t Carrier = BB_PLAYER_ALIVE | BB_PLAYER_BOT | BB_PLAYER_HAS_BOMB;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f, Carrier),
        Player(EnemyEntity, BB_TEAM_CT, 400.0f, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_BOT) };
    const auto count = static_cast<std::uint32_t>(players.size());
    const TeamModel model;
    Coordinator terrorists(BB_TEAM_TERRORIST);
    Coordinator counters(BB_TEAM_CT);
    bb_round_state round {};
    round.time_remaining = FreezeLeft;
    terrorists.Update(world, model, players.data(), count, round, 1.0f);
    counters.Update(world, model, players.data(), count, round, 1.0f);
    round.time_remaining = RoundLeft;
    terrorists.Update(world, model, players.data(), count, round, 2.0f);
    counters.Update(world, model, players.data(), count, round, 2.0f);
    Vec3 site;
    CHECK(!terrorists.Execute(site));

    round.time_remaining = LateLeft;
    terrorists.Update(world, model, players.data(), count, round, 3.0f);
    counters.Update(world, model, players.data(), count, round, 3.0f);
    CHECK(terrorists.Execute(site) && Length(site - world.GoalAt(GoalFirstObjective).point) < 1.0f);
    CHECK(!counters.Execute(site));

    players[0].flags = BB_PLAYER_ALIVE | BB_PLAYER_BOT;
    terrorists.Update(world, model, players.data(), count, round, 4.0f);
    CHECK(!terrorists.Execute(site));
    players[0].flags = Carrier;
    round.flags = BB_ROUND_BOMB_PLANTED;
    terrorists.Update(world, model, players.data(), count, round, 5.0f);
    CHECK(!terrorists.Execute(site));
}

// A counter-terrorist near the planted bomb waits for a teammate while the
// rest are far and time allows; not with a teammate beside it, not too far
// out, not with too little time, and never a terrorist.
void TestRetake() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int TeammateEntity = EnemyEntity + 1;
    constexpr float NearX = 700.0f;
    constexpr float FarX = 3000.0f;
    constexpr float BesideX = 900.0f;
    constexpr float PlentySeconds = 30.0f;
    constexpr float ShortSeconds = 15.0f;
    constexpr float DefuseSeconds = 10.0f;
    constexpr std::uint32_t Live = BB_PLAYER_ALIVE | BB_PLAYER_BOT;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_CT, NearX, 0.0f, Live),
        Player(TeammateEntity, BB_TEAM_CT, FarX, 0.0f, Live),
        Player(EnemyEntity, BB_TEAM_TERRORIST, 0.0f, 0.0f, Live) };
    const auto count = static_cast<std::uint32_t>(players.size());
    const TeamModel model;
    Coordinator counters(BB_TEAM_CT);
    Coordinator terrorists(BB_TEAM_TERRORIST);
    bb_round_state round {};
    round.flags = BB_ROUND_BOMB_PLANTED;
    counters.Update(world, model, players.data(), count, round, 1.0f);
    terrorists.Update(world, model, players.data(), count, round, 1.0f);
    const Vec3 bomb = FeetPosition(players[2]);
    Vec3 hold;
    CHECK(counters.Retake(SelfEntity, bomb, PlentySeconds, DefuseSeconds, hold)
        && Length(hold - FeetPosition(players[0])) < 1.0f);
    CHECK(!counters.Retake(TeammateEntity, bomb, PlentySeconds, DefuseSeconds, hold));
    CHECK(!counters.Retake(SelfEntity, bomb, ShortSeconds, DefuseSeconds, hold));
    CHECK(!terrorists.Retake(EnemyEntity, bomb, PlentySeconds, DefuseSeconds, hold));

    players[1] = Player(TeammateEntity, BB_TEAM_CT, BesideX, 0.0f, Live);
    counters.Update(world, model, players.data(), count, round, 2.0f);
    CHECK(!counters.Retake(SelfEntity, bomb, PlentySeconds, DefuseSeconds, hold));
}

// Counter-terrorists far from a site where the team sees two enemies go
// there; the near ones stay, and nobody goes once the bomb is down or the
// callouts are old.
void TestRotate() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int SecondEnemyEntity = EnemyEntity + 1;
    constexpr int NearEntity = EnemyEntity + 2;
    constexpr int FarEntity = EnemyEntity + 3;
    constexpr float FarX = -1600.0f;
    constexpr float LaterSeconds = 30.0f;
    constexpr std::uint32_t Live = BB_PLAYER_ALIVE | BB_PLAYER_BOT;
    // The team hears the enemies fire.
    constexpr std::uint32_t Firing = Live | BB_PLAYER_FIRING;
    std::vector<bb_player_state> players = { Player(EnemyEntity, BB_TEAM_TERRORIST, 300.0f, 0.0f, Firing),
        Player(SecondEnemyEntity, BB_TEAM_TERRORIST, 450.0f, 50.0f, Firing),
        Player(NearEntity, BB_TEAM_CT, -300.0f, 0.0f, Live), Player(FarEntity, BB_TEAM_CT, FarX, 0.0f, Live) };
    const auto count = static_cast<std::uint32_t>(players.size());
    const TeamModel model;
    Coordinator counters(BB_TEAM_CT);
    Coordinator terrorists(BB_TEAM_TERRORIST);
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    bb_round_state round {};
    round.time_remaining = FreezeLeft;
    counters.Update(world, model, players.data(), count, round, 0.5f);
    terrorists.Update(world, model, players.data(), count, round, 0.5f);
    round.time_remaining = RoundLeft;
    counters.Update(world, model, players.data(), count, round, 1.0f);
    terrorists.Update(world, model, players.data(), count, round, 1.0f);
    Vec3 site;
    CHECK(counters.Rotate(FarEntity, site) && Length(site - world.GoalAt(GoalFirstObjective).point) < 1.0f);
    CHECK(!counters.Rotate(NearEntity, site));
    CHECK(!terrorists.Rotate(EnemyEntity, site));

    // Quiet since, out of sight: the callouts grow old.
    players[0].flags = Live;
    players[1].flags = Live;
    counters.Update(world, model, players.data(), count, round, LaterSeconds);
    CHECK(!counters.Rotate(FarEntity, site));

    players[0].flags = Firing;
    players[1].flags = Firing;
    round.flags = BB_ROUND_BOMB_PLANTED;
    counters.Update(world, model, players.data(), count, round, LaterSeconds + 1.0f);
    CHECK(!counters.Rotate(FarEntity, site));
}

// The terrorist bot nearest a dropped bomb fetches it and keeps the role,
// unless a person of its team stands by it; a counter-terrorist bot guards
// it once its team has seen it; every terrorist bot guards a planted bomb.
void TestBombRoles() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr float Lane = 300.0f;
    constexpr float BombX = 200.0f;
    constexpr int NearEntity = 3;
    constexpr int FarEntity = 4;
    constexpr int GuardEntity = 5;
    constexpr int PersonEntity = 6;
    constexpr float FreezeLeft = 5.0f;
    constexpr float RoundLeft = 115.0f;
    constexpr std::uint32_t Bot = BB_PLAYER_ALIVE | BB_PLAYER_BOT;
    std::vector<bb_player_state> players = { Player(NearEntity, BB_TEAM_TERRORIST, 100.0f, Lane, Bot),
        Player(FarEntity, BB_TEAM_TERRORIST, -400.0f, Lane, Bot),
        Player(GuardEntity, BB_TEAM_CT, -300.0f, Lane, Bot) };
    // The counter-terrorist looks away from the bomb at first.
    players[2].view_angles.y = 180.0f;
    const TeamModel model;
    Coordinator terrorists(BB_TEAM_TERRORIST);
    Coordinator counters(BB_TEAM_CT);
    bb_round_state round {};
    float time = 1.0f;
    const auto update = [&]() {
        const auto count = static_cast<std::uint32_t>(players.size());
        terrorists.Update(world, model, players.data(), count, round, time);
        counters.Update(world, model, players.data(), count, round, time);
        time += 0.5f;
    };

    round.time_remaining = FreezeLeft;
    update();
    round.time_remaining = RoundLeft;
    update();
    CHECK(terrorists.BombRole(NearEntity) == BB_BOMB_ROLE_NONE);

    round.flags = BB_ROUND_BOMB_LOOSE;
    round.bomb = { BombX, Lane, PlayerZ };
    update();
    CHECK(terrorists.BombRole(NearEntity) == BB_BOMB_ROLE_FETCH);
    CHECK(terrorists.BombRole(FarEntity) == BB_BOMB_ROLE_NONE);
    CHECK(counters.BombRole(GuardEntity) == BB_BOMB_ROLE_NONE);

    // Looking at it, but blinded or with smoke before it, it finds none either.
    players[2].view_angles.y = 0.0f;
    players[2].flags |= BB_PLAYER_BLIND;
    update();
    CHECK(counters.BombRole(GuardEntity) == BB_BOMB_ROLE_NONE);
    players[2].flags &= ~static_cast<std::uint32_t>(BB_PLAYER_BLIND);
    const bb_smoke cloud = { { 0.0f, Lane, 0.0f }, CloudRadius };
    CHECK(world.Smoke().Set(&cloud, 1));
    update();
    CHECK(counters.BombRole(GuardEntity) == BB_BOMB_ROLE_NONE);
    world.Smoke().Clear();

    // The fetcher keeps its role as another bot comes nearer.
    players[0].origin.x = -350.0f;
    players[1].origin.x = 150.0f;
    update();
    CHECK(terrorists.BombRole(NearEntity) == BB_BOMB_ROLE_FETCH);
    CHECK(terrorists.BombRole(FarEntity) == BB_BOMB_ROLE_NONE);
    CHECK(counters.BombRole(GuardEntity) == BB_BOMB_ROLE_GUARD_LOOSE);

    // A person by the bomb picks it up.
    players.push_back(Player(PersonEntity, BB_TEAM_TERRORIST, BombX, Lane - 100.0f, BB_PLAYER_ALIVE));
    update();
    CHECK(terrorists.BombRole(NearEntity) == BB_BOMB_ROLE_NONE);
    CHECK(terrorists.BombRole(FarEntity) == BB_BOMB_ROLE_NONE);
    players.pop_back();

    round.flags = BB_ROUND_BOMB_PLANTED;
    update();
    CHECK(terrorists.BombRole(NearEntity) == BB_BOMB_ROLE_GUARD_PLANTED);
    CHECK(terrorists.BombRole(FarEntity) == BB_BOMB_ROLE_GUARD_PLANTED);
    CHECK(counters.BombRole(GuardEntity) == BB_BOMB_ROLE_NONE);
}

constexpr int FirstHostage = 40;
constexpr int SecondHostage = 41;
constexpr std::uint32_t LiveBot = BB_PLAYER_ALIVE | BB_PLAYER_BOT;

bb_hostage Hostage(int entity, float x, float y, int leader = 0) {
    bb_hostage hostage {};
    hostage.entity_index = entity;
    hostage.feet = { x, y, 0.0f };
    hostage.leader = leader;
    return hostage;
}

// A live round of a team that plays for hostages, told where they are before each
// update.
struct HostageRound {
    HostageRound(const World &map, std::vector<bb_player_state> start, int team = BB_TEAM_CT)
        : world(map), coordinator(team), players(std::move(start)) {
        constexpr float FreezeLeft = 5.0f;
        constexpr float RoundLeft = 115.0f;
        round.time_remaining = FreezeLeft;
        Update();
        round.time_remaining = RoundLeft;
        Update();
    }

    void Update(float seconds = 0.1f) {
        time += seconds;
        coordinator.SetHostages(hostages, zones);
        coordinator.Update(world, model, players.data(), static_cast<std::uint32_t>(players.size()), round, time);
    }

    int Role(int entity) const {
        int hostage = 0;
        return coordinator.HostageRole(entity, hostage);
    }

    // The hostage the player with this entity index fetches, or 0.
    int Fetches(int entity) const {
        int hostage = 0;
        return coordinator.HostageRole(entity, hostage) == BB_HOSTAGE_ROLE_FETCH ? hostage : 0;
    }

    const World &world;
    Coordinator coordinator;
    const TeamModel model;
    std::vector<bb_player_state> players;
    std::vector<bb_hostage> hostages;
    std::vector<Vec3> zones;
    bb_round_state round {};
    float time = 1.0f;
};

// One bot fetches a free hostage, who leads some rescues them or takes one more on
// the way, and a person beside a hostage is left to take it.
void TestHostageRoles() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int First = 3;
    constexpr int Second = 4;
    constexpr int Third = 5;
    constexpr int Terrorist = 6;
    constexpr int Person = 7;
    const bb_player_state enemy = Player(Terrorist, BB_TEAM_TERRORIST, 450.0f, 450.0f, LiveBot);
    const std::vector<bb_player_state> team = { Player(First, BB_TEAM_CT, -250.0f, 0.0f, LiveBot),
        Player(Second, BB_TEAM_CT, -400.0f, 0.0f, LiveBot), Player(Third, BB_TEAM_CT, -480.0f, 0.0f, LiveBot), enemy };

    // The nearest fetches, and keeps to it as another comes nearer. Dead, the next one
    // that does not fight takes over.
    {
        HostageRound game(world, team);
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_NONE);
        game.hostages = { Hostage(FirstHostage, -150.0f, 0.0f) };
        game.zones = { Vec3(-450.0f, 0.0f, 0.0f) };
        game.Update();
        CHECK(game.Fetches(First) == FirstHostage);
        CHECK(game.Role(Second) == BB_HOSTAGE_ROLE_NONE && game.Role(Third) == BB_HOSTAGE_ROLE_NONE);
        CHECK(game.Role(Terrorist) == BB_HOSTAGE_ROLE_NONE);
        game.players[1].origin.x = -160.0f;
        game.Update();
        CHECK(game.Fetches(First) == FirstHostage && game.Role(Second) == BB_HOSTAGE_ROLE_NONE);
        game.players[0].flags = 0;
        game.players[1].flags |= BB_PLAYER_FIRING;
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_NONE && game.Role(Second) == BB_HOSTAGE_ROLE_NONE);
        CHECK(game.Fetches(Third) == FirstHostage);

        // A fetcher that begins to fight remains the fetcher.
        game.players[2].flags |= BB_PLAYER_FIRING;
        game.Update();
        CHECK(game.Fetches(Third) == FirstHostage);
    }

    // With one that follows, the zone nearer than the next hostage: to the zone, and
    // another bot fetches.
    {
        HostageRound game(world, team);
        game.hostages = { Hostage(FirstHostage, -200.0f, 0.0f, First), Hostage(SecondHostage, 450.0f, 0.0f) };
        game.zones = { Vec3(-300.0f, 0.0f, 0.0f) };
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_RESCUE);
        CHECK(game.Fetches(Second) == SecondHostage && game.Role(Third) == BB_HOSTAGE_ROLE_NONE);
    }

    // The hostage nearer: that one first, and nobody else goes; not with too little
    // time for both walks.
    constexpr float LittleTime = 20.0f;
    for (const bool late : { false, true }) {
        HostageRound game(world, team);
        game.hostages = { Hostage(FirstHostage, -200.0f, 0.0f, First), Hostage(SecondHostage, -150.0f, 0.0f) };
        game.zones = { Vec3(1700.0f, 0.0f, 0.0f) };
        if (late) {
            game.round.time_remaining = LittleTime;
        }

        game.Update();
        CHECK(game.Fetches(First) == (late ? 0 : SecondHostage));
        CHECK(game.Role(First) == (late ? BB_HOSTAGE_ROLE_RESCUE : BB_HOSTAGE_ROLE_FETCH));
        CHECK((game.Fetches(Second) == SecondHostage) == late);
        CHECK(game.Role(Third) == BB_HOSTAGE_ROLE_NONE);

        // Once that one follows too, both go to the zone.
        game.hostages[1].leader = First;
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_RESCUE && game.Role(Second) == BB_HOSTAGE_ROLE_NONE);
    }

    // A person beside the only free hostage has ten seconds to take it.
    {
        HostageRound game(world, team);
        game.players.push_back(Player(Person, BB_TEAM_CT, -100.0f, 50.0f, BB_PLAYER_ALIVE));
        game.hostages = { Hostage(FirstHostage, -150.0f, 0.0f) };
        game.zones = { Vec3(-450.0f, 0.0f, 0.0f) };
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_NONE);
        game.Update(9.0f);
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_NONE && game.Role(Person) == BB_HOSTAGE_ROLE_NONE);
        game.Update(1.5f);
        CHECK(game.Fetches(First) == FirstHostage);
    }

    // A person who comes to the hostage of a bot on its way there does not stop it.
    {
        HostageRound game(world, team);
        game.players.push_back(Player(Person, BB_TEAM_CT, 1700.0f, 0.0f, BB_PLAYER_ALIVE));
        game.hostages = { Hostage(FirstHostage, -150.0f, 0.0f) };
        game.zones = { Vec3(-450.0f, 0.0f, 0.0f) };
        game.Update();
        CHECK(game.Fetches(First) == FirstHostage);
        game.players.back().origin.x = -100.0f;
        game.Update();
        CHECK(game.Fetches(First) == FirstHostage);
        game.Update(5.0f);
        CHECK(game.Fetches(First) == FirstHostage);

        // Unless that one leads it away.
        game.hostages[0].leader = Person;
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_NONE);
    }

    // A hostage that is gone, none at all, the other team, and a round that is not live.
    {
        HostageRound game(world, team);
        game.hostages = { Hostage(FirstHostage, -150.0f, 0.0f), Hostage(SecondHostage, 450.0f, 0.0f) };
        game.zones = { Vec3(-450.0f, 0.0f, 0.0f) };
        game.Update();
        CHECK(game.Fetches(First) == FirstHostage);
        game.hostages.erase(game.hostages.begin());
        game.Update();
        CHECK(game.Fetches(First) == SecondHostage);
        game.hostages.clear();
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_NONE);
        game.hostages = { Hostage(FirstHostage, -150.0f, 0.0f) };
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_FETCH);
        game.players[3].flags = 0;
        game.Update();
        CHECK(game.Role(First) == BB_HOSTAGE_ROLE_NONE);

        HostageRound other(world, { enemy, team[0] }, BB_TEAM_TERRORIST);
        other.hostages = { Hostage(FirstHostage, -150.0f, 0.0f) };
        other.Update();
        CHECK(other.Role(Terrorist) == BB_HOSTAGE_ROLE_NONE && other.Role(First) == BB_HOSTAGE_ROLE_NONE);
    }

    // The fetcher is not sent to a teammate's fight, nor to the site the enemy is at.
    for (const bool told : { false, true }) {
        Vec3 feet;
        HostageRound fight(world, { Player(First, BB_TEAM_CT, 300.0f, 0.0f, LiveBot),
                                      Player(Person, BB_TEAM_CT, -300.0f, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_FIRING),
                                      enemy });
        HostageRound attack(world, { Player(Terrorist, BB_TEAM_TERRORIST, 300.0f, 0.0f, LiveBot | BB_PLAYER_FIRING),
                                       Player(Person, BB_TEAM_TERRORIST, 450.0f, 50.0f, LiveBot | BB_PLAYER_FIRING),
                                       Player(Second, BB_TEAM_CT, -300.0f, 0.0f, LiveBot),
                                       Player(First, BB_TEAM_CT, -1600.0f, 0.0f, LiveBot) });
        if (told) {
            fight.hostages = { Hostage(FirstHostage, 450.0f, 0.0f) };
            attack.hostages = { Hostage(FirstHostage, -1650.0f, 0.0f) };
        }

        fight.Update();
        attack.Update();
        CHECK((fight.Fetches(First) != 0) == told && (attack.Fetches(First) != 0) == told);
        CHECK((fight.coordinator.Support(First, feet) != 0) != told);
        CHECK(attack.coordinator.Rotate(First, feet) != told);
    }
}

// The one that fetches is placed where its hostage is, and one that rescues where the
// zone is; without hostages a coordinator draws as it did.
void TestHostagePlaces() {
    constexpr float Width = 448.0f;
    constexpr int Regions = 4;
    std::vector<TestArea> areas;
    for (int index = 0; index < Regions; index++) {
        const auto id = static_cast<std::uint32_t>(index + 1);
        const float west = static_cast<float>(index - Regions / 2) * Width;
        areas.push_back({ id, west, -Width * 0.5f, west + Width, Width * 0.5f, 0.0f, { id - 1, id + 1 } });
    }

    World world("room");
    std::string error;
    const std::vector<std::uint8_t> bsp = RoomMap(NodeLinks::Tree, RoomEntities);
    const std::vector<std::uint8_t> nav = NavFile(areas, static_cast<std::uint32_t>(bsp.size()));
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    CHECK(world.RegionCount() == Regions);
    TeamModel model;
    const std::vector<std::uint8_t> file = TeamModelFile();
    CHECK(model.Load(file.data(), file.size(), error));

    constexpr int First = 3;
    constexpr int Second = 4;
    constexpr int Terrorist = 6;
    constexpr int Decisions = 50;
    constexpr float WestX = -700.0f;
    constexpr float EastX = 700.0f;
    std::vector<bb_player_state> players = { Player(First, BB_TEAM_CT, 100.0f, 0.0f, LiveBot),
        Player(Second, BB_TEAM_CT, -850.0f, 0.0f, LiveBot),
        Player(Terrorist, BB_TEAM_TERRORIST, 450.0f, 0.0f, LiveBot) };
    const auto count = static_cast<std::uint32_t>(players.size());
    const int west = world.RegionFor(Vec3(WestX, 0.0f, 0.0f));
    const int east = world.RegionFor(Vec3(EastX, 0.0f, 0.0f));
    CHECK(west >= 0 && east >= 0 && west != east);
    Coordinator told(BB_TEAM_CT, 1);
    Coordinator empty(BB_TEAM_CT, 1);
    Coordinator plain(BB_TEAM_CT, 1);
    const std::vector<Vec3> zones = { Vec3(WestX, 0.0f, 0.0f) };
    bb_round_state round {};
    round.time_remaining = 5.0f;
    float time = 1.0f;
    for (Coordinator *coordinator : { &told, &empty, &plain }) {
        coordinator->Update(world, model, players.data(), count, round, time);
    }

    round.time_remaining = 300.0f;
    bool moved = false;
    int last = -1;
    for (int decision = 0; decision < 2 * Decisions; decision++) {
        const bool rescues = decision >= Decisions;
        time += TeamStaySeconds;
        // On the move, so it is sent on, and always nearer the hostage than the other.
        players[0].origin.x = (static_cast<float>(decision % Regions) - 1.5f) * Width;
        told.SetHostages({ Hostage(FirstHostage, rescues ? 100.0f : EastX, 0.0f, rescues ? First : 0) }, zones);
        empty.SetHostages({}, zones);
        for (Coordinator *coordinator : { &told, &empty, &plain }) {
            coordinator->Update(world, model, players.data(), count, round, time);
        }

        CHECK(told.Destination(First) == (rescues ? west : east));
        CHECK(told.Destination(Second) >= 0);
        CHECK(empty.Destination(First) == plain.Destination(First));
        CHECK(empty.Destination(Second) == plain.Destination(Second));
        moved = moved || (last >= 0 && plain.Destination(First) != last);
        last = plain.Destination(First);
    }

    CHECK(moved);
}

// A coordinator that goes by where its bots went sends one on the way it runs, and lets one that stood stay. What it
// makes of people is as before, and so is all of it once it goes by its model alone again.
void TestPlanByCourse() {
    constexpr float Width = 448.0f;
    constexpr int Regions = 4;
    std::vector<TestArea> areas;
    for (int index = 0; index < Regions; index++) {
        const auto id = static_cast<std::uint32_t>(index + 1);
        const float west = static_cast<float>(index - Regions / 2) * Width;
        areas.push_back({ id, west, -Width * 0.5f, west + Width, Width * 0.5f, 0.0f, { id - 1, id + 1 } });
    }

    World world("room");
    std::string error;
    const std::vector<std::uint8_t> bsp = RoomMap();
    const std::vector<std::uint8_t> nav = NavFile(areas, static_cast<std::uint32_t>(bsp.size()));
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    CHECK(world.RegionCount() == Regions);
    TeamModel model;
    const std::vector<std::uint8_t> file = TeamModelFile();
    CHECK(model.Load(file.data(), file.size(), error));

    constexpr int BotEntity = 3;
    constexpr int PersonEntity = 4;
    constexpr int EnemyBotEntity = 6;
    constexpr float UpdateSeconds = 0.1f;
    constexpr float Sure = 40.0f;
    constexpr int StoodHere = 3;
    constexpr int Seeds = 20;
    const auto regionAt = [&world](float x) {
        return world.RegionFor(Vec3(x, 0.0f, 0.0f));
    };
    // The model does not count, and all of a way toward a region, or a stand in it, makes it certain.
    CoursePlan plan {};
    plan[StoodHere] = Sure;
    plan.back() = Sure;
    // From the second area from the west: a run to the third, then a stand there.
    constexpr float Start = -300.0f;
    constexpr float Run = 400.0f;
    int strayed = 0;
    for (int seed = 1; seed <= Seeds; seed++) {
        for (const float side : { 1.0f, -1.0f }) {
            Coordinator told(BB_TEAM_CT, static_cast<std::uint64_t>(seed));
            Coordinator plain(BB_TEAM_CT, static_cast<std::uint64_t>(seed));
            Coordinator again(BB_TEAM_CT, static_cast<std::uint64_t>(seed));
            told.PlanByCourse(&plan);
            again.PlanByCourse(&plan);
            again.PlanByCourse(nullptr);
            std::vector<bb_player_state> players = {
                Player(BotEntity, BB_TEAM_CT, side * Start, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_BOT),
                Player(PersonEntity, BB_TEAM_CT, side * Start, 50.0f, BB_PLAYER_ALIVE),
                Player(EnemyBotEntity, BB_TEAM_TERRORIST, 450.0f, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_BOT) };
            bb_round_state round {};
            round.time_remaining = 5.0f;
            float time = 1.0f;
            const auto update = [&](float x) {
                players[0].origin.x = side * x;
                players[1].origin.x = side * x;
                for (Coordinator *coordinator : { &told, &plain, &again }) {
                    coordinator->Update(world, model, players.data(), static_cast<std::uint32_t>(players.size()), round,
                        time);
                }

                CHECK(told.Destination(PersonEntity) == plain.Destination(PersonEntity));
                CHECK(again.Destination(BotEntity) == plain.Destination(BotEntity));
                time += UpdateSeconds;
            };
            update(Start);
            round.time_remaining = 300.0f;
            constexpr int RunUpdates = 21;
            for (int step = 0; step <= RunUpdates; step++) {
                update(Start + Run * static_cast<float>(step) / static_cast<float>(RunUpdates));
            }

            const float end = Start + Run;
            const int there = regionAt(side * end);
            const int beyond = regionAt(side * (end + Width));
            CHECK(there != regionAt(side * Start) && there != beyond);
            const auto ahead = [&](int region) {
                return region == there || region == beyond;
            };
            CHECK(ahead(told.Destination(BotEntity)));
            strayed += ahead(plain.Destination(BotEntity)) ? 0 : 1;
            constexpr int StandUpdates = 50;
            for (int step = 0; step < StandUpdates; step++) {
                update(end);
            }

            CHECK(told.Destination(BotEntity) == there);
            strayed += plain.Destination(BotEntity) == there ? 0 : 1;
        }
    }

    // By its model alone every region is as likely.
    CHECK(strayed > Seeds);
}

// By the numbers that were learned from people a bot on the run is sent back the way it came less often. That ends
// with a model that holds none, and it is not so while the team hears an enemy fire.
void TestPlanByPeople() {
    constexpr float Width = 448.0f;
    constexpr int Regions = 6;
    std::vector<TestArea> areas;
    for (int index = 0; index < Regions; index++) {
        const auto id = static_cast<std::uint32_t>(index + 1);
        const float west = static_cast<float>(index - Regions / 2) * Width;
        areas.push_back({ id, west, -Width * 0.5f, west + Width, Width * 0.5f, 0.0f, { id - 1, id + 1 } });
    }

    const std::vector<std::uint8_t> bsp = RoomMap();
    const std::vector<std::uint8_t> nav = NavFile(areas, static_cast<std::uint32_t>(bsp.size()));
    bb_world_desc desc {};
    desc.map_name = "room";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    const std::vector<std::uint8_t> file = TeamModelFile();

    constexpr int BotEntity = 3;
    constexpr int FarEnemy = 6;
    constexpr float UpdateSeconds = 0.1f;
    constexpr int Seeds = 60;
    // From one end to the other, at 100 units a second. A destination lasts for 8 s and more.
    constexpr float Start = -1300.0f;
    constexpr float Step = 10.0f;
    constexpr int RunUpdates = 250;
    enum Kind { People, Plain, Ended, Kinds };
    std::array<int, Kinds> back {};
    bool ended = true;
    bool sameInFights = true;
    for (int game = 0; game < 2 * Seeds; game++) {
        const bool fires = game >= Seeds;
        std::array<bb_coordinator *, Kinds> teams {};
        for (bb_coordinator *&team : teams) {
            CHECK(bb_coordinator_create(world, file.data(), static_cast<std::uint32_t>(file.size()), BB_TEAM_CT,
                      static_cast<std::uint64_t>(game + 1), &team)
                == BB_OK);
        }

        bb_coordinator_plan_by_people(teams[People]);
        bb_coordinator_plan_by_people(teams[Ended]);
        CHECK(bb_coordinator_plan_by_course(teams[Ended], nullptr) == 0);
        std::array<bb_player_state, 2> players = {
            Player(BotEntity, BB_TEAM_CT, Start, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_BOT),
            Player(FarEnemy, BB_TEAM_TERRORIST, -Start, 0.0f, BB_PLAYER_ALIVE | BB_PLAYER_BOT) };
        bb_player_state &player = players.front();
        // A clock that jumps up is that of a new round.
        bb_round_state round {};
        round.time_remaining = 5.0f;
        for (bb_coordinator *team : teams) {
            bb_coordinator_update(team, players.data(), static_cast<std::uint32_t>(players.size()), &round,
                UpdateSeconds);
        }

        round.time_remaining = 300.0f;
        players.back().flags |= fires ? BB_PLAYER_FIRING : 0u;
        for (int update = 0; update < RunUpdates; update++) {
            player.origin.x = Start + Step * static_cast<float>(update);
            // One that fires runs along, behind the bot's back.
            players.back().origin.x = fires ? player.origin.x - Width : -Start;
            std::array<bb_vec3, Kinds> points {};
            for (std::size_t kind = 0; kind < teams.size(); kind++) {
                bb_coordinator_update(teams[kind], players.data(), static_cast<std::uint32_t>(players.size()), &round,
                    UpdateSeconds * static_cast<float>(update + 2));
                CHECK(bb_coordinator_destination(teams[kind], BotEntity, &points[kind]) >= 0);
                back[kind] += !fires && points[kind].x < player.origin.x - Width ? 1 : 0;
            }

            ended = ended && points[Ended].x == points[Plain].x;
            sameInFights = sameInFights && (!fires || points[People].x == points[Plain].x);
        }

        for (bb_coordinator *team : teams) {
            bb_coordinator_destroy(team);
        }
    }

    CHECK(ended && sameInFights);
    CHECK(back[Plain] > Seeds && 3 * back[People] < 2 * back[Plain]);
    bb_coordinator_plan_by_people(nullptr);
    bb_world_destroy(world);
}

// Who leads hostages waits for one that fell far behind until it is near again, but
// not without an end.
void TestHostageWaits() {
    World world("room");
    CHECK(LoadRoom(world));
    constexpr int Leader = 3;
    constexpr int Other = 4;
    constexpr float LeaderX = 450.0f;
    HostageRound game(world, { Player(Leader, BB_TEAM_CT, LeaderX, 0.0f, LiveBot),
                                 Player(Other, BB_TEAM_CT, LeaderX, 50.0f, LiveBot),
                                 Player(5, BB_TEAM_TERRORIST, 450.0f, 450.0f, LiveBot) });
    game.zones = { Vec3(480.0f, 0.0f, 0.0f) };
    const auto behind = [&](float distance, float seconds) {
        game.hostages = { Hostage(FirstHostage, LeaderX - 50.0f, 0.0f, Leader),
            Hostage(SecondHostage, LeaderX - distance, 0.0f, Leader) };
        game.Update(seconds);
        CHECK(!game.coordinator.WaitsForHostages(Other));
        return game.coordinator.WaitsForHostages(Leader);
    };

    CHECK(!behind(499.0f, 0.1f));
    CHECK(behind(501.0f, 0.1f));
    CHECK(behind(300.0f, 0.1f));
    CHECK(!behind(199.0f, 0.1f));
    CHECK(!behind(300.0f, 0.1f));

    // One that stays behind: ten seconds, then three on the way, then again.
    CHECK(behind(600.0f, 0.1f));
    CHECK(behind(600.0f, 9.5f));
    CHECK(!behind(600.0f, 1.0f));
    CHECK(!behind(600.0f, 2.5f));
    CHECK(behind(600.0f, 1.0f));

    // Nobody waits for one that follows no more.
    game.hostages = { Hostage(FirstHostage, LeaderX - 50.0f, 0.0f, Leader),
        Hostage(SecondHostage, LeaderX - 600.0f, 0.0f) };
    game.Update();
    CHECK(!game.coordinator.WaitsForHostages(Leader));
    CHECK(!game.coordinator.WaitsForHostages(0));
}

void TestLostEnemy() {
    World world("room");
    CHECK(LoadRoom(world));

    // An enemy in view goes behind the pillar: the bot knows where its head
    // was, but saw it there itself only until then.
    constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f, Alive),
        Player(EnemyEntity, BB_TEAM_CT, -200.0f, 200.0f, Alive) };
    Observer observer;
    Features features {};
    Action previous;
    constexpr float Start = 10.0f;
    constexpr float Hidden = 0.25f;
    CHECK(observer.Observe(world, Snapshot(Start, players), previous, false, features));
    Vec3 head;
    float age = 0.0f;
    CHECK(!observer.LostEnemy(world, Start, 1.0f, head, age));
    CHECK(observer.SawEnemyWithin(Start, 0.5f));

    players[1].origin = bb_vec3 { 200.0f, 0.0f, PlayerZ };
    CHECK(observer.Observe(world, Snapshot(Start + Hidden, players), previous, true, features));
    CHECK(observer.LostEnemy(world, Start + Hidden, 1.0f, head, age));
    CHECK(Near(age, Hidden));
    CHECK(Near(head.x, -200.0f));
    CHECK(Near(head.y, 200.0f));
    CHECK(!observer.LostEnemy(world, Start + 2.0f, 1.0f, head, age));

    // The bot aims at its head: straight ahead, 45 degrees to the left.
    float yaw = 0.0f;
    float pitch = 0.0f;
    AimTowards(players[0], head, yaw, pitch);
    CHECK(Near(yaw, 45.0f, 0.01f));
    CHECK(Near(pitch, 0.0f, 0.01f));

    // Bullets cross open space; none pierce the 64-unit pillar, and a knife
    // or pistol goes through no wall at all.
    constexpr int Ak47 = 28;
    constexpr int Awp = 18;
    constexpr int Knife = 29;
    const Vec3 eye(-400.0f, 0.0f, PlayerZ);
    CHECK(BulletReaches(world, eye, Vec3(-200.0f, 200.0f, PlayerZ), Ak47));
    CHECK(BulletReaches(world, eye, Vec3(-200.0f, 200.0f, PlayerZ), Knife));
    CHECK(!BulletReaches(world, eye, Vec3(200.0f, 0.0f, PlayerZ), Ak47));
    CHECK(!BulletReaches(world, eye, Vec3(200.0f, 0.0f, PlayerZ), Awp));
    CHECK(!BulletReaches(world, eye, Vec3(200.0f, 0.0f, PlayerZ), Knife));
    World empty("empty");
    CHECK(!BulletReaches(empty, eye, Vec3(-200.0f, 200.0f, PlayerZ), Ak47));
}

} // namespace

int main(int argc, char **argv) {
    const std::string directory = argc > 1 ? argv[1] : ".";
    TestLayout();
    TestRateBins();
    TestActions();
    TestTurnGlide();
    TestTurnGlideFollows();
    TestGlidingView();
    TestHalf();
    TestObserver();
    TestSmokeClouds();
    TestSenses();
    TestCallouts();
    TestCalloutsUnseen();
    TestSupport();
    TestShotsAtNothing();
    TestSteadyHelpers();
    TestHelpersThatFire();
    TestExecute();
    TestRetake();
    TestRotate();
    TestBombRoles();
    TestHostageRoles();
    TestHostagePlaces();
    TestHostageWaits();
    TestLostEnemy();
    TestExport(directory);
    TestExportClock(directory);
    TestExportGaps(directory);
    TestExportKeys(directory);
    TestThreatFiles();
    TestLookout();
    TestBlindLookout();
    TestLookCost();
    TestAppearancePoint();
    TestThreatToWatch();
    TestThreatBuilder(directory);
    TestSeenPlayers();
    TestDenseLayer();
    TestHiddenLayers();
    TestTeamHiddenLayers();
    TestModel();
    TestLearnedBot(directory);
    TestDecisionCount();
    TestHeldFire();
    TestBlindCover(directory);
    TestSkillRange();
    TestSettle(directory);
    TestSettleSlows(directory);
    TestPreaim(directory);
    TestSkillWhilePlaying(directory);
    TestReaction();
    TestReactionAddsUp();
    TestReactionBehind();
    TestReactionKeepsMemory();
    TestReactionOverGap();
    TestReactionNextLife();
    TestReactionFire();
    TestReactionOdds(directory);
    TestOddsOff(directory);
    TestRein();
    TestLooksRange();
    TestLooksOff(directory);
    TestHandOnlySteers(directory);
    TestLooksAreNotCharged(directory);
    TestLooksPayNoHeight(directory);
    TestLooksAreNotPaidForTheView(directory);
    TestHandSteers();
    TestHandIsTold();
    TestHandLooksAhead();
    TestHandIsToldTheSide();
    TestBotKnowsWhereEnemiesComeIntoSight();
    TestBotKnowsSightsOfWhereItWalks();
    TestBotLooksWhereItsStepOpens();
    TestHandLeavesTurning();
    TestHandIsToldTheSize();
    TestHandKnowsItsTurns();
    TestHandCaps();
    TestHandEndsEvenly();
    TestLooksRein(directory);
    TestLooksGoal(directory);
    TestLooksPull();
    TestLooksRules(directory);
    TestLooksSteer();
    TestLooksSlowServer();
    TestLooksFastest();
    TestLooksFollow();
    TestLooksOwnWay();
    TestLooksBorder();
    TestLooksEnd();
    TestLooksForget();
    TestLookStyles();
    TestReactionWhilePlaying();
    TestKnownEnemies();
    TestTeamKnowsEnemy();
    TestCalloutOut();
    TestCalloutKinds();
    TestCalloutIn();
    TestCalloutHeard();
    TestLookoutPending();
    TestLookoutToldAgain();
    TestReactionInTeam();
    TestHurtTurns();
    TestHurtFromNear();
    TestHurtHoldsFire();
    TestHurtFiresOn();
    TestHurtKnows();
    TestHurtByTwo();
    TestHurtAtTheBest(directory);
    TestHurtInTeam();
    TestHurtByNobody();
    TestRotateKinds();
    TestTeam();
    TestPlanByCourse();
    TestPlanByPeople();
    TestReplay(directory);
    TestReplayKeepsInputs(directory);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d feature check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("features: all checks passed");
    return 0;
}
