#include "stops.h"

#include <cmath>
#include <cstring>

#include "botbrain/botbrain.h"
#include "little_endian.h"

namespace cse::botbrain {

namespace {

constexpr char OpenMagic[8] = { 'B', 'B', 'O', 'P', 'E', 'N', 'P', 'L' };
constexpr char StopMagic[8] = { 'B', 'B', 'S', 'T', 'O', 'P', 'S', '\0' };
constexpr std::size_t ValueBytes = 4;
constexpr std::size_t VersionOffset = 8;
// Of a file of open places.
constexpr std::size_t MapCrcOffset = 12;
constexpr std::size_t EnemyPlacesOffset = 16;
constexpr std::size_t CellUnitsOffset = 20;
constexpr std::size_t CellHeightOffset = 24;
constexpr std::size_t LowOffset = 28;
constexpr std::size_t SizeOffset = 40;
constexpr std::size_t CutsOffset = 52;
// Of a file of factors.
constexpr std::size_t AgesOffset = 12;
constexpr std::size_t ClassesOffset = 16;
// The value of a cell nobody was in, and the most enemy places another one tells of.
constexpr int Nobody = 255;
constexpr std::uint32_t MostSeen = 254;
// Beyond this no map reaches, so that its cells fit an int.
constexpr float MaxCoordinate = 1.0e6f;

} // namespace

bool OpenPlaces::Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::string &error) {
    Clear();
    if (data == nullptr || size < OpenHeaderBytes || std::memcmp(data, OpenMagic, sizeof(OpenMagic)) != 0) {
        error = "not a file of open places";
        return false;
    }

    if (ReadU32(data + VersionOffset) != OpenFileVersion || ReadU32(data + EnemyPlacesOffset) != OpenEnemyPlaces
        || ReadU32(data + CellUnitsOffset) != OpenCellUnits || ReadU32(data + CellHeightOffset) != OpenCellHeight) {
        error = "unsupported version of a file of open places";
        return false;
    }

    if (ReadU32(data + MapCrcOffset) != mapCrc) {
        error = "the open places are those of a different build of the map";
        return false;
    }

    std::array<int, 3> low {};
    std::array<int, 3> steps {};
    std::size_t cells = 1;
    for (std::size_t axis = 0; axis < steps.size(); axis++) {
        low[axis] = static_cast<std::int32_t>(ReadU32(data + LowOffset + axis * ValueBytes));
        const std::uint32_t count = ReadU32(data + SizeOffset + axis * ValueBytes);
        // The product of three such sizes fits any size_t.
        if (count == 0 || count > OpenMaxGrid || low[axis] < -OpenMaxGrid || low[axis] > OpenMaxGrid) {
            error = "the grid of open places is damaged";
            return false;
        }

        steps[axis] = static_cast<int>(count);
        cells *= count;
    }

    const std::uint32_t covered = ReadU32(data + CutsOffset);
    const std::uint32_t open = ReadU32(data + CutsOffset + ValueBytes);
    if (cells > OpenMaxCells || covered >= open || open > MostSeen) {
        error = "the grid of open places is damaged";
        return false;
    }

    if (size - OpenHeaderBytes != cells * OpenTeams) {
        error = "the file of open places has the wrong size";
        return false;
    }

    m_low = low;
    m_size = steps;
    m_cuts = { static_cast<int>(covered), static_cast<int>(open) };
    m_seen.assign(data + OpenHeaderBytes, data + size);
    return true;
}

StopClass OpenPlaces::ClassAt(int team, const Vec3 &feet) const {
    if (!Loaded() || (team != BB_TEAM_TERRORIST && team != BB_TEAM_CT)) {
        return StopUnknown;
    }

    constexpr std::array<float, 3> CellSize = { static_cast<float>(OpenCellUnits),
        static_cast<float>(OpenCellUnits), static_cast<float>(OpenCellHeight) };
    std::array<int, 3> cell {};
    for (std::size_t axis = 0; axis < cell.size(); axis++) {
        const float value = feet[static_cast<int>(axis)];
        if (!(std::fabs(value) < MaxCoordinate)) {
            return StopUnknown;
        }

        cell[axis] = static_cast<int>(std::floor(value / CellSize[axis])) - m_low[axis];
        if (cell[axis] < 0 || cell[axis] >= m_size[axis]) {
            return StopUnknown;
        }
    }

    const int block = team == BB_TEAM_TERRORIST ? 0 : 1;
    const int index = ((block * m_size[2] + cell[2]) * m_size[1] + cell[1]) * m_size[0] + cell[0];
    const int seen = m_seen[static_cast<std::size_t>(index)];
    if (seen == Nobody) {
        return StopUnknown;
    }

    if (seen <= m_cuts[0]) {
        return StopCovered;
    }

    return seen <= m_cuts[1] ? StopBetween : StopOpen;
}

bool StopTable::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    Clear();
    if (data == nullptr || size < StopHeaderBytes || std::memcmp(data, StopMagic, sizeof(StopMagic)) != 0) {
        error = "not a file of stops";
        return false;
    }

    if (ReadU32(data + VersionOffset) != StopFileVersion || ReadU32(data + AgesOffset) != StopAges
        || ReadU32(data + ClassesOffset) != StopClasses) {
        error = "unsupported version of a file of stops";
        return false;
    }

    auto factors = m_factors;
    if (size - StopHeaderBytes != factors.size() * StopAges * StopClasses * ValueBytes) {
        error = "the file of stops has the wrong size";
        return false;
    }

    const std::uint8_t *cursor = data + StopHeaderBytes;
    for (auto &ages : factors) {
        for (auto &classes : ages) {
            for (float &factor : classes) {
                factor = ReadF32(cursor);
                cursor += ValueBytes;
                if (!(factor >= StopLeastFactor && factor <= StopMostFactor)) {
                    error = "the file of stops holds factors that cannot be";
                    return false;
                }
            }
        }
    }

    m_factors = factors;
    m_loaded = true;
    return true;
}

StopFactors StopTable::At(StopClass place, float roundSeconds) const {
    StopFactors factors;
    if (!m_loaded || place == StopUnknown || !(roundSeconds >= StopAgeStarts[0])) {
        return factors;
    }

    const std::size_t age = roundSeconds >= StopAgeStarts[1] ? 1 : 0;
    factors.begin = m_factors[0][age][static_cast<std::size_t>(place)];
    factors.leave = m_factors[1][age][static_cast<std::size_t>(place)];
    return factors;
}

} // namespace cse::botbrain
