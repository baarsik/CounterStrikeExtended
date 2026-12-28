#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "grenade_set.h"
#include "nade_places.h"
#include "snapshot_file.h"

namespace cse::botbrain::demo {

// Maps with fewer throws get no places.
constexpr std::size_t MinPlacesThrows = 100;

struct NadePlacesStats {
    std::uint32_t recordings = 0;    // that gave a throw
    std::uint32_t empty = 0;         // that gave none
};

// Collects where people threw grenades in recordings of one map, then writes
// the file bots look places up in.
class NadePlacesBuilder {
public:
    // Adds the throws of grenades; reader gives the snapshots of the same demo, which
    // tell when its rounds started. Takes those seen leaving the hand whose burst is
    // known, in a round whose start is: in a player's own recording the player's,
    // since of the others it shows only the throws near it, in a spectator's all. Where the
    // server's clock went back within the demo, throws at times it had twice are left out.
    // professional says whose game it is.
    bool Add(SnapshotReader &reader, const GrenadeFile &grenades, bool professional, std::string &error);

    const NadePlacesStats &Stats() const {
        return m_stats;
    }

    const std::vector<PersonThrow> &Throws() const {
        return m_throws;
    }

    // The file of everything added, for the map with this CRC.
    std::vector<std::uint8_t> Finish(std::uint32_t mapCrc) const;

private:
    NadePlacesStats m_stats;
    std::vector<PersonThrow> m_throws;
};

} // namespace cse::botbrain::demo
