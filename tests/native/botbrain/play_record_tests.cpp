// Checks of the play record: which rows a player's commands give, on the
// synthetic room of map_fixture.h, the file they are written to, and that a
// recording of a person gives the rows its commands give live.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "demo/play_set.h"
#include "demo/snapshot_file.h"
#include "demo/training_set.h"
#include "features.h"
#include "little_endian.h"
#include "map_fixture.h"
#include "play_record.h"
#include "team.h"
#include "world.h"

namespace {

using namespace cse::botbrain;
using namespace botbrain_fixture;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "play_record_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool Near(float value, float expected, float tolerance = 0.01f) {
    return std::fabs(value - expected) <= tolerance;
}

constexpr int SelfEntity = 1;
constexpr int EnemyEntity = 2;
constexpr float PlayerZ = 36.0f;
constexpr std::uint32_t Standing = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
constexpr std::uint16_t InAttack = 1u << 0;
constexpr std::uint16_t InForward = 1u << 3;
constexpr std::uint16_t InBack = 1u << 4;
constexpr std::uint16_t InMoveLeft = 1u << 9;
constexpr std::uint16_t InMoveRight = 1u << 10;
constexpr float AttackBit = 1.0f;
constexpr float RunMove = 250.0f;

constexpr float StartTime = 100.0f;
constexpr double CommandSeconds = 0.01;
// How far a player goes before its rows begin.
constexpr float WayBeforeRows = 16.0f;

float TimeOf(int index) {
    return static_cast<float>(static_cast<double>(StartTime) + CommandSeconds * index);
}

bb_player_state Player(int entity, int team, float x, float y) {
    bb_player_state player {};
    player.entity_index = entity;
    player.team = team;
    player.flags = Standing;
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

bool LoadRoom(World &world) {
    std::string error;
    const std::vector<std::uint8_t> bsp = RoomMap();
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    return world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error);
}

// One player's commands, 10 ms apart, and the rows they give. The player,
// players[0], goes along the x axis at speed.
struct Play {
    explicit Play(const World &owner, float x = -400.0f, float y = -200.0f)
        : world(owner), players({ Player(SelfEntity, BB_TEAM_TERRORIST, x, y) }) {
    }

    void Send(float commandTime, float serverTime, std::uint8_t earlierButtons = 0) {
        bb_snapshot snapshot = Snapshot(serverTime, players);
        if (roundEnd > 0.0f) {
            const float left = std::max(roundEnd - serverTime, 0.0f);
            snapshot.round.time_remaining = wholeSeconds ? std::floor(left) : left;
        }

        PlayRow row;
        if (track.Add(world, snapshot, command, commandTime, earlierButtons, row)) {
            rows.push_back(row);
        }
    }

    // Sets the round's timer to so many seconds from the next command on.
    void SetTimer(float seconds) {
        roundEnd = TimeOf(index + serverAhead) + seconds;
    }

    // The next command, before which the player moved on.
    void Step(std::uint8_t earlierButtons = 0) {
        players[0].origin.x += speed * static_cast<float>(CommandSeconds);
        players[0].velocity.x = speed;
        Send(TimeOf(index), TimeOf(index + serverAhead), earlierButtons);
        index++;
    }

    void Steps(int count) {
        for (int step = 0; step < count; step++) {
            Step();
        }
    }

    const World &world;
    PlayTrack track;
    std::vector<bb_player_state> players;
    bb_command command {};
    float speed = 100.0f;
    int index = 0;
    int serverAhead = 0;         // of the command clock, in commands
    float roundEnd = 0.0f;       // server time; 0 with the round's timer unknown
    bool wholeSeconds = false;   // the timer as a live server gives it
    std::vector<PlayRow> rows;
};

void TestSpacing(const World &world) {
    // The way before the first row takes the first 18.
    constexpr int Commands = 1018;
    constexpr int ExpectedRows = 232;
    constexpr float ClosestRows = 0.03f;
    constexpr float FarthestRows = 0.06f;
    constexpr float StartX = -450.0f;
    Play play(world, StartX);
    play.speed = 90.0f;
    play.Steps(Commands);
    CHECK(std::abs(static_cast<int>(play.rows.size()) - ExpectedRows) <= 1);
    for (std::size_t index = 0; index < play.rows.size(); index++) {
        const PlayRow &row = play.rows[index];
        CHECK(row.entity == static_cast<float>(SelfEntity));
        CHECK(row.episode == 0.0f);
        // A row holds where the player was as it began.
        const float commands = (row.time - StartTime) / static_cast<float>(CommandSeconds) + 1.0f;
        CHECK(Near(row.x, StartX + play.speed * static_cast<float>(CommandSeconds) * commands, 0.05f));
        CHECK(index == 0 || row.time - play.rows[index - 1].time >= ClosestRows);
        CHECK(index == 0 || row.time - play.rows[index - 1].time <= FarthestRows);
    }
}

void TestRates(const World &world) {
    // Over the seam at 180 degrees, the short way round.
    constexpr int StepsBefore = 50;
    Play play(world);
    play.command.view_angles = bb_vec3 { 10.0f, 170.0f, 0.0f };
    play.Steps(StepsBefore);
    play.command.view_angles = bb_vec3 { 5.0f, -170.0f, 0.0f };
    play.Steps(StepsBefore);
    int turns = 0;
    for (std::size_t index = 0; index + 1 < play.rows.size(); index++) {
        const PlayRow &row = play.rows[index];
        const float seconds = play.rows[index + 1].time - row.time;
        if (row.yawRate != 0.0f) {
            turns++;
            CHECK(Near(row.yawRate * seconds, 20.0f));
            CHECK(Near(row.pitchRate * seconds, -5.0f));
            CHECK(row.pitch == 10.0f);
        }
    }

    CHECK(turns == 1);

    // An even turn on the player's clock stays even although packets arrive
    // unevenly.
    constexpr float TurnRate = 90.0f;
    constexpr float JitterSeconds[] = { -0.008f, 0.0f, 0.008f, 0.005f, 0.0f, -0.004f };
    constexpr int JitterCount = static_cast<int>(sizeof(JitterSeconds) / sizeof(JitterSeconds[0]));
    constexpr int Commands = 300;
    Play turning(world);
    for (int index = 0; index < Commands; index++) {
        turning.players[0].origin.x += 1.0f;
        turning.players[0].velocity.x = 100.0f;
        turning.command.view_angles.y = TurnRate * static_cast<float>(CommandSeconds * index);
        turning.Send(TimeOf(index), TimeOf(index) + JitterSeconds[index % JitterCount]);
    }

    CHECK(turning.rows.size() > 60);
    float shortest = std::numeric_limits<float>::max();
    float longest = 0.0f;
    for (std::size_t index = 0; index < turning.rows.size(); index++) {
        CHECK(Near(turning.rows[index].yawRate, TurnRate, 0.5f));
        CHECK(turning.rows[index].episode == 0.0f);
        if (index > 0) {
            const float gap = turning.rows[index].time - turning.rows[index - 1].time;
            shortest = std::min(shortest, gap);
            longest = std::max(longest, gap);
        }
    }

    // The time column is the server's, jitter and all.
    CHECK(shortest < 0.035f && longest > 0.055f);
}

void TestStance(const World &world) {
    // Speeds are along the view the command turned to, not the one the
    // snapshot still holds.
    Play play(world);
    play.command.view_angles.y = 90.0f;
    play.players[0].velocity.z = -30.0f;
    play.players[0].flags = BB_PLAYER_ALIVE | BB_PLAYER_DUCKING;
    play.Steps(40);
    CHECK(!play.rows.empty());
    for (const PlayRow &row : play.rows) {
        CHECK(Near(row.velForward, 0.0f));
        CHECK(Near(row.velLeft, -play.speed));
        CHECK(row.velUp == -30.0f);
        CHECK(Near(row.speed, play.speed));
        CHECK(row.onGround == 0.0f);
        CHECK(row.ducking == 1.0f);
    }
}

void TestKeys(const World &world) {
    constexpr int StepsHeld = 60;
    constexpr float WalkMove = 120.0f;
    Play play(world);
    play.command.forward_move = RunMove;
    play.command.side_move = -RunMove;
    play.command.buttons = InForward | InMoveLeft;
    play.Steps(StepsHeld);
    const float released = TimeOf(play.index);
    play.command.forward_move = 0.0f;
    play.command.side_move = WalkMove;
    play.command.buttons = InMoveRight;
    play.Steps(StepsHeld);
    CHECK(play.rows.size() > 20);
    for (std::size_t index = 0; index + 1 < play.rows.size(); index++) {
        const PlayRow &row = play.rows[index];
        const bool held = play.rows[index + 1].time < released;
        CHECK(row.forward == (held ? 1.0f : 0.0f));
        CHECK(row.side == (held ? -1.0f : 1.0f));
        CHECK(row.walk == (held ? 0.0f : 1.0f));
        CHECK(row.buttons == 0.0f);
    }

    // The keys are those held, whatever the move values: a rule bends them
    // without a second key, and two opposite keys cancel out.
    struct KeyCase {
        std::uint16_t buttons;
        float forwardMove;
        float sideMove;
        float forward;
        float side;
    };
    constexpr KeyCase Cases[] = {
        { InForward, RunMove, 30.0f, 1.0f, 0.0f },
        { InBack, -RunMove, -30.0f, -1.0f, 0.0f },
        { InMoveRight, 30.0f, RunMove, 0.0f, 1.0f },
        { InMoveLeft, -30.0f, -RunMove, 0.0f, -1.0f },
        { InForward | InBack, RunMove, 0.0f, 0.0f, 0.0f },
        { InMoveLeft | InMoveRight, 0.0f, RunMove, 0.0f, 0.0f },
        { InForward | InMoveLeft | InMoveRight, RunMove, RunMove, 1.0f, 0.0f },
        { 0, RunMove, RunMove, 0.0f, 0.0f },
    };
    for (const KeyCase &keys : Cases) {
        Play bent(world);
        bent.command.forward_move = keys.forwardMove;
        bent.command.side_move = keys.sideMove;
        bent.command.buttons = keys.buttons;
        bent.Steps(StepsHeld);
        CHECK(!bent.rows.empty());
        for (const PlayRow &row : bent.rows) {
            CHECK(row.forward == keys.forward);
            CHECK(row.side == keys.side);
            CHECK(row.walk == 0.0f);
            CHECK(row.buttons == 0.0f);
        }
    }

    // A press of one command is in the row it falls into and in no other,
    // wherever in the row it falls, also when only its buttons are passed on.
    constexpr int FirstPress = 40;
    constexpr int Presses = 10;
    for (int press = FirstPress; press < FirstPress + Presses; press++) {
        for (const bool earlier : { false, true }) {
            Play pressing(world);
            for (int index = 0; index < 2 * StepsHeld; index++) {
                const bool pressed = index == press;
                pressing.command.buttons = pressed && !earlier ? InAttack : 0;
                pressing.Step(static_cast<std::uint8_t>(pressed && earlier ? 1u << ActionAttack : 0u));
            }

            int found = 0;
            for (std::size_t index = 0; index + 1 < pressing.rows.size(); index++) {
                const PlayRow &row = pressing.rows[index];
                if (row.buttons != 0.0f) {
                    found++;
                    CHECK(row.buttons == AttackBit);
                    CHECK(row.time < TimeOf(press) && TimeOf(press) <= pressing.rows[index + 1].time);
                }
            }

            CHECK(found == 1);
        }
    }
}

// Rows begin within a cell of the way a walk needs, begun at startX.
void CheckWalk(const Play &play, float startX) {
    constexpr float CellSeconds = 0.05f;
    CHECK(play.rows.size() > 20);
    if (!play.rows.empty()) {
        const float way = play.rows.front().x - startX;
        CHECK(way > WayBeforeRows - 0.01f && way < WayBeforeRows + 2.0f * CellSeconds * play.speed);
        CHECK(play.rows.front().speed == play.speed);
    }
}

// Seconds of freeze in which a player creeps and hops as far as the game lets
// it, then walks.
void TestDrift(const World &world) {
    constexpr int DriftCommands = 1500;
    constexpr int WalkCommands = 150;
    constexpr int HopCommands = 70;
    constexpr float HopHeight = 45.0f;
    Play play(world);
    const float startX = play.players[0].origin.x;
    play.speed = 1.0f;
    for (int index = 0; index < DriftCommands; index++) {
        const float share = static_cast<float>(index % HopCommands) / static_cast<float>(HopCommands);
        play.players[0].origin.z = PlayerZ + 4.0f * HopHeight * share * (1.0f - share);
        play.players[0].flags = share > 0.0f ? BB_PLAYER_ALIVE : Standing;
        play.Step();
    }

    CHECK(play.players[0].origin.x - startX > 10.0f);
    CHECK(play.rows.empty());

    const float walkX = play.players[0].origin.x;
    play.speed = 100.0f;
    play.Steps(WalkCommands);
    CheckWalk(play, walkX);
}

// A freeze on a sloped spawn: each landing slides the player 3 units. Together
// they lead farther than the way before the first row.
void TestSlides(const World &world) {
    constexpr int Slides = 15;
    constexpr int SlideCommands = 5;
    constexpr int RestCommands = 15;
    constexpr int WalkCommands = 150;
    constexpr float SlideSpeed = 62.0f;
    // The slowest that still counts as standing.
    for (const float restSpeed : { 0.0f, 10.0f }) {
        Play play(world);
        for (int slide = 0; slide < Slides; slide++) {
            play.speed = SlideSpeed;
            play.Steps(SlideCommands);
            play.speed = restSpeed;
            play.Steps(RestCommands);
        }

        CHECK(play.rows.empty());

        const float walkX = play.players[0].origin.x;
        play.speed = 100.0f;
        play.Steps(WalkCommands);
        CheckWalk(play, walkX);
    }
}

void TestFreeze(const World &world) {
    constexpr int FreezeCommands = 300;
    constexpr int DropCommands = 20;
    constexpr float DropHeight = 4.0f;
    constexpr int CrouchBegin = 100;
    constexpr int CrouchEnd = 150;
    constexpr float CrouchDrop = StandingHalfHeight - DuckingHalfHeight;
    Play play(world);
    const float startX = play.players[0].origin.x;
    play.speed = 0.0f;
    for (int index = 0; index < FreezeCommands; index++) {
        const float fallen = std::min(static_cast<float>(index) / static_cast<float>(DropCommands), 1.0f);
        const bool crouched = index >= CrouchBegin && index < CrouchEnd;
        play.players[0].origin.z = PlayerZ + DropHeight * (1.0f - fallen) - (crouched ? CrouchDrop : 0.0f);
        play.players[0].flags = Standing | (crouched ? BB_PLAYER_DUCKING : 0u);
        play.command.view_angles.y = static_cast<float>(index % 90);
        play.Step();
    }

    CHECK(play.rows.empty());

    play.speed = 20.0f;
    play.Steps(FreezeCommands);
    CHECK(play.rows.size() > 45);
    for (const PlayRow &row : play.rows) {
        CHECK(row.speed == play.speed);
    }

    // Once on its way a player that stands still is recorded, also where it
    // began.
    const std::size_t moving = play.rows.size();
    play.players[0].origin.x = startX;
    play.speed = 0.0f;
    play.Steps(FreezeCommands);
    CHECK(play.rows.size() > moving + 60);
    CHECK(play.rows.back().x == startX);
}

// A restart puts a survivor back 30 units away, too near for a teleport, and
// sets the round's timer to the freeze time, down or, once time ran out, up.
void TestRestart(const World &world) {
    constexpr int StepsBefore = 300;
    constexpr int FreezeCommands = 600;
    constexpr float FreezeSeconds = 6.0f;
    constexpr float RoundSeconds = 120.0f;
    constexpr float SpawnDistance = 30.0f;
    for (const float left : { 70.0f, 0.0f }) {
        for (const bool wholeSeconds : { false, true }) {
            Play play(world);
            play.wholeSeconds = wholeSeconds;
            play.speed = 50.0f;
            // What is left of the round at the restart, or a second too little.
            play.SetTimer(left > 0.0f ? left + TimeOf(StepsBefore) - StartTime : 1.0f);
            play.Steps(StepsBefore);
            const std::size_t before = play.rows.size();
            CHECK(before > 60);
            CHECK(!play.rows.empty() && play.rows.back().episode == 0.0f);

            play.players[0].origin.y += SpawnDistance;
            play.speed = 0.0f;
            play.SetTimer(FreezeSeconds);
            play.Steps(FreezeCommands);
            CHECK(play.rows.size() == before);

            play.SetTimer(RoundSeconds);
            play.speed = 50.0f;
            play.Steps(StepsBefore);
            CHECK(play.rows.size() > before + 60);
            for (std::size_t index = before; index < play.rows.size(); index++) {
                CHECK(play.rows[index].episode > 0.0f);
                CHECK(play.rows[index].speed == play.speed);
            }
        }
    }
}

// What the round's timer does without a restart starts no episode.
void TestTimer(const World &world) {
    constexpr int Commands = 300;
    for (const bool wholeSeconds : { false, true }) {
        // It runs down to 0 and stays there.
        Play play(world);
        play.wholeSeconds = wholeSeconds;
        play.speed = 50.0f;
        play.SetTimer(4.5f);
        play.Steps(2 * Commands);
        CHECK(play.rows.size() > 120);
        CHECK(!play.rows.empty() && play.rows.back().episode == 0.0f);

        // It is unknown until the first message, and for a while later on.
        Play unknown(world);
        unknown.wholeSeconds = wholeSeconds;
        unknown.speed = 50.0f;
        for (const float seconds : { 0.0f, 100.0f, 0.0f, 90.0f }) {
            if (seconds > 0.0f) {
                unknown.SetTimer(seconds);
            } else {
                unknown.roundEnd = 0.0f;
            }

            unknown.Steps(Commands / 2);
        }

        CHECK(unknown.rows.size() > 120);
        CHECK(!unknown.rows.empty() && unknown.rows.back().episode == 0.0f);
    }

    // The game sends whole seconds, so a message may set it off by one.
    Play corrected(world);
    corrected.speed = 50.0f;
    corrected.SetTimer(60.0f);
    corrected.Steps(Commands);
    corrected.roundEnd -= 1.0f;
    corrected.Steps(Commands);
    CHECK(!corrected.rows.empty() && corrected.rows.back().episode == 0.0f);
}

void TestEpisodes(const World &world) {
    static constexpr int StepsBetween = 80;
    // Less than a teleport's margin makes up for, and more than the longest gap.
    static constexpr int StepBack = 3;
    static constexpr int Gap = 30;
    // What ends the first episode; each gives no row of its own.
    const std::function<void(Play &)> events[] = {
        // Death.
        [](Play &play) {
            play.players[0].flags = 0;
            play.Step();
            play.players[0].flags = Standing;
        },
        // A move to a spawn.
        [](Play &play) {
            play.players[0].origin.x += 1000.0f;
            play.speed = -play.speed;
            play.Step();
        },
        // Both clocks going back, and each alone.
        [](Play &play) {
            play.index -= StepsBetween / 2;
            play.Step();
        },
        [](Play &play) {
            play.index -= StepBack;
            play.serverAhead = StepBack;
            play.Step();
        },
        [](Play &play) {
            play.serverAhead = -StepBack;
            play.Step();
        },
        // A gap on either.
        [](Play &play) {
            play.index += Gap;
            play.serverAhead = -Gap;
            play.Step();
        },
        [](Play &play) {
            play.serverAhead = Gap;
            play.Step();
        },
        // Another team.
        [](Play &play) {
            play.players[0].team = BB_TEAM_CT;
            play.Step();
        },
    };
    for (const auto &event : events) {
        Play play(world, -500.0f);
        play.Steps(StepsBetween);
        const std::size_t before = play.rows.size();
        CHECK(before > 10);
        // A row across the event would hold this turn.
        play.command.view_angles.y = 90.0f;
        event(play);
        CHECK(play.rows.size() == before);
        const float eventX = play.players[0].origin.x;
        play.Steps(StepsBetween);
        CHECK(play.rows.size() > before + 10);
        // The new episode's rows wait for a way of its own.
        CHECK(play.rows.size() <= before || std::fabs(play.rows[before].x - eventX) > WayBeforeRows - 0.01f);
        for (std::size_t index = 0; index < play.rows.size(); index++) {
            CHECK(play.rows[index].episode == (index < before ? 0.0f : 1.0f));
            CHECK(play.rows[index].yawRate == 0.0f);
        }
    }
}

// In a paused match the server's clock stands still and the players with it,
// speeds and all, while a person's client goes on sending commands.
void TestPause(const World &world) {
    constexpr int StepsBetween = 80;
    constexpr int PausedCommands = 300;
    // The rows that fit into the 0.25 s after which a clock counts as stopped.
    constexpr std::size_t RowsBeforePause = 7;
    for (const int stepsBefore : { 0, StepsBetween }) {
        Play play(world, -500.0f);
        play.Steps(stepsBefore);
        const std::size_t before = play.rows.size();
        const float stopped = TimeOf(play.index);
        play.players[0].velocity.x = play.speed;
        for (int command = 0; command < PausedCommands; command++) {
            // Looking around does not start the clock.
            play.command.view_angles.y = command < PausedCommands / 2 ? 0.0f : 90.0f;
            play.Send(TimeOf(play.index), stopped);
            play.index++;
        }

        const std::size_t paused = play.rows.size();
        CHECK(paused <= before + RowsBeforePause);
        play.serverAhead = -PausedCommands;
        const float resumedX = play.players[0].origin.x;
        play.Steps(StepsBetween);
        CHECK(play.rows.size() > paused + 10);
        CHECK(play.rows.size() <= paused || std::fabs(play.rows[paused].x - resumedX) > WayBeforeRows - 0.01f);
        for (std::size_t index = 0; index < play.rows.size(); index++) {
            CHECK(play.rows[index].episode == (index < paused ? 0.0f : 1.0f));
            CHECK(play.rows[index].yawRate == 0.0f);
        }
    }

    // Commands sent between two packets are no pause, however far apart those
    // of a poor connection are.
    constexpr int Commands = 400;
    Play even(world, -500.0f);
    even.Steps(Commands);
    for (const int packetEvery : { 2, 10, 20 }) {
        Play uneven(world, -500.0f);
        for (int index = 0; index < Commands; index++) {
            uneven.players[0].origin.x += uneven.speed * static_cast<float>(CommandSeconds);
            uneven.players[0].velocity.x = uneven.speed;
            uneven.Send(TimeOf(index), TimeOf(index - index % packetEvery));
        }

        CHECK(uneven.rows.size() == even.rows.size());
        for (const PlayRow &row : uneven.rows) {
            CHECK(row.episode == 0.0f);
        }
    }
}

constexpr float TurnedYaw = 30.0f;

// The rows of a player that walks in sight of an enemy, with more flags of its
// own. Its command turned the view; the snapshot has it straight ahead.
std::vector<PlayRow> RowsBeforeEnemy(const World &world, std::uint32_t flags) {
    Play play(world, -400.0f, 0.0f);
    play.players[0].flags |= flags;
    play.command.view_angles.y = TurnedYaw;
    play.players.push_back(Player(EnemyEntity, BB_TEAM_CT, -200.0f, 200.0f));
    play.Steps(30);
    return play.rows;
}

bool SameRows(const std::vector<PlayRow> &left, const std::vector<PlayRow> &right) {
    return left.size() == right.size() && std::memcmp(left.data(), right.data(), left.size() * sizeof(PlayRow)) == 0;
}

std::vector<std::uint8_t> ReadFile(const std::string &path) {
    std::vector<std::uint8_t> bytes;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    CHECK(file != nullptr);
    if (file == nullptr) {
        return bytes;
    }

    for (int byte = std::fgetc(file); byte != EOF; byte = std::fgetc(file)) {
        bytes.push_back(static_cast<std::uint8_t>(byte));
    }

    std::fclose(file);
    return bytes;
}

// The layout as written down, not as the library's constants have it.
constexpr std::size_t HeaderBytes = 128;
constexpr std::size_t Columns = 28;
constexpr std::size_t RowBytes = Columns * 4;

float Column(const std::vector<std::uint8_t> &file, std::size_t row, std::size_t column) {
    return ReadF32(file.data() + HeaderBytes + row * RowBytes + column * 4);
}

constexpr std::size_t EntityColumn = 1;
constexpr std::size_t YawRateColumn = 13;
constexpr std::size_t ButtonsColumn = 18;
constexpr std::size_t EnemyVisibleColumn = 19;
constexpr std::size_t EnemyDistanceColumn = 25;

bb_world *CreateRoom() {
    const std::vector<std::uint8_t> bsp = RoomMap();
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

void TestUnseen(const std::string &directory) {
    // Neither smoke nor a flash changes what is recorded.
    World world("room");
    CHECK(LoadRoom(world));
    const std::vector<PlayRow> clear = RowsBeforeEnemy(world, 0);
    CHECK(!clear.empty());
    for (const PlayRow &row : clear) {
        CHECK(row.enemyVisible == 1.0f && row.enemyInView == 1.0f);
        // Half a turn is 1, as is ten degrees for the fine angles.
        const float yaw = std::atan2(200.0f, -200.0f - row.x) * 57.29578f - TurnedYaw;
        CHECK(Near(row.enemyYaw, yaw / 180.0f, 0.001f) && row.enemyFineYaw == 1.0f);
        CHECK(Near(row.enemyPitch, 0.0f) && Near(row.enemyFinePitch, 0.0f));
        CHECK(Near(row.enemyDistance, std::hypot(200.0f, -200.0f - row.x) / 1024.0f, 0.001f));
    }

    CHECK(SameRows(RowsBeforeEnemy(world, BB_PLAYER_BLIND), clear));
    const bb_smoke cloud = { { -300.0f, 100.0f, 0.0f }, 115.0f };
    CHECK(world.Smoke().Set(&cloud, 1));
    const std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f),
        Player(EnemyEntity, BB_TEAM_CT, -200.0f, 200.0f) };
    CHECK(!SeesPlayer(world, Snapshot(StartTime, players), EnemyEntity));
    CHECK(SameRows(RowsBeforeEnemy(world, 0), clear));
    world.Smoke().Clear();

    // Behind the pillar stands an enemy that a teammate sees and calls out.
    constexpr int Commands = 100;
    std::vector<bb_player_state> team = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f),
        Player(EnemyEntity, BB_TEAM_CT, 200.0f, 0.0f),
        Player(EnemyEntity + 1, BB_TEAM_TERRORIST, 200.0f, 200.0f) };
    team[2].view_angles.y = -90.0f;
    const auto count = static_cast<std::uint32_t>(team.size());
    bb_round_state round {};
    round.time_remaining = 5.0f;
    TeamMemory memory(BB_TEAM_TERRORIST);
    memory.Update(world, team.data(), count, round, StartTime - 2.0f);
    round.time_remaining = 115.0f;
    memory.Update(world, team.data(), count, round, StartTime - 1.0f);
    std::vector<Callout> callouts;
    memory.Callouts(callouts);
    CHECK(callouts.size() == 1);

    const std::string path = directory + "/play_record_unseen.bbplay";
    bb_world *room = CreateRoom();
    bb_coordinator *coordinator = nullptr;
    CHECK(bb_coordinator_create(room, nullptr, 0, BB_TEAM_TERRORIST, 1, &coordinator) == BB_OK);
    bb_play_record *record = nullptr;
    CHECK(bb_play_record_create(room, path.c_str(), &record) == BB_OK);
    round.time_remaining = 5.0f;
    bb_coordinator_update(coordinator, team.data(), count, &round, StartTime - 1.0f);
    round.time_remaining = 115.0f;
    const bb_command command {};
    for (int index = 0; index < Commands; index++) {
        team[0].origin.x += 1.0f;
        team[0].velocity.x = 100.0f;
        bb_coordinator_update(coordinator, team.data(), count, &round, TimeOf(index));
        bb_snapshot snapshot = Snapshot(TimeOf(index), team);
        snapshot.team = coordinator;
        CHECK(bb_play_record_add(record, &snapshot, &command) == BB_OK);
    }

    bb_play_record_destroy(record);
    bb_coordinator_destroy(coordinator);
    bb_world_destroy(room);
    const std::vector<std::uint8_t> file = ReadFile(path);
    const std::size_t rows = (file.size() - HeaderBytes) / RowBytes;
    CHECK(rows > 10);
    for (std::size_t row = 0; row < rows; row++) {
        CHECK(Column(file, row, EnemyVisibleColumn) == 0.0f);
        CHECK(Column(file, row, EnemyDistanceColumn) == 0.0f);
    }
}

// A row names the weapon in hand as it began: one drawn within it is the next row's.
void TestWeapon(const World &world) {
    constexpr int StepsEach = 100;
    constexpr int Knife = 29;
    constexpr int Flash = 25;
    constexpr int None = 0;
    Play play(world);
    std::vector<float> drawnAt;
    const int first = play.players[0].weapon_id;
    for (const int weapon : { first, Knife, Flash, None }) {
        play.players[0].weapon_id = weapon;
        drawnAt.push_back(TimeOf(play.index));
        play.Steps(StepsEach);
    }

    const int weapons[] = { first, Knife, Flash, None };
    CHECK(play.rows.size() > 60);
    for (const PlayRow &row : play.rows) {
        std::size_t held = 0;
        while (held + 1 < drawnAt.size() && row.time >= drawnAt[held + 1]) {
            held++;
        }

        CHECK(row.weapon == static_cast<float>(weapons[held]));
    }
}

void TestFile(const std::string &directory) {
    const std::string path = directory + "/play_record_tests.bbplay";
    bb_world *world = CreateRoom();
    bb_play_record *record = nullptr;
    CHECK(bb_play_record_create(nullptr, path.c_str(), &record) == BB_INVALID_ARGUMENT);
    CHECK(bb_play_record_create(world, nullptr, &record) == BB_INVALID_ARGUMENT);
    CHECK(bb_play_record_create(world, path.c_str(), nullptr) == BB_INVALID_ARGUMENT);
    CHECK(bb_play_record_create(world, (directory + "/missing/x.bbplay").c_str(), &record) == BB_INVALID_ARGUMENT);
    CHECK(record == nullptr);
    bb_play_record_destroy(nullptr);
    CHECK(bb_play_record_create(world, path.c_str(), &record) == BB_OK);

    // Two players that take turns, as in a game.
    constexpr int OtherEntity = 32;
    constexpr int Commands = 120;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, 0.0f),
        Player(OtherEntity, BB_TEAM_TERRORIST, -400.0f, -300.0f) };
    bb_command command {};
    command.view_angles.x = 12.0f;
    command.forward_move = RunMove;
    command.buttons = InAttack | InForward;
    bb_snapshot snapshot = Snapshot(StartTime, players);
    CHECK(bb_play_record_add(nullptr, &snapshot, &command) == BB_INVALID_ARGUMENT);
    CHECK(bb_play_record_add(record, nullptr, &command) == BB_INVALID_ARGUMENT);
    CHECK(bb_play_record_add(record, &snapshot, nullptr) == BB_INVALID_ARGUMENT);
    snapshot.time = std::numeric_limits<float>::quiet_NaN();
    CHECK(bb_play_record_add(record, &snapshot, &command) == BB_INVALID_ARGUMENT);
    snapshot.time = StartTime;
    for (const int entity : { -1, 0, OtherEntity + 1 }) {
        players[0].entity_index = entity;
        CHECK(bb_play_record_add(record, &snapshot, &command) == BB_INVALID_ARGUMENT);
    }

    players[0].entity_index = SelfEntity;
    for (int index = 0; index < Commands; index++) {
        for (std::uint32_t self = 0; self < players.size(); self++) {
            players[self].origin.x += 2.0f;
            players[self].velocity = bb_vec3 { 200.0f, 0.0f, 0.0f };
            snapshot = Snapshot(TimeOf(index), players);
            snapshot.self = self;
            CHECK(bb_play_record_add(record, &snapshot, &command) == BB_OK);
        }
    }

    // The dead give nothing, and no error.
    players[0].flags = 0;
    snapshot = Snapshot(TimeOf(Commands), players);
    CHECK(bb_play_record_add(record, &snapshot, &command) == BB_OK);
    bb_play_record_destroy(record);
    bb_world_destroy(world);

    const std::vector<std::uint8_t> file = ReadFile(path);
    CHECK(file.size() > HeaderBytes + 40 * RowBytes && (file.size() - HeaderBytes) % RowBytes == 0);
    if (file.size() < HeaderBytes + RowBytes) {
        return;
    }

    CHECK(std::memcmp(file.data(), "BBPLAY\0\0", 8) == 0);
    CHECK(ReadU32(file.data() + 8) == 2);
    CHECK(ReadU32(file.data() + 12) == HeaderBytes);
    CHECK(ReadU32(file.data() + 16) == Columns);
    CHECK(ReadF32(file.data() + 20) == 0.043f);
    CHECK(std::memcmp(file.data() + 24, "room", 5) == 0);
    CHECK(std::all_of(file.begin() + 28, file.begin() + HeaderBytes, [](std::uint8_t byte) {
        return byte == 0;
    }));

    // The player has covered 16 units at 100.08 s. The next cell begins at
    // 100.104 s, its first command, the twelfth, is at 100.11 s.
    const float x = -400.0f + 12.0f * 2.0f;
    const float expected[Columns] = { TimeOf(11), 1.0f, 0.0f, x, 0.0f, PlayerZ, 200.0f, 0.0f, 0.0f, 200.0f, 1.0f, 0.0f,
        12.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, AttackBit, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
        (x + RoomHalfWidth) / 1024.0f,
        28.0f };
    for (std::size_t column = 0; column < Columns; column++) {
        CHECK(Near(Column(file, 0, column), expected[column], 0.001f));
    }

    // Each player has rows of its own, at the same times.
    const std::size_t rows = (file.size() - HeaderBytes) / RowBytes;
    for (std::size_t row = 0; row < rows; row++) {
        CHECK(Column(file, row, EntityColumn) == static_cast<float>(row % 2 == 0 ? SelfEntity : OtherEntity));
        CHECK(Column(file, row, 0) == Column(file, row - row % 2, 0));
    }

    // Without the map every player would count as visible.
    bb_world_desc bare {};
    bare.map_name = "room";
    CHECK(bb_world_create(&bare, &world) == BB_OK);
    record = nullptr;
    CHECK(bb_play_record_create(world, path.c_str(), &record) == BB_INVALID_MAP_DATA);
    CHECK(record == nullptr);
    bb_world_destroy(world);
}

// The commands of a recorder, 10 ms apart, and what the server told it of the
// players at each.
struct Recorded {
    std::vector<float> commandTimes;
    std::vector<float> serverTimes;
    std::vector<bb_command> commands;
    std::vector<std::vector<bb_player_state>> players;
};

// Walks to and fro and turns, with keys and presses that change, past an
// enemy that walks too.
Recorded RecordedWalk(int count) {
    constexpr int LegCommands = 200;
    constexpr int PressEvery = 37;
    constexpr float Speed = 200.0f;
    constexpr float EnemySpeed = 100.0f;
    constexpr float TurnRate = 45.0f;
    Recorded recorded;
    std::vector<bb_player_state> players = { Player(SelfEntity, BB_TEAM_TERRORIST, -400.0f, -200.0f),
        Player(EnemyEntity, BB_TEAM_CT, -300.0f, 200.0f) };
    for (int index = 0; index < count; index++) {
        const bool ahead = index / LegCommands % 2 == 0;
        const float way = ahead ? 1.0f : -1.0f;
        players[0].velocity.x = way * Speed;
        players[0].origin.x += players[0].velocity.x * static_cast<float>(CommandSeconds);
        players[1].velocity.x = way * EnemySpeed;
        players[1].origin.x += players[1].velocity.x * static_cast<float>(CommandSeconds);
        bb_command command {};
        command.view_angles = bb_vec3 { 5.0f * way, TurnRate * static_cast<float>(CommandSeconds * index), 0.0f };
        command.forward_move = way * RunMove;
        command.buttons = static_cast<std::uint16_t>(ahead ? InForward : InBack | InMoveLeft);
        if (index % PressEvery == 0) {
            command.buttons |= InAttack;
        }

        players[0].view_angles = command.view_angles;
        recorded.commandTimes.push_back(TimeOf(index));
        recorded.serverTimes.push_back(TimeOf(index));
        recorded.commands.push_back(command);
        recorded.players.push_back(players);
    }

    return recorded;
}

// Writes the .bbsnap demo2snap makes of it when a server message arrives only
// every so many commands.
bool WriteRecording(const std::string &path, const Recorded &recorded, int every) {
    demo::SnapshotFileHeader header;
    header.mapName = "room";
    header.recorderEntity = SelfEntity;
    demo::SnapshotWriter writer;
    std::string error;
    if (!writer.Open(path, header, error)) {
        return false;
    }

    const std::size_t count = recorded.commands.size();
    for (std::size_t index = 0; index < count; index += static_cast<std::size_t>(every)) {
        demo::SnapshotCommands commands;
        commands.hostFrame = static_cast<std::uint32_t>(index);
        commands.previous.known = true;
        commands.previous.demoTime = recorded.commandTimes[index];
        commands.previous.command = recorded.commands[index];
        if (index + 1 < count) {
            commands.response.known = true;
            commands.response.frameOffset = 1;
            commands.response.demoTime = recorded.commandTimes[index + 1];
            commands.response.command = recorded.commands[index + 1];
        }

        if (!writer.Write(Snapshot(recorded.serverTimes[index], recorded.players[index]), commands, error)) {
            return false;
        }
    }

    return writer.Close(error);
}

// The play file a recording gives, and what was counted.
std::vector<std::uint8_t> PlayOfRecording(const World &world, const std::string &recording, const std::string &path,
    float interpSeconds, demo::PlayExportStats &stats) {
    demo::SnapshotReader reader;
    PlayWriter writer;
    std::string error;
    CHECK(reader.Open(recording, error));
    CHECK(writer.Open(path, reader.Header().mapName, error));
    demo::PlayExporter exporter(world, interpSeconds);
    CHECK(exporter.Run(reader, writer, stats, error));
    CHECK(error.empty());
    CHECK(writer.Close());
    const std::vector<std::uint8_t> file = ReadFile(path);
    CHECK(file.size() == HeaderBytes + static_cast<std::size_t>(stats.rows) * RowBytes);
    return file;
}

// The play file the server makes of the same commands run by a bot.
std::vector<std::uint8_t> PlayOfBot(const Recorded &recorded, const std::string &path) {
    bb_world *room = CreateRoom();
    bb_play_record *record = nullptr;
    CHECK(bb_play_record_create(room, path.c_str(), &record) == BB_OK);
    for (std::size_t index = 0; index < recorded.commands.size(); index++) {
        const bb_snapshot snapshot = Snapshot(recorded.serverTimes[index], recorded.players[index]);
        CHECK(bb_play_record_add(record, &snapshot, &recorded.commands[index]) == BB_OK);
    }

    bb_play_record_destroy(record);
    bb_world_destroy(room);
    return ReadFile(path);
}

void TestPeople(const World &world, const std::string &directory) {
    constexpr int Commands = 1000;
    constexpr float NoInterp = 0.0f;
    const std::string snapshots = directory + "/play_record_people.bbsnap";
    const std::string output = directory + "/play_record_people.bbplay";
    const std::string live = directory + "/play_record_people_live.bbplay";
    demo::PlayExportStats stats;

    // The same commands give the same file, whoever ran them.
    const Recorded walk = RecordedWalk(Commands);
    CHECK(WriteRecording(snapshots, walk, 1));
    const std::vector<std::uint8_t> person = PlayOfRecording(world, snapshots, output, NoInterp, stats);
    const std::vector<std::uint8_t> bot = PlayOfBot(walk, live);
    CHECK(stats.frames == Commands);
    CHECK(stats.rows > 200);
    CHECK(person == bot);

    // Others are where the recorder saw them, a moment behind: as for a bot
    // that sees them there.
    constexpr int BehindCommands = 10;
    Recorded behind = walk;
    for (std::size_t index = 0; index < behind.players.size(); index++) {
        const std::size_t seen = index < BehindCommands ? 0 : index - BehindCommands;
        behind.players[index][1].origin = walk.players[seen][1].origin;
    }

    const std::vector<std::uint8_t> delayed =
        PlayOfRecording(world, snapshots, output, demo::DefaultInterpSeconds, stats);
    const std::vector<std::uint8_t> trailing = PlayOfBot(behind, live);
    CHECK(delayed.size() == trailing.size());
    CHECK(delayed != person);
    float farthest = 0.0f;
    for (std::size_t offset = HeaderBytes; offset < std::min(delayed.size(), trailing.size()); offset += 4) {
        farthest = std::max(farthest, std::fabs(ReadF32(delayed.data() + offset) - ReadF32(trailing.data() + offset)));
    }

    CHECK(farthest < 0.01f);

    // A press of a command between two messages is known only as the reply to
    // the first. It is in the row it falls into and in no other.
    constexpr int Every = 2;
    constexpr int FirstPress = 41;
    constexpr int LastPress = 61;
    for (int press = FirstPress; press <= LastPress; press += Every) {
        Recorded pressing = RecordedWalk(2 * LastPress);
        for (std::size_t index = 0; index < pressing.commands.size(); index++) {
            pressing.commands[index].buttons = static_cast<int>(index) == press ? InAttack : 0;
        }

        CHECK(WriteRecording(snapshots, pressing, Every));
        const std::vector<std::uint8_t> file = PlayOfRecording(world, snapshots, output, NoInterp, stats);
        int found = 0;
        for (std::size_t row = 0; row + 1 < static_cast<std::size_t>(stats.rows); row++) {
            if (Column(file, row, ButtonsColumn) != 0.0f) {
                found++;
                CHECK(Column(file, row, ButtonsColumn) == AttackBit);
                CHECK(Column(file, row, 0) < TimeOf(press) && TimeOf(press) < Column(file, row + 1, 0));
            }
        }

        CHECK(found == 1);
    }

    // Turns are timed by the recorder's clock, which starts anywhere and runs
    // evenly, while messages arrive unevenly. The time column is the server's.
    constexpr float ClockOffset = 70.0f;
    constexpr float JitterSeconds[] = { -0.008f, 0.0f, 0.008f, 0.005f, 0.0f, -0.004f };
    constexpr std::size_t JitterCount = sizeof(JitterSeconds) / sizeof(JitterSeconds[0]);
    Recorded jittered = walk;
    for (std::size_t index = 0; index < jittered.serverTimes.size(); index++) {
        jittered.commandTimes[index] -= ClockOffset;
        jittered.serverTimes[index] += JitterSeconds[index % JitterCount];
    }

    CHECK(WriteRecording(snapshots, jittered, 1));
    const std::vector<std::uint8_t> uneven = PlayOfRecording(world, snapshots, output, NoInterp, stats);
    CHECK(stats.rows > 200);
    for (std::size_t row = 0; row < static_cast<std::size_t>(stats.rows); row++) {
        CHECK(Near(Column(uneven, row, YawRateColumn), 45.0f, 0.5f));
        CHECK(Column(uneven, row, 0) > StartTime);
    }

    // Frames that cannot be used, without the recorder, its command or a
    // place, are passed over, as the server's library refuses them.
    demo::SnapshotFileHeader header;
    header.mapName = "room";
    demo::SnapshotWriter writer;
    std::string error;
    CHECK(writer.Open(snapshots, header, error));
    for (std::size_t index = 0; index < walk.commands.size(); index++) {
        // Each comes before the frame it could take the place of.
        demo::SnapshotCommands commands;
        CHECK(writer.Write(Snapshot(walk.serverTimes[index], walk.players[index]), commands, error));
        commands.previous.known = true;
        commands.previous.demoTime = walk.commandTimes[index];
        commands.previous.command = walk.commands[index];
        bb_snapshot missing = Snapshot(walk.serverTimes[index], walk.players[index]);
        missing.self = demo::SnapshotNoSelf;
        CHECK(writer.Write(missing, commands, error));
        std::vector<bb_player_state> nowhere = walk.players[index];
        nowhere[0].origin.x = std::numeric_limits<float>::quiet_NaN();
        CHECK(writer.Write(Snapshot(walk.serverTimes[index], nowhere), commands, error));
        demo::SnapshotCommands unusable = commands;
        unusable.previous.command.view_angles.y = std::numeric_limits<float>::quiet_NaN();
        CHECK(writer.Write(Snapshot(walk.serverTimes[index], walk.players[index]), unusable, error));

        CHECK(writer.Write(Snapshot(walk.serverTimes[index], walk.players[index]), commands, error));
    }

    CHECK(writer.Close(error));
    CHECK(PlayOfRecording(world, snapshots, output, NoInterp, stats) == person);
    CHECK(stats.frames == 5 * Commands);
}

} // namespace

int main(int argc, char **argv) {
    const std::string directory = argc > 1 ? argv[1] : ".";
    World world("room");
    CHECK(LoadRoom(world));
    TestSpacing(world);
    TestWeapon(world);
    TestRates(world);
    TestStance(world);
    TestKeys(world);
    TestFreeze(world);
    TestDrift(world);
    TestSlides(world);
    TestRestart(world);
    TestTimer(world);
    TestEpisodes(world);
    TestPause(world);
    TestUnseen(directory);
    TestFile(directory);
    TestPeople(world, directory);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d play record check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("play record: all checks passed");
    return 0;
}
