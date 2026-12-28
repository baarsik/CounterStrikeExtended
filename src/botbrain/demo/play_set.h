#pragma once

#include <cstdint>
#include <string>

#include "snapshot_file.h"
#include "training_set.h"

namespace cse::botbrain {
class PlayWriter;
class World;
}

namespace cse::botbrain::demo {

struct PlayExportStats {
    std::uint64_t frames = 0;
    std::uint64_t rows = 0;
};

// Writes the play record of a recording's player, by the code that records
// live bots (PlayTrack). Its commands are timed by the recorder's clock, and
// other players are shown where the recorder saw them, interpSeconds behind,
// as TrainingExporter shows them.
class PlayExporter {
public:
    explicit PlayExporter(const World &world, float interpSeconds = DefaultInterpSeconds)
        : m_world(world), m_interpSeconds(interpSeconds) {
    }

    bool Run(SnapshotReader &reader, PlayWriter &writer, PlayExportStats &stats, std::string &error);

private:
    const World &m_world;
    float m_interpSeconds;
};

} // namespace cse::botbrain::demo
