#include "play_record.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "little_endian.h"

namespace cse::botbrain {

namespace {

constexpr char PlayMagic[8] = { 'B', 'B', 'P', 'L', 'A', 'Y', '\0', '\0' };
// Header field offsets.
constexpr std::size_t VersionOffset = sizeof(PlayMagic);
constexpr std::size_t HeaderSizeOffset = VersionOffset + sizeof(std::uint32_t);
constexpr std::size_t ColumnsOffset = HeaderSizeOffset + sizeof(std::uint32_t);
constexpr std::size_t SpacingOffset = ColumnsOffset + sizeof(std::uint32_t);
constexpr std::size_t MapNameOffset = SpacingOffset + sizeof(float);
static_assert(MapNameOffset + PlayMapNameBytes <= PlayHeaderBytes, "the header holds its fields");

// A player over the ground faster than this, in units per second, is on its
// way: in the freeze period it can still creep and hop at 1, and walking is
// many times this.
constexpr float MovingSpeed = 10.0f;
// How far it goes like that, in units, before its rows begin: landing on a
// sloped spawn slides it about 3, faster than MovingSpeed.
constexpr float MovingDistance = 16.0f;

// A round's timer this many seconds off a running clock was set anew: a
// restart sets it to the freeze time, mostly down, and the freeze period's end
// up. Whole seconds, as the game gives them, put it off by up to one.
constexpr float TimerTolerance = 2.0f;

constexpr float DegreesToRadians = 3.14159265358979323846f / 180.0f;

float Flag(bool value) {
    return value ? 1.0f : 0.0f;
}

// 1 with only the first of two opposite keys held, -1 with only the second.
float KeyPair(std::uint16_t buttons, std::uint16_t positive, std::uint16_t negative) {
    return Flag((buttons & positive) != 0) - Flag((buttons & negative) != 0);
}

} // namespace

bool Breaks(float commandTime, float lastCommandTime, float serverTime, float lastServerTime, const Vec3 &origin,
    const Vec3 &lastOrigin) {
    return commandTime < lastCommandTime || commandTime - lastCommandTime > MaxObservationGap
        || serverTime < lastServerTime || serverTime - lastServerTime > MaxObservationGap
        || Length(origin - lastOrigin) > MaxTravelSpeed * (serverTime - lastServerTime) + TeleportMargin;
}

void PlayTrack::EndEpisode() {
    m_inEpisode = false;
    m_open = false;
    m_observer.Reset();
}

bool PlayTrack::TimerSet(float remaining, float serverTime) {
    const float expected = m_lastRemaining - (serverTime - m_timerTime);
    // An unknown time is 0 too: only a timer that ran down to 0 is known to
    // be there.
    const bool known = remaining > 0.0f || (m_timerKnown && expected <= TimerTolerance);
    const bool set = m_timerKnown && known && std::fabs(remaining - expected) > TimerTolerance;
    m_timerKnown = known;
    m_lastRemaining = remaining;
    m_timerTime = serverTime;
    return set;
}

bool PlayTrack::Paused(float commandTime, float serverTime) {
    if (!m_clockKnown || serverTime != m_clockTime || commandTime < m_clockCommandTime) {
        m_clockKnown = true;
        m_clockTime = serverTime;
        m_clockCommandTime = commandTime;
    }

    return commandTime - m_clockCommandTime > MaxObservationGap;
}

bool PlayTrack::Add(const World &world, const bb_snapshot &snapshot, const bb_command &command, float commandTime,
    std::uint8_t earlierButtons, PlayRow &row) {
    // Both followed also while the player is dead.
    const bool timerSet = TimerSet(snapshot.round.time_remaining, snapshot.time);
    const bool paused = Paused(commandTime, snapshot.time);
    const bb_player_state &self = snapshot.players[snapshot.self];
    if (paused || (self.flags & BB_PLAYER_ALIVE) == 0 || (self.team != BB_TEAM_TERRORIST && self.team != BB_TEAM_CT)) {
        EndEpisode();
        return false;
    }

    const Vec3 origin = ToVec3(self.origin);
    if (m_inEpisode
        && (self.team != m_team || timerSet
            || Breaks(commandTime, m_lastCommandTime, snapshot.time, m_lastServerTime, origin, m_lastOrigin))) {
        EndEpisode();
    }

    const float elapsed = commandTime - m_lastCommandTime;
    m_lastCommandTime = commandTime;
    m_lastServerTime = snapshot.time;
    m_lastOrigin = origin;
    const float cell = std::floor(commandTime / PlaySpacing);
    if (!m_inEpisode) {
        // No row begins before the next cell: the episode's first command need
        // not be the first of its own.
        m_inEpisode = true;
        m_episodes++;
        m_team = self.team;
        m_moved = false;
        m_way = 0.0f;
        m_cell = cell;
        return false;
    }

    // By speed, not by origin: a restart may move the player a command before it
    // stops it.
    const float speed = Length2D(ToVec3(self.velocity));
    m_way = speed > MovingSpeed ? m_way + speed * elapsed : 0.0f;
    m_moved = m_moved || m_way >= MovingDistance;
    if (m_open) {
        m_rowButtons = static_cast<std::uint8_t>(m_rowButtons | earlierButtons);
        // The command a row began with may be passed again with a newer snapshot.
        if (commandTime > m_rowCommandTime) {
            m_rowButtons = static_cast<std::uint8_t>(m_rowButtons | ActionButtonsOf(command));
        }
    }

    if (cell == m_cell) {
        return false;
    }

    m_cell = cell;
    const bool complete = m_open;
    if (complete) {
        const Action action = ActionBetween(m_rowCommand, command, commandTime - m_rowCommandTime, m_rowButtons);
        row = m_row;
        row.yawRate = action.yawRate;
        row.pitchRate = action.pitchRate;
        row.forward = KeyPair(command.buttons, ForwardKeyBit, BackKeyBit);
        row.side = KeyPair(command.buttons, RightKeyBit, LeftKeyBit);
        row.walk = Flag(action.walk);
        row.buttons = static_cast<float>(action.buttons);
    }

    if (m_moved) {
        Begin(world, snapshot, command, commandTime);
    }

    return complete;
}

void PlayTrack::Begin(const World &world, const bb_snapshot &snapshot, const bb_command &command, float commandTime) {
    m_players.assign(snapshot.players, snapshot.players + snapshot.player_count);
    bb_player_state &self = m_players[snapshot.self];
    self.flags &= ~static_cast<std::uint32_t>(BB_PLAYER_BLIND);
    self.view_angles = command.view_angles;
    bb_snapshot seen = snapshot;
    seen.players = m_players.data();
    Features features {};
    m_open = m_observer.Observe(world, seen, Action(), false, features);
    if (!m_open) {
        return;
    }

    m_rowCommand = command;
    m_rowCommandTime = commandTime;
    m_rowButtons = 0;

    const float yaw = command.view_angles.y * DegreesToRadians;
    const Vec3 velocity = ToVec3(self.velocity);
    m_row.time = snapshot.time;
    m_row.entity = static_cast<float>(self.entity_index);
    m_row.episode = static_cast<float>(m_episodes - 1);
    m_row.x = self.origin.x;
    m_row.y = self.origin.y;
    m_row.z = self.origin.z;
    m_row.velForward = velocity.x * std::cos(yaw) + velocity.y * std::sin(yaw);
    m_row.velLeft = velocity.y * std::cos(yaw) - velocity.x * std::sin(yaw);
    m_row.velUp = velocity.z;
    m_row.speed = Length2D(velocity);
    m_row.onGround = Flag((self.flags & BB_PLAYER_ON_GROUND) != 0);
    m_row.ducking = Flag((self.flags & BB_PLAYER_DUCKING) != 0);
    m_row.pitch = command.view_angles.x;

    const auto enemy = [&features](int feature) {
        return features[static_cast<std::size_t>(PlayerOffset + feature)];
    };
    m_row.enemyVisible = enemy(PlayerVisibleFeature);
    m_row.enemyInView = enemy(PlayerInViewFeature);
    m_row.enemyYaw = enemy(PlayerAimYawFeature);
    m_row.enemyPitch = enemy(PlayerAimPitchFeature);
    m_row.enemyFineYaw = enemy(PlayerFineYawFeature);
    m_row.enemyFinePitch = enemy(PlayerFinePitchFeature);
    m_row.enemyDistance = enemy(PlayerDistanceFeature);
    const auto rays = features.begin() + GeometryOffset + EyeRayAheadFeature;
    m_row.wallNearest = *std::min_element(rays, rays + RayDirections);
    m_row.weapon = static_cast<float>(self.weapon_id);
}

PlayWriter::~PlayWriter() {
    Close();
}

bool PlayWriter::Open(const std::string &path, const std::string &mapName, std::string &error) {
    Close();
    m_file = std::fopen(path.c_str(), "wb");
    if (m_file == nullptr) {
        error = "cannot create " + path;
        return false;
    }

    std::vector<std::uint8_t> header(PlayHeaderBytes, 0);
    std::memcpy(header.data(), PlayMagic, sizeof(PlayMagic));
    PutU32(header, VersionOffset, PlayFileVersion);
    PutU32(header, HeaderSizeOffset, static_cast<std::uint32_t>(PlayHeaderBytes));
    PutU32(header, ColumnsOffset, static_cast<std::uint32_t>(PlayColumns));
    PutF32(header, SpacingOffset, PlaySpacing);
    // A zero ends the longest name too.
    std::memcpy(header.data() + MapNameOffset, mapName.data(), std::min(mapName.size(), PlayMapNameBytes - 1));
    if (std::fwrite(header.data(), 1, header.size(), m_file) != header.size()) {
        Close();
        error = "cannot write " + path;
        return false;
    }

    return true;
}

bool PlayWriter::Write(const PlayRow &row) {
    if (m_file == nullptr) {
        return false;
    }

    std::array<float, PlayColumns> values {};
    std::memcpy(values.data(), &row, sizeof(row));
    std::vector<std::uint8_t> bytes(PlayRowBytes);
    for (std::size_t column = 0; column < PlayColumns; column++) {
        PutF32(bytes, column * sizeof(float), values[column]);
    }

    if (std::fwrite(bytes.data(), 1, bytes.size(), m_file) != bytes.size()) {
        Close();
        return false;
    }

    return true;
}

bool PlayWriter::Close() {
    if (m_file == nullptr) {
        return false;
    }

    const bool closed = std::fclose(m_file) == 0;
    m_file = nullptr;
    return closed;
}

} // namespace cse::botbrain
