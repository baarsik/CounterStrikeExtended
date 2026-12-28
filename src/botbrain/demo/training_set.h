#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

#include "features.h"
#include "message_parser.h"
#include "snapshot_file.h"

namespace cse::botbrain {
class World;
}

namespace cse::botbrain::demo {

// Training sample file ("BBTRAIN", version 1): a 256-byte header, then
// fixed-size samples. All values are little-endian; docs/bot-brain.md
// describes the layout.
constexpr std::uint32_t TrainingFileVersion = 1;
constexpr std::size_t TrainingHeaderBytes = 256;
constexpr std::size_t TrainingLabelBytes = 24;
constexpr std::size_t TrainingSampleBytes = 2 * FeatureCount + TrainingLabelBytes;
constexpr std::size_t TrainingMapNameBytes = 64;

enum TrainingSampleFlags : std::uint16_t {
    TrainingHasPrevious = 1u << 0,
};

struct TrainingSample {
    Features features {};
    Action action;
    bool hasPrevious = false;
    std::uint32_t episode = 0;   // a life of the recording player, counted from 0 in each file
    float time = 0.0f;           // server time of the decision
};

class TrainingWriter {
public:
    TrainingWriter() = default;
    TrainingWriter(const TrainingWriter &) = delete;
    TrainingWriter &operator=(const TrainingWriter &) = delete;
    ~TrainingWriter();

    bool Open(const std::string &path, const std::string &mapName, std::string &error);
    bool Write(const TrainingSample &sample, std::string &error);
    bool Close(std::string &error);

private:
    bool Flush(std::string &error);

    std::FILE *m_file = nullptr;
    std::vector<std::uint8_t> m_buffer;
};

// Reads a training file back, one sample at a time.
class TrainingReader {
public:
    TrainingReader() = default;
    TrainingReader(const TrainingReader &) = delete;
    TrainingReader &operator=(const TrainingReader &) = delete;
    ~TrainingReader();

    // Refuses files written for other features or actions.
    bool Open(const std::string &path, std::string &error);

    const std::string &MapName() const {
        return m_mapName;
    }

    // Returns false at the end of the file or on error; error is empty at the end.
    bool Next(TrainingSample &sample, std::string &error);

private:
    std::FILE *m_file = nullptr;
    std::string m_mapName;
    std::vector<std::uint8_t> m_record;
};

struct ExportStats {
    std::uint64_t frames = 0;
    std::uint64_t decisions = 0;
    std::uint64_t samples = 0;
    std::uint64_t episodes = 0;
    // Decisions without a label: the first of each episode (its view may be
    // replaced by the server), windows cut short or stretched by gaps, and
    // view jumps faster than a player turns.
    std::uint64_t unlabelled = 0;
};

// Other players' recent positions, to place them where the recorder's client
// drew them: interpolated between the two packets around the newest packet's
// time less the interpolation delay.
class SeenPlayers {
public:
    explicit SeenPlayers(float interpSeconds) : m_interpSeconds(interpSeconds) {
    }

    // Moves the frame's other players to where the recorder saw them.
    void Apply(SnapshotFrame &frame);

private:
    struct Position {
        float time = 0.0f;
        Vec3 origin;
    };

    float m_interpSeconds;
    std::array<std::vector<Position>, MaxPlayers + 1> m_history;
};

// Samples a snapshot file the way a live bot decides: an observation every
// DecisionSeconds of the recorder's command clock, on a clock that runs on,
// labelled with the turn the recorder made until the next one and the keys it
// pressed or let go nearer to this decision than to its neighbours. Episodes
// end when the recorder dies, leaves the teams, is teleported or the recording
// has a gap; the observer starts afresh in each.
//
// Other players are shown where the recorder saw them: the client draws them
// interpolated interpSeconds behind the newest packet (ex_interp, by default
// 0.1), while a bot sees them where they are. Aim learned against the newest
// positions would trail moving targets.
constexpr float DefaultInterpSeconds = 0.1f;
constexpr float MaxInterpSeconds = 0.5f;

class TrainingExporter {
public:
    explicit TrainingExporter(const World &world, float interpSeconds = DefaultInterpSeconds)
        : m_world(world), m_interpSeconds(interpSeconds) {
    }

    bool Run(SnapshotReader &reader, TrainingWriter &writer, ExportStats &stats, std::string &error);

private:
    const World &m_world;
    float m_interpSeconds;
};

} // namespace cse::botbrain::demo
