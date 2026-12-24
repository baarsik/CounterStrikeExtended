#include "map/bsp.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace cse::botbrain {

namespace {

constexpr std::int32_t BspVersion = 30;
constexpr int LumpCount = 15;
constexpr std::size_t HeaderBytes = sizeof(std::int32_t) + LumpCount * 2 * sizeof(std::int32_t);

enum Lump : int {
    LumpEntities = 0,
    LumpPlanes = 1,
    LumpVisibility = 4,
    LumpNodes = 5,
    LumpClipNodes = 9,
    LumpLeaves = 10,
    LumpModels = 14,
};

// Record sizes of the file's dplane_t, dnode_t, dclipnode_t, dleaf_t and dmodel_t.
constexpr std::size_t PlaneBytes = 20;
constexpr std::size_t NodeBytes = 24;
constexpr std::size_t ClipNodeBytes = 8;
constexpr std::size_t LeafBytes = 28;
constexpr std::size_t ModelBytes = 64;
constexpr int HullCount = 4;
constexpr int AxialPlaneTypes = 3;
constexpr int BitsPerByte = 8;

// The engine places a trace's crossing point this far on the near side of the
// plane it hits.
constexpr float DistEpsilon = 0.03125f;
// When the crossing point still ends up in solid, the engine backs it up by
// this fraction until it is out.
constexpr float BackupFraction = 0.05f;
// The server merges the visibility of every leaf within this distance of the
// view origin (SV_AddToFatPVS).
constexpr float FatPvsRadius = 8.0f;
// Deepest node tree accepted, far beyond what map compilers produce; it bounds
// the recursion of every query.
constexpr int MaxTreeDepth = 1024;
// Nothing in a map lies farther out along an axis; what does is not used.
constexpr float MaxWorldCoordinate = 32768.0f;

struct HullBox {
    Vec3 mins;
    Vec3 maxs;
};

// Player hull sizes from the engine (Mod_LoadClipnodes); hull 0 is a point.
constexpr HullBox HullBoxes[HullCount] = {
    { Vec3(0.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 0.0f) },
    { Vec3(-16.0f, -16.0f, -36.0f), Vec3(16.0f, 16.0f, 36.0f) },
    { Vec3(-32.0f, -32.0f, -32.0f), Vec3(32.0f, 32.0f, 32.0f) },
    { Vec3(-16.0f, -16.0f, -18.0f), Vec3(16.0f, 16.0f, 18.0f) },
};

// Brush entity classes that collide with players, as they spawn.
constexpr const char *SolidBrushClasses[] = {
    "func_wall", "func_wall_toggle", "func_breakable", "func_pushable", "func_door", "func_door_rotating",
    "func_conveyor",
};

// kRenderNormal: the brush is drawn opaque.
constexpr int RenderModeNormal = 0;

// A func_breakable with this spawn flag breaks only when triggered, and one of
// this material (unbreakable glass) never does.
constexpr int BreakOnTriggerOnly = 1;
constexpr int UnbreakableGlass = 7;
// The most breakables navigation looks at, and the most floor they may cover
// together, counted this far around each: far more than any map has. The rest
// count as solid for good.
constexpr std::size_t MaxBreakables = 1024;
constexpr double MaxBreakableFloor = 8192.0 * 8192.0;
constexpr double BreakableFloorMargin = 48.0;

std::uint32_t ReadU32(const std::uint8_t *bytes) {
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8)
        | (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
}

std::int32_t ReadS32(const std::uint8_t *bytes) {
    return static_cast<std::int32_t>(ReadU32(bytes));
}

std::int16_t ReadS16(const std::uint8_t *bytes) {
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8)));
}

float ReadF32(const std::uint8_t *bytes) {
    const std::uint32_t bits = ReadU32(bytes);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

Vec3 ReadVec3(const std::uint8_t *bytes) {
    return Vec3(ReadF32(bytes), ReadF32(bytes + sizeof(float)), ReadF32(bytes + 2 * sizeof(float)));
}

struct LumpView {
    const std::uint8_t *data = nullptr;
    std::size_t size = 0;
};

// Checks the header of a version 30 BSP file and locates its lumps.
bool ReadLumps(const std::uint8_t *data, std::size_t size, LumpView (&lumps)[LumpCount], std::string &error) {
    if (data == nullptr || size < HeaderBytes) {
        error = "the map file is too small";
        return false;
    }

    if (ReadS32(data) != BspVersion) {
        error = "not a version 30 BSP map";
        return false;
    }

    for (int lump = 0; lump < LumpCount; lump++) {
        const std::uint8_t *entry = data + sizeof(std::int32_t) + lump * 2 * sizeof(std::int32_t);
        const std::int32_t offset = ReadS32(entry);
        const std::int32_t length = ReadS32(entry + sizeof(std::int32_t));
        if (offset < 0 || length < 0 || static_cast<std::size_t>(offset) > size
            || static_cast<std::size_t>(length) > size - static_cast<std::size_t>(offset)) {
            error = "map lump " + std::to_string(lump) + " lies outside the file";
            return false;
        }

        lumps[lump].data = data + offset;
        lumps[lump].size = static_cast<std::size_t>(length);
    }

    return true;
}

// Distance of a point from a plane, using the axis directly for axial planes
// as the engine does.
template <typename PlaneType>
float PlaneDistance(const PlaneType &plane, const Vec3 &point) {
    if (plane.type >= 0 && plane.type < AxialPlaneTypes) {
        return point[plane.type] - plane.dist;
    }

    return Dot(plane.normal, point) - plane.dist;
}

// 1 if the box is in front of the plane, 2 if behind, 3 if it straddles it.
template <typename PlaneType>
int BoxOnPlaneSide(const Vec3 &mins, const Vec3 &maxs, const PlaneType &plane) {
    Vec3 nearCorner;
    Vec3 farCorner;
    const float normal[3] = { plane.normal.x, plane.normal.y, plane.normal.z };
    float nearValues[3] = {};
    float farValues[3] = {};
    for (int axis = 0; axis < 3; axis++) {
        if (normal[axis] >= 0.0f) {
            farValues[axis] = maxs[axis];
            nearValues[axis] = mins[axis];
        } else {
            farValues[axis] = mins[axis];
            nearValues[axis] = maxs[axis];
        }
    }

    nearCorner = Vec3(nearValues[0], nearValues[1], nearValues[2]);
    farCorner = Vec3(farValues[0], farValues[1], farValues[2]);
    int sides = 0;
    if (Dot(plane.normal, farCorner) - plane.dist >= 0.0f) {
        sides |= 1;
    }

    if (Dot(plane.normal, nearCorner) - plane.dist < 0.0f) {
        sides |= 2;
    }

    return sides;
}

// True when the nodes form an acyclic graph whose longest path stays within
// MaxTreeDepth. Children are already known to be in range.
template <typename NodeType>
bool CheckNodeGraph(const std::vector<NodeType> &nodes) {
    constexpr int Unvisited = -1;
    constexpr int InProgress = -2;
    std::vector<int> height(nodes.size(), Unvisited);
    std::vector<std::pair<int, int>> stack;   // node, next child side to visit
    for (std::size_t root = 0; root < nodes.size(); root++) {
        if (height[root] != Unvisited) {
            continue;
        }

        height[root] = InProgress;
        stack.emplace_back(static_cast<int>(root), 0);
        while (!stack.empty()) {
            auto &[node, side] = stack.back();
            if (side < 2) {
                const int child = nodes[static_cast<std::size_t>(node)].children[side++];
                if (child < 0) {
                    continue;
                }

                if (height[static_cast<std::size_t>(child)] == InProgress) {
                    return false;
                }

                if (height[static_cast<std::size_t>(child)] == Unvisited) {
                    height[static_cast<std::size_t>(child)] = InProgress;
                    stack.emplace_back(child, 0);
                }

                continue;
            }

            int tallest = 0;
            for (int child : nodes[static_cast<std::size_t>(node)].children) {
                if (child >= 0) {
                    tallest = std::max(tallest, height[static_cast<std::size_t>(child)]);
                }
            }

            if (tallest + 1 > MaxTreeDepth) {
                return false;
            }

            height[static_cast<std::size_t>(node)] = tallest + 1;
            stack.pop_back();
        }
    }

    return true;
}

bool SkipSpace(const char *text, std::size_t size, std::size_t &position) {
    while (position < size && (text[position] == ' ' || text[position] == '\t' || text[position] == '\r'
        || text[position] == '\n')) {
        position++;
    }

    return position < size;
}

// The whole number a key begins with, as the game reads it; 0 without one.
long WholeNumber(const BspEntity &entity, const char *key) {
    constexpr int DecimalBase = 10;
    const std::string *value = entity.Find(key);
    return value != nullptr ? std::strtol(value->c_str(), nullptr, DecimalBase) : 0;
}

// Whether a player's weapon can break a func_breakable, and what it takes.
bool ReadBreakable(const BspEntity &entity, Breakable &breakable) {
    const std::string *health = entity.Find("health");
    breakable.health = health != nullptr ? std::strtof(health->c_str(), nullptr) : 0.0f;
    breakable.explodes = WholeNumber(entity, "explodemagnitude") > 0;
    return (WholeNumber(entity, "spawnflags") & BreakOnTriggerOnly) == 0
        && WholeNumber(entity, "material") != UnbreakableGlass && std::isfinite(breakable.health)
        && breakable.health >= 0.0f;
}

// Whether the bounds of a model are a box in the world.
bool IsBox(const Vec3 &mins, const Vec3 &maxs) {
    for (int axis = 0; axis < 3; axis++) {
        if (!(mins[axis] >= -MaxWorldCoordinate && mins[axis] <= maxs[axis] && maxs[axis] <= MaxWorldCoordinate)) {
            return false;
        }
    }

    return true;
}

bool ReadQuoted(const char *text, std::size_t size, std::size_t &position, std::string &value) {
    if (position >= size || text[position] != '"') {
        return false;
    }

    const std::size_t start = position + 1;
    std::size_t end = start;
    while (end < size && text[end] != '"') {
        end++;
    }

    if (end >= size) {
        return false;
    }

    value.assign(text + start, end - start);
    position = end + 1;
    return true;
}

} // namespace

struct Bsp::HullTrace {
    const std::vector<ClipNode> *nodes = nullptr;
    int head = 0;
    int last = 0;
    TraceResult result;
};

const std::string *BspEntity::Find(const char *key) const {
    for (const auto &pair : keys) {
        if (pair.first == key) {
            return &pair.second;
        }
    }

    return nullptr;
}

std::string BspEntity::ClassName() const {
    const std::string *value = Find("classname");
    return value != nullptr ? *value : std::string();
}

int BspEntity::BrushModel() const {
    const std::string *value = Find("model");
    if (value == nullptr || value->size() < 2 || (*value)[0] != '*') {
        return -1;
    }

    constexpr int DecimalBase = 10;
    char *end = nullptr;
    // long is 32 bits on Windows and 64 elsewhere; bound it the same everywhere.
    const long model = std::strtol(value->c_str() + 1, &end, DecimalBase);
    if (end == nullptr || *end != '\0' || model <= 0 || model > std::numeric_limits<int>::max()) {
        return -1;
    }

    return static_cast<int>(model);
}

Vec3 BspEntity::Origin() const {
    const std::string *value = Find("origin");
    if (value == nullptr) {
        return Vec3();
    }

    float components[3] = {};
    const char *cursor = value->c_str();
    for (float &component : components) {
        char *end = nullptr;
        component = std::strtof(cursor, &end);
        if (end == cursor || !(std::fabs(component) <= MaxWorldCoordinate)) {
            return Vec3();
        }

        cursor = end;
    }

    return Vec3(components[0], components[1], components[2]);
}

bool MapCrc(const std::uint8_t *data, std::size_t size, std::uint32_t &crc, std::string &error) {
    // CRC-32 (reflected polynomial 0xEDB88320) started at all ones, as the
    // engine's CRC32_Init and CRC32_ProcessBuffer compute it.
    constexpr std::uint32_t Crc32Polynomial = 0xEDB88320u;
    constexpr std::uint32_t Crc32Initial = 0xFFFFFFFFu;

    LumpView lumps[LumpCount];
    if (!ReadLumps(data, size, lumps, error)) {
        return false;
    }

    crc = Crc32Initial;
    for (int lump = 0; lump < LumpCount; lump++) {
        if (lump == LumpEntities) {
            continue;
        }

        for (std::size_t index = 0; index < lumps[lump].size; index++) {
            crc ^= lumps[lump].data[index];
            for (int bit = 0; bit < BitsPerByte; bit++) {
                crc = (crc >> 1) ^ ((crc & 1u) != 0 ? Crc32Polynomial : 0u);
            }
        }
    }

    return true;
}

bool Bsp::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    *this = Bsp();
    LumpView lumps[LumpCount];
    if (!ReadLumps(data, size, lumps, error)) {
        return false;
    }

    const LumpView &planes = lumps[LumpPlanes];
    const LumpView &nodes = lumps[LumpNodes];
    const LumpView &clipNodes = lumps[LumpClipNodes];
    const LumpView &leaves = lumps[LumpLeaves];
    const LumpView &models = lumps[LumpModels];
    if (planes.size % PlaneBytes != 0 || nodes.size % NodeBytes != 0 || clipNodes.size % ClipNodeBytes != 0
        || leaves.size % LeafBytes != 0 || models.size % ModelBytes != 0 || models.size == 0 || nodes.size == 0
        || leaves.size == 0) {
        error = "map lumps have invalid sizes";
        return false;
    }

    m_planes.resize(planes.size / PlaneBytes);
    for (std::size_t index = 0; index < m_planes.size(); index++) {
        const std::uint8_t *record = planes.data + index * PlaneBytes;
        constexpr std::size_t DistOffset = 12;
        constexpr std::size_t TypeOffset = 16;
        m_planes[index].normal = ReadVec3(record);
        m_planes[index].dist = ReadF32(record + DistOffset);
        m_planes[index].type = ReadS32(record + TypeOffset);
    }

    const int planeCount = static_cast<int>(m_planes.size());
    m_leaves.resize(leaves.size / LeafBytes);
    for (std::size_t index = 0; index < m_leaves.size(); index++) {
        const std::uint8_t *record = leaves.data + index * LeafBytes;
        m_leaves[index].contents = ReadS32(record);
        m_leaves[index].visOffset = ReadS32(record + sizeof(std::int32_t));
        if (m_leaves[index].contents >= 0) {
            error = "map leaf " + std::to_string(index) + " has invalid contents";
            return false;
        }
    }

    const int leafCount = static_cast<int>(m_leaves.size());
    m_nodes.resize(nodes.size / NodeBytes);
    m_hull0.resize(m_nodes.size());
    for (std::size_t index = 0; index < m_nodes.size(); index++) {
        const std::uint8_t *record = nodes.data + index * NodeBytes;
        constexpr std::size_t ChildrenOffset = 4;
        Node &node = m_nodes[index];
        node.plane = ReadS32(record);
        if (node.plane < 0 || node.plane >= planeCount) {
            error = "map node " + std::to_string(index) + " has an invalid plane";
            return false;
        }

        ClipNode &hullNode = m_hull0[index];
        hullNode.plane = node.plane;
        for (int side = 0; side < 2; side++) {
            const int child = ReadS16(record + ChildrenOffset + side * sizeof(std::int16_t));
            node.children[side] = child;
            if (child >= 0) {
                if (child >= static_cast<int>(m_nodes.size())) {
                    error = "map node " + std::to_string(index) + " has an invalid child";
                    return false;
                }

                hullNode.children[side] = child;
            } else {
                const int leaf = -1 - child;
                if (leaf >= leafCount) {
                    error = "map node " + std::to_string(index) + " has an invalid leaf";
                    return false;
                }

                hullNode.children[side] = m_leaves[static_cast<std::size_t>(leaf)].contents;
            }
        }
    }

    m_clipNodes.resize(clipNodes.size / ClipNodeBytes);
    for (std::size_t index = 0; index < m_clipNodes.size(); index++) {
        const std::uint8_t *record = clipNodes.data + index * ClipNodeBytes;
        ClipNode &node = m_clipNodes[index];
        node.plane = ReadS32(record);
        if (node.plane < 0 || node.plane >= planeCount) {
            error = "map clip node " + std::to_string(index) + " has an invalid plane";
            return false;
        }

        for (int side = 0; side < 2; side++) {
            const int child = ReadS16(record + sizeof(std::int32_t) + side * sizeof(std::int16_t));
            if (child >= 0 && child >= static_cast<int>(m_clipNodes.size())) {
                error = "map clip node " + std::to_string(index) + " has an invalid child";
                return false;
            }

            node.children[side] = child;
        }
    }

    // Compilers may share identical subtrees, so the trees are checked as
    // graphs: no cycles, and no path deeper than the queries may recurse.
    if (!CheckNodeGraph(m_hull0) || !CheckNodeGraph(m_clipNodes)) {
        error = "map node trees are cyclic or too deep";
        return false;
    }

    m_models.resize(models.size / ModelBytes);
    int visLeaves = 0;
    for (std::size_t index = 0; index < m_models.size(); index++) {
        const std::uint8_t *record = models.data + index * ModelBytes;
        constexpr std::size_t MaxsOffset = 12;
        constexpr std::size_t HeadNodesOffset = 36;
        constexpr std::size_t VisLeavesOffset = 52;
        Model &model = m_models[index];
        model.mins = ReadVec3(record);
        model.maxs = ReadVec3(record + MaxsOffset);
        // A head at or past a hull's last node makes the model empty in that
        // hull, as in the engine; compilers write the node count for empty hulls.
        for (int hull = 0; hull < HullCount; hull++) {
            model.headNodes[hull] = ReadS32(record + HeadNodesOffset + hull * sizeof(std::int32_t));
        }

        if (index == 0) {
            visLeaves = ReadS32(record + VisLeavesOffset);
        }
    }

    // The navigation graph samples the whole world box.
    const auto inWorld = [](const Vec3 &point) {
        return std::fabs(point.x) <= MaxWorldCoordinate && std::fabs(point.y) <= MaxWorldCoordinate
            && std::fabs(point.z) <= MaxWorldCoordinate;
    };
    if (!inWorld(m_models[0].mins) || !inWorld(m_models[0].maxs)) {
        error = "the map's world bounds are invalid";
        return false;
    }

    if (m_models[0].headNodes[0] < 0 || m_models[0].headNodes[0] >= static_cast<int>(m_nodes.size())
        || visLeaves < 0 || visLeaves >= leafCount) {
        error = "the map's world model is invalid";
        return false;
    }

    // Every leaf's visibility row must decode, so queries never meet a bad one.
    m_visibility.assign(lumps[LumpVisibility].data, lumps[LumpVisibility].data + lumps[LumpVisibility].size);
    m_visRowBytes = (static_cast<std::size_t>(visLeaves) + BitsPerByte - 1) / BitsPerByte;
    std::vector<std::uint8_t> row(m_visRowBytes);
    for (int leaf = 1; leaf < leafCount; leaf++) {
        const int offset = m_leaves[static_cast<std::size_t>(leaf)].visOffset;
        if (offset < 0) {
            continue;
        }

        if (static_cast<std::size_t>(offset) >= m_visibility.size()) {
            error = "map leaf " + std::to_string(leaf) + " has an invalid visibility offset";
            return false;
        }

        std::size_t source = static_cast<std::size_t>(offset);
        std::size_t written = 0;
        while (written < m_visRowBytes) {
            if (source >= m_visibility.size()) {
                error = "map leaf " + std::to_string(leaf) + " has a truncated visibility row";
                return false;
            }

            const std::uint8_t value = m_visibility[source++];
            if (value != 0) {
                written++;
                continue;
            }

            if (source >= m_visibility.size() || m_visibility[source] == 0) {
                error = "map leaf " + std::to_string(leaf) + " has an invalid visibility row";
                return false;
            }

            written += std::min<std::size_t>(m_visibility[source++], m_visRowBytes - written);
        }
    }

    const LumpView &entities = lumps[LumpEntities];
    if (!LoadEntities(entities.data, entities.size, error)) {
        return false;
    }

    ClassifyBrushes();
    return true;
}

bool Bsp::LoadEntities(const std::uint8_t *data, std::size_t size, std::string &error) {
    const char *text = reinterpret_cast<const char *>(data);
    // The lump is usually terminated; stop at the terminator.
    const std::size_t length = static_cast<std::size_t>(std::find(text, text + size, '\0') - text);
    std::size_t position = 0;
    while (SkipSpace(text, length, position)) {
        if (text[position] != '{') {
            error = "malformed map entity lump";
            return false;
        }

        position++;
        BspEntity entity;
        while (true) {
            if (!SkipSpace(text, length, position)) {
                error = "unterminated map entity";
                return false;
            }

            if (text[position] == '}') {
                position++;
                break;
            }

            std::string key;
            std::string value;
            if (!ReadQuoted(text, length, position, key) || !SkipSpace(text, length, position)
                || !ReadQuoted(text, length, position, value)) {
                error = "malformed map entity key";
                return false;
            }

            entity.keys.emplace_back(std::move(key), std::move(value));
        }

        m_entities.push_back(std::move(entity));
    }

    return true;
}

void Bsp::ClassifyBrushes() {
    m_modelOrigins.assign(m_models.size(), Vec3());
    std::vector<std::uint8_t> used(m_models.size(), 0);
    for (const BspEntity &entity : m_entities) {
        const int model = entity.BrushModel();
        if (model <= 0 || model >= static_cast<int>(m_models.size())) {
            continue;
        }

        // Brushes are told apart by their model: of entities that share one,
        // only the first can break.
        const bool first = used[static_cast<std::size_t>(model)] == 0;
        if (first) {
            used[static_cast<std::size_t>(model)] = 1;
            m_modelOrigins[static_cast<std::size_t>(model)] = entity.Origin();
        }

        const std::string className = entity.ClassName();
        const bool solid = std::any_of(std::begin(SolidBrushClasses), std::end(SolidBrushClasses),
            [&className](const char *name) { return className == name; });
        if (!solid) {
            continue;
        }

        const std::string *renderMode = entity.Find("rendermode");
        SolidBrush brush;
        Place(model, entity.Origin(), brush);
        brush.blocksVision = renderMode == nullptr || std::atoi(renderMode->c_str()) == RenderModeNormal;
        brush.opens = className == "func_door" || className == "func_door_rotating";
        m_brushes.push_back(brush);
        Breakable breakable;
        if (first && className == "func_breakable" && ReadBreakable(entity, breakable)) {
            breakable.model = model;
            breakable.mins = brush.mins;
            breakable.maxs = brush.maxs;
            m_breakables.push_back(breakable);
        }
    }

    LimitBreakables();
}

void Bsp::LimitBreakables() {
    std::sort(m_breakables.begin(), m_breakables.end(),
        [](const Breakable &left, const Breakable &right) { return left.model < right.model; });
    std::vector<Breakable> kept;
    double floor = 0.0;
    for (const Breakable &breakable : m_breakables) {
        if (kept.size() >= MaxBreakables || !IsBox(breakable.mins, breakable.maxs)) {
            continue;
        }

        const double width = static_cast<double>(breakable.maxs.x) - breakable.mins.x + 2.0 * BreakableFloorMargin;
        const double depth = static_cast<double>(breakable.maxs.y) - breakable.mins.y + 2.0 * BreakableFloorMargin;
        if (floor + width * depth > MaxBreakableFloor) {
            continue;
        }

        floor += width * depth;
        kept.push_back(breakable);
    }

    m_breakables.swap(kept);
    std::vector<std::uint8_t> breaks(m_models.size(), 0);
    for (const Breakable &breakable : m_breakables) {
        breaks[static_cast<std::size_t>(breakable.model)] = 1;
    }

    // The first brush of each such model is the one that breaks.
    for (SolidBrush &brush : m_brushes) {
        std::uint8_t &left = breaks[static_cast<std::size_t>(brush.model)];
        brush.breaks = left != 0;
        left = 0;
    }
}

const std::vector<Bsp::ClipNode> &Bsp::HullNodes(Hull hull) const {
    return hull == Hull::Point ? m_hull0 : m_clipNodes;
}

int Bsp::HullContents(const std::vector<ClipNode> &nodes, int node, const Vec3 &point) const {
    while (node >= 0) {
        const ClipNode &current = nodes[static_cast<std::size_t>(node)];
        const Plane &plane = m_planes[static_cast<std::size_t>(current.plane)];
        node = current.children[PlaneDistance(plane, point) < 0.0f ? 1 : 0];
    }

    return node;
}

bool Bsp::Selected(const SolidBrush &brush, TraceMask mask) const {
    switch (mask) {
    case TraceMask::Vision:
        return brush.blocksVision;
    case TraceMask::Navigation:
        return !brush.opens;
    case TraceMask::Broken:
        return !brush.opens && !brush.breaks;
    case TraceMask::Movement:
    default:
        return true;
    }
}

// Splits the vertical segment from z0 to z1 at x, y by the hull's planes and
// adds the parts in solid leaves (or in the others) to spans, low to high.
void Bsp::ColumnSpans(const std::vector<ClipNode> &nodes, int node, float x, float y, float z0, float z1, bool solid,
    std::vector<std::pair<float, float>> &spans) const {
    while (node >= 0) {
        const ClipNode &current = nodes[static_cast<std::size_t>(node)];
        const Plane &plane = m_planes[static_cast<std::size_t>(current.plane)];
        const float d0 = PlaneDistance(plane, Vec3(x, y, z0));
        const float d1 = PlaneDistance(plane, Vec3(x, y, z1));
        const int side0 = d0 < 0.0f ? 1 : 0;
        const int side1 = d1 < 0.0f ? 1 : 0;
        if (side0 == side1) {
            node = current.children[side0];
            continue;
        }

        const float middle = z0 + (z1 - z0) * (d0 / (d0 - d1));
        ColumnSpans(nodes, current.children[side0], x, y, z0, middle, solid, spans);
        z0 = middle;
        node = current.children[side1];
    }

    if ((node == ContentsSolid) != solid || z1 <= z0) {
        return;
    }

    if (!spans.empty() && spans.back().second >= z0) {
        spans.back().second = std::max(spans.back().second, z1);
        return;
    }

    spans.emplace_back(z0, z1);
}

void Bsp::Place(int model, const Vec3 &origin, SolidBrush &brush) const {
    brush.model = model;
    brush.origin = origin;
    brush.mins = m_models[static_cast<std::size_t>(model)].mins + origin;
    brush.maxs = m_models[static_cast<std::size_t>(model)].maxs + origin;
}

bool Bsp::PlaceExtra(const ExtraBrush *extra, SolidBrush &brush) const {
    if (extra == nullptr || extra->model <= 0 || extra->model >= static_cast<int>(m_models.size())) {
        return false;
    }

    Place(extra->model, m_modelOrigins[static_cast<std::size_t>(extra->model)] + extra->offset, brush);
    return true;
}

std::vector<std::pair<float, float>> Bsp::ClearSpans(float x, float y, float zLow, float zHigh, Hull hull,
    TraceMask mask, const ExtraBrush *extra) const {
    std::vector<std::pair<float, float>> clear;
    if (m_models.empty() || zHigh <= zLow) {
        return clear;
    }

    const int hullIndex = static_cast<int>(hull);
    const std::vector<ClipNode> &nodes = HullNodes(hull);
    const int last = static_cast<int>(nodes.size()) - 1;
    const int worldHead = m_models[0].headNodes[hullIndex];
    if (worldHead >= last) {
        clear.emplace_back(zLow, zHigh);
    } else {
        ColumnSpans(nodes, worldHead, x, y, zLow, zHigh, false, clear);
    }

    const HullBox &box = HullBoxes[hullIndex];
    const auto cut = [&](const SolidBrush &brush) {
        const Vec3 mins = brush.mins + box.mins;
        const Vec3 maxs = brush.maxs + box.maxs;
        const int head = m_models[static_cast<std::size_t>(brush.model)].headNodes[hullIndex];
        if (head >= last || x < mins.x || x > maxs.x || y < mins.y || y > maxs.y || zHigh < mins.z
            || zLow > maxs.z) {
            return;
        }

        std::vector<std::pair<float, float>> solid;
        ColumnSpans(nodes, head, x - brush.origin.x, y - brush.origin.y, zLow - brush.origin.z,
            zHigh - brush.origin.z, true, solid);
        for (const auto &[solidLow, solidHigh] : solid) {
            const float low = solidLow + brush.origin.z;
            const float high = solidHigh + brush.origin.z;
            std::vector<std::pair<float, float>> remaining;
            for (const auto &[clearLow, clearHigh] : clear) {
                if (clearHigh <= low || clearLow >= high) {
                    remaining.emplace_back(clearLow, clearHigh);
                    continue;
                }

                if (clearLow < low) {
                    remaining.emplace_back(clearLow, low);
                }

                if (clearHigh > high) {
                    remaining.emplace_back(high, clearHigh);
                }
            }

            clear.swap(remaining);
        }
    };
    for (const SolidBrush &brush : m_brushes) {
        if (Selected(brush, mask)) {
            cut(brush);
        }
    }

    SolidBrush placed;
    if (PlaceExtra(extra, placed)) {
        cut(placed);
    }

    return clear;
}

int Bsp::PointContents(const Vec3 &point) const {
    if (m_models.empty()) {
        return ContentsEmpty;
    }

    return HullContents(m_hull0, m_models[0].headNodes[0], point);
}

// A port of the engine's PM_RecursiveHullCheck.
bool Bsp::RecursiveHullCheck(HullTrace &trace, int node, float p1f, float p2f, const Vec3 &p1,
    const Vec3 &p2) const {
    TraceResult &result = trace.result;
    if (node < 0) {
        if (node != ContentsSolid) {
            result.allSolid = false;
        } else {
            result.startSolid = true;
        }

        return true;
    }

    const ClipNode &current = (*trace.nodes)[static_cast<std::size_t>(node)];
    const Plane &plane = m_planes[static_cast<std::size_t>(current.plane)];
    const float t1 = PlaneDistance(plane, p1);
    const float t2 = PlaneDistance(plane, p2);
    if (t1 >= 0.0f && t2 >= 0.0f) {
        return RecursiveHullCheck(trace, current.children[0], p1f, p2f, p1, p2);
    }

    if (t1 < 0.0f && t2 < 0.0f) {
        return RecursiveHullCheck(trace, current.children[1], p1f, p2f, p1, p2);
    }

    const int side = t1 < 0.0f ? 1 : 0;
    float fraction = side != 0 ? (t1 + DistEpsilon) / (t1 - t2) : (t1 - DistEpsilon) / (t1 - t2);
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    float midf = p1f + (p2f - p1f) * fraction;
    Vec3 mid = p1 + (p2 - p1) * fraction;

    if (!RecursiveHullCheck(trace, current.children[side], p1f, midf, p1, mid)) {
        return false;
    }

    if (HullContents(*trace.nodes, current.children[side ^ 1], mid) != ContentsSolid) {
        return RecursiveHullCheck(trace, current.children[side ^ 1], midf, p2f, mid, p2);
    }

    if (result.allSolid) {
        return false;
    }

    result.normal = side == 0 ? plane.normal : -plane.normal;
    while (HullContents(*trace.nodes, trace.head, mid) == ContentsSolid) {
        fraction -= BackupFraction;
        // Also ends for the NaN of a trace to a point at infinity.
        if (!(fraction >= 0.0f)) {
            result.fraction = midf;
            result.end = mid;
            return false;
        }

        midf = p1f + (p2f - p1f) * fraction;
        mid = p1 + (p2 - p1) * fraction;
    }

    result.fraction = midf;
    result.end = mid;
    return false;
}

TraceResult Bsp::TraceModel(int model, const Vec3 &origin, const Vec3 &start, const Vec3 &end, Hull hull) const {
    const int hullIndex = static_cast<int>(hull);
    HullTrace trace;
    trace.nodes = &HullNodes(hull);
    trace.head = m_models[static_cast<std::size_t>(model)].headNodes[hullIndex];
    trace.last = static_cast<int>(trace.nodes->size()) - 1;
    trace.result.allSolid = true;
    trace.result.end = end;

    // The engine treats a hull whose head is at or past its last node as empty.
    if (trace.head >= trace.last) {
        TraceResult open;
        open.end = end;
        return open;
    }

    const Vec3 localStart = start - origin;
    const Vec3 localEnd = end - origin;
    trace.result.end = localEnd;
    RecursiveHullCheck(trace, trace.head, 0.0f, 1.0f, localStart, localEnd);

    TraceResult result = trace.result;
    if (result.allSolid) {
        result.startSolid = true;
    }

    if (result.startSolid) {
        result.fraction = 0.0f;
        result.end = localStart;
    }

    result.end = result.end + origin;
    return result;
}

TraceResult Bsp::Trace(const Vec3 &start, const Vec3 &end, Hull hull, TraceMask mask,
    const ExtraBrush *extra) const {
    TraceResult best;
    best.end = end;
    if (m_models.empty()) {
        return best;
    }

    best = TraceModel(0, Vec3(), start, end, hull);
    const HullBox &box = HullBoxes[static_cast<int>(hull)];
    const Vec3 sweepMins(std::min(start.x, end.x) + box.mins.x, std::min(start.y, end.y) + box.mins.y,
        std::min(start.z, end.z) + box.mins.z);
    const Vec3 sweepMaxs(std::max(start.x, end.x) + box.maxs.x, std::max(start.y, end.y) + box.maxs.y,
        std::max(start.z, end.z) + box.maxs.z);

    const auto collide = [&](const SolidBrush &brush) {
        if (sweepMins.x > brush.maxs.x || sweepMins.y > brush.maxs.y || sweepMins.z > brush.maxs.z
            || sweepMaxs.x < brush.mins.x || sweepMaxs.y < brush.mins.y || sweepMaxs.z < brush.mins.z) {
            return;
        }

        const TraceResult trace = TraceModel(brush.model, brush.origin, start, end, hull);
        const bool startSolid = best.startSolid || trace.startSolid;
        const bool allSolid = best.allSolid || trace.allSolid;
        if (trace.fraction < best.fraction) {
            best = trace;
        }

        best.startSolid = startSolid;
        best.allSolid = allSolid;
    };
    for (const SolidBrush &brush : m_brushes) {
        if (Selected(brush, mask)) {
            collide(brush);
        }
    }

    SolidBrush placed;
    if (PlaceExtra(extra, placed)) {
        collide(placed);
    }

    return best;
}

bool Bsp::LineOfSight(const Vec3 &from, const Vec3 &to) const {
    const TraceResult trace = Trace(from, to, Hull::Point, TraceMask::Vision);
    return !trace.startSolid && trace.fraction >= 1.0f;
}

int Bsp::LeafAt(const Vec3 &point) const {
    int node = m_models[0].headNodes[0];
    while (node >= 0) {
        const Node &current = m_nodes[static_cast<std::size_t>(node)];
        const Plane &plane = m_planes[static_cast<std::size_t>(current.plane)];
        node = current.children[PlaneDistance(plane, point) < 0.0f ? 1 : 0];
    }

    return -1 - node;
}

void Bsp::AddLeafVisibility(int leaf, std::vector<std::uint8_t> &visible) const {
    const int offset = m_leaves[static_cast<std::size_t>(leaf)].visOffset;
    // Leaf 0 and leaves without visibility data see everything, as in the engine.
    if (leaf == 0 || offset < 0) {
        std::fill(visible.begin(), visible.end(), static_cast<std::uint8_t>(0xFF));
        return;
    }

    // Rows were validated by Load.
    std::size_t source = static_cast<std::size_t>(offset);
    std::size_t written = 0;
    while (written < m_visRowBytes) {
        const std::uint8_t value = m_visibility[source++];
        if (value != 0) {
            visible[written++] |= value;
            continue;
        }

        written += std::min<std::size_t>(m_visibility[source++], m_visRowBytes - written);
    }
}

void Bsp::AddFatVisibility(int node, const Vec3 &origin, std::vector<std::uint8_t> &visible) const {
    while (node >= 0) {
        const Node &current = m_nodes[static_cast<std::size_t>(node)];
        const float distance = PlaneDistance(m_planes[static_cast<std::size_t>(current.plane)], origin);
        if (distance > FatPvsRadius) {
            node = current.children[0];
        } else if (distance < -FatPvsRadius) {
            node = current.children[1];
        } else {
            AddFatVisibility(current.children[0], origin, visible);
            node = current.children[1];
        }
    }

    const int leaf = -1 - node;
    if (m_leaves[static_cast<std::size_t>(leaf)].contents != ContentsSolid) {
        AddLeafVisibility(leaf, visible);
    }
}

bool Bsp::BoxTouchesVisible(int node, const Vec3 &mins, const Vec3 &maxs,
    const std::vector<std::uint8_t> &visible) const {
    while (node >= 0) {
        const Node &current = m_nodes[static_cast<std::size_t>(node)];
        const int sides = BoxOnPlaneSide(mins, maxs, m_planes[static_cast<std::size_t>(current.plane)]);
        if (sides == 3) {
            if (BoxTouchesVisible(current.children[0], mins, maxs, visible)) {
                return true;
            }

            node = current.children[1];
        } else {
            node = current.children[sides == 1 ? 0 : 1];
        }
    }

    const int leaf = -1 - node;
    if (leaf == 0 || m_leaves[static_cast<std::size_t>(leaf)].contents == ContentsSolid) {
        return false;
    }

    // Visibility bits start at leaf 1.
    const std::size_t bit = static_cast<std::size_t>(leaf - 1);
    const std::size_t byte = bit / BitsPerByte;
    return byte < visible.size() && (visible[byte] & (1u << (bit % BitsPerByte))) != 0;
}

bool Bsp::PotentiallyVisible(const Vec3 &viewOrigin, const Vec3 &mins, const Vec3 &maxs) const {
    if (m_models.empty()) {
        return true;
    }

    std::vector<std::uint8_t> visible(m_visRowBytes, 0);
    AddFatVisibility(m_models[0].headNodes[0], viewOrigin, visible);
    return BoxTouchesVisible(m_models[0].headNodes[0], mins, maxs, visible);
}

bool Bsp::ModelBounds(int model, Vec3 &mins, Vec3 &maxs) const {
    if (model < 0 || model >= static_cast<int>(m_models.size())) {
        return false;
    }

    mins = m_models[static_cast<std::size_t>(model)].mins;
    maxs = m_models[static_cast<std::size_t>(model)].maxs;
    return true;
}

} // namespace cse::botbrain
