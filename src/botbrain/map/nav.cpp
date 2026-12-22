#include "map/nav.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <queue>
#include <unordered_map>
#include <utility>

#include "map/bsp.h"

namespace cse::botbrain {

namespace {

constexpr std::uint32_t NavMagic = 0xFEEDFACEu;
constexpr std::uint32_t NavVersion = 5;
// File versions that added the BSP size, encounter path directions and places.
constexpr std::uint32_t FirstVersionWithBspSize = 4;
constexpr std::uint32_t FirstVersionWithSpotOrders = 3;
constexpr std::uint32_t FirstVersionWithPlaces = 5;
constexpr std::uint32_t VersionWithBareHidingSpots = 1;
constexpr int Directions = 4;
constexpr std::uint8_t MaxApproachAreas = 16;
constexpr std::size_t MaxPlaceNameBytes = 256;

// Bytes of records that are skipped.
constexpr std::size_t ApproachBytes = 14;          // u32 here, u32 prev, u8 how, u32 next, u8 how
constexpr std::size_t OldEncounterBytes = 32;      // u32 from, u32 to, float[3] from, float[3] to
constexpr std::size_t OldEncounterSpotBytes = 16;  // float[3] position, float
constexpr std::size_t EncounterBytes = 10;         // u32 from, u8 dir, u32 to, u8 dir
constexpr std::size_t EncounterSpotBytes = 5;      // u32 spot, u8 t
// The smallest possible area record: id, attributes, extent, corner heights,
// four empty connection lists, no hiding spots, approaches or encounters.
constexpr std::size_t MinAreaBytes = 4 + 1 + 24 + 8 + 16 + 1 + 1 + 4;

// ZBot's area lookup grid cell size and how far below a position an area may
// be to count as under it.
constexpr float GridCellSize = 300.0f;
constexpr float BeneathLimit = 120.0f;

// Ladder ends join the areas around them within these distances.
constexpr float LadderReach = 48.0f;
constexpr float LadderHeightTolerance = 64.0f;

class Cursor {
public:
    Cursor(const std::uint8_t *data, std::size_t size) : m_data(data), m_size(size) {
    }

    bool Skip(std::size_t bytes) {
        if (bytes > m_size - m_position) {
            return false;
        }

        m_position += bytes;
        return true;
    }

    bool U8(std::uint8_t &value) {
        if (m_position >= m_size) {
            return false;
        }

        value = m_data[m_position++];
        return true;
    }

    bool U16(std::uint16_t &value) {
        if (sizeof(value) > m_size - m_position) {
            return false;
        }

        value = static_cast<std::uint16_t>(m_data[m_position] | (m_data[m_position + 1] << 8));
        m_position += sizeof(value);
        return true;
    }

    bool U32(std::uint32_t &value) {
        if (sizeof(value) > m_size - m_position) {
            return false;
        }

        const std::uint8_t *bytes = m_data + m_position;
        value = static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8)
            | (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
        m_position += sizeof(value);
        return true;
    }

    bool F32(float &value) {
        std::uint32_t bits = 0;
        if (!U32(bits)) {
            return false;
        }

        std::memcpy(&value, &bits, sizeof(value));
        return std::isfinite(value);
    }

    std::size_t Remaining() const {
        return m_size - m_position;
    }

private:
    const std::uint8_t *m_data;
    std::size_t m_size;
    std::size_t m_position = 0;
};

bool ReadArea(Cursor &cursor, std::uint32_t version, NavArea &area, std::vector<std::uint32_t> (&links)[Directions]) {
    if (!cursor.U32(area.id) || !cursor.U8(area.attributes)) {
        return false;
    }

    float extent[6] = {};
    for (float &value : extent) {
        if (!cursor.F32(value)) {
            return false;
        }
    }

    area.lo = Vec3(extent[0], extent[1], extent[2]);
    area.hi = Vec3(extent[3], extent[4], extent[5]);
    area.center = (area.lo + area.hi) * 0.5f;
    if (!cursor.F32(area.northEastZ) || !cursor.F32(area.southWestZ)) {
        return false;
    }

    for (auto &direction : links) {
        std::uint32_t count = 0;
        if (!cursor.U32(count) || count > cursor.Remaining() / sizeof(std::uint32_t)) {
            return false;
        }

        direction.resize(count);
        for (std::uint32_t &id : direction) {
            if (!cursor.U32(id)) {
                return false;
            }
        }
    }

    // A hiding spot is its position, after an id and before flags from
    // version 2 on; the first version's spots are all in cover.
    std::uint8_t hidingSpots = 0;
    if (!cursor.U8(hidingSpots)) {
        return false;
    }

    area.spots.resize(hidingSpots);
    for (NavSpot &spot : area.spots) {
        std::uint32_t id = 0;
        float position[3] = {};
        spot.flags = NavSpotInCover;
        if ((version != VersionWithBareHidingSpots && !cursor.U32(id)) || !cursor.F32(position[0])
            || !cursor.F32(position[1]) || !cursor.F32(position[2])
            || (version != VersionWithBareHidingSpots && !cursor.U8(spot.flags))) {
            return false;
        }

        spot.position = Vec3(position[0], position[1], position[2]);
    }

    std::uint8_t approaches = 0;
    if (!cursor.U8(approaches) || approaches > MaxApproachAreas || !cursor.Skip(approaches * ApproachBytes)) {
        return false;
    }

    std::uint32_t encounters = 0;
    if (!cursor.U32(encounters)) {
        return false;
    }

    const bool oldEncounters = version < FirstVersionWithSpotOrders;
    for (std::uint32_t encounter = 0; encounter < encounters; encounter++) {
        std::uint8_t spots = 0;
        const std::size_t bytes = oldEncounters ? OldEncounterBytes : EncounterBytes;
        const std::size_t perSpot = oldEncounters ? OldEncounterSpotBytes : EncounterSpotBytes;
        if (!cursor.Skip(bytes) || !cursor.U8(spots) || !cursor.Skip(spots * perSpot)) {
            return false;
        }
    }

    if (version >= FirstVersionWithPlaces) {
        std::uint16_t place = 0;
        if (!cursor.U16(place)) {
            return false;
        }
    }

    return true;
}

} // namespace

float NavArea::GroundZ(float x, float y) const {
    const float dx = hi.x - lo.x;
    const float dy = hi.y - lo.y;
    if (dx == 0.0f || dy == 0.0f) {
        return northEastZ;
    }

    const float u = std::clamp((x - lo.x) / dx, 0.0f, 1.0f);
    const float v = std::clamp((y - lo.y) / dy, 0.0f, 1.0f);
    const float northZ = lo.z + u * (northEastZ - lo.z);
    const float southZ = southWestZ + u * (hi.z - southWestZ);
    return northZ + v * (southZ - northZ);
}

bool NavMesh::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    *this = NavMesh();
    Cursor cursor(data, data == nullptr ? 0 : size);
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    if (!cursor.U32(magic) || magic != NavMagic || !cursor.U32(version) || version == 0 || version > NavVersion) {
        error = "not a supported navigation file";
        return false;
    }

    if (version >= FirstVersionWithBspSize && !cursor.U32(m_bspSize)) {
        error = "truncated navigation file";
        return false;
    }

    if (version >= FirstVersionWithPlaces) {
        std::uint16_t places = 0;
        if (!cursor.U16(places)) {
            error = "truncated navigation file";
            return false;
        }

        for (std::uint16_t place = 0; place < places; place++) {
            std::uint16_t length = 0;
            if (!cursor.U16(length) || length == 0 || length > MaxPlaceNameBytes || !cursor.Skip(length)) {
                error = "invalid navigation place directory";
                return false;
            }
        }
    }

    std::uint32_t count = 0;
    if (!cursor.U32(count) || count == 0 || count > cursor.Remaining() / MinAreaBytes) {
        error = "invalid navigation area count";
        return false;
    }

    m_areas.resize(count);
    std::vector<std::vector<std::uint32_t>> links(count);
    std::unordered_map<std::uint32_t, int> indexById;
    for (std::uint32_t index = 0; index < count; index++) {
        std::vector<std::uint32_t> directions[Directions];
        if (!ReadArea(cursor, version, m_areas[index], directions)) {
            error = "navigation area " + std::to_string(index) + " is truncated or invalid";
            return false;
        }

        if (!indexById.emplace(m_areas[index].id, static_cast<int>(index)).second) {
            error = "navigation area id " + std::to_string(m_areas[index].id) + " is repeated";
            return false;
        }

        for (const auto &direction : directions) {
            links[index].insert(links[index].end(), direction.begin(), direction.end());
        }
    }

    // ZBot drops connections to areas that do not exist.
    for (std::uint32_t index = 0; index < count; index++) {
        std::vector<int> &successors = m_areas[index].successors;
        for (std::uint32_t id : links[index]) {
            const auto found = indexById.find(id);
            if (found != indexById.end() && found->second != static_cast<int>(index)) {
                successors.push_back(found->second);
            }
        }

        std::sort(successors.begin(), successors.end());
        successors.erase(std::unique(successors.begin(), successors.end()), successors.end());
    }

    BuildGrid();
    return true;
}

void NavMesh::BuildGrid() {
    float minX = m_areas.front().lo.x;
    float minY = m_areas.front().lo.y;
    float maxX = m_areas.front().hi.x;
    float maxY = m_areas.front().hi.y;
    for (const NavArea &area : m_areas) {
        minX = std::min(minX, area.lo.x);
        minY = std::min(minY, area.lo.y);
        maxX = std::max(maxX, area.hi.x);
        maxY = std::max(maxY, area.hi.y);
    }

    // Bound the grid for absurd extents and for areas whose corners are
    // swapped; lookups clamp into it either way.
    constexpr float MaxGridCells = 1024.0f;
    m_gridX = minX;
    m_gridY = minY;
    m_gridWidth = static_cast<int>(std::clamp((maxX - minX) / GridCellSize + 1.0f, 1.0f, MaxGridCells));
    m_gridHeight = static_cast<int>(std::clamp((maxY - minY) / GridCellSize + 1.0f, 1.0f, MaxGridCells));
    m_cells.assign(static_cast<std::size_t>(m_gridWidth) * static_cast<std::size_t>(m_gridHeight), {});
    for (std::size_t index = 0; index < m_areas.size(); index++) {
        const NavArea &area = m_areas[index];
        ForCells(area.lo.x, area.lo.y, area.hi.x, area.hi.y,
            [this, index](std::size_t cell) { m_cells[cell].push_back(static_cast<int>(index)); });
    }
}

template <typename Visit>
void NavMesh::ForCells(float loX, float loY, float hiX, float hiY, Visit visit) const {
    // Out-of-grid and non-finite positions fall to the nearest edge cell;
    // converting NaN to an integer is undefined.
    const auto cellIndex = [](float position, float start, int count) {
        const float cell = std::floor((position - start) / GridCellSize);
        if (!(cell > 0.0f)) {
            return 0;
        }

        return cell >= static_cast<float>(count - 1) ? count - 1 : static_cast<int>(cell);
    };
    const auto column = [this, &cellIndex](float x) {
        return cellIndex(x, m_gridX, m_gridWidth);
    };
    const auto row = [this, &cellIndex](float y) {
        return cellIndex(y, m_gridY, m_gridHeight);
    };

    for (int y = row(loY); y <= row(hiY); y++) {
        for (int x = column(loX); x <= column(hiX); x++) {
            visit(static_cast<std::size_t>(y) * static_cast<std::size_t>(m_gridWidth) + static_cast<std::size_t>(x));
        }
    }
}

int NavMesh::AreaAt(const Vec3 &position) const {
    if (m_cells.empty()) {
        return -1;
    }

    int best = -1;
    float bestZ = 0.0f;
    ForCells(position.x, position.y, position.x, position.y, [&](std::size_t cell) {
        for (int index : m_cells[cell]) {
            const NavArea &area = m_areas[static_cast<std::size_t>(index)];
            if (position.x < area.lo.x || position.x > area.hi.x || position.y < area.lo.y
                || position.y > area.hi.y) {
                continue;
            }

            const float z = area.GroundZ(position.x, position.y);
            if (z > position.z || z < position.z - BeneathLimit) {
                continue;
            }

            if (best < 0 || z > bestZ) {
                best = index;
                bestZ = z;
            }
        }
    });
    return best;
}

int NavMesh::NearestArea(const Vec3 &position) const {
    int best = -1;
    float bestDistance = 0.0f;
    for (std::size_t index = 0; index < m_areas.size(); index++) {
        const NavArea &area = m_areas[index];
        const float x = std::clamp(position.x, area.lo.x, area.hi.x);
        const float y = std::clamp(position.y, area.lo.y, area.hi.y);
        const Vec3 closest(x, y, area.GroundZ(x, y));
        const Vec3 offset = position - closest;
        const float distance = Dot(offset, offset);
        if (best < 0 || distance < bestDistance) {
            best = static_cast<int>(index);
            bestDistance = distance;
        }
    }

    return best;
}

void NavMesh::AddLadders(const Bsp &bsp) {
    for (const BspEntity &entity : bsp.Entities()) {
        Vec3 mins;
        Vec3 maxs;
        if (entity.ClassName() != "func_ladder" || !bsp.ModelBounds(entity.BrushModel(), mins, maxs)) {
            continue;
        }

        mins = mins + entity.Origin();
        maxs = maxs + entity.Origin();
        const float centerX = (mins.x + maxs.x) * 0.5f;
        const float centerY = (mins.y + maxs.y) * 0.5f;
        // The area around the ladder whose ground is closest to the given height.
        const auto areaNear = [&](float height) {
            int best = -1;
            float bestGap = LadderHeightTolerance;
            ForCells(mins.x - LadderReach, mins.y - LadderReach, maxs.x + LadderReach, maxs.y + LadderReach,
                [&](std::size_t cell) {
                    for (int index : m_cells[cell]) {
                        const NavArea &area = m_areas[static_cast<std::size_t>(index)];
                        if (area.hi.x < mins.x - LadderReach || area.lo.x > maxs.x + LadderReach
                            || area.hi.y < mins.y - LadderReach || area.lo.y > maxs.y + LadderReach) {
                            continue;
                        }

                        const float x = std::clamp(centerX, area.lo.x, area.hi.x);
                        const float y = std::clamp(centerY, area.lo.y, area.hi.y);
                        const float gap = std::fabs(area.GroundZ(x, y) - height);
                        if (gap < bestGap) {
                            best = index;
                            bestGap = gap;
                        }
                    }
                });
            return best;
        };

        const int bottom = areaNear(mins.z);
        const int top = areaNear(maxs.z);
        if (bottom < 0 || top < 0 || bottom == top) {
            continue;
        }

        for (const auto &[from, to] : { std::pair<int, int>(bottom, top), std::pair<int, int>(top, bottom) }) {
            std::vector<int> &successors = m_areas[static_cast<std::size_t>(from)].successors;
            if (std::find(successors.begin(), successors.end(), to) == successors.end()) {
                successors.push_back(to);
            }
        }
    }
}

void PathField::Build(const NavMesh &mesh, const std::vector<int> &goalAreas) {
    const std::vector<NavArea> &areas = mesh.Areas();
    m_distance.assign(areas.size(), Unreachable);
    std::vector<std::vector<int>> predecessors(areas.size());
    for (std::size_t index = 0; index < areas.size(); index++) {
        for (int successor : areas[index].successors) {
            predecessors[static_cast<std::size_t>(successor)].push_back(static_cast<int>(index));
        }
    }

    using Entry = std::pair<float, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
    for (int goal : goalAreas) {
        if (goal >= 0 && goal < static_cast<int>(areas.size())) {
            m_distance[static_cast<std::size_t>(goal)] = 0.0f;
            queue.emplace(0.0f, goal);
        }
    }

    while (!queue.empty()) {
        const auto [distance, area] = queue.top();
        queue.pop();
        if (distance > m_distance[static_cast<std::size_t>(area)]) {
            continue;
        }

        const Vec3 &center = areas[static_cast<std::size_t>(area)].center;
        for (int predecessor : predecessors[static_cast<std::size_t>(area)]) {
            const float candidate = distance + Length(areas[static_cast<std::size_t>(predecessor)].center - center);
            if (candidate < m_distance[static_cast<std::size_t>(predecessor)]) {
                m_distance[static_cast<std::size_t>(predecessor)] = candidate;
                queue.emplace(candidate, predecessor);
            }
        }
    }
}

float PathField::Distance(int area) const {
    if (area < 0 || area >= static_cast<int>(m_distance.size())) {
        return Unreachable;
    }

    return m_distance[static_cast<std::size_t>(area)];
}

int PathField::NextArea(const NavMesh &mesh, int area) const {
    const float distance = Distance(area);
    if (distance == 0.0f || distance == Unreachable) {
        return -1;
    }

    const NavArea &current = mesh.Areas()[static_cast<std::size_t>(area)];
    int best = -1;
    float bestDistance = Unreachable;
    for (int successor : current.successors) {
        const float through = Distance(successor)
            + Length(mesh.Areas()[static_cast<std::size_t>(successor)].center - current.center);
        if (through < bestDistance) {
            best = successor;
            bestDistance = through;
        }
    }

    return best;
}

} // namespace cse::botbrain
