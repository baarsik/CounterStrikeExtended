#pragma once

// Synthetic map data shared by the bot brain fixtures: a version 30 BSP of a
// walled room with a pillar, a glass wall brush entity and two visibility
// leaves, and ZBot navigation files.

#include <cmath>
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

// A plane across an axis, or with SlantedAxis one with any normal: an upright one,
// whose normal is horizontal, or a slope.
constexpr int SlantedAxis = 3;
struct TestPlane {
    int axis;
    float dist;
    float normalX = 0.0f;
    float normalY = 0.0f;
    float normalZ = 0.0f;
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

    int SlantedPlane(float normalX, float normalY, float dist) {
        m_planes.push_back(TestPlane { SlantedAxis, dist, normalX, normalY });
        return static_cast<int>(m_planes.size()) - 1;
    }

    int SlopedPlane(float normalX, float normalY, float normalZ, float dist) {
        m_planes.push_back(TestPlane { SlantedAxis, dist, normalX, normalY, normalZ });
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
            PutF32(lumps[LumpPlanes], plane.axis == 0 ? 1.0f : plane.normalX);
            PutF32(lumps[LumpPlanes], plane.axis == 1 ? 1.0f : plane.normalY);
            PutF32(lumps[LumpPlanes], plane.axis == 2 ? 1.0f : plane.normalZ);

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

// A box standing on the floor, east of the pillar, turned about its middle by
// some radians. Its top may rise by so much a unit along the axes; top is its
// height in the middle. With a cut nothing of it is higher than that.
struct TestBox {
    float x0;
    float y0;
    float x1;
    float y1;
    float top;
    float turn = 0.0f;
    float slopeX = 0.0f;
    float slopeY = 0.0f;
    float cut = 0.0f;
};

// Appends a box grown to the sides and up by a hull: `inside` within it and
// `outside` around it. Returns the first node.
inline int AddBox(MapBuilder &builder, std::vector<TestNode> &nodes, const TestBox &box, float grow, float lift,
    int inside, int outside) {
    const int first = static_cast<int>(nodes.size());
    if (box.turn == 0.0f) {
        nodes.push_back({ builder.Plane(0, box.x1 + grow), outside, first + 1 });
        nodes.push_back({ builder.Plane(0, box.x0 - grow), first + 2, outside });
        nodes.push_back({ builder.Plane(1, box.y1 + grow), outside, first + 3 });
        nodes.push_back({ builder.Plane(1, box.y0 - grow), first + 4, outside });
    } else {
        // The hull touches a slanted side with a corner.
        const float x = std::cos(box.turn);
        const float y = std::sin(box.turn);
        const float reach = grow * (std::fabs(x) + std::fabs(y));
        const float middleX = (box.x0 + box.x1) * 0.5f;
        const float middleY = (box.y0 + box.y1) * 0.5f;
        const float east = middleX * x + middleY * y;
        const float north = middleY * x - middleX * y;
        const float halfX = (box.x1 - box.x0) * 0.5f + reach;
        const float halfY = (box.y1 - box.y0) * 0.5f + reach;
        nodes.push_back({ builder.SlantedPlane(x, y, east + halfX), outside, first + 1 });
        nodes.push_back({ builder.SlantedPlane(x, y, east - halfX), first + 2, outside });
        nodes.push_back({ builder.SlantedPlane(-y, x, north + halfY), outside, first + 3 });
        nodes.push_back({ builder.SlantedPlane(-y, x, north - halfY), first + 4, outside });
    }

    if (box.slopeX == 0.0f && box.slopeY == 0.0f) {
        nodes.push_back({ builder.Plane(2, box.top + lift), outside, inside });
        return first;
    }

    if (box.cut != 0.0f) {
        nodes.push_back({ builder.Plane(2, box.cut + lift), outside, static_cast<int>(nodes.size()) + 1 });
    }

    // The hull touches a slope with a corner of its bottom.
    const float middleX = (box.x0 + box.x1) * 0.5f;
    const float middleY = (box.y0 + box.y1) * 0.5f;
    const float up = 1.0f / std::sqrt(1.0f + box.slopeX * box.slopeX + box.slopeY * box.slopeY);
    const float x = -box.slopeX * up;
    const float y = -box.slopeY * up;
    const float reach = grow * (std::fabs(x) + std::fabs(y)) + lift * up;
    const float dist = middleX * x + middleY * y + box.top * up + reach;
    nodes.push_back({ builder.SlopedPlane(x, y, up, dist), outside, inside });
    return first;
}

// A brush entity: a box from lo to hi. keys are further lines of the entity,
// each as "\"health\" \"20\"\n". With a gap the box is open in the middle, that
// wide along the y axis, and its bounds stay those of the whole. With parts it is
// solid only in those boxes, as a cage is. With a lean its east side is that much farther
// west at the top than at the bottom, as that of a ladder can be.
struct TestPart {
    float lo[3];
    float hi[3];
};

struct TestBrush {
    float lo[3];
    float hi[3];
    std::string className;
    std::string keys;
    float gap = 0.0f;
    std::vector<TestPart> parts = {};
    float lean = 0.0f;
};

// Appends a brush model's box, grown to the sides and up and down by a hull:
// `inside` within it and `outside` around it. Returns the first node.
inline int AddWholeBrush(MapBuilder &builder, std::vector<TestNode> &nodes, const TestBrush &brush, float grow,
    float lift, int inside, int outside) {
    const int first = static_cast<int>(nodes.size());
    for (int axis = 0; axis < 3; axis++) {
        const float margin = axis == 2 ? lift : grow;
        const int node = static_cast<int>(nodes.size());
        int high = 0;
        if (axis == 0 && brush.lean > 0.0f) {
            // Grown to the side only, as in the maps: a standing hull at the foot of the
            // ladder on de_inferno touches it 4.5 units later than its box.
            const float height = brush.hi[2] - brush.lo[2];
            const float length = std::sqrt(height * height + brush.lean * brush.lean);
            const float x = height / length;
            const float z = brush.lean / length;
            high = builder.SlopedPlane(x, 0.0f, z, brush.hi[0] * x + brush.lo[2] * z + grow * x);
        } else {
            high = builder.Plane(axis, brush.hi[axis] + margin);
        }

        nodes.push_back({ high, outside, node + 1 });
        nodes.push_back({ builder.Plane(axis, brush.lo[axis] - margin), axis == 2 ? inside : node + 2, outside });
    }

    return first;
}

// As AddWholeBrush, with the brush's gap or parts.
inline int AddBrush(MapBuilder &builder, std::vector<TestNode> &nodes, const TestBrush &brush, float grow, float lift,
    int inside, int outside) {
    constexpr int WholeNodes = 6;
    if (!brush.parts.empty()) {
        const int first = static_cast<int>(nodes.size());
        for (std::size_t index = 0; index < brush.parts.size(); index++) {
            const TestPart &part = brush.parts[index];
            const TestBrush box { { part.lo[0], part.lo[1], part.lo[2] }, { part.hi[0], part.hi[1], part.hi[2] }, "",
                "" };
            const bool last = index + 1 == brush.parts.size();
            const int next = last ? outside : static_cast<int>(nodes.size()) + WholeNodes;
            AddWholeBrush(builder, nodes, box, grow, lift, inside, next);
        }

        return first;
    }

    if (brush.gap <= 0.0f) {
        return AddWholeBrush(builder, nodes, brush, grow, lift, inside, outside);
    }

    const float middle = (brush.lo[1] + brush.hi[1]) * 0.5f;
    TestBrush south = brush;
    TestBrush north = brush;
    south.hi[1] = middle - brush.gap * 0.5f;
    north.lo[1] = middle + brush.gap * 0.5f;
    const int second = static_cast<int>(nodes.size()) + WholeNodes;
    const int first = AddWholeBrush(builder, nodes, south, grow, lift, inside, second);
    AddWholeBrush(builder, nodes, north, grow, lift, inside, outside);
    return first;
}

// The room without the glass wall, with boxes east of the pillar. brushes
// become the models *1, *2 and so on; extraEntities are appended to the
// entity lump. The room is roomHeight high.
inline std::vector<std::uint8_t> BoxesMap(const std::vector<TestBox> &boxes, const std::vector<TestBrush> &brushes = {},
    const std::string &extraEntities = "", float roomHeight = RoomHeight) {
    MapBuilder builder;
    std::vector<TestNode> nodes;
    std::vector<TestNode> clipNodes;
    constexpr int EastLeaf = 1;
    constexpr int WestLeaf = 2;
    constexpr int RoomNodes = 10;
    constexpr int BoxNodes = 5;
    // A room's boxes follow its ten nodes, each box's outside leading to the
    // next box. A cut takes one node more.
    const auto addBoxes = [&](std::vector<TestNode> &tree, float grow, float lift, int solid, int empty) {
        for (std::size_t index = 0; index < boxes.size(); index++) {
            const int size = BoxNodes + (boxes[index].cut != 0.0f ? 1 : 0);
            const int next = index + 1 < boxes.size() ? static_cast<int>(tree.size()) + size : empty;
            AddBox(builder, tree, boxes[index], grow, lift, solid, next);
        }
    };
    const int east = boxes.empty() ? Leaf(EastLeaf) : RoomNodes;
    const int worldHull0 =
        AddRoom(builder, nodes, RoomHalfWidth, 0.0f, roomHeight, PillarHalfWidth, Leaf(0), east, Leaf(WestLeaf));
    addBoxes(nodes, 0.0f, 0.0f, Leaf(0), Leaf(EastLeaf));

    const float standingWidth = RoomHalfWidth - HullHalfWidth;
    const auto clipRoom = [&](float halfHeight) {
        const int head = static_cast<int>(clipNodes.size());
        const int clipEast = boxes.empty() ? Empty : head + RoomNodes;
        AddRoom(builder, clipNodes, standingWidth, halfHeight, roomHeight - halfHeight,
            PillarHalfWidth + HullHalfWidth, Solid, clipEast, Empty);
        addBoxes(clipNodes, HullHalfWidth, halfHeight, Solid, Empty);
        return head;
    };
    const int worldHull1 = clipRoom(StandingHalfHeight);
    const int worldHull3 = clipRoom(DuckingHalfHeight);

    // The last leaf is the empty space around the brush models.
    constexpr int BrushEmptyLeaf = 3;
    const std::vector<std::uint8_t> visibility = { 0x01, 0x02 };
    const std::vector<std::int32_t> contents = { Solid, Empty, Empty, Empty };
    const std::vector<std::int32_t> visOffsets = { -1, 0, 1, -1 };
    constexpr int VisLeaves = 2;
    std::vector<std::vector<std::int32_t>> heads = { { worldHull0, worldHull1, Empty, worldHull3 } };
    std::vector<std::vector<float>> bounds = {
        { -RoomHalfWidth, -RoomHalfWidth, 0.0f, RoomHalfWidth, RoomHalfWidth, roomHeight },
    };
    std::string entities = "{\n\"classname\" \"worldspawn\"\n}\n"
                           "{\n\"classname\" \"info_player_start\"\n\"origin\" \"-400 0 36\"\n}\n";
    for (const TestBrush &brush : brushes) {
        entities += "{\n\"classname\" \"" + brush.className + "\"\n\"model\" \"*" + std::to_string(heads.size())
            + "\"\n" + brush.keys + "}\n";
        const int hull0 = AddBrush(builder, nodes, brush, 0.0f, 0.0f, Leaf(0), Leaf(BrushEmptyLeaf));
        const int hull1 = AddBrush(builder, clipNodes, brush, HullHalfWidth, StandingHalfHeight, Solid, Empty);
        const int hull3 = AddBrush(builder, clipNodes, brush, HullHalfWidth, DuckingHalfHeight, Solid, Empty);
        heads.push_back({ hull0, hull1, Empty, hull3 });
        bounds.push_back({ brush.lo[0], brush.lo[1], brush.lo[2], brush.hi[0], brush.hi[1], brush.hi[2] });
    }

    entities += extraEntities;
    return builder.Build(nodes, clipNodes, contents, visOffsets, visibility, heads, bounds, VisLeaves, entities);
}

// Two platforms of the boxes map with a gap between them that a player jumps,
// but not in one of the eight directions in which navigation looks for gaps. The
// east one, whose top is that much lower, is too high to be climbed from
// anywhere; a player drops off it. One starts on the west one.
constexpr float WayTurn = 0.523598776f;    // 30 degrees
constexpr float WayTop = 130.0f;
constexpr float WayGap = 70.0f;
constexpr float WestMiddle[2] = { 175.0f, -100.0f };
constexpr float WestHalf[2] = { 70.0f, 80.0f };

// A place on the line through the middle of the gap, so far beyond the edge of
// the west platform, and so far to the left of it.
inline void PlaceAlong(float beyond, float aside, float &x, float &y) {
    const float along = WestHalf[0] + beyond;
    x = WestMiddle[0] + along * std::cos(WayTurn) - aside * std::sin(WayTurn);
    y = WestMiddle[1] + along * std::sin(WayTurn) + aside * std::cos(WayTurn);
}

inline std::vector<TestBox> WayBoxes(float lower = 0.0f, float gap = WayGap) {
    float x = 0.0f;
    float y = 0.0f;
    PlaceAlong(gap + WestHalf[0], 0.0f, x, y);
    return {
        { WestMiddle[0] - WestHalf[0], WestMiddle[1] - WestHalf[1], WestMiddle[0] + WestHalf[0],
            WestMiddle[1] + WestHalf[1], WayTop, WayTurn },
        { x - WestHalf[0], y - WestHalf[1], x + WestHalf[0], y + WestHalf[1], WayTop - lower, WayTurn },
    };
}

// A third platform, to the right of the west one and as far from it, whose gap
// lies in none of the eight directions either. PlaceBeside gives a place on the
// line through the middle of that gap, so far beyond the west one's edge.
constexpr float SideHalf = 70.0f;

inline void PlaceBeside(float beyond, float &x, float &y) {
    PlaceAlong(-WestHalf[0], -WestHalf[1] - beyond, x, y);
}

inline TestBox SideBox() {
    float x = 0.0f;
    float y = 0.0f;
    PlaceBeside(WayGap + SideHalf, x, y);
    return { x - SideHalf, y - SideHalf, x + SideHalf, y + SideHalf, WayTop, WayTurn };
}

inline const std::string WaySpawn = "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"175 -100 166\"\n}\n";

inline std::string Key(const std::string &name, const std::string &value) {
    return "\"" + name + "\" \"" + value + "\"\n";
}

// The room of the lift maps is higher, so there is room to stand on what is up
// there.
constexpr float LiftRoomHeight = 400.0f;
// A platform lift from the floor to a ledge, which has its south side at the
// lift: beside it a button is on the ledge's face, and another one stands on it.
constexpr float LedgeTop = 200.0f;
constexpr float LiftThickness = 8.0f;
constexpr float LiftLow[2] = { 140.0f, -60.0f };
constexpr float LiftHigh[2] = { 250.0f, 60.0f };
// The numbers of cs_siege's buttons.
constexpr float LiftDelay = 2.0f;
constexpr float LiftWait = 1.0f;
constexpr const char *StaysAway = "32";
constexpr const char *AngleUp = "-90 0 0";

inline std::string Text(float value) {
    return std::to_string(value);
}

inline TestBrush Door(const TestPart &box, const std::string &keys) {
    return { { box.lo[0], box.lo[1], box.lo[2] }, { box.hi[0], box.hi[1], box.hi[2] }, "func_door", keys };
}

// A door called lift that goes up so far.
inline TestBrush Lift(const TestPart &box, float travel, const std::string &keys = Key("spawnflags", StaysAway)) {
    const float lip = box.hi[2] - box.lo[2] - travel;
    return Door(box, Key("targetname", "lift") + Key("angles", AngleUp) + Key("speed", "120") + Key("lip", Text(lip))
            + Key("wait", "-1") + keys);
}

inline TestBrush Button(const TestPart &box, const std::string &keys = Key("spawnflags", "1")) {
    return { { box.lo[0], box.lo[1], box.lo[2] }, { box.hi[0], box.hi[1], box.hi[2] }, "func_button",
        Key("target", "lift") + Key("delay", Text(LiftDelay)) + Key("wait", Text(LiftWait)) + keys };
}

inline TestBrush LedgeLift(const std::string &keys = Key("spawnflags", StaysAway)) {
    return Lift({ { LiftLow[0], LiftLow[1], 0.0f }, { LiftHigh[0], LiftHigh[1], LiftThickness } },
        LedgeTop - LiftThickness, keys);
}

inline const TestPart LowButton = { { 246.0f, -94.0f, 40.0f }, { 250.0f, -84.0f, 56.0f } };
inline const TestPart HighButton = { { 310.0f, 84.0f, 240.0f }, { 314.0f, 94.0f, 256.0f } };

// With stairs there is a long way up as well: crouch jumps in a corner, and from
// there in a crouch along two walls of the room.
inline std::vector<std::uint8_t> LedgeMap(std::vector<TestBrush> brushes, bool stairs = false,
    const std::string &extraEntities = "") {
    std::vector<TestBox> boxes = { { LiftHigh[0], -150.0f, 480.0f, 150.0f, LedgeTop } };
    if (stairs) {
        constexpr float Ceiling = LedgeTop + 50.0f;
        boxes.push_back({ 20.0f, 330.0f, 70.0f, 370.0f, 50.0f });
        boxes.push_back({ 20.0f, 370.0f, 70.0f, 410.0f, 100.0f });
        boxes.push_back({ 20.0f, 410.0f, 70.0f, 450.0f, 150.0f });
        boxes.push_back({ 20.0f, 450.0f, 480.0f, 510.0f, LedgeTop });
        boxes.push_back({ 430.0f, 150.0f, 480.0f, 450.0f, LedgeTop });
        // Rails, so nobody cuts the corner.
        boxes.push_back({ 100.0f, 442.0f, 422.0f, 450.0f, LiftRoomHeight });
        boxes.push_back({ 422.0f, 150.0f, 430.0f, 450.0f, LiftRoomHeight });
        brushes.push_back({ { 100.0f, 440.0f, Ceiling }, { 490.0f, 512.0f, LiftRoomHeight }, "func_wall", "" });
        brushes.push_back({ { 420.0f, 160.0f, Ceiling }, { 490.0f, 440.0f, LiftRoomHeight }, "func_wall", "" });
    }

    return BoxesMap(boxes, brushes, extraEntities, LiftRoomHeight);
}

inline std::vector<std::uint8_t> TwoButtonMap(bool stairs = false) {
    return LedgeMap({ LedgeLift(), Button(LowButton), Button(HighButton) }, stairs);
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
