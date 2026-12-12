#pragma once

// Synthetic map data shared by the bot brain fixtures: a version 30 BSP of a
// walled room with a pillar, a glass wall brush entity and two visibility
// leaves, and ZBot navigation files.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace botbrain_fixture {

constexpr int LumpCount = 15;
constexpr int LumpEntities = 0;
constexpr int LumpPlanes = 1;
constexpr int LumpVisibility = 4;
constexpr int LumpNodes = 5;
constexpr int LumpClipNodes = 9;
constexpr int LumpLeaves = 10;
constexpr int LumpModels = 14;
constexpr std::int32_t BspVersion = 30;
constexpr int Solid = -2;
constexpr int Empty = -1;
constexpr float DistEpsilon = 0.03125f;

// Room interior and the pillar in its middle, in world units.
constexpr float RoomHalfWidth = 512.0f;
constexpr float RoomHeight = 256.0f;
constexpr float PillarHalfWidth = 32.0f;
// The glass wall brush spans the room's width between these x values.
constexpr float GlassNear = 300.0f;
constexpr float GlassFar = 310.0f;
// Player hull half extents.
constexpr float HullHalfWidth = 16.0f;
constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;

inline void PutS32(std::vector<std::uint8_t> &out, std::int32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>((static_cast<std::uint32_t>(value) >> shift) & 0xFFu));
    }
}

inline void PutS16(std::vector<std::uint8_t> &out, std::int16_t value) {
    const auto bits = static_cast<std::uint16_t>(value);
    out.push_back(static_cast<std::uint8_t>(bits & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(bits >> 8));
}

inline void PutF32(std::vector<std::uint8_t> &out, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutS32(out, static_cast<std::int32_t>(bits));
}

struct TestPlane {
    int axis;
    float dist;
};

// A splitting node: children are node numbers, or values from Leaf()/Contents.
struct TestNode {
    int plane;
    int front;
    int back;
};

class MapBuilder {
public:
    int Plane(int axis, float dist) {
        m_planes.push_back(TestPlane { axis, dist });
        return static_cast<int>(m_planes.size()) - 1;
    }

    std::vector<std::uint8_t> Build(const std::vector<TestNode> &nodes, const std::vector<TestNode> &clipNodes,
        const std::vector<std::int32_t> &leafContents, const std::vector<std::int32_t> &leafVisOffsets,
        const std::vector<std::uint8_t> &visibility, const std::vector<std::vector<std::int32_t>> &modelHeads,
        const std::vector<std::vector<float>> &modelBounds, int visLeaves, const std::string &entities) const {
        std::vector<std::uint8_t> lumps[LumpCount];

        lumps[LumpEntities].assign(entities.begin(), entities.end());
        lumps[LumpEntities].push_back(0);

        for (const TestPlane &plane : m_planes) {
            for (int axis = 0; axis < 3; axis++) {
                PutF32(lumps[LumpPlanes], axis == plane.axis ? 1.0f : 0.0f);
            }

            PutF32(lumps[LumpPlanes], plane.dist);
            PutS32(lumps[LumpPlanes], plane.axis);
        }

        lumps[LumpVisibility] = visibility;

        constexpr int NodeTailBytes = 16;   // short mins[3], maxs[3], ushort firstface, numfaces
        for (const TestNode &node : nodes) {
            PutS32(lumps[LumpNodes], node.plane);
            PutS16(lumps[LumpNodes], static_cast<std::int16_t>(node.front));
            PutS16(lumps[LumpNodes], static_cast<std::int16_t>(node.back));
            lumps[LumpNodes].insert(lumps[LumpNodes].end(), NodeTailBytes, 0);
        }

        for (const TestNode &node : clipNodes) {
            PutS32(lumps[LumpClipNodes], node.plane);
            PutS16(lumps[LumpClipNodes], static_cast<std::int16_t>(node.front));
            PutS16(lumps[LumpClipNodes], static_cast<std::int16_t>(node.back));
        }

        constexpr int LeafTailBytes = 20;   // bounds, marksurfaces and ambient levels
        for (std::size_t leaf = 0; leaf < leafContents.size(); leaf++) {
            PutS32(lumps[LumpLeaves], leafContents[leaf]);
            PutS32(lumps[LumpLeaves], leafVisOffsets[leaf]);
            lumps[LumpLeaves].insert(lumps[LumpLeaves].end(), LeafTailBytes, 0);
        }

        constexpr int OriginBytes = 12;
        for (std::size_t model = 0; model < modelHeads.size(); model++) {
            for (float bound : modelBounds[model]) {
                PutF32(lumps[LumpModels], bound);
            }

            lumps[LumpModels].insert(lumps[LumpModels].end(), OriginBytes, 0);
            for (std::int32_t head : modelHeads[model]) {
                PutS32(lumps[LumpModels], head);
            }

            PutS32(lumps[LumpModels], model == 0 ? visLeaves : 0);
            PutS32(lumps[LumpModels], 0);
            PutS32(lumps[LumpModels], 0);
        }

        std::vector<std::uint8_t> file;
        PutS32(file, BspVersion);
        std::size_t offset = sizeof(std::int32_t) + LumpCount * 2 * sizeof(std::int32_t);
        for (const auto &lump : lumps) {
            PutS32(file, static_cast<std::int32_t>(offset));
            PutS32(file, static_cast<std::int32_t>(lump.size()));
            offset += lump.size();
        }

        for (const auto &lump : lumps) {
            file.insert(file.end(), lump.begin(), lump.end());
        }

        return file;
    }

private:
    std::vector<TestPlane> m_planes;
};

// Leaf child value of a rendering node.
inline int Leaf(int index) {
    return -1 - index;
}

// Appends a room to nodes: `solid` outside the walls and in the pillar, the
// `east` child east of the pillar and `west` elsewhere. Returns the first node.
inline int AddRoom(MapBuilder &builder, std::vector<TestNode> &nodes, float halfWidth, float bottom, float top,
    float pillar, int solid, int east, int west) {
    const int outside = solid;
    const int first = static_cast<int>(nodes.size());
    const int next = first + 1;
    nodes.push_back({ builder.Plane(0, halfWidth), outside, next });
    nodes.push_back({ builder.Plane(0, -halfWidth), next + 1, outside });
    nodes.push_back({ builder.Plane(1, halfWidth), outside, next + 2 });
    nodes.push_back({ builder.Plane(1, -halfWidth), next + 3, outside });
    nodes.push_back({ builder.Plane(2, top), outside, next + 4 });
    nodes.push_back({ builder.Plane(2, bottom), next + 5, outside });
    // Pillar: east of x = pillar is the east leaf; the rest of the room the west one.
    nodes.push_back({ builder.Plane(0, pillar), east, next + 6 });
    nodes.push_back({ builder.Plane(0, -pillar), next + 7, west });
    nodes.push_back({ builder.Plane(1, pillar), west, next + 8 });
    nodes.push_back({ builder.Plane(1, -pillar), solid, west });
    return first;
}

// Appends a wall between x = nearX and x = farX across the whole room.
inline int AddWall(MapBuilder &builder, std::vector<TestNode> &nodes, float nearX, float farX, int inside,
    int outside) {
    const int first = static_cast<int>(nodes.size());
    nodes.push_back({ builder.Plane(0, farX), outside, first + 1 });
    nodes.push_back({ builder.Plane(0, nearX), inside, outside });
    return first;
}

enum class NodeLinks {
    Tree,
    // The ducking hull reuses the standing hull's identical last pillar node,
    // as compilers that share subtrees do.
    Shared,
    // A clip node points back at its parent.
    Cycle,
};

// extraEntities are appended to the entity lump.
inline std::vector<std::uint8_t> RoomMap(NodeLinks links = NodeLinks::Tree, const std::string &extraEntities = "") {
    MapBuilder builder;
    std::vector<TestNode> nodes;
    std::vector<TestNode> clipNodes;

    // Leaves: 0 solid, 1 the room east of the pillar, 2 the rest of the room,
    // 3 the glass model's empty space.
    constexpr int EastLeaf = 1;
    constexpr int WestLeaf = 2;
    constexpr int GlassEmptyLeaf = 3;
    const int worldHull0 = AddRoom(builder, nodes, RoomHalfWidth, 0.0f, RoomHeight, PillarHalfWidth, Leaf(0),
        Leaf(EastLeaf), Leaf(WestLeaf));
    const int glassHull0 = AddWall(builder, nodes, GlassNear, GlassFar, Leaf(0), Leaf(GlassEmptyLeaf));

    const float standingWidth = RoomHalfWidth - HullHalfWidth;
    const int worldHull1 = AddRoom(builder, clipNodes, standingWidth, StandingHalfHeight,
        RoomHeight - StandingHalfHeight, PillarHalfWidth + HullHalfWidth, Solid, Empty, Empty);
    const int worldHull3 = AddRoom(builder, clipNodes, standingWidth, DuckingHalfHeight,
        RoomHeight - DuckingHalfHeight, PillarHalfWidth + HullHalfWidth, Solid, Empty, Empty);
    const int glassHull1 =
        AddWall(builder, clipNodes, GlassNear - HullHalfWidth, GlassFar + HullHalfWidth, Solid, Empty);
    const int glassHull3 =
        AddWall(builder, clipNodes, GlassNear - HullHalfWidth, GlassFar + HullHalfWidth, Solid, Empty);

    constexpr int RoomNodes = 10;
    constexpr int LastRoomNode = RoomNodes - 1;
    if (links == NodeLinks::Cycle) {
        clipNodes[1].front = 0;
    } else if (links == NodeLinks::Shared) {
        clipNodes[static_cast<std::size_t>(worldHull3 + LastRoomNode - 1)].back = worldHull1 + LastRoomNode;
    }

    // Each room leaf sees only itself: rows of one byte, bit 0 for leaf 1.
    const std::vector<std::uint8_t> visibility = { 0x01, 0x02 };
    const std::vector<std::int32_t> contents = { Solid, Empty, Empty, Empty };
    const std::vector<std::int32_t> visOffsets = { -1, 0, 1, -1 };
    constexpr int VisLeaves = 2;
    const std::vector<std::vector<std::int32_t>> heads = {
        { worldHull0, worldHull1, Empty, worldHull3 },
        { glassHull0, glassHull1, Empty, glassHull3 },
    };
    const std::vector<std::vector<float>> bounds = {
        { -RoomHalfWidth, -RoomHalfWidth, 0.0f, RoomHalfWidth, RoomHalfWidth, RoomHeight },
        { GlassNear, -RoomHalfWidth, 0.0f, GlassFar, RoomHalfWidth, RoomHeight },
    };
    const std::string entities = "{\n\"classname\" \"worldspawn\"\n}\n"
                                 "{\n\"classname\" \"func_wall\"\n\"model\" \"*1\"\n\"rendermode\" \"2\"\n}\n"
                                 "{\n\"classname\" \"info_player_start\"\n\"origin\" \"-400 0 36\"\n}\n"
                                 "{\n\"classname\" \"func_ladder\"\n\"model\" \"*1\"\n}\n"
        + extraEntities;
    return builder.Build(nodes, clipNodes, contents, visOffsets, visibility, heads, bounds, VisLeaves, entities);
}

// Appends a box standing on the floor, from (x0, y0) to (x1, y1) and up to
// top: `inside` within it and `outside` around it. Returns the first node.
inline int AddBox(MapBuilder &builder, std::vector<TestNode> &nodes, float x0, float y0, float x1, float y1,
    float top, int inside, int outside) {
    const int first = static_cast<int>(nodes.size());
    nodes.push_back({ builder.Plane(0, x1), outside, first + 1 });
    nodes.push_back({ builder.Plane(0, x0), first + 2, outside });
    nodes.push_back({ builder.Plane(1, y1), outside, first + 3 });
    nodes.push_back({ builder.Plane(1, y0), first + 4, outside });
    nodes.push_back({ builder.Plane(2, top), outside, inside });
    return first;
}

// A box standing on the floor, east of the pillar.
struct TestBox {
    float x0;
    float y0;
    float x1;
    float y1;
    float top;
};

// The room without the glass wall, with boxes east of the pillar.
inline std::vector<std::uint8_t> BoxesMap(const std::vector<TestBox> &boxes) {
    MapBuilder builder;
    std::vector<TestNode> nodes;
    std::vector<TestNode> clipNodes;
    constexpr int EastLeaf = 1;
    constexpr int WestLeaf = 2;
    constexpr int RoomNodes = 10;
    constexpr int BoxNodes = 5;
    // A room's boxes follow its ten nodes, each box's outside leading to the
    // next box.
    const auto addBoxes = [&](std::vector<TestNode> &tree, float grow, float lift, int solid, int empty) {
        for (std::size_t index = 0; index < boxes.size(); index++) {
            const TestBox &box = boxes[index];
            const int next = index + 1 < boxes.size() ? static_cast<int>(tree.size()) + BoxNodes : empty;
            AddBox(builder, tree, box.x0 - grow, box.y0 - grow, box.x1 + grow, box.y1 + grow, box.top + lift, solid,
                next);
        }
    };
    const int east = boxes.empty() ? Leaf(EastLeaf) : RoomNodes;
    const int worldHull0 =
        AddRoom(builder, nodes, RoomHalfWidth, 0.0f, RoomHeight, PillarHalfWidth, Leaf(0), east, Leaf(WestLeaf));
    addBoxes(nodes, 0.0f, 0.0f, Leaf(0), Leaf(EastLeaf));

    const float standingWidth = RoomHalfWidth - HullHalfWidth;
    const auto clipRoom = [&](float halfHeight) {
        const int head = static_cast<int>(clipNodes.size());
        const int clipEast = boxes.empty() ? Empty : head + RoomNodes;
        AddRoom(builder, clipNodes, standingWidth, halfHeight, RoomHeight - halfHeight,
            PillarHalfWidth + HullHalfWidth, Solid, clipEast, Empty);
        addBoxes(clipNodes, HullHalfWidth, halfHeight, Solid, Empty);
        return head;
    };
    const int worldHull1 = clipRoom(StandingHalfHeight);
    const int worldHull3 = clipRoom(DuckingHalfHeight);

    const std::vector<std::uint8_t> visibility = { 0x01, 0x02 };
    const std::vector<std::int32_t> contents = { Solid, Empty, Empty };
    const std::vector<std::int32_t> visOffsets = { -1, 0, 1 };
    constexpr int VisLeaves = 2;
    const std::vector<std::vector<std::int32_t>> heads = { { worldHull0, worldHull1, Empty, worldHull3 } };
    const std::vector<std::vector<float>> bounds = {
        { -RoomHalfWidth, -RoomHalfWidth, 0.0f, RoomHalfWidth, RoomHalfWidth, RoomHeight },
    };
    const std::string entities = "{\n\"classname\" \"worldspawn\"\n}\n"
                                 "{\n\"classname\" \"info_player_start\"\n\"origin\" \"-400 0 36\"\n}\n";
    return builder.Build(nodes, clipNodes, contents, visOffsets, visibility, heads, bounds, VisLeaves, entities);
}

struct TestArea {
    std::uint32_t id;
    float loX;
    float loY;
    float hiX;
    float hiY;
    float z;
    std::vector<std::uint32_t> links;
    // The flags of the area's hiding spot.
    std::uint8_t spotFlags = 1;
};

constexpr std::uint32_t NavMagic = 0xFEEDFACEu;
constexpr std::uint32_t NavVersion = 5;
constexpr std::uint32_t NavBspSize = 123456;

// bspSize is the size of the BSP the mesh claims to belong to.
inline std::vector<std::uint8_t> NavFile(const std::vector<TestArea> &areas, std::uint32_t bspSize = NavBspSize) {
    std::vector<std::uint8_t> file;
    PutS32(file, static_cast<std::int32_t>(NavMagic));
    PutS32(file, static_cast<std::int32_t>(NavVersion));
    PutS32(file, static_cast<std::int32_t>(bspSize));
    // Place directory: one name, counted with its terminator.
    const std::string place = "Alpha";
    PutS16(file, 1);
    PutS16(file, static_cast<std::int16_t>(place.size() + 1));
    file.insert(file.end(), place.begin(), place.end());
    file.push_back(0);

    PutS32(file, static_cast<std::int32_t>(areas.size()));
    for (const TestArea &area : areas) {
        PutS32(file, static_cast<std::int32_t>(area.id));
        file.push_back(0);
        for (float value : { area.loX, area.loY, area.z, area.hiX, area.hiY, area.z, area.z, area.z }) {
            PutF32(file, value);
        }

        // Every link goes in the first direction; the other three are empty.
        PutS32(file, static_cast<std::int32_t>(area.links.size()));
        for (std::uint32_t link : area.links) {
            PutS32(file, static_cast<std::int32_t>(link));
        }

        for (int direction = 1; direction < 4; direction++) {
            PutS32(file, 0);
        }

        // One hiding spot (id, position, flags) at the area's centre, no
        // approach areas, one encounter path with one spot, and the place
        // entry.
        constexpr int EncounterBytes = 10;
        constexpr int EncounterSpotBytes = 5;
        file.push_back(1);
        PutS32(file, static_cast<std::int32_t>(area.id));
        PutF32(file, (area.loX + area.hiX) * 0.5f);
        PutF32(file, (area.loY + area.hiY) * 0.5f);
        PutF32(file, area.z);
        file.push_back(area.spotFlags);
        file.push_back(0);
        PutS32(file, 1);
        file.insert(file.end(), EncounterBytes, 0);
        file.push_back(1);
        file.insert(file.end(), EncounterSpotBytes, 0);
        PutS16(file, 1);
    }

    return file;
}

// In cover and an ideal sniper spot, as ZBot flags hiding spots.
constexpr std::uint8_t TestSniperSpotFlags = 0x01 | 0x04;

// Areas: 1 west, 2 a corridor north of the pillar, 3 east, 4 a balcony over
// the east area that only the ladder (the glass model's bounds) reaches. The
// west area drops one way straight into the east one; 99 does not exist.
constexpr float BalconyZ = 250.0f;
inline const std::vector<TestArea> TestAreas = {
    { 1, -500.0f, -100.0f, -100.0f, 100.0f, 0.0f, { 2, 3, 99 } },
    { 2, -100.0f, 100.0f, 100.0f, 300.0f, 0.0f, { 1, 3 } },
    { 3, 100.0f, -100.0f, 500.0f, 100.0f, 0.0f, { 2 }, TestSniperSpotFlags },
    { 4, 100.0f, 200.0f, 500.0f, 300.0f, BalconyZ, {} },
};

} // namespace botbrain_fixture
