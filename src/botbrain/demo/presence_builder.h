#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "presence.h"
#include "snapshot_file.h"

namespace cse::botbrain {
class World;
}

namespace cse::botbrain::demo {

// Maps with fewer recordings get no presence: a share of a few games says
// little of the next one.
constexpr std::uint32_t MinPresenceRecordings = 20;

struct PresenceStats {
    std::uint32_t recordings = 0;
    std::uint32_t rounds = 0;
    std::uint64_t samples = 0;
};

// Counts how often a living enemy is near each navigation area over a round, in
// recordings that show every player, then writes the presence map.
class PresenceBuilder {
public:
    explicit PresenceBuilder(const World &world);

    // Adds one recording of the world's map. A player's own recording is refused:
    // it shows only the enemies near the player.
    bool Add(SnapshotReader &reader, std::string &error);

    const PresenceStats &Stats() const {
        return m_stats;
    }

    // The presence file of everything added.
    std::vector<std::uint8_t> Finish() const;

private:
    using Counts = std::array<std::uint32_t, PresenceBins>;

    void Count(const std::vector<bb_player_state> &players, std::size_t bin);

    const World &m_world;
    PresenceStats m_stats;
    // Samples by bin, and those with an enemy near, PresenceTeams blocks of one
    // for each area.
    Counts m_samples {};
    std::vector<Counts> m_near;
};

} // namespace cse::botbrain::demo
