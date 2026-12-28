#include "snapshot_builder.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace cse::botbrain::demo {

namespace {

// Engine values used to read entity and clientdata fields.
constexpr int MoveTypeFly = 5;                 // ladders
constexpr int DuckingHull = 1;                 // usehull of a crouched player
constexpr std::uint32_t EngineDucking = 1u << 14;
// The engine sets entity pitch to the view pitch divided by -3 (sv_user.cpp).
constexpr double EntityPitchScale = -3.0;
constexpr double HalfCircleDegrees = 180.0;
constexpr double FullCircleDegrees = 360.0;

// Origin changes faster than this are teleports or respawns, not movement.
constexpr float MaxPlausibleSpeed = 2000.0f;
// Velocity needs this much time between samples to be estimated; closer
// samples keep the previous estimate.
constexpr double MinVelocityInterval = 0.001;
// Samples further apart than this (a player out of view, a lost packet run)
// restart the estimate instead of averaging over the gap.
constexpr double MaxVelocityInterval = 0.25;

constexpr int UnknownValue = -1;

struct WeaponModel {
    const char *name;
    int id;
};

// Model base names after "p_" (or "p_shield_") and their weapon ids.
constexpr WeaponModel WeaponModels[] = {
    { "p228", 1 }, { "scout", 3 }, { "hegrenade", 4 }, { "xm1014", 5 }, { "c4", 6 }, { "mac10", 7 },
    { "aug", 8 }, { "smokegrenade", 9 }, { "elite", 10 }, { "fiveseven", 11 }, { "ump45", 12 },
    { "sg550", 13 }, { "galil", 14 }, { "famas", 15 }, { "usp", 16 }, { "glock18", 17 }, { "awp", 18 },
    { "mp5", 19 }, { "m249", 20 }, { "m3", 21 }, { "m4a1", 22 }, { "tmp", 23 }, { "g3sg1", 24 },
    { "flashbang", 25 }, { "deagle", 26 }, { "sg552", 27 }, { "ak47", 28 }, { "knife", 29 }, { "p90", 30 },
};

bb_vec3 ReadVector(const DeltaView &view, const char *prefix) {
    const std::string base(prefix);
    bb_vec3 value {};
    value.x = static_cast<float>(view.Number((base + "[0]").c_str()));
    value.y = static_cast<float>(view.Number((base + "[1]").c_str()));
    value.z = static_cast<float>(view.Number((base + "[2]").c_str()));
    return value;
}

// Wraps an angle in degrees to [-180, 180).
double WrapAngle(double degrees) {
    const double wrapped = std::fmod(degrees + HalfCircleDegrees, FullCircleDegrees);
    return (wrapped < 0.0 ? wrapped + FullCircleDegrees : wrapped) - HalfCircleDegrees;
}

bb_vec3 ToVector(const float (&value)[3]) {
    return bb_vec3 { value[0], value[1], value[2] };
}

bb_command ToCommand(const cse::demo::LegacyDemoCommand &stored) {
    bb_command command {};
    command.view_angles = ToVector(stored.viewangles);
    command.forward_move = stored.forwardmove;
    command.side_move = stored.sidemove;
    command.up_move = stored.upmove;
    command.buttons = stored.buttons;
    command.impulse = stored.impulse;
    command.msec = stored.msec;
    return command;
}

// Map names compare without case, like the game's file names.
bool SameMapName(const std::string &left, const std::string &right) {
    if (left.size() != right.size()) {
        return false;
    }

    for (std::size_t index = 0; index < left.size(); index++) {
        const unsigned char a = static_cast<unsigned char>(left[index]);
        const unsigned char b = static_cast<unsigned char>(right[index]);
        if (std::tolower(a) != std::tolower(b)) {
            return false;
        }
    }

    return true;
}

} // namespace

bb_team TeamFromName(const std::string &name) {
    if (name == "TERRORIST") {
        return BB_TEAM_TERRORIST;
    }

    if (name == "CT") {
        return BB_TEAM_CT;
    }

    if (name == "SPECTATOR") {
        return BB_TEAM_SPECTATOR;
    }

    return BB_TEAM_UNASSIGNED;
}

int WeaponIdForModel(const std::string &model) {
    const std::size_t slash = model.find_last_of('/');
    std::string base = slash == std::string::npos ? model : model.substr(slash + 1);
    const std::size_t dot = base.rfind(".mdl");
    if (dot != std::string::npos) {
        base.resize(dot);
    }

    const char *const prefixes[] = { "p_shield_", "p_" };
    for (const char *prefix : prefixes) {
        const std::size_t length = std::strlen(prefix);
        if (base.compare(0, length, prefix) == 0) {
            base.erase(0, length);
            break;
        }
    }

    for (const WeaponModel &weapon : WeaponModels) {
        if (base == weapon.name) {
            return weapon.id;
        }
    }

    return 0;
}

std::string MapNameForLevel(const std::string &level) {
    const std::size_t slash = level.find_last_of('/');
    std::string name = slash == std::string::npos ? level : level.substr(slash + 1);
    const std::size_t dot = name.rfind(".bsp");
    if (dot != std::string::npos && dot + std::strlen(".bsp") == name.size()) {
        name.resize(dot);
    }

    return name;
}

bb_vec3 SnapshotBuilder::EstimateVelocity(int entity, const bb_vec3 &origin, double time) {
    Motion &motion = m_motion[static_cast<std::size_t>(entity)];
    const double interval = time - motion.time;
    if (!motion.known || interval < 0.0 || interval > MaxVelocityInterval) {
        motion.known = true;
        motion.time = time;
        motion.origin = origin;
        motion.velocity = bb_vec3 {};
        return motion.velocity;
    }

    if (interval < MinVelocityInterval) {
        return motion.velocity;
    }

    bb_vec3 velocity {};
    velocity.x = static_cast<float>((origin.x - motion.origin.x) / interval);
    velocity.y = static_cast<float>((origin.y - motion.origin.y) / interval);
    velocity.z = static_cast<float>((origin.z - motion.origin.z) / interval);
    const float speed = std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z);
    if (speed > MaxPlausibleSpeed) {
        velocity = bb_vec3 {};
    }

    motion.time = time;
    motion.origin = origin;
    motion.velocity = velocity;
    return velocity;
}

void SnapshotBuilder::AddRecorder(const MessageParser &parser, const Frame &frame, bb_player_state &player) {
    static const DeltaState noClientData;
    const PacketFrame &packet = parser.CurrentFrame();
    const bool hasClientData =
        !packet.clientData.empty() && packet.clientDataSequence == parser.IncomingSequence();
    const DeltaView client(parser.Description("clientdata_t"), hasClientData ? &packet.clientData : &noClientData);
    const GameMessages &game = parser.Game();
    const cse::demo::LegacyRefParams &view = frame.info.rp;

    // The recorder acted on its client's predicted state, which runs ahead of
    // the server's by the round trip, as the view angles do; a bot's state is
    // the server's, current when it decides.
    player.origin = ToVector(view.simorg);
    player.velocity = ToVector(view.simvel);
    player.punch_angles = ToVector(view.punchangle);
    player.view_angles = ToVector(view.cl_viewangles);

    const auto engineFlags = static_cast<std::uint32_t>(client.Number("flags"));
    const double health = client.Number("health", view.health);
    // A dead recorder who watches another player through his eyes is sent that
    // player's clientdata, alive; only iuser1, the observer mode, stays his own.
    const bool dead = client.Number("iuser1") != 0.0 || client.Number("deadflag") != 0.0 || health <= 0.0;
    std::uint32_t flags = player.flags & BB_PLAYER_ON_LADDER;
    if (!dead) {
        flags |= BB_PLAYER_ALIVE;
    }

    // The engine stores whether prediction put the player on the ground: 1 or
    // 0 in Steam demos (in the air when the vertical speed says so), not the
    // ground entity the client's own view code compares with -1.
    if (view.onground != 0) {
        flags |= BB_PLAYER_ON_GROUND;
    }

    // Ducked once the hull has changed, as a bot's flags say; not while the
    // duck is still lowering the view.
    if ((engineFlags & EngineDucking) != 0) {
        flags |= BB_PLAYER_DUCKING;
    }

    if (client.Number("waterlevel", view.waterlevel) != 0.0) {
        flags |= BB_PLAYER_IN_WATER;
    }

    player.flags = flags;
    player.health = static_cast<float>(health);
    player.armor = static_cast<float>(game.armor);
    player.weapon_id = game.weaponId >= 0 ? game.weaponId : static_cast<std::int32_t>(client.Number("m_iId"));
    player.weapon_clip = game.weaponClip;
}

bool SnapshotBuilder::Build(const MessageParser &parser, const Frame &frame, bb_snapshot &snapshot) {
    const PacketFrame &packet = parser.CurrentFrame();
    const DeltaDescription *playerDescription = parser.Description("entity_state_player_t");
    if (!parser.EntitiesUpdated() || !packet.hasEntities || playerDescription == nullptr) {
        return false;
    }

    const GameMessages &game = parser.Game();
    const double time = parser.ServerTime();
    const int recorderEntity = parser.RecorderEntity();
    const bool recorderValid = !parser.Spectator() && recorderEntity >= 1 && recorderEntity <= MaxPlayers;
    const int recorder = recorderValid ? recorderEntity : 0;
    m_players.clear();

    for (const PacketEntity &entity : packet.entities) {
        if (entity.kind != EntityKind::Player) {
            continue;
        }

        const DeltaView view(playerDescription, &entity.state);
        if (view.Number("spectator") != 0.0) {
            continue;
        }

        const auto slot = static_cast<std::size_t>(entity.number);
        bb_player_state player {};
        player.entity_index = entity.number;
        player.team = TeamFromName(game.teams[slot]);
        player.origin = ReadVector(view, "origin");
        player.velocity = EstimateVelocity(entity.number, player.origin, time);
        player.view_angles.x = static_cast<float>(EntityPitchScale * WrapAngle(view.Number("angles[0]")));
        player.view_angles.y = static_cast<float>(view.Number("angles[1]"));
        player.health = UnknownValue;
        player.armor = UnknownValue;
        player.weapon_id = WeaponIdForModel(parser.ModelName(static_cast<int>(view.Number("weaponmodel"))));
        player.weapon_clip = UnknownValue;

        std::uint32_t flags = 0;
        if ((game.scoreAttributes[slot] & ScoreAttributeDead) == 0) {
            flags |= BB_PLAYER_ALIVE;
        }

        if (static_cast<int>(view.Number("usehull")) == DuckingHull) {
            flags |= BB_PLAYER_DUCKING;
        }

        if (static_cast<int>(view.Number("movetype")) == MoveTypeFly) {
            flags |= BB_PLAYER_ON_LADDER;
        }

        player.flags = flags;
        m_players.push_back(player);
    }

    // The scoreboard tells every player who is dead, sent or not, as a live
    // server tells its bots: dead players the packet left out join as dead.
    std::array<bool, MaxPlayers + 1> listed {};
    for (const bb_player_state &player : m_players) {
        listed[static_cast<std::size_t>(player.entity_index)] = true;
    }

    for (int entity = 1; entity <= MaxPlayers; entity++) {
        const auto slot = static_cast<std::size_t>(entity);
        const bb_team team = TeamFromName(game.teams[slot]);
        if (listed[slot] || entity == recorder || (game.scoreAttributes[slot] & ScoreAttributeDead) == 0
            || (team != BB_TEAM_TERRORIST && team != BB_TEAM_CT)) {
            continue;
        }

        bb_player_state player {};
        player.entity_index = entity;
        player.team = team;
        player.health = UnknownValue;
        player.armor = UnknownValue;
        player.weapon_clip = UnknownValue;
        m_players.push_back(player);
    }

    snapshot = bb_snapshot {};
    snapshot.self = SnapshotNoSelf;
    if (recorder != 0) {
        auto found = std::find_if(m_players.begin(), m_players.end(), [recorder](const bb_player_state &player) {
            return player.entity_index == recorder;
        });
        if (found == m_players.end()) {
            bb_player_state player {};
            player.entity_index = recorder;
            player.team = TeamFromName(game.teams[static_cast<std::size_t>(recorder)]);
            m_players.push_back(player);
            found = m_players.end() - 1;
        }

        AddRecorder(parser, frame, *found);
        snapshot.self = static_cast<std::uint32_t>(found - m_players.begin());
    }

    snapshot.time = static_cast<float>(time);
    snapshot.players = m_players.data();
    snapshot.player_count = static_cast<std::uint32_t>(m_players.size());
    if (game.bombPlanted) {
        snapshot.round.flags |= BB_ROUND_BOMB_PLANTED;
    }

    if (game.roundSeconds >= 0) {
        const double remaining = game.roundSeconds - (time - game.roundStartedAt);
        snapshot.round.time_remaining = static_cast<float>(std::max(0.0, remaining));
    }

    return true;
}

bool DemoConverter::Run(DemoReader &reader, SnapshotWriter &writer, const std::string &outputPath,
    ConversionStats &stats, std::string &error) {
    bool opened = false;
    if (Convert(reader, writer, outputPath, stats, opened, error)) {
        return true;
    }

    if (opened) {
        std::string ignored;
        writer.Close(ignored);
        std::remove(outputPath.c_str());
    }

    return false;
}

void FixedRateDetector::Add(const bb_command &command, float demoTime, std::int32_t frameNumber) {
    // The fixed movement clock's step, and a frame interval no stock client
    // with a command that long could have.
    constexpr std::uint8_t FixedCommandMsec = 10;
    constexpr float ShorterThanStep = 0.008f;
    // A stock client that reads two packets in one frame stores that frame's
    // command twice under one frame number; only later frames are repeats.
    const bool repeat = m_hasLast && frameNumber != m_lastFrame && command.msec == FixedCommandMsec
        && m_last.msec == FixedCommandMsec && demoTime - m_lastTime < ShorterThanStep && std::memcmp(&command.view_angles, &m_last.view_angles,
                                                                  sizeof(command.view_angles)) == 0
        && command.forward_move == m_last.forward_move && command.side_move == m_last.side_move
        && command.up_move == m_last.up_move && command.buttons == m_last.buttons;
    m_commands++;
    if (repeat) {
        m_repeats++;
    }

    m_hasLast = true;
    m_last = command;
    m_lastTime = demoTime;
    m_lastFrame = frameNumber;
}

bool FixedRateDetector::Detected() const {
    // A stock client can only match by chance; a fixed-rate one repeats in
    // most frames above 100 FPS.
    constexpr std::uint64_t MinimumRepeats = 20;
    constexpr std::uint64_t RepeatShareDivisor = 100;
    return m_repeats >= MinimumRepeats && m_repeats * RepeatShareDivisor > m_commands;
}

void CommandPairing::AddSnapshot(SnapshotFrame frame) {
    m_pending.push_back(std::move(frame));
    m_pending.back().snapshot.players = m_pending.back().players.data();
}

void CommandPairing::AddCommand(std::int64_t createdFrame, const bb_command &command, float demoTime) {
    for (SnapshotFrame &pending : m_pending) {
        SnapshotCommands &commands = pending.commands;
        const std::int64_t offset = createdFrame - static_cast<std::int64_t>(commands.hostFrame);
        if (offset <= 0) {
            // Commands arrive in order, so the latest such command is the
            // closest one before the message.
            commands.previous.known = true;
            commands.previous.frameOffset = static_cast<std::int32_t>(offset);
            commands.previous.command = command;
            commands.previous.demoTime = demoTime;
        } else if (!commands.response.known) {
            commands.response.known = true;
            commands.response.frameOffset = static_cast<std::int32_t>(offset);
            commands.response.command = command;
            commands.response.demoTime = demoTime;
        }
    }
}

bool CommandPairing::PopReady(bool flushAll, SnapshotFrame &frame) {
    if (m_pending.empty() || (!flushAll && !m_pending.front().commands.response.known)) {
        return false;
    }

    SnapshotFrame &pending = m_pending.front();
    const SnapshotCommands &commands = pending.commands;

    // The player's view is the one it last commanded, as for a bot whose view
    // angles come from its previous command.
    if (commands.previous.known && pending.snapshot.self < pending.players.size()) {
        pending.players[pending.snapshot.self].view_angles = commands.previous.command.view_angles;
    }

    frame = std::move(pending);
    frame.snapshot.players = frame.players.data();
    m_pending.pop_front();
    return true;
}

bool DemoConverter::WriteReady(DemoReader &reader, SnapshotWriter &writer, const std::string &outputPath,
    ConversionStats &stats, bool &opened, bool flushAll, std::string &error) {
    SnapshotFrame frame;
    while (m_pairing.PopReady(flushAll, frame)) {
        if (!opened) {
            SnapshotFileHeader header;
            header.mapName = reader.Header().mapName;
            header.gameDirectory = reader.Header().gameDirectory;
            header.netProtocol = reader.Header().netProtocol;
            header.recorderEntity = m_parser.Spectator() ? 0 : m_parser.RecorderEntity();
            header.maxClients = static_cast<std::uint32_t>(m_parser.MaxClients());
            header.flags = m_parser.Spectator() ? SnapshotFromSpectator : 0;
            header.mapCrc = reader.Header().mapCrc;
            if (!writer.Open(outputPath, header, error)) {
                return false;
            }

            opened = true;
            stats.fromSpectator = m_parser.Spectator();
        }

        if (!writer.Write(frame.snapshot, frame.commands, error)) {
            return false;
        }

        stats.snapshots++;
    }

    return true;
}

bool DemoConverter::Convert(DemoReader &reader, SnapshotWriter &writer, const std::string &outputPath,
    ConversionStats &stats, bool &opened, std::string &error) {
    stats = ConversionStats();
    m_pairing.Clear();
    FixedRateDetector fixedRate;
    Frame frame;
    bool haveLastFrame = false;
    std::int32_t lastFrameNumber = 0;
    std::size_t lastSegment = 0;
    while (reader.Next(frame, error)) {
        stats.frames++;
        if (frame.type != FrameType::Startup && frame.type != FrameType::Normal) {
            continue;
        }

        if (!m_parser.Parse(frame, error)) {
            error = "frame " + std::to_string(stats.frames) + " (demo time " + std::to_string(frame.time)
                + "): " + error;
            return false;
        }

        // The snapshot file names one map, so a demo that follows the server to
        // another map ends at the change.
        const std::string &level = m_parser.LevelName();
        if (!level.empty() && !SameMapName(MapNameForLevel(level), reader.Header().mapName)) {
            stats.stoppedAtMapChange = true;
            break;
        }

        if (frame.type != FrameType::Normal) {
            continue;
        }

        // Client frame numbers only compare within one run of playback frames.
        const bool continuous = haveLastFrame && frame.segment == lastSegment
            && frame.frameNumber >= lastFrameNumber;
        if (!continuous && !WriteReady(reader, writer, outputPath, stats, opened, true, error)) {
            return false;
        }

        haveLastFrame = true;
        lastFrameNumber = frame.frameNumber;
        lastSegment = frame.segment;

        bb_snapshot snapshot {};
        if (m_builder.Build(m_parser, frame, snapshot)) {
            SnapshotFrame built;
            built.snapshot = snapshot;
            built.players.assign(snapshot.players, snapshot.players + snapshot.player_count);
            built.commands.hostFrame = static_cast<std::uint32_t>(frame.frameNumber);
            m_pairing.AddSnapshot(std::move(built));
        }

        // A demo frame stores the view the client rendered before reading the
        // frame's message, and with it the command of the previous client frame.
        if (!m_parser.Spectator()) {
            const std::int64_t created = static_cast<std::int64_t>(frame.frameNumber) - 1;
            const bb_command command = ToCommand(frame.info.cmd);
            m_pairing.AddCommand(created, command, frame.time);
            fixedRate.Add(command, frame.time, frame.frameNumber);
        }

        // Spectator recordings carry no player commands to wait for.
        const bool flushAll = m_parser.Spectator();
        if (!WriteReady(reader, writer, outputPath, stats, opened, flushAll, error)) {
            return false;
        }
    }

    stats.messages = m_parser.MessagesParsed();
    if (!error.empty()) {
        return false;
    }

    if (fixedRate.Detected()) {
        error = "the recorder sent movement on a fixed clock (" + std::to_string(fixedRate.Repeats())
            + " commands stored more than once), so its commands cannot be timed; record with"
              " cl_movcmd_rate_fixed 0 or fps_override 0";
        return false;
    }

    if (!WriteReady(reader, writer, outputPath, stats, opened, true, error)) {
        return false;
    }

    if (!opened) {
        error = "the demo has no playback frames with player data";
        return false;
    }

    return writer.Close(error);
}

} // namespace cse::botbrain::demo
