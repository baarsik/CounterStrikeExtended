#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"
#include "map/bsp.h"
#include "map/ways.h"
#include "map_fixture.h"

using namespace botbrain_fixture;

namespace {

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "botbrain_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr int ThinkingBotEntity = 3;
constexpr int OtherPlayerEntity = 7;
constexpr std::size_t PlayerCount = 2;

// Compares fields, not bytes: struct padding has no defined value.
bool SameCommand(const bb_command &left, const bb_command &right) {
    return left.view_angles.x == right.view_angles.x && left.view_angles.y == right.view_angles.y
        && left.view_angles.z == right.view_angles.z && left.forward_move == right.forward_move
        && left.side_move == right.side_move && left.up_move == right.up_move && left.buttons == right.buttons
        && left.impulse == right.impulse && left.msec == right.msec;
}

bb_command SampleCommand() {
    bb_command command {};
    command.view_angles = { -12.5f, 271.25f, 0.0f };
    command.forward_move = 250.0f;
    command.side_move = -250.0f;
    command.up_move = 0.0f;
    command.buttons = static_cast<uint16_t>((1u << 0) | (1u << 2));
    command.impulse = 0;
    command.msec = 33;
    return command;
}

bb_command MarkerCommand() {
    bb_command command {};
    command.forward_move = -1.0f;
    command.msec = 1;
    return command;
}

struct Fixture {
    bb_player_state players[PlayerCount] {};
    bb_snapshot snapshot {};

    Fixture() {
        players[0].entity_index = OtherPlayerEntity;
        players[0].team = BB_TEAM_CT;
        players[0].flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        players[1].entity_index = ThinkingBotEntity;
        players[1].team = BB_TEAM_TERRORIST;
        players[1].flags = BB_PLAYER_ALIVE | BB_PLAYER_BOT;

        snapshot.time = 12.0f;
        snapshot.players = players;
        snapshot.player_count = PlayerCount;
        snapshot.self = 1;
        snapshot.fallback = SampleCommand();
    }
};

void TestWorldLifetime() {
    bb_world *world = nullptr;
    CHECK(bb_world_create(nullptr, &world) == BB_INVALID_ARGUMENT);

    bb_world_desc desc {};
    CHECK(bb_world_create(&desc, &world) == BB_INVALID_ARGUMENT);

    desc.map_name = "de_dust2";
    CHECK(bb_world_create(&desc, nullptr) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    CHECK(world != nullptr);
    CHECK(std::strcmp(bb_world_map_name(world), "de_dust2") == 0);
    CHECK(std::strcmp(bb_world_map_name(nullptr), "") == 0);

    bb_world_destroy(world);
    bb_world_destroy(nullptr);

    // Map data needs both files, and malformed data is refused.
    const std::uint8_t garbage[] = { 1, 2, 3, 4 };
    bb_world *mapped = nullptr;
    desc.bsp_data = garbage;
    desc.bsp_size = sizeof(garbage);
    CHECK(bb_world_create(&desc, &mapped) == BB_INVALID_MAP_DATA);
    desc.nav_data = garbage;
    desc.nav_size = sizeof(garbage);
    CHECK(bb_world_create(&desc, &mapped) == BB_INVALID_MAP_DATA);
    CHECK(mapped == nullptr);
}

void TestBotLifetime() {
    bb_world_desc worldDesc {};
    worldDesc.map_name = "de_inferno";
    bb_world *world = nullptr;
    CHECK(bb_world_create(&worldDesc, &world) == BB_OK);

    bb_bot_desc desc {};
    desc.policy = BB_POLICY_PASSTHROUGH;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(nullptr, &desc, &bot) == BB_INVALID_ARGUMENT);
    CHECK(bb_bot_create(world, nullptr, &bot) == BB_INVALID_ARGUMENT);
    CHECK(bb_bot_create(world, &desc, nullptr) == BB_INVALID_ARGUMENT);

    constexpr int UnknownPolicy = 99;
    bb_bot_desc unknown {};
    unknown.policy = static_cast<bb_policy>(UnknownPolicy);
    CHECK(bb_bot_create(world, &unknown, &bot) == BB_INVALID_ARGUMENT);
    CHECK(bot == nullptr);

    bb_bot_desc negative = desc;
    negative.temperature = -1.0f;
    CHECK(bb_bot_create(world, &negative, &bot) == BB_INVALID_ARGUMENT);
    bb_bot_desc undefined = desc;
    undefined.temperature = std::numeric_limits<float>::quiet_NaN();
    CHECK(bb_bot_create(world, &undefined, &bot) == BB_INVALID_ARGUMENT);
    constexpr float AboveModelOnset = 1.5f;
    bb_bot_desc eager = desc;
    eager.onset = AboveModelOnset;
    CHECK(bb_bot_create(world, &eager, &bot) == BB_INVALID_ARGUMENT);
    bb_bot_desc negativeOnset = desc;
    negativeOnset.onset = -1.0f;
    CHECK(bb_bot_create(world, &negativeOnset, &bot) == BB_INVALID_ARGUMENT);
    bb_bot_desc undefinedOnset = desc;
    undefinedOnset.onset = std::numeric_limits<float>::quiet_NaN();
    CHECK(bb_bot_create(world, &undefinedOnset, &bot) == BB_INVALID_ARGUMENT);
    bb_bot_desc unknownOdds = desc;
    unknownOdds.odds_off = BB_ODDS_ALL + 1;
    CHECK(bb_bot_create(world, &unknownOdds, &bot) == BB_INVALID_ARGUMENT);
    CHECK(bot == nullptr);

    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    CHECK(bot != nullptr);
    CHECK(bb_bot_policy(bot) == BB_POLICY_PASSTHROUGH);

    bb_bot_destroy(bot);
    bb_bot_destroy(nullptr);
    bb_world_destroy(world);
}

void TestPassThrough() {
    bb_world_desc worldDesc {};
    worldDesc.map_name = "de_nuke";
    bb_world *world = nullptr;
    bb_bot_desc desc {};
    bb_bot *bot = nullptr;
    CHECK(bb_world_create(&worldDesc, &world) == BB_OK);
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);

    Fixture fixture;
    bb_command command = MarkerCommand();
    CHECK(bb_bot_think(bot, &fixture.snapshot, &command) == BB_OK);
    CHECK(SameCommand(command, fixture.snapshot.fallback));

    bb_bot_destroy(bot);
    bb_world_destroy(world);
}

// Every rejected call must leave the caller's command untouched.
void CheckRejected(bb_bot *bot, const bb_snapshot *snapshot) {
    bb_command command = MarkerCommand();
    CHECK(bb_bot_think(bot, snapshot, &command) == BB_INVALID_ARGUMENT);
    CHECK(SameCommand(command, MarkerCommand()));
}

void TestRejectedInput() {
    bb_world_desc worldDesc {};
    worldDesc.map_name = "cs_office";
    bb_world *world = nullptr;
    bb_bot_desc desc {};
    bb_bot *bot = nullptr;
    CHECK(bb_world_create(&worldDesc, &world) == BB_OK);
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);

    Fixture valid;
    bb_command command = MarkerCommand();
    CHECK(bb_bot_think(nullptr, &valid.snapshot, &command) == BB_INVALID_ARGUMENT);
    CHECK(bb_bot_think(bot, &valid.snapshot, nullptr) == BB_INVALID_ARGUMENT);
    CheckRejected(bot, nullptr);

    const float notANumber = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();

    Fixture noPlayers;
    noPlayers.snapshot.player_count = 0;
    CheckRejected(bot, &noPlayers.snapshot);

    Fixture missingPlayers;
    missingPlayers.snapshot.players = nullptr;
    CheckRejected(bot, &missingPlayers.snapshot);

    Fixture selfOutOfRange;
    selfOutOfRange.snapshot.self = PlayerCount;
    CheckRejected(bot, &selfOutOfRange.snapshot);

    Fixture badTime;
    badTime.snapshot.time = notANumber;
    CheckRejected(bot, &badTime.snapshot);

    Fixture badAngle;
    badAngle.snapshot.fallback.view_angles.y = notANumber;
    CheckRejected(bot, &badAngle.snapshot);

    Fixture badMove;
    badMove.snapshot.fallback.side_move = infinity;
    CheckRejected(bot, &badMove.snapshot);

    bb_bot_destroy(bot);
    bb_world_destroy(world);
}

// A box in the east of the room, low enough to jump onto.
constexpr float BoxTop = 40.0f;

std::vector<std::uint8_t> BoxMap() {
    return BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
}

// The room with a wall across it, whose only opening is shut by a grate of 20
// health; a breakable crate stands in the north of the room.
std::vector<std::uint8_t> GrateMap() {
    using namespace botbrain_fixture;
    const std::string health = "\"health\" \"20\"\n";
    const TestBrush grate { { 204.0f, -32.0f, 0.0f }, { 212.0f, 32.0f, RoomHeight }, "func_breakable", health };
    const TestBrush wall { { 300.0f, 200.0f, 0.0f }, { 310.0f, 210.0f, 50.0f }, "func_wall", "" };
    const TestBrush crate { { -300.0f, 300.0f, 0.0f }, { -236.0f, 364.0f, 40.0f }, "func_breakable", health };
    return BoxesMap({ { 200.0f, -RoomHalfWidth, 216.0f, -32.0f, RoomHeight },
                        { 200.0f, 32.0f, 216.0f, RoomHalfWidth, RoomHeight } },
        { grate, wall, crate });
}

bb_world *CreateWorld(const std::vector<std::uint8_t> &map) {
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(map.size()));
    bb_world_desc desc {};
    desc.map_name = "test_boxes";
    desc.bsp_data = map.data();
    desc.bsp_size = static_cast<std::uint32_t>(map.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    return world;
}

// Whether a map could be used once it has a navigation mesh.
void TestMapCheck() {
    const std::vector<std::uint8_t> map = BoxMap();
    const std::uint32_t size = static_cast<std::uint32_t>(map.size());
    CHECK(bb_map_check(map.data(), size) == BB_OK);
    CHECK(bb_map_check(map.data(), size / 2) == BB_INVALID_MAP_DATA);
    const std::uint8_t garbage[] = { 1, 2, 3, 4 };
    CHECK(bb_map_check(garbage, sizeof(garbage)) == BB_INVALID_MAP_DATA);
    CHECK(bb_map_check(map.data(), 0) == BB_INVALID_MAP_DATA);
    CHECK(bb_map_check(nullptr, size) == BB_INVALID_ARGUMENT);
}

void TestWorldMapCrc() {
    CHECK(bb_world_map_crc(nullptr) == 0);
    bb_world_desc desc {};
    desc.map_name = "de_dust2";
    bb_world *unmapped = nullptr;
    CHECK(bb_world_create(&desc, &unmapped) == BB_OK);
    CHECK(bb_world_map_crc(unmapped) == 0);
    bb_world_destroy(unmapped);

    const std::vector<std::uint8_t> map = BoxMap();
    std::uint32_t expected = 0;
    std::string error;
    CHECK(cse::botbrain::MapCrc(map.data(), map.size(), expected, error));
    bb_world *world = CreateWorld(map);
    CHECK(expected != 0 && bb_world_map_crc(world) == expected);
    bb_world_destroy(world);
}

void TestRouteMoveNames() {
    const char *const names[] = { "walk", "crouch", "drop", "jump", "crouchjump", "gap", "ladder", "way", "ride",
        "teleport", "break" };
    CHECK(sizeof(names) / sizeof(names[0]) == BB_ROUTE_MOVES);
    for (int move = 0; move < BB_ROUTE_MOVES; move++) {
        CHECK(std::strcmp(bb_route_move_name(move), names[move]) == 0);
    }

    CHECK(std::strcmp(bb_route_move_name(-1), "unknown") == 0);
    CHECK(std::strcmp(bb_route_move_name(BB_ROUTE_MOVES), "unknown") == 0);
    CHECK(std::strcmp(bb_route_move_name(std::numeric_limits<std::int32_t>::max()), "unknown") == 0);
}

// A route for a player that stands at a takeoff the whole time: no move while
// the game holds it, then one that fails and names itself, once: no jump gets it off
// the ground until the time for all of it is over. A new round starts the route afresh.
void TestRouteOverInterface() {
    constexpr float FrameSeconds = 0.01f;
    constexpr float Reach = 64.0f;
    constexpr float MoveLimit = 5.0f;
    constexpr int FrozenFrames = 500;
    constexpr int MostFrames = 600;
    constexpr int JumpMove = 3;
    bb_world_new_round(nullptr);
    bb_world *world = CreateWorld(BoxMap());
    bb_route *route = nullptr;
    CHECK(bb_route_create(world, &route) == BB_OK);
    const bb_vec3 destination = { 250.0f, 0.0f, BoxTop };
    bb_route_set_destination(route, &destination);

    bb_player_state self {};
    self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    self.origin = { 120.0f, 24.0f, StandingHalfHeight };
    bb_movement movement {};
    movement.gravity = 800.0f;
    movement.max_speed = 250.0f;
    movement.flags = BB_MOVEMENT_FROZEN;
    bb_route_result result {};
    float time = 100.0f;
    bool still = true;
    for (int frame = 0; frame < FrozenFrames; frame++) {
        CHECK(bb_route_update(route, &self, &movement, time, Reach, &result) == BB_OK);
        still = still && result.flags == BB_ROUTE_PATH && result.event.kind == BB_ROUTE_EVENT_NONE;
        time += FrameSeconds;
    }

    CHECK(still);
    movement.flags = 0;
    CHECK(bb_route_update(route, &self, &movement, time, Reach, &result) == BB_OK);
    CHECK(result.flags == (BB_ROUTE_PATH | BB_ROUTE_STEER));

    // A new round in the middle of the move: a new one begins, and no event.
    constexpr float HalfLimit = MoveLimit * 0.5f;
    const float began = time;
    while (time < began + HalfLimit) {
        time += FrameSeconds;
        CHECK(bb_route_update(route, &self, &movement, time, Reach, &result) == BB_OK);
        CHECK(result.event.kind == BB_ROUTE_EVENT_NONE);
    }

    bb_world_new_round(world);
    const float again = time + FrameSeconds;
    int events = 0;
    bb_route_event event {};
    float failedAt = 0.0f;
    for (int frame = 0; frame < MostFrames && events == 0; frame++) {
        time += FrameSeconds;
        CHECK(bb_route_update(route, &self, &movement, time, Reach, &result) == BB_OK);
        if (result.event.kind != BB_ROUTE_EVENT_NONE) {
            event = result.event;
            failedAt = time;
            events++;
        }
    }

    constexpr float Tolerance = 0.05f;
    CHECK(events == 1);
    CHECK(event.kind == BB_ROUTE_EVENT_FAILED && event.cause == BB_ROUTE_CAUSE_TIME);
    CHECK(event.move == JumpMove);
    CHECK(failedAt > again + MoveLimit - Tolerance && failedAt < again + MoveLimit + Tolerance);
    CHECK(event.seconds > MoveLimit - Tolerance && event.seconds < MoveLimit + Tolerance);
    CHECK(std::fabs(event.from.x - self.origin.x) < 1.0f && std::fabs(event.from.y - self.origin.y) < 1.0f);
    CHECK(std::fabs(event.from.z) < 1.0f && std::fabs(event.to.z - BoxTop) < 1.0f);
    CHECK(bb_route_update(route, &self, &movement, time + FrameSeconds, Reach, &result) == BB_OK);
    CHECK(result.event.kind == BB_ROUTE_EVENT_NONE);

    bb_route_destroy(route);
    bb_world_destroy(world);
}

// Tired legs delay the jump onto something high, and a stamina that is no number
// is refused.
void TestRouteStamina() {
    constexpr float HighTop = 56.0f;
    constexpr float FrameSeconds = 0.01f;
    constexpr float Reach = 64.0f;
    constexpr float JustJumped = 1315.0f;
    constexpr float LongestWait = 2.0f;
    const bb_vec3 destination = { 250.0f, 24.0f, HighTop };
    // Where the run-up to the box begins.
    bb_player_state self {};
    self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    self.origin = { 104.0f, 24.0f, StandingHalfHeight };
    bb_movement movement {};
    movement.gravity = 800.0f;
    movement.max_speed = 250.0f;
    bb_world *world = CreateWorld(BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, HighTop } }));
    // Seconds until the route asks for a jump; the player stands still.
    const auto waits = [&](float staminaMs) {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        bb_route_set_destination(route, &destination);
        bb_route_result result {};
        float waited = 0.0f;
        for (; waited < LongestWait && (result.buttons & BB_BUTTON_JUMP) == 0; waited += FrameSeconds) {
            movement.stamina_ms = staminaMs - waited * 1000.0f;
            CHECK(bb_route_update(route, &self, &movement, 100.0f + waited, Reach, &result) == BB_OK);
        }

        bb_route_destroy(route);
        return waited;
    };
    const float rested = waits(0.0f);
    const float tired = waits(JustJumped);
    CHECK(rested < 0.3f);
    CHECK(tired > rested + 0.8f && tired < rested + 1.1f);
    // More than a jump leaves counts as that.
    CHECK(std::fabs(waits(std::numeric_limits<float>::max()) - LongestWait) < 0.1f);

    bb_route *route = nullptr;
    CHECK(bb_route_create(world, &route) == BB_OK);
    bb_route_result result {};
    for (const float value : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
        movement.stamina_ms = value;
        CHECK(bb_route_update(route, &self, &movement, 100.0f, Reach, &result) == BB_INVALID_ARGUMENT);
    }

    movement.stamina_ms = 0.0f;
    CHECK(bb_route_update(route, &self, &movement, 100.0f, Reach, &result) == BB_OK);

    // Nor is a player taken that is nowhere or moves without measure. One far off the
    // map has no way.
    bb_route_set_destination(route, &destination);
    for (const float value : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
        bb_player_state lost = self;
        lost.origin.x = value;
        CHECK(bb_route_update(route, &lost, &movement, 100.0f, Reach, &result) == BB_INVALID_ARGUMENT);
        bb_player_state wild = self;
        wild.velocity.y = value;
        CHECK(bb_route_update(route, &wild, &movement, 100.0f, Reach, &result) == BB_INVALID_ARGUMENT);
    }

    for (const float value : { -1.0e30f, 1.0e30f }) {
        bb_player_state away = self;
        away.origin = { value, value, value };
        CHECK(bb_route_update(route, &away, &movement, 100.0f, Reach, &result) == BB_OK);
        CHECK((result.flags & BB_ROUTE_PATH) == 0);
    }

    bb_route_destroy(route);
    bb_world_destroy(world);
}

} // namespace

// The brushes a world wants told of, and what it refuses.
void TestWorldBrushes() {
    constexpr std::uint32_t Grate = 1;
    constexpr std::uint32_t Wall = 2;
    constexpr std::uint32_t Crate = 3;
    constexpr std::uint32_t Unset = 77;
    CHECK(bb_world_brushes(nullptr, nullptr, 0) == 0);
    CHECK(bb_world_set_brushes(nullptr, nullptr, 0) == BB_INVALID_ARGUMENT);
    bb_world *plain = CreateWorld(BoxMap());
    CHECK(bb_world_brushes(plain, nullptr, 0) == 0);
    bb_world_destroy(plain);

    bb_world *world = CreateWorld(GrateMap());
    std::uint32_t models[] = { Unset, Unset, Unset };
    CHECK(bb_world_brushes(world, nullptr, 3) == 2);
    CHECK(bb_world_brushes(world, models, 1) == 2);
    CHECK(models[0] == Grate && models[1] == Unset);
    CHECK(bb_world_brushes(world, models, 3) == 2);
    CHECK(models[0] == Grate && models[1] == Crate && models[2] == Unset);

    // Whether a route leads through the grate now.
    const auto leads = [world](std::uint32_t flags) {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        const bb_vec3 destination = { 400.0f, 0.0f, 0.0f };
        bb_route_set_destination(route, &destination);
        bb_player_state self {};
        self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        self.origin = { 0.0f, 100.0f, StandingHalfHeight };
        bb_movement movement {};
        movement.gravity = 800.0f;
        movement.max_speed = 250.0f;
        movement.flags = flags;
        bb_route_result result {};
        CHECK(bb_route_update(route, &self, &movement, 100.0f, 64.0f, &result) == BB_OK);
        bb_route_destroy(route);
        return (result.flags & BB_ROUTE_PATH) != 0;
    };
    CHECK(!leads(BB_MOVEMENT_BREAKS));
    bb_brush_state whole {};
    whole.model = Grate;
    whole.flags = BB_BRUSH_BREAKABLE;
    whole.health = 20.0f;
    bb_brush_state gone {};
    gone.model = Grate;
    gone.flags = BB_BRUSH_GONE;
    CHECK(bb_world_set_brushes(world, nullptr, 1) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_set_brushes(world, nullptr, 0) == BB_OK);
    CHECK(bb_world_set_brushes(world, &whole, 1) == BB_OK);
    CHECK(leads(BB_MOVEMENT_BREAKS));
    CHECK(!leads(0));

    // One value that is not finite, and nothing changes.
    const float undefined = std::numeric_limits<float>::quiet_NaN();
    for (int value = 0; value < 3; value++) {
        bb_brush_state brushes[] = { gone, whole };
        brushes[1].model = Crate;
        float *const values[] = { &brushes[1].health, &brushes[1].origin.y, &brushes[1].velocity.z };
        *values[value] = undefined;
        CHECK(bb_world_set_brushes(world, brushes, 2) == BB_INVALID_ARGUMENT);
        CHECK(!leads(0));
    }

    // Models the world does not list, and the last of two states for one.
    bb_brush_state others[] = { gone, gone, gone, gone };
    others[0].model = Wall;
    others[1].model = 0;
    others[2].model = Unset;
    others[3].model = std::numeric_limits<std::uint32_t>::max();
    CHECK(bb_world_set_brushes(world, others, 4) == BB_OK);
    CHECK(!leads(0));
    const bb_brush_state twice[] = { gone, whole };
    CHECK(bb_world_set_brushes(world, twice, 2) == BB_OK);
    CHECK(!leads(0));
    CHECK(bb_world_set_brushes(world, &gone, 1) == BB_OK);
    CHECK(leads(0));
    // A new round does not mend it: the host tells.
    bb_world_new_round(world);
    CHECK(leads(0));

    // No spot behind it is worth holding, though a bot could get there.
    constexpr float GrateX = 212.0f;
    int spots = 0;
    for (const float x : { -300.0f, 0.0f, 300.0f }) {
        const int region = bb_world_region(world, { x, 0.0f, 0.0f });
        bb_vec3 spot {};
        for (std::uint32_t seed = 0; seed < 4; seed++) {
            if (bb_world_hold_spot(world, region, 0, seed, &spot) != 0) {
                CHECK(spot.x < GrateX);
                spots++;
            }
        }
    }

    CHECK(spots > 0);
    bb_world_destroy(world);
}

// The hostages a host tells a coordinator: what is refused leaves the last ones in
// force.
void TestHostageList() {
    constexpr int HostageEntity = 40;
    bb_world *world = CreateWorld(BoxMap());
    bb_coordinator *coordinator = nullptr;
    CHECK(bb_coordinator_create(world, nullptr, 0, BB_TEAM_CT, 1, &coordinator) == BB_OK);
    bb_player_state players[PlayerCount] {};
    players[0].entity_index = ThinkingBotEntity;
    players[0].team = BB_TEAM_CT;
    players[0].flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND | BB_PLAYER_BOT;
    players[0].origin = { -400.0f, 0.0f, StandingHalfHeight };
    players[1].entity_index = OtherPlayerEntity;
    players[1].team = BB_TEAM_TERRORIST;
    players[1].flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    players[1].origin = { 450.0f, 450.0f, StandingHalfHeight };
    bb_round_state round {};
    float time = 1.0f;
    const auto fetched = [&]() {
        round.time_remaining = time == 1.0f ? 5.0f : 115.0f;
        bb_coordinator_update(coordinator, players, PlayerCount, &round, time);
        time += 1.0f;
        int32_t hostage = 0;
        const int role = bb_coordinator_hostage_role(coordinator, ThinkingBotEntity, &hostage);
        CHECK((role == BB_HOSTAGE_ROLE_FETCH) == (hostage != 0));
        CHECK(bb_coordinator_hostage_role(coordinator, ThinkingBotEntity, nullptr) == role);
        return hostage;
    };

    const bb_hostage good = { HostageEntity, { -300.0f, 0.0f, 0.0f }, 0 };
    const bb_vec3 zone = { -450.0f, 0.0f, 0.0f };
    CHECK(fetched() == 0);
    CHECK(fetched() == 0);
    CHECK(bb_coordinator_set_hostages(coordinator, &good, 1, &zone, 1) == BB_OK);
    CHECK(fetched() == HostageEntity);

    const auto refused = [&](const bb_hostage *hostages, std::uint32_t count, const bb_vec3 *points,
                             std::uint32_t pointCount) {
        CHECK(bb_coordinator_set_hostages(coordinator, hostages, count, points, pointCount)
            == BB_INVALID_ARGUMENT);
        CHECK(fetched() == HostageEntity);
    };

    bb_hostage other = good;
    other.entity_index = HostageEntity + 1;
    const std::vector<bb_hostage> many(BB_MAX_HOSTAGES + 1, other);
    const std::vector<bb_vec3> points(BB_MAX_RESCUE_POINTS + 1, zone);
    CHECK(bb_coordinator_set_hostages(nullptr, &good, 1, &zone, 1) == BB_INVALID_ARGUMENT);
    refused(many.data(), BB_MAX_HOSTAGES + 1, &zone, 1);
    refused(&other, 1, points.data(), BB_MAX_RESCUE_POINTS + 1);
    refused(nullptr, 1, &zone, 1);
    refused(&other, 1, nullptr, 1);
    for (const float value : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
        bb_hostage bad = other;
        bad.feet.y = value;
        refused(&bad, 1, &zone, 1);
        const bb_vec3 nowhere = { 0.0f, 0.0f, value };
        refused(&other, 1, &nowhere, 1);
    }

    for (const int entity : { 0, -1 }) {
        bb_hostage bad = other;
        bad.entity_index = entity;
        refused(&bad, 1, &zone, 1);
    }

    for (const int leader : { 33, -1 }) {
        bb_hostage bad = other;
        bad.leader = leader;
        refused(&bad, 1, &zone, 1);
    }

    CHECK(bb_coordinator_set_hostages(coordinator, &other, 1, &zone, 1) == BB_OK);
    CHECK(fetched() == HostageEntity + 1);
    CHECK(bb_coordinator_waits_for_hostages(coordinator, ThinkingBotEntity) == 0);
    CHECK(bb_coordinator_set_hostages(coordinator, nullptr, 0, nullptr, 0) == BB_OK);
    CHECK(fetched() == 0);
    CHECK(bb_coordinator_hostage_role(nullptr, ThinkingBotEntity, nullptr) == BB_HOSTAGE_ROLE_NONE);
    CHECK(bb_coordinator_waits_for_hostages(nullptr, ThinkingBotEntity) == 0);
    bb_coordinator_destroy(coordinator);
    bb_world_destroy(world);
}

// The clouds a host tells its world. Whether smoke hides the dropped bomb from
// a counter-terrorist bot that looks at it shows which ones count.
void TestWorldSmoke() {
    constexpr float CloudRadius = 115.0f;
    constexpr float NotANumber = std::numeric_limits<float>::quiet_NaN();
    constexpr float Infinite = std::numeric_limits<float>::infinity();
    bb_world *world = CreateWorld(BoxMap());
    const auto sees = [world]() {
        bb_coordinator *coordinator = nullptr;
        CHECK(bb_coordinator_create(world, nullptr, 0, BB_TEAM_CT, 1, &coordinator) == BB_OK);
        bb_player_state players[PlayerCount] {};
        bb_player_state &guard = players[0];
        guard.entity_index = ThinkingBotEntity;
        guard.team = BB_TEAM_CT;
        guard.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND | BB_PLAYER_BOT;
        guard.origin = { -400.0f, 0.0f, StandingHalfHeight };
        // An enemy far from both keeps the round going.
        players[1].entity_index = OtherPlayerEntity;
        players[1].team = BB_TEAM_TERRORIST;
        players[1].flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        players[1].origin = { 450.0f, 450.0f, StandingHalfHeight };
        // A round begins when its timer is set back.
        bb_round_state round {};
        round.time_remaining = 5.0f;
        bb_coordinator_update(coordinator, players, PlayerCount, &round, 1.0f);
        round.flags = BB_ROUND_BOMB_LOOSE;
        round.bomb = { -100.0f, 0.0f, 0.0f };
        round.time_remaining = 115.0f;
        bb_coordinator_update(coordinator, players, PlayerCount, &round, 2.0f);
        const int role = bb_coordinator_bomb_role(coordinator, ThinkingBotEntity);
        bb_coordinator_destroy(coordinator);
        return role == BB_BOMB_ROLE_GUARD_LOOSE;
    };

    const bb_smoke between = { { -250.0f, 0.0f, 0.0f }, CloudRadius };
    const bb_smoke elsewhere = { { 0.0f, 400.0f, 0.0f }, CloudRadius };
    CHECK(sees());
    CHECK(bb_world_set_smoke(world, &between, 1) == BB_OK);
    CHECK(!sees());

    // What is refused leaves the clouds told before.
    CHECK(bb_world_set_smoke(nullptr, &elsewhere, 1) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_set_smoke(nullptr, nullptr, 0) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_set_smoke(world, nullptr, 1) == BB_INVALID_ARGUMENT);
    const std::vector<bb_smoke> most(BB_MAX_SMOKES + 1, elsewhere);
    CHECK(bb_world_set_smoke(world, most.data(), BB_MAX_SMOKES + 1) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_set_smoke(world, most.data(), std::numeric_limits<std::uint32_t>::max()) == BB_INVALID_ARGUMENT);
    for (const float value : { NotANumber, Infinite, -Infinite }) {
        for (int field = 0; field < 4; field++) {
            bb_smoke clouds[] = { elsewhere, elsewhere };
            float *const fields[] = { &clouds[1].center.x, &clouds[1].center.y, &clouds[1].center.z,
                &clouds[1].radius };
            *fields[field] = value;
            CHECK(bb_world_set_smoke(world, clouds, 2) == BB_INVALID_ARGUMENT);
        }
    }

    for (const float radius : { 0.0f, -CloudRadius }) {
        const bb_smoke cloud = { elsewhere.center, radius };
        CHECK(bb_world_set_smoke(world, &cloud, 1) == BB_INVALID_ARGUMENT);
    }

    CHECK(!sees());

    // Those told next replace them, also none at all, and a new round clears them.
    CHECK(bb_world_set_smoke(world, most.data(), BB_MAX_SMOKES) == BB_OK);
    CHECK(sees());
    CHECK(bb_world_set_smoke(world, &between, 1) == BB_OK);
    CHECK(!sees());
    CHECK(bb_world_set_smoke(world, nullptr, 0) == BB_OK);
    CHECK(sees());
    CHECK(bb_world_set_smoke(world, &between, 1) == BB_OK);
    bb_world_new_round(world);
    CHECK(sees());
    bb_world_destroy(world);
}

// A bot in front of a grate is asked to look at it, attack it with its view on
// it, and go on once it is gone.
void TestBreakingOverInterface() {
    constexpr std::int32_t Usp = 16;
    constexpr std::int32_t Knife = 29;
    constexpr int BreakMove = 10;
    bb_world *world = CreateWorld(GrateMap());
    bb_brush_state brush {};
    brush.model = 1;
    brush.flags = BB_BRUSH_BREAKABLE;
    brush.health = 20.0f;
    CHECK(bb_world_set_brushes(world, &brush, 1) == BB_OK);
    bb_route *route = nullptr;
    CHECK(bb_route_create(world, &route) == BB_OK);
    const bb_vec3 destination = { 400.0f, 0.0f, 0.0f };
    bb_route_set_destination(route, &destination);
    bb_player_state self {};
    self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    self.origin = { 120.0f, 0.0f, StandingHalfHeight };
    self.weapon_id = Usp;
    self.weapon_clip = 12;
    bb_movement movement {};
    movement.gravity = 800.0f;
    movement.max_speed = 250.0f;
    movement.flags = BB_MOVEMENT_BREAKS;
    bb_route_result result {};
    constexpr float Reach = 64.0f;
    constexpr float FrameSeconds = 0.01f;
    constexpr std::uint32_t Asked =
        BB_ROUTE_PATH | BB_ROUTE_STEER | BB_ROUTE_LOOK | BB_ROUTE_BREAK | BB_ROUTE_KNIFE;
    float time = 100.0f;
    const auto update = [&]() {
        time += FrameSeconds;
        CHECK(bb_route_update(route, &self, &movement, time, Reach, &result) == BB_OK);
    };
    update();
    CHECK(result.flags == Asked);
    CHECK((result.buttons & BB_BUTTON_ATTACK) != 0);
    CHECK(result.look.x > 203.0f && result.look.x < 213.0f && std::fabs(result.look.y) < 32.0f);

    // Looking aside, or with the pitch turned the wrong way up.
    self.view_angles.y = 90.0f;
    update();
    CHECK(result.flags == Asked && (result.buttons & BB_BUTTON_ATTACK) == 0);
    self.view_angles.y = 0.0f;
    self.view_angles.x = 60.0f;
    update();
    CHECK((result.buttons & BB_BUTTON_ATTACK) == 0);
    self.view_angles.x = 0.0f;

    // A view that is not a number is on nothing.
    for (const float broken : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
        for (const bool tilts : { false, true }) {
            const bb_vec3 straight = self.view_angles;
            (tilts ? self.view_angles.x : self.view_angles.y) = broken;
            constexpr int Updates = 40;
            for (int count = 0; count < Updates; count++) {
                update();
                CHECK(result.flags == Asked && (result.buttons & BB_BUTTON_ATTACK) == 0);
            }

            self.view_angles = straight;
        }
    }

    // A knife does not reach from here.
    self.weapon_id = Knife;
    self.weapon_clip = -1;
    update();
    CHECK(result.flags == Asked && (result.buttons & BB_BUTTON_ATTACK) == 0);

    brush.flags = BB_BRUSH_GONE;
    CHECK(bb_world_set_brushes(world, &brush, 1) == BB_OK);
    update();
    CHECK(result.event.kind == BB_ROUTE_EVENT_LANDED && result.event.move == BreakMove);
    CHECK(result.flags == BB_ROUTE_PATH);
    bb_route_destroy(route);
    bb_world_destroy(world);
}

// Pushes against something on the way over the interface: what is refused, and
// how two routes of a world come to agree that it is blocked.
void TestPushOverInterface() {
    constexpr float FrameSeconds = 0.01f;
    constexpr float Reach = 64.0f;
    constexpr float Run = 250.0f;
    constexpr float BlockSeconds = 20.0f;
    constexpr float MapSeconds = 1.0f;
    constexpr float PersonSeconds = 3.0f;
    constexpr float NotANumber = std::numeric_limits<float>::quiet_NaN();
    constexpr float Infinity = std::numeric_limits<float>::infinity();
    bb_world *world = CreateWorld(BoxMap());
    const bb_vec3 destination = { 400.0f, 0.0f, 0.0f };
    bb_player_state self {};
    self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    self.origin = { 0.0f, 200.0f, StandingHalfHeight };
    bb_movement movement {};
    movement.gravity = 800.0f;
    movement.max_speed = Run;
    float time = 100.0f;
    // How long a player without a way past pushes until its route says so,
    // negative when it never does; block is what it then said.
    bb_block block {};
    const auto pushes = [&](bb_route *route, int entity, std::uint32_t flags, const bb_push &wanted, float seconds) {
        self.entity_index = entity;
        movement.flags = flags;
        const float start = time;
        while (time < start + seconds) {
            bb_route_result result {};
            CHECK(bb_route_update(route, &self, &movement, time, Reach, &result) == BB_OK);
            bb_push push = wanted;
            push.yaw += result.path_yaw;
            const int stuck = bb_route_push(route, &self, &push, time, &block);
            time += FrameSeconds;
            if (stuck != 0) {
                return time - start;
            }
        }

        return -1.0f;
    };
    const auto create = [&] {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        bb_route_set_destination(route, &destination);
        return route;
    };
    // A route's first push counts for more than a frame.
    constexpr float Tolerance = 0.15f;
    constexpr float Longest = 5.0f;
    const bb_push map = { 0.0f, Run, BB_OBSTACLE_MAP };

    // Without the flag, and before the first update.
    bb_route *first = create();
    CHECK(bb_route_push(first, &self, &map, time, &block) == 0);
    CHECK(pushes(first, 1, 0, map, Longest) < 0.0f);

    // Nothing of these counts, however often it is said.
    bb_push noYaw = map;
    noYaw.yaw = NotANumber;
    bb_push noSpeed = map;
    noSpeed.speed = Infinity;
    bb_push backward = map;
    backward.speed = -Run;
    for (const bb_push &push : { noYaw, noSpeed, backward }) {
        CHECK(pushes(first, 1, BB_MOVEMENT_SHARES_BLOCKS, push, Longest) < 0.0f);
    }

    const bb_player_state good = self;
    for (float bb_vec3::*axis : { &bb_vec3::x, &bb_vec3::y, &bb_vec3::z }) {
        bb_player_state lost = good;
        lost.origin.*axis = NotANumber;
        bb_player_state wild = good;
        wild.velocity.*axis = Infinity;
        for (int push = 0; push < 200; push++) {
            time += FrameSeconds;
            CHECK(bb_route_push(first, &lost, &map, time, &block) == 0);
            CHECK(bb_route_push(first, &wild, &map, time, &block) == 0);
        }
    }

    CHECK(bb_route_push(nullptr, &self, &map, time, &block) == 0);
    CHECK(bb_route_push(first, nullptr, &map, time, &block) == 0);
    CHECK(bb_route_push(first, &self, nullptr, time, &block) == 0);
    CHECK(bb_route_push(first, &self, &map, NotANumber, &block) == 0);

    // One that says it is people, or what the library does not know, waits
    // longer. The pushes above left nothing on its clock.
    for (const std::int32_t obstacle : { -1, 0, 2, 3, 4, std::numeric_limits<std::int32_t>::max() }) {
        bb_route *patient = create();
        const bb_push push = { 0.0f, Run, obstacle };
        const float waited = pushes(patient, 1, BB_MOVEMENT_SHARES_BLOCKS, push, Longest);
        CHECK(std::fabs(waited - PersonSeconds) < Tolerance && block.strikes == 0);
        bb_route_destroy(patient);
    }

    float waited = pushes(first, 1, BB_MOVEMENT_SHARES_BLOCKS, map, Longest);
    CHECK(std::fabs(waited - MapSeconds) < Tolerance);
    CHECK(block.strikes == 0 && std::fabs(block.seconds - BlockSeconds) < Tolerance);
    const bb_block found = block;
    CHECK(found.from.x >= self.origin.x && found.to.x > found.from.x && found.to.x < destination.x);
    CHECK(std::fabs(found.from.z) < 1.0f && std::fabs(found.to.z) < 1.0f);

    // Its word is not enough for itself or for others; a second one's is.
    bb_route *second = create();
    waited = pushes(second, 2, BB_MOVEMENT_SHARES_BLOCKS, map, Longest);
    CHECK(std::fabs(waited - MapSeconds) < Tolerance);
    CHECK(block.strikes == 1 && std::fabs(block.seconds - BlockSeconds) < Tolerance);
    CHECK(block.from.x == found.from.x && block.from.y == found.from.y && block.to.x == found.to.x);
    bb_world_new_round(world);
    bb_route *third = create();
    waited = pushes(third, 3, BB_MOVEMENT_SHARES_BLOCKS, map, Longest);
    CHECK(std::fabs(waited - MapSeconds) < Tolerance && block.strikes == 0);

    // The report may go nowhere.
    bb_world_new_round(world);
    int stuck = 0;
    for (int frame = 0; frame < 200; frame++) {
        bb_route_result result {};
        CHECK(bb_route_update(third, &self, &movement, time, Reach, &result) == BB_OK);
        const bb_push push = { result.path_yaw, Run, BB_OBSTACLE_MAP };
        stuck += bb_route_push(third, &self, &push, time, nullptr);
        time += FrameSeconds;
    }

    CHECK(stuck > 0);
    for (bb_route *route : { first, second, third }) {
        bb_route_destroy(route);
    }

    bb_world_destroy(world);
}

// A bot waits before a ladder that a teammate is on, as far as the world was told
// of players that make sense, and a route that is destroyed gives its turn back.
void TestLadderTurnsOverInterface() {
    constexpr float Top = 168.0f;
    constexpr float Time = 100.0f;
    constexpr float Reach = 64.0f;
    constexpr std::uint32_t Many = 1000;
    bb_world *world = CreateWorld(BoxesMap({ { 200.0f, -200.0f, 500.0f, 200.0f, Top } },
        { { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, Top }, "func_ladder", "" } }));
    bb_player_state climber {};
    climber.entity_index = OtherPlayerEntity;
    climber.team = BB_TEAM_TERRORIST;
    climber.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_LADDER;
    climber.origin = { 182.0f, 0.0f, 80.0f + StandingHalfHeight };
    CHECK(bb_world_set_players(nullptr, &climber, 1, Time) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_set_players(world, nullptr, 1, Time) == BB_INVALID_ARGUMENT);

    bb_player_state self {};
    self.entity_index = ThinkingBotEntity;
    self.team = BB_TEAM_TERRORIST;
    self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    self.origin = { 100.0f, 0.0f, StandingHalfHeight };
    bb_movement movement {};
    movement.gravity = 800.0f;
    movement.max_speed = 250.0f;
    movement.flags = BB_MOVEMENT_LADDER_TURNS;
    const auto create = [&] {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        const bb_vec3 destination = { 300.0f, 0.0f, Top };
        bb_route_set_destination(route, &destination);
        return route;
    };
    // Whether a new route has its bot wait.
    const auto waits = [&]() {
        bb_route *route = create();
        bb_route_result result {};
        CHECK(bb_route_update(route, &self, &movement, Time, Reach, &result) == BB_OK);
        constexpr std::uint32_t Waiting = BB_ROUTE_PATH | BB_ROUTE_STEER | BB_ROUTE_WALK | BB_ROUTE_WAIT;
        const bool waiting = (result.flags & BB_ROUTE_WAIT) != 0;
        CHECK((result.flags & BB_ROUTE_PATH) != 0 && result.remaining > Top);
        CHECK(!waiting || (result.flags == Waiting && std::fabs(result.goal.x - self.origin.x) < Reach));
        bb_route_destroy(route);
        return waiting;
    };
    CHECK(!waits());
    CHECK(bb_world_set_players(world, &climber, 1, Time) == BB_OK);
    CHECK(waits());
    movement.flags = 0;
    CHECK(!waits());
    movement.flags = BB_MOVEMENT_LADDER_TURNS;

    // A time that is not finite changes nothing; no players are nobody there.
    const float undefined = std::numeric_limits<float>::quiet_NaN();
    const float infinite = std::numeric_limits<float>::infinity();
    CHECK(bb_world_set_players(world, nullptr, 0, undefined) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_set_players(world, nullptr, 0, infinite) == BB_INVALID_ARGUMENT);
    CHECK(waits());
    CHECK(bb_world_set_players(world, nullptr, 0, Time) == BB_OK);
    CHECK(!waits());

    // Players that are nowhere are left out, and so are the dead, however many.
    for (const float value : { undefined, infinite, -infinite }) {
        for (int field = 0; field < 4; field++) {
            bb_player_state broken = climber;
            float *const values[] = { &broken.origin.x, &broken.origin.z, &broken.velocity.y, &broken.velocity.z };
            *values[field] = value;
            CHECK(bb_world_set_players(world, &broken, 1, Time) == BB_OK);
            CHECK(!waits());
        }
    }

    std::vector<bb_player_state> many(Many, climber);
    for (bb_player_state &player : many) {
        player.flags &= ~static_cast<std::uint32_t>(BB_PLAYER_ALIVE);
    }

    CHECK(bb_world_set_players(world, many.data(), Many, Time) == BB_OK);
    CHECK(!waits());
    many.back() = climber;
    CHECK(bb_world_set_players(world, many.data(), Many, Time) == BB_OK);
    CHECK(waits());
    many.assign(Many, climber);
    CHECK(bb_world_set_players(world, many.data(), Many, Time) == BB_OK);
    CHECK(waits());

    // The first has the turn until its route is gone.
    CHECK(bb_world_set_players(world, nullptr, 0, Time) == BB_OK);
    bb_route *first = create();
    bb_player_state other = self;
    other.entity_index = OtherPlayerEntity;
    bb_route_result result {};
    CHECK(bb_route_update(first, &other, &movement, Time, Reach, &result) == BB_OK);
    CHECK((result.flags & BB_ROUTE_WAIT) == 0 && (result.flags & BB_ROUTE_WALK) != 0);
    CHECK(waits());
    bb_route_destroy(first);
    CHECK(!waits());
    bb_world_destroy(world);
}

// A world takes the ways learned on its map, and runs without those of another;
// only players that take them are led over them.
void TestLearnedWays() {
    using cse::botbrain::NavWay;
    const std::vector<std::uint8_t> bsp = BoxesMap(WayBoxes(), {}, WaySpawn);
    float eastX = 0.0f;
    float eastY = 0.0f;
    PlaceAlong(WayGap + WestHalf[0], 0.0f, eastX, eastY);
    constexpr float AreaHalf = 40.0f;
    const auto areaAt = [&](std::uint32_t id, float x, float y) {
        return TestArea { id, x - AreaHalf, y - AreaHalf, x + AreaHalf, y + AreaHalf, WayTop, {} };
    };
    const std::vector<std::uint8_t> nav =
        NavFile({ areaAt(1, WestMiddle[0], WestMiddle[1]), areaAt(2, eastX, eastY) },
            static_cast<std::uint32_t>(bsp.size()));
    bb_world_desc desc {};
    desc.map_name = "de_test";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    std::uint32_t crc = 0;
    std::string error;
    CHECK(cse::botbrain::MapCrc(bsp.data(), bsp.size(), crc, error));
    NavWay way;
    PlaceAlong(4.0f, 0.0f, way.takeoff.x, way.takeoff.y);
    PlaceAlong(WayGap + 30.0f, 0.0f, way.landing.x, way.landing.y);
    way.takeoff.z = WayTop;
    way.landing.z = WayTop;
    way.style = cse::botbrain::WayStyle::Jump;
    NavWay wild = way;
    wild.landing.z = -WayTop;

    // Whether a route leads from one platform to the other, and whether a spot
    // on the other is one to hold.
    const auto leads = [&](bb_world *world, std::uint32_t flags) {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        const bb_vec3 destination = { eastX, eastY, WayTop };
        bb_route_set_destination(route, &destination);
        bb_player_state self {};
        self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        self.origin = { WestMiddle[0], WestMiddle[1], WayTop + StandingHalfHeight };
        bb_movement movement {};
        movement.gravity = 800.0f;
        movement.max_speed = 250.0f;
        movement.flags = flags;
        bb_route_result result {};
        CHECK(bb_route_update(route, &self, &movement, 100.0f, 64.0f, &result) == BB_OK);
        bb_route_destroy(route);
        return (result.flags & BB_ROUTE_PATH) != 0;
    };
    struct Case {
        std::vector<std::uint8_t> file;
        int ways;
    };
    const std::vector<Case> cases = {
        { cse::botbrain::SerializeWays(crc, 20, { way }), 1 },
        { cse::botbrain::SerializeWays(crc, 20, { wild, way, wild }), 1 },
        { cse::botbrain::SerializeWays(crc + 1, 20, { way }), 0 },
        { {}, 0 },
    };
    for (const Case &test : cases) {
        const std::uint8_t none = 0;
        desc.ways_data = test.file.empty() ? &none : test.file.data();
        desc.ways_size = static_cast<std::uint32_t>(test.file.size());
        bb_world *world = nullptr;
        CHECK(bb_world_create(&desc, &world) == BB_OK);
        CHECK(bb_world_ways(world) == test.ways);
        CHECK(leads(world, BB_MOVEMENT_WAYS) == (test.ways != 0));
        CHECK(!leads(world, 0));
        const int region = bb_world_region(world, { WestMiddle[0], WestMiddle[1], WayTop });
        CHECK(region >= 0 && region == bb_world_region(world, { eastX, eastY, WayTop }));
        for (std::uint32_t seed = 0; seed < 4; seed++) {
            constexpr float GapX = 260.0f;
            bb_vec3 spot {};
            CHECK(bb_world_hold_spot(world, region, 0, seed, &spot) != 0 && spot.x < GapX);
        }

        bb_world_destroy(world);
    }

    CHECK(bb_world_ways(nullptr) == 0);

    // Without map data there is nothing to have ways on.
    desc.bsp_data = nullptr;
    desc.nav_data = nullptr;
    desc.ways_data = cases[0].file.data();
    desc.ways_size = static_cast<std::uint32_t>(cases[0].file.size());
    bb_world *unmapped = nullptr;
    CHECK(bb_world_create(&desc, &unmapped) == BB_OK && bb_world_ways(unmapped) == 0);
    bb_world_destroy(unmapped);
}

// A graph's checksum is the same each time it is built, and another with the box's
// wall moved. Learned ways do not change it.
void TestGraphId() {
    const auto idOf = [](float moved, bool learned) {
        // Onto a platform so low there is a way over the floor, too: a learned way that
        // alone leads somewhere adds that ground to the graph.
        constexpr float Lower = 80.0f;
        std::vector<TestBox> boxes = WayBoxes(Lower);
        boxes.back().x1 += moved;
        const std::vector<std::uint8_t> bsp = BoxesMap(boxes, {}, WaySpawn);
        const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
        std::uint32_t crc = 0;
        std::string error;
        CHECK(cse::botbrain::MapCrc(bsp.data(), bsp.size(), crc, error));
        cse::botbrain::NavWay way;
        PlaceAlong(4.0f, 0.0f, way.takeoff.x, way.takeoff.y);
        PlaceAlong(WayGap + 30.0f, 0.0f, way.landing.x, way.landing.y);
        way.takeoff.z = WayTop;
        way.landing.z = WayTop - Lower;
        way.style = cse::botbrain::WayStyle::Jump;
        const std::vector<std::uint8_t> ways = cse::botbrain::SerializeWays(crc, 20, { way });
        bb_world_desc desc {};
        desc.map_name = "de_test";
        desc.bsp_data = bsp.data();
        desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
        desc.nav_data = nav.data();
        desc.nav_size = static_cast<std::uint32_t>(nav.size());
        desc.ways_data = learned ? ways.data() : nullptr;
        desc.ways_size = learned ? static_cast<std::uint32_t>(ways.size()) : 0;
        bb_world *world = nullptr;
        CHECK(bb_world_create(&desc, &world) == BB_OK && bb_world_ways(world) == (learned ? 1 : 0));
        const std::uint32_t id = bb_world_graph_id(world);
        CHECK(id != 0 && id == bb_world_graph_id(world));
        bb_world_destroy(world);
        return id;
    };
    constexpr float Moved = 32.0f;
    const std::uint32_t id = idOf(0.0f, false);
    CHECK(id == idOf(0.0f, false));
    CHECK(id == idOf(0.0f, true));
    CHECK(id != idOf(Moved, false));

    bb_world_desc desc {};
    desc.map_name = "de_test";
    bb_world *unmapped = nullptr;
    CHECK(bb_world_create(&desc, &unmapped) == BB_OK);
    CHECK(bb_world_graph_id(unmapped) == 0 && bb_world_graph_id(nullptr) == 0);
    bb_world_destroy(unmapped);
}

// A bot that has its turn on a learned way gives it back when it is gone, and
// with the round.
void TestWayTurnsOverInterface() {
    // Onto a platform so low there is a way over the floor, too.
    constexpr float Lower = 80.0f;
    constexpr float EastTop = WayTop - Lower;
    const std::vector<std::uint8_t> bsp = BoxesMap(WayBoxes(Lower), {}, WaySpawn);
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    std::uint32_t crc = 0;
    std::string error;
    CHECK(cse::botbrain::MapCrc(bsp.data(), bsp.size(), crc, error));
    cse::botbrain::NavWay way;
    PlaceAlong(4.0f, 0.0f, way.takeoff.x, way.takeoff.y);
    PlaceAlong(WayGap + 30.0f, 0.0f, way.landing.x, way.landing.y);
    way.takeoff.z = WayTop;
    way.landing.z = EastTop;
    way.style = cse::botbrain::WayStyle::Jump;
    const std::vector<std::uint8_t> ways = cse::botbrain::SerializeWays(crc, 20, { way });
    bb_world_desc desc {};
    desc.map_name = "de_test";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    desc.ways_data = ways.data();
    desc.ways_size = static_cast<std::uint32_t>(ways.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK && bb_world_ways(world) == 1);

    // Whether a bot at the start of the way begins it, all at the same time.
    const auto begins = [&](std::int32_t entity, bb_route **out) {
        bb_route *route = nullptr;
        CHECK(bb_route_create(world, &route) == BB_OK);
        bb_vec3 destination = { 0.0f, 0.0f, EastTop };
        PlaceAlong(WayGap + WestHalf[0], 0.0f, destination.x, destination.y);
        bb_route_set_destination(route, &destination);
        bb_player_state self {};
        self.entity_index = entity;
        self.team = BB_TEAM_CT;
        self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        self.origin.z = WayTop + StandingHalfHeight;
        PlaceAlong(4.0f - way.runUp, 0.0f, self.origin.x, self.origin.y);
        bb_movement movement {};
        movement.gravity = 800.0f;
        movement.max_speed = 250.0f;
        movement.flags = BB_MOVEMENT_WAYS;
        bb_route_result result {};
        CHECK(bb_route_update(route, &self, &movement, 100.0f, 64.0f, &result) == BB_OK);
        CHECK((result.flags & BB_ROUTE_PATH) != 0);
        *out = route;
        return (result.flags & BB_ROUTE_STEER) != 0;
    };
    std::array<bb_route *, 4> routes {};
    CHECK(begins(1, &routes[0]));
    CHECK(!begins(2, &routes[1]));
    bb_route_destroy(routes[0]);
    routes[0] = nullptr;
    CHECK(begins(3, &routes[2]));
    bb_world_new_round(world);
    CHECK(begins(4, &routes[3]));
    for (bb_route *route : routes) {
        bb_route_destroy(route);
    }

    bb_world_destroy(world);
}

// A lift is listed among the brushes, and a bot takes it once the host said where
// it is: it is asked to press the button and to stand still on it, and one that
// may not ride is not.
void TestLiftOverInterface() {
    constexpr std::uint32_t Lift = 1;
    constexpr float Reach = 64.0f;
    constexpr float FrameSeconds = 0.01f;
    constexpr std::uint32_t Rides = BB_ROUTE_PATH | BB_ROUTE_STEER | BB_ROUTE_RIDE;
    bb_world *world = CreateWorld(LedgeMap({ LedgeLift(), Button(LowButton), Button(HighButton) }));
    std::uint32_t model = 0;
    CHECK(bb_world_brushes(world, &model, 1) == 1 && model == Lift);

    bb_player_state self {};
    self.entity_index = ThinkingBotEntity;
    self.team = BB_TEAM_TERRORIST;
    self.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    bb_movement movement {};
    movement.gravity = 800.0f;
    movement.max_speed = 250.0f;
    bb_route *route = nullptr;
    CHECK(bb_route_create(world, &route) == BB_OK);
    const bb_vec3 destination = { 420.0f, 0.0f, LedgeTop };
    bb_route_set_destination(route, &destination);
    float time = 100.0f;
    bb_route_result result {};
    const auto update = [&](float x, float y, float feetZ) {
        // Later than it takes to plan again.
        time += 10.0f;
        self.origin = { x, y, feetZ + StandingHalfHeight };
        bb_route_update(route, &self, &movement, time, Reach, &result);
        return result.flags;
    };
    // Nobody has said where it is.
    movement.flags = BB_MOVEMENT_RIDES;
    CHECK((update(0.0f, -200.0f, 0.0f) & BB_ROUTE_PATH) == 0);
    bb_brush_state lift {};
    lift.model = Lift;
    CHECK(bb_world_set_brushes(world, &lift, 1) == BB_OK);
    movement.flags = 0;
    CHECK((update(0.0f, -200.0f, 0.0f) & BB_ROUTE_PATH) == 0);
    movement.flags = BB_MOVEMENT_RIDES;
    CHECK((update(0.0f, -200.0f, 0.0f) & BB_ROUTE_PATH) != 0);

    // It walks to the button, turns to it and presses it once.
    int presses = 0;
    bool asked = false;
    bool moved = false;
    float x = 160.0f;
    float y = -100.0f;
    for (int frame = 0; frame < 400; frame++) {
        time += FrameSeconds;
        self.origin = { x, y, StandingHalfHeight };
        CHECK(bb_route_update(route, &self, &movement, time, Reach, &result) == BB_OK);
        if ((result.flags & BB_ROUTE_RIDE) == 0) {
            continue;
        }

        asked = true;
        CHECK((result.flags & Rides) == Rides && result.event.kind == BB_ROUTE_EVENT_NONE);
        CHECK((result.buttons & BB_BUTTON_ATTACK) == 0);
        if ((result.buttons & BB_BUTTON_USE) != 0) {
            CHECK((result.flags & BB_ROUTE_LOOK) != 0 && std::fabs(result.look.z - 48.0f) < 1.0f);
            presses++;
            break;
        }

        const float radians = result.move_yaw / 57.29578f;
        x += std::cos(radians) * result.move_speed * FrameSeconds;
        y += std::sin(radians) * result.move_speed * FrameSeconds;
        moved = moved || result.move_speed > 0.0f;
        if ((result.flags & BB_ROUTE_LOOK) != 0) {
            const bb_vec3 eye = { x, y, StandingHalfHeight + 17.0f };
            self.view_angles.y = std::atan2(result.look.y - eye.y, result.look.x - eye.x) * 57.29578f;
            self.view_angles.x = -std::atan2(result.look.z - eye.z,
                std::hypot(result.look.x - eye.x, result.look.y - eye.y)) * 57.29578f;
        }
    }

    CHECK(asked && moved && presses == 1);

    // Once it is gone there is no way.
    lift.flags = BB_BRUSH_GONE;
    CHECK(bb_world_set_brushes(world, &lift, 1) == BB_OK);
    CHECK((update(0.0f, -200.0f, 0.0f) & (BB_ROUTE_PATH | BB_ROUTE_RIDE)) == 0);
    bb_route_destroy(route);
    bb_world_destroy(world);
}

int main() {
    TestWorldLifetime();
    TestBotLifetime();
    TestPassThrough();
    TestRejectedInput();
    TestMapCheck();
    TestWorldMapCrc();
    TestRouteMoveNames();
    TestRouteOverInterface();
    TestRouteStamina();
    TestWorldBrushes();
    TestHostageList();
    TestWorldSmoke();
    TestBreakingOverInterface();
    TestPushOverInterface();
    TestLadderTurnsOverInterface();
    TestLearnedWays();
    TestGraphId();
    TestLiftOverInterface();
    TestWayTurnsOverInterface();

    if (g_failures != 0) {
        std::fprintf(stderr, "%d botbrain check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("botbrain: all checks passed");
    return 0;
}
