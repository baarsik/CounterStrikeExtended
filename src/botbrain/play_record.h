#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"
#include "features.h"
#include "vec3.h"

namespace cse::botbrain {

// Play records: what players did, as a spectator would see it, to tell bots
// from people. Bots and people go through the same code, so that nothing but
// how they play sets their rows apart. A play file ("BBPLAY", version 2),
// little-endian, holds a header (magic, version, header bytes, columns, all
// but the magic 32 bits wide, PlaySpacing, the map's name in
// PlayMapNameBytes, zeros), then PlayRows. The last row may be cut off.
// Version 1 is the same without the last column, weapon.
constexpr std::uint32_t PlayFileVersion = 2;
constexpr std::size_t PlayHeaderBytes = 128;
constexpr std::size_t PlayMapNameBytes = 64;
// Seconds from one row to the next.
constexpr float PlaySpacing = 0.043f;

// A player moving faster than this, beyond a margin, was teleported (a round
// restart moves survivors to the spawns without killing them).
constexpr float MaxTravelSpeed = 2000.0f;
constexpr float TeleportMargin = 64.0f;

// Whether a player's play breaks between two of its commands: its command
// clock or the server's steps back or skips, or it was teleported.
bool Breaks(float commandTime, float lastCommandTime, float serverTime, float lastServerTime, const Vec3 &origin,
    const Vec3 &lastOrigin);

// The columns of a play file, in this order.
struct PlayRow {
    // Server time, and an unbroken stretch of the player's life, counted from
    // 0. Some episodes have no rows.
    float time = 0.0f;
    float entity = 0.0f;
    float episode = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    // Units per second along the view's yaw and to its left; flags are 0 or 1.
    float velForward = 0.0f;
    float velLeft = 0.0f;
    float velUp = 0.0f;
    float speed = 0.0f;          // over the ground
    float onGround = 0.0f;
    float ducking = 0.0f;
    // Degrees and degrees per second.
    float pitch = 0.0f;
    float yawRate = 0.0f;
    float pitchRate = 0.0f;
    // Keys: back or left -1, none or both 0, forward or right 1.
    float forward = 0.0f;
    float side = 0.0f;
    float walk = 0.0f;
    float buttons = 0.0f;        // ActionButton bits
    // The first enemy slot of Features and the shortest of its rays at eye
    // height, in the units they have there.
    float enemyVisible = 0.0f;
    float enemyInView = 0.0f;
    float enemyYaw = 0.0f;
    float enemyPitch = 0.0f;
    float enemyFineYaw = 0.0f;
    float enemyFinePitch = 0.0f;
    float enemyDistance = 0.0f;
    float wallNearest = 0.0f;
    // The WEAPON_* number of what the player held as the row began, so that a press can be told for a shot, a
    // stab or a throw; 0 for nothing, or where a recording does not tell.
    float weapon = 0.0f;
};

constexpr std::size_t PlayColumns = sizeof(PlayRow) / sizeof(float);
constexpr std::size_t PlayRowBytes = PlayColumns * sizeof(float);
static_assert(PlayColumns == 28, "readers know the columns of version 2");

// Turns the commands of one player into rows. A row begins at the first
// command of each PlaySpacing of the player's command clock and ends at the
// first of a later one; it holds where the player was and looked as it began,
// and the keys and turns that led to its end, as training labels do; but the
// movement keys are those its last command holds, not what its move values come
// to, which a bot's rules bend without pressing a second key. A death,
// a change of team, a break, a paused match or a round's timer set anew ends
// the episode and drops the row under way. The timer shows a restart that puts
// a survivor back too near for a break. An episode has no rows until the player
// has gone some way at one go, faster than one can creep in the freeze period,
// which bots and people wait out differently.
class PlayTrack {
public:
    // command is what the game ran, commandTime its own clock: a person's view
    // belongs to the client's, while snapshot.time is the server's.
    // earlierButtons holds the ActionButton bits of commands run since the last
    // call that were not passed themselves. What a flash or smoke hides is
    // recorded as seen, since recordings of people hold neither. Returns true
    // and fills row when a row is complete. snapshot and command must be valid.
    bool Add(const World &world, const bb_snapshot &snapshot, const bb_command &command, float commandTime,
        std::uint8_t earlierButtons, PlayRow &row);

private:
    void EndEpisode();
    // Whether the round's timer was set to remaining rather than ran on to it.
    bool TimerSet(float remaining, float serverTime);
    // Whether the server's clock has stood still for over MaxObservationGap of
    // the command clock, as in a paused match: the client's commands go on, but
    // nobody moves. A live bot's commands run on the server's clock.
    bool Paused(float commandTime, float serverTime);
    // Fills in what the row under way holds from its beginning.
    void Begin(const World &world, const bb_snapshot &snapshot, const bb_command &command, float commandTime);

    static constexpr bool ThroughSmoke = true;
    Observer m_observer { ThroughSmoke };
    // The snapshot's players as the observer is shown them.
    std::vector<bb_player_state> m_players;
    std::uint32_t m_episodes = 0;
    bool m_inEpisode = false;
    int m_team = 0;
    bool m_moved = false;        // in this episode
    // How far the player has gone since it last stood.
    float m_way = 0.0f;
    float m_lastCommandTime = 0.0f;
    float m_lastServerTime = 0.0f;
    Vec3 m_lastOrigin;
    // The round's timer, and the server time it was last seen at.
    bool m_timerKnown = false;
    float m_lastRemaining = 0.0f;
    float m_timerTime = 0.0f;
    // The server's clock, and the command that first showed it there.
    bool m_clockKnown = false;
    float m_clockTime = 0.0f;
    float m_clockCommandTime = 0.0f;
    float m_cell = 0.0f;         // the PlaySpacing of the last command
    // The row under way.
    bool m_open = false;
    PlayRow m_row;
    bb_command m_rowCommand {};
    float m_rowCommandTime = 0.0f;
    std::uint8_t m_rowButtons = 0;
};

// Writes rows to one play file.
class PlayWriter {
public:
    PlayWriter() = default;
    PlayWriter(const PlayWriter &) = delete;
    PlayWriter &operator=(const PlayWriter &) = delete;
    ~PlayWriter();

    // Creates path, replacing a file there, and writes the header.
    bool Open(const std::string &path, const std::string &mapName, std::string &error);
    // Stops writing after the first write that fails; false from then on.
    bool Write(const PlayRow &row);
    // Whether everything written reached the file.
    bool Close();

private:
    std::FILE *m_file = nullptr;
};

} // namespace cse::botbrain
