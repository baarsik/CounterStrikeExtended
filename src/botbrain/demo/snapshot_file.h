#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"

namespace cse::botbrain::demo {

// Snapshot stream file ("BBSNAP", version 4). All values are little-endian and
// every record has a fixed size; docs/bot-brain.md describes the layout.
constexpr std::uint32_t SnapshotFileVersion = 4;
constexpr std::size_t SnapshotFileHeaderBytes = 132;
constexpr std::size_t SnapshotFrameHeaderBytes = 100;
constexpr std::size_t SnapshotCommandBytes = 28;
constexpr std::size_t SnapshotPlayerBytes = 76;
constexpr std::size_t SnapshotMapNameBytes = 64;
constexpr std::size_t SnapshotGameDirectoryBytes = 32;
// Frame self index when the recording player is not among the players.
constexpr std::uint32_t SnapshotNoSelf = 0xFFFFFFFFu;

enum SnapshotFileFlags : std::uint32_t {
    // Recorded by an HLTV proxy or a spectator: frames carry no player command.
    SnapshotFromSpectator = 1u << 0,
};

struct SnapshotFileHeader {
    std::string mapName;
    std::string gameDirectory;
    std::int32_t netProtocol = 0;
    std::int32_t recorderEntity = 0;   // entity index of the recording player, 0 if unknown
    std::uint32_t maxClients = 0;
    std::uint32_t flags = 0;           // SnapshotFileFlags
    std::uint32_t mapCrc = 0;          // the server's map CRC (map/bsp.h MapCrc), 0 when the demo has none
};

enum SnapshotCommandFlags : std::uint32_t {
    SnapshotPreviousKnown = 1u << 0,
    SnapshotResponseKnown = 1u << 1,
};

// A command of the recording player. frameOffset counts client frames from
// the frame that read the snapshot's message to the frame that created the
// command; demoTime is the demo clock of the frame that stored it, one client
// frame after the command was made.
struct RecordedCommand {
    bool known = false;
    std::int32_t frameOffset = 0;
    float demoTime = 0.0f;
    bb_command command {};
};

// The recorder's commands around one snapshot. The client creates a frame's
// command before it reads that frame's messages, so the reply to a message is
// the command of a later frame.
struct SnapshotCommands {
    std::uint32_t hostFrame = 0;   // client frame that read the message
    RecordedCommand previous;      // latest command created before the message was read (offset <= 0)
    RecordedCommand response;      // first command created after it was read (offset >= 1)
};

// A decoded frame: snapshot.players points into players, and snapshot.self is
// SnapshotNoSelf when the recorder is not in the list. snapshot.fallback is
// not stored; commands holds the recorder's input instead.
struct SnapshotFrame {
    bb_snapshot snapshot {};
    std::vector<bb_player_state> players;
    SnapshotCommands commands;
};

class SnapshotWriter {
public:
    SnapshotWriter() = default;
    SnapshotWriter(const SnapshotWriter &) = delete;
    SnapshotWriter &operator=(const SnapshotWriter &) = delete;
    ~SnapshotWriter();

    bool Open(const std::string &path, const SnapshotFileHeader &header, std::string &error);

    // snapshot.self may be SnapshotNoSelf; snapshot.fallback is not written.
    bool Write(const bb_snapshot &snapshot, const SnapshotCommands &commands, std::string &error);
    bool Close(std::string &error);

    std::uint64_t FramesWritten() const {
        return m_frames;
    }

private:
    bool Flush(std::string &error);

    std::FILE *m_file = nullptr;
    std::vector<std::uint8_t> m_buffer;
    std::uint64_t m_frames = 0;
};

class SnapshotReader {
public:
    bool Open(const std::string &path, std::string &error);

    const SnapshotFileHeader &Header() const {
        return m_header;
    }

    // Returns false at the end of the file or on error; error is empty at the end.
    bool Next(SnapshotFrame &frame, std::string &error);

    // Goes back to the first frame.
    void Rewind() {
        m_position = m_firstFrame;
    }

private:
    std::vector<std::uint8_t> m_bytes;
    std::size_t m_position = 0;
    std::size_t m_firstFrame = 0;
    SnapshotFileHeader m_header;
};

} // namespace cse::botbrain::demo
