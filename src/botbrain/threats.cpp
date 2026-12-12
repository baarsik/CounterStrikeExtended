#include "threats.h"

#include <cmath>
#include <cstring>
#include <utility>

#include "botbrain/botbrain.h"

namespace cse::botbrain {

namespace {

constexpr char ThreatMagic[8] = { 'B', 'B', 'T', 'H', 'R', 'E', 'A', 'T' };
// Header field offsets.
constexpr std::size_t VersionOffset = 8;
constexpr std::size_t MapCrcOffset = 12;
constexpr std::size_t AreaCountOffset = 16;
constexpr std::size_t SlotCountOffset = 20;
constexpr std::size_t RecordingsOffset = 24;
// A cell: its rate, then each place's share and point.
constexpr std::size_t PlaceValues = 4;
constexpr std::size_t CellBytes = (1 + ThreatSlots * PlaceValues) * sizeof(float);

std::uint32_t ReadU32(const std::uint8_t *data) {
    std::uint32_t value = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        value |= static_cast<std::uint32_t>(*data++) << shift;
    }

    return value;
}

float ReadF32(const std::uint8_t *data) {
    const std::uint32_t bits = ReadU32(data);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void PutU32(std::vector<std::uint8_t> &bytes, std::size_t offset, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        bytes[offset++] = static_cast<std::uint8_t>(value >> shift);
    }
}

void PutF32(std::vector<std::uint8_t> &bytes, std::size_t offset, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutU32(bytes, offset, bits);
}

} // namespace

bool ThreatMap::Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::size_t areaCount,
    std::string &error) {
    Clear();
    if (data == nullptr || size < ThreatHeaderBytes || std::memcmp(data, ThreatMagic, sizeof(ThreatMagic)) != 0) {
        error = "not a threat file";
        return false;
    }

    if (ReadU32(data + VersionOffset) != ThreatFileVersion || ReadU32(data + SlotCountOffset) != ThreatSlots) {
        error = "unsupported threat file version";
        return false;
    }

    if (ReadU32(data + MapCrcOffset) != mapCrc) {
        error = "the threats were built for a different build of the map";
        return false;
    }

    if (ReadU32(data + AreaCountOffset) != areaCount) {
        error = "the threats were built for a different navigation mesh";
        return false;
    }

    const std::size_t cellCount = areaCount * ThreatTeams;
    if (areaCount == 0 || (size - ThreatHeaderBytes) / CellBytes != cellCount
        || (size - ThreatHeaderBytes) % CellBytes != 0) {
        error = "threat file has the wrong size";
        return false;
    }

    std::vector<ThreatCell> cells(cellCount);
    const std::uint8_t *cursor = data + ThreatHeaderBytes;
    for (ThreatCell &cell : cells) {
        cell.rate = ReadF32(cursor);
        cursor += sizeof(float);
        bool valid = std::isfinite(cell.rate) && cell.rate >= 0.0f;
        for (ThreatPlace &place : cell.places) {
            place.share = ReadF32(cursor);
            place.point = Vec3(ReadF32(cursor + sizeof(float)), ReadF32(cursor + 2 * sizeof(float)),
                ReadF32(cursor + 3 * sizeof(float)));
            cursor += PlaceValues * sizeof(float);
            valid = valid && place.share >= 0.0f && place.share <= 1.0f && std::isfinite(place.point.x)
                && std::isfinite(place.point.y) && std::isfinite(place.point.z);
        }

        if (!valid) {
            error = "threat file holds invalid values";
            return false;
        }
    }

    m_cells = std::move(cells);
    m_areaCount = areaCount;
    return true;
}

std::vector<std::uint8_t> ThreatMap::Serialize(std::uint32_t mapCrc, std::uint32_t recordings,
    const std::vector<ThreatCell> &cells) {
    std::vector<std::uint8_t> bytes(ThreatHeaderBytes + cells.size() * CellBytes, 0);
    std::memcpy(bytes.data(), ThreatMagic, sizeof(ThreatMagic));
    PutU32(bytes, VersionOffset, ThreatFileVersion);
    PutU32(bytes, MapCrcOffset, mapCrc);
    PutU32(bytes, AreaCountOffset, static_cast<std::uint32_t>(cells.size() / ThreatTeams));
    PutU32(bytes, SlotCountOffset, ThreatSlots);
    PutU32(bytes, RecordingsOffset, recordings);
    std::size_t offset = ThreatHeaderBytes;
    for (const ThreatCell &cell : cells) {
        PutF32(bytes, offset, cell.rate);
        offset += sizeof(float);
        for (const ThreatPlace &place : cell.places) {
            PutF32(bytes, offset, place.share);
            PutF32(bytes, offset + sizeof(float), place.point.x);
            PutF32(bytes, offset + 2 * sizeof(float), place.point.y);
            PutF32(bytes, offset + 3 * sizeof(float), place.point.z);
            offset += PlaceValues * sizeof(float);
        }
    }

    return bytes;
}

const ThreatCell *ThreatMap::CellFor(int team, int area) const {
    if (area < 0 || static_cast<std::size_t>(area) >= m_areaCount) {
        return nullptr;
    }

    if (team != BB_TEAM_TERRORIST && team != BB_TEAM_CT) {
        return nullptr;
    }

    const std::size_t block = team == BB_TEAM_TERRORIST ? 0 : 1;

    return &m_cells[block * m_areaCount + static_cast<std::size_t>(area)];
}

} // namespace cse::botbrain
