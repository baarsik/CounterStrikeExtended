#include "presence.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "botbrain/botbrain.h"
#include "little_endian.h"

namespace cse::botbrain {

namespace {

constexpr char PresenceMagic[8] = { 'B', 'B', 'P', 'R', 'E', 'S', 'E', 'N' };
// Header field offsets.
constexpr std::size_t VersionOffset = 8;
constexpr std::size_t MapCrcOffset = 12;
constexpr std::size_t AreaCountOffset = 16;
constexpr std::size_t BinCountOffset = 20;
constexpr std::size_t RecordingsOffset = 24;
constexpr float ShareScale = 255.0f;
constexpr float Unknown = -1.0f;

} // namespace

bool PresenceMap::Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::size_t areaCount,
    std::string &error) {
    Clear();
    if (data == nullptr || size < PresenceHeaderBytes || std::memcmp(data, PresenceMagic, sizeof(PresenceMagic)) != 0) {
        error = "not a presence file";
        return false;
    }

    if (ReadU32(data + VersionOffset) != PresenceFileVersion || ReadU32(data + BinCountOffset) != PresenceBins) {
        error = "unsupported presence file version";
        return false;
    }

    if (ReadU32(data + MapCrcOffset) != mapCrc) {
        error = "the presence was built for a different build of the map";
        return false;
    }

    if (ReadU32(data + AreaCountOffset) != areaCount) {
        error = "the presence was built for a different navigation mesh";
        return false;
    }

    const std::size_t cellCount = areaCount * PresenceTeams;
    if (areaCount == 0 || size - PresenceHeaderBytes != cellCount * PresenceBins) {
        error = "presence file has the wrong size";
        return false;
    }

    std::vector<PresenceCell> cells(cellCount);
    const std::uint8_t *cursor = data + PresenceHeaderBytes;
    for (PresenceCell &cell : cells) {
        std::copy(cursor, cursor + PresenceBins, cell.begin());
        cursor += PresenceBins;
    }

    m_cells = std::move(cells);
    m_areaCount = areaCount;
    return true;
}

std::vector<std::uint8_t> PresenceMap::Serialize(std::uint32_t mapCrc, std::uint32_t recordings,
    const std::vector<PresenceCell> &cells) {
    std::vector<std::uint8_t> bytes(PresenceHeaderBytes, 0);
    std::memcpy(bytes.data(), PresenceMagic, sizeof(PresenceMagic));
    PutU32(bytes, VersionOffset, PresenceFileVersion);
    PutU32(bytes, MapCrcOffset, mapCrc);
    PutU32(bytes, AreaCountOffset, static_cast<std::uint32_t>(cells.size() / PresenceTeams));
    PutU32(bytes, BinCountOffset, PresenceBins);
    PutU32(bytes, RecordingsOffset, recordings);
    bytes.reserve(PresenceHeaderBytes + cells.size() * PresenceBins);
    for (const PresenceCell &cell : cells) {
        bytes.insert(bytes.end(), cell.begin(), cell.end());
    }

    return bytes;
}

float PresenceMap::ShareFor(int team, int area, float roundSeconds) const {
    if ((team != BB_TEAM_TERRORIST && team != BB_TEAM_CT) || area < 0
        || static_cast<std::size_t>(area) >= m_areaCount || !std::isfinite(roundSeconds)) {
        return Unknown;
    }

    constexpr float LastBin = static_cast<float>(PresenceBins - 1);
    const float bin = std::clamp(std::floor(roundSeconds / PresenceBinSeconds), 0.0f, LastBin);
    const std::size_t block = team == BB_TEAM_TERRORIST ? 0 : 1;
    const PresenceCell &cell = m_cells[block * m_areaCount + static_cast<std::size_t>(area)];
    return static_cast<float>(cell[static_cast<std::size_t>(bin)]) / ShareScale;
}

} // namespace cse::botbrain
