#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"
#include "demo_file.h"
#include "message_parser.h"
#include "snapshot_file.h"

namespace cse::botbrain::demo {

// Counter-Strike weapon id for a player weapon model such as
// "models/p_ak47.mdl" or "models/shield/p_shield_usp.mdl"; 0 if unknown.
int WeaponIdForModel(const std::string &model);

// The team a TeamInfo message names.
bb_team TeamFromName(const std::string &name);

struct ConversionStats {
    std::uint64_t frames = 0;
    std::uint64_t messages = 0;
    std::uint64_t snapshots = 0;
    bool fromSpectator = false;
    // The server changed to another map; the frames after it were not converted.
    bool stoppedAtMapChange = false;
};

// Recognizes recordings whose client sent movement on a fixed clock (this
// project's cl_movcmd_rate_fixed above 100 FPS): demo frames then store one
// command several times, so commands no longer mark client frames. A stock
// client's command lasts its own frame, so a 10 ms command stored again by a
// frame less than 10 ms later can only be a repeat.
class FixedRateDetector {
public:
    // frameNumber is the client frame that stored the command.
    void Add(const bb_command &command, float demoTime, std::int32_t frameNumber);

    // More than a small share of the commands were repeats.
    bool Detected() const;

    std::uint64_t Repeats() const {
        return m_repeats;
    }

private:
    bool m_hasLast = false;
    bb_command m_last {};
    float m_lastTime = 0.0f;
    std::int32_t m_lastFrame = 0;
    std::uint64_t m_commands = 0;
    std::uint64_t m_repeats = 0;
};

// Map name of a serverinfo level path such as "maps/de_dust2.bsp".
std::string MapNameForLevel(const std::string &level);

// Builds bot brain snapshots from parsed demo frames. One snapshot is made per
// playback frame whose message carried packet entities. The recorder's
// commands are attached by DemoConverter, which can look ahead.
class SnapshotBuilder {
public:
    // Builds the snapshot for the parser's current state and the frame that
    // was just parsed. Returns false when there is nothing to emit yet.
    bool Build(const MessageParser &parser, const Frame &frame, bb_snapshot &snapshot);

private:
    struct Motion {
        bool known = false;
        double time = 0.0;
        bb_vec3 origin {};
        bb_vec3 velocity {};
    };

    bb_vec3 EstimateVelocity(int entity, const bb_vec3 &origin, double time);
    void AddRecorder(const MessageParser &parser, const Frame &frame, bb_player_state &player);

    std::vector<bb_player_state> m_players;
    std::array<Motion, MaxPlayers + 1> m_motion {};
};

// Attaches the recorder's commands to snapshots. Snapshots and commands must
// be added in client frame order; a snapshot is ready once the first command
// created after its message has arrived.
class CommandPairing {
public:
    // frame.commands.hostFrame names the client frame that read the message.
    void AddSnapshot(SnapshotFrame frame);
    // A command created in client frame createdFrame and stored in the demo
    // frame at demoTime.
    void AddCommand(std::int64_t createdFrame, const bb_command &command, float demoTime);
    // Moves the oldest snapshot into frame if its reply is known, or if
    // flushAll is set; returns false when there is none.
    bool PopReady(bool flushAll, SnapshotFrame &frame);

    void Clear() {
        m_pending.clear();
    }

private:
    std::deque<SnapshotFrame> m_pending;
};

// Reads every frame of a demo and writes the snapshots it yields, each with
// the recorder's command before and after its message. A failed conversion
// removes the output file it started.
class DemoConverter {
public:
    bool Run(DemoReader &reader, SnapshotWriter &writer, const std::string &outputPath, ConversionStats &stats,
        std::string &error);

private:
    bool Convert(DemoReader &reader, SnapshotWriter &writer, const std::string &outputPath, ConversionStats &stats,
        bool &opened, std::string &error);
    // Writes the ready snapshots in order, or all waiting ones when flushAll is set.
    bool WriteReady(DemoReader &reader, SnapshotWriter &writer, const std::string &outputPath,
        ConversionStats &stats, bool &opened, bool flushAll, std::string &error);

    MessageParser m_parser;
    SnapshotBuilder m_builder;
    CommandPairing m_pairing;
};

} // namespace cse::botbrain::demo
