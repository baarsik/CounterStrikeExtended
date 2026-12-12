#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "snapshot_file.h"
#include "threats.h"
#include "vec3.h"

namespace cse::botbrain {
class World;
}

namespace cse::botbrain::demo {

// An enemy counts as first seen when it comes into the recorder's line of
// sight after at least this long out of it, or for the first time in a life.
constexpr float ThreatReappearSeconds = 1.0f;
// Areas with fewer first sightings than this take their region's.
constexpr std::uint32_t MinThreatSightings = 12;
// Maps with fewer recordings get no threats: training data from a recording
// that makes up much of its map's threats would show a policy where that very
// recorder met enemies.
constexpr std::uint32_t MinThreatRecordings = 20;

struct ThreatStats {
    std::uint32_t recordings = 0;
    std::uint64_t decisions = 0;
    std::uint64_t sightings = 0;
};

// Collects where the recorders of one map first saw enemies, then writes the
// threat map: for each team and area, the regions those enemies stood in,
// the likeliest first, with their mean head position. Areas with fewer than
// minSightings first sightings take their region's, and have none when their
// region has fewer too.
class ThreatBuilder {
public:
    explicit ThreatBuilder(const World &world, std::uint32_t minSightings = MinThreatSightings);

    // Adds one recording of the world's map, sampled every DecisionSeconds.
    bool Add(SnapshotReader &reader, std::string &error);

    const ThreatStats &Stats() const {
        return m_stats;
    }

    // The threat file of everything added.
    std::vector<std::uint8_t> Finish() const;

private:
    struct Tally {
        std::uint32_t count = 0;
        Vec3 sum;
    };

    // Seconds spent and sightings by enemy region, of one team in one place.
    struct Bucket {
        float seconds = 0.0f;
        std::uint32_t sightings = 0;
        std::vector<Tally> regions;
    };

    Bucket &BucketFor(int team, int area);
    ThreatCell CellOf(const Bucket &bucket) const;

    const World &m_world;
    std::uint32_t m_minSightings;
    ThreatStats m_stats;
    std::vector<Bucket> m_buckets;   // ThreatTeams blocks of one bucket per area
};

} // namespace cse::botbrain::demo
