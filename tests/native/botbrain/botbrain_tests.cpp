#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

#include "botbrain/botbrain.h"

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

} // namespace

int main() {
    TestWorldLifetime();
    TestBotLifetime();
    TestPassThrough();
    TestRejectedInput();

    if (g_failures != 0) {
        std::fprintf(stderr, "%d botbrain check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("botbrain: all checks passed");
    return 0;
}
