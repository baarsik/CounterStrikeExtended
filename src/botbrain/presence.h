#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cse::botbrain {

// How often enemies are near a place at a time of the round, learned from
// recordings of one map that show every player: for each team, navigation area
// and PresenceBinSeconds of the round, the share of the time in which a living
// enemy of that team was within PresenceReach of the area's centre. A grenade
// thrown ahead of any sight of an enemy is worth throwing only where one is
// likely to be when it goes off. Presence files ("BBPRESEN", version 1) come
// from demo2snap --presence; docs/bot-brain.md describes the layout.
constexpr std::uint32_t PresenceFileVersion = 1;
constexpr std::size_t PresenceHeaderBytes = 64;
// Teams with enemies: terrorists, then counter-terrorists.
constexpr int PresenceTeams = 2;
constexpr int PresenceBins = 21;
constexpr float PresenceBinSeconds = 5.0f;
constexpr float PresenceReach = 1000.0f;

// An area's shares over the round, for one team. A byte holds share * 255.
using PresenceCell = std::array<std::uint8_t, PresenceBins>;

class PresenceMap {
public:
    // Reads a presence file from memory for a map with this CRC and number of
    // navigation areas; on failure the map stays empty.
    bool Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::size_t areaCount,
        std::string &error);

    // Writes cells, PresenceTeams blocks of one cell per area, as a presence file.
    static std::vector<std::uint8_t> Serialize(std::uint32_t mapCrc, std::uint32_t recordings,
        const std::vector<PresenceCell> &cells);

    bool Loaded() const {
        return !m_cells.empty();
    }

    // How likely an enemy of team is near a navigation area roundSeconds after the
    // freeze time ended, from 0 to 1. Later than the last bin counts as the last
    // bin. Negative when the map has no such area or the team no enemies.
    float ShareFor(int team, int area, float roundSeconds) const;

    void Clear() {
        m_cells.clear();
        m_areaCount = 0;
    }

private:
    std::vector<PresenceCell> m_cells;
    std::size_t m_areaCount = 0;
};

} // namespace cse::botbrain
