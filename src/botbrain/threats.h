#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "vec3.h"

namespace cse::botbrain {

// Where enemies show up, learned from recordings of one map: for each team
// and navigation area, the places players standing there first saw an enemy
// and how often they did. Players hold their crosshair where enemies are
// expected; a policy told where that is can learn to do the same. Threat
// files ("BBTHREAT", version 1) come from demo2snap --threats;
// docs/bot-brain.md describes the layout.
constexpr std::uint32_t ThreatFileVersion = 1;
constexpr std::size_t ThreatHeaderBytes = 64;
// Places kept per area, the likeliest first.
constexpr int ThreatSlots = 3;
// Teams with threats: terrorists, then counter-terrorists.
constexpr int ThreatTeams = 2;

struct ThreatPlace {
    float share = 0.0f;   // of the area's first sightings, 0 when the slot is empty
    Vec3 point;           // the mean head position of the enemies first seen there
};

struct ThreatCell {
    float rate = 0.0f;    // first sightings per minute spent in the area
    std::array<ThreatPlace, ThreatSlots> places;
};

class ThreatMap {
public:
    // Reads a threat file from memory for a map with this CRC and number of
    // navigation areas; on failure the map stays empty.
    bool Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::size_t areaCount,
        std::string &error);

    // Writes cells, ThreatTeams blocks of one cell per area, as a threat file.
    static std::vector<std::uint8_t> Serialize(std::uint32_t mapCrc, std::uint32_t recordings,
        const std::vector<ThreatCell> &cells);

    bool Loaded() const {
        return !m_cells.empty();
    }

    // The cell of a team's players in a navigation area, or nullptr when the
    // map has none or the team takes no part in fights.
    const ThreatCell *CellFor(int team, int area) const;

    void Clear() {
        m_cells.clear();
        m_areaCount = 0;
    }

private:
    std::vector<ThreatCell> m_cells;
    std::size_t m_areaCount = 0;
};

} // namespace cse::botbrain
