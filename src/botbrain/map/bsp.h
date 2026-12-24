#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "vec3.h"

namespace cse::botbrain {

// Collision hulls of a GoldSrc map, by the engine's hull numbers.
enum class Hull : int {
    Point = 0,      // lines of sight and point probes
    Standing = 1,   // a standing player, (-16 -16 -36) to (16 16 36) around the origin
    Large = 2,
    Ducking = 3,    // a ducking player, (-16 -16 -18) to (16 16 18)
};

// What a trace collides with besides the world.
enum class TraceMask {
    // Solid brush entities as they spawn: walls, breakables, doors (closed).
    Movement,
    // Only brush entities drawn opaque; glass, grates and additive brushes
    // are seen through.
    Vision,
    // As Movement, with doors open: where players can go in a round.
    Navigation,
    // As Navigation, with everything a player's weapon could break gone.
    Broken,
};

// One brush model to trace as well as the mask's, moved by offset from where
// the map drew it.
struct ExtraBrush {
    int model = 0;
    Vec3 offset;
};

// A brush entity a player's weapon can break.
struct Breakable {
    int model = 0;
    // Its bounds in the world.
    Vec3 mins;
    Vec3 maxs;
    float health = 0.0f;
    // It hurts who is near when it breaks.
    bool explodes = false;
};

// BSP leaf contents values.
constexpr int ContentsEmpty = -1;
constexpr int ContentsSolid = -2;

struct TraceResult {
    float fraction = 1.0f;   // part of the line travelled before the impact
    Vec3 end;
    Vec3 normal;             // impact plane normal; zero without an impact
    bool startSolid = false;
    bool allSolid = false;
};

// One entity of the map's entity lump.
struct BspEntity {
    std::vector<std::pair<std::string, std::string>> keys;

    // Value of the first key of this name, or null.
    const std::string *Find(const char *key) const;
    std::string ClassName() const;
    // Inline brush model number from a "*N" model key, or -1.
    int BrushModel() const;
    // The "origin" key, or zero.
    Vec3 Origin() const;
};

// The map CRC the engine checks clients against and demos record: CRC-32 over
// every lump but the entities, without the final inversion, so maps that
// differ only in their entities share it. False when the file is not a valid
// version 30 BSP.
bool MapCrc(const std::uint8_t *data, std::size_t size, std::uint32_t &crc, std::string &error);

// Collision and visibility data of a version 30 (GoldSrc) BSP file. The file is
// untrusted: Load validates every index the queries follow and rejects node
// graphs with cycles or paths too deep to recurse.
class Bsp {
public:
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);

    // Moves the hull's origin from start towards end through the world and the
    // brush entities the mask selects, like the engine's player traces. extra
    // collides whether or not the mask selects it; a model the map does not
    // have is ignored.
    TraceResult Trace(const Vec3 &start, const Vec3 &end, Hull hull, TraceMask mask,
        const ExtraBrush *extra = nullptr) const;

    // True when nothing the mask selects blocks the line between the points.
    bool LineOfSight(const Vec3 &from, const Vec3 &to) const;

    // World contents at a point.
    int PointContents(const Vec3 &point) const;

    // Where on the vertical line through x, y between zLow and zHigh the
    // hull's origin is clear of the world and of the brush entities the mask
    // selects, and of extra as in Trace: the clear intervals of z, from low to
    // high. A hull resting on ground has its origin at the bottom of an interval.
    std::vector<std::pair<float, float>> ClearSpans(float x, float y, float zLow, float zHigh, Hull hull,
        TraceMask mask, const ExtraBrush *extra = nullptr) const;

    // Whether the server would send an entity with this bounding box to a
    // client viewing from viewOrigin: any leaf of the box is in the potentially
    // visible set of the leaves near the view origin.
    bool PotentiallyVisible(const Vec3 &viewOrigin, const Vec3 &mins, const Vec3 &maxs) const;

    const std::vector<BspEntity> &Entities() const {
        return m_entities;
    }

    // What players can break, in ascending model order. Breakables only a
    // trigger breaks, those of unbreakable glass and those past the limits of
    // what navigation looks at are not among them.
    const std::vector<Breakable> &Breakables() const {
        return m_breakables;
    }

    // Bounds of an inline brush model; false for an unknown model number.
    bool ModelBounds(int model, Vec3 &mins, Vec3 &maxs) const;

    Vec3 WorldMins() const {
        return m_models.empty() ? Vec3() : m_models[0].mins;
    }

    Vec3 WorldMaxs() const {
        return m_models.empty() ? Vec3() : m_models[0].maxs;
    }

private:
    struct Plane {
        Vec3 normal;
        float dist = 0.0f;
        int type = 0;   // 0..2: axial along x, y or z
    };

    // A clip hull node. A child of zero or more is a node index; a negative
    // child is the contents on that side.
    struct ClipNode {
        int plane = 0;
        int children[2] = {};
    };

    // A rendering node. A negative child is the leaf -1 - child.
    struct Node {
        int plane = 0;
        int children[2] = {};
    };

    struct Leaf {
        int contents = 0;
        int visOffset = -1;
    };

    struct Model {
        Vec3 mins;
        Vec3 maxs;
        int headNodes[4] = {};
    };

    // A brush entity included in traces, with the mask bits it blocks.
    struct SolidBrush {
        int model = 0;
        Vec3 origin;
        // In the world.
        Vec3 mins;
        Vec3 maxs;
        bool blocksVision = false;
        // A door: it opens for players, so navigation passes it.
        bool opens = false;
        // One of Breakables().
        bool breaks = false;
    };

    struct HullTrace;

    bool LoadEntities(const std::uint8_t *data, std::size_t size, std::string &error);
    void ClassifyBrushes();
    // Orders the breakables found and leaves out those past the limits.
    void LimitBreakables();

    const std::vector<ClipNode> &HullNodes(Hull hull) const;
    int HullContents(const std::vector<ClipNode> &nodes, int node, const Vec3 &point) const;
    void ColumnSpans(const std::vector<ClipNode> &nodes, int node, float x, float y, float z0, float z1,
        bool solid, std::vector<std::pair<float, float>> &spans) const;
    bool Selected(const SolidBrush &brush, TraceMask mask) const;
    bool RecursiveHullCheck(HullTrace &trace, int node, float p1f, float p2f, const Vec3 &p1, const Vec3 &p2) const;
    TraceResult TraceModel(int model, const Vec3 &origin, const Vec3 &start, const Vec3 &end, Hull hull) const;
    void Place(int model, const Vec3 &origin, SolidBrush &brush) const;
    // Where extra is, or false when the map does not have its model.
    bool PlaceExtra(const ExtraBrush *extra, SolidBrush &brush) const;

    int LeafAt(const Vec3 &point) const;
    void AddLeafVisibility(int leaf, std::vector<std::uint8_t> &visible) const;
    void AddFatVisibility(int node, const Vec3 &origin, std::vector<std::uint8_t> &visible) const;
    bool BoxTouchesVisible(int node, const Vec3 &mins, const Vec3 &maxs, const std::vector<std::uint8_t> &visible) const;

    std::vector<Plane> m_planes;
    std::vector<ClipNode> m_clipNodes;   // hulls 1..3 of every model
    std::vector<ClipNode> m_hull0;       // rendering nodes as a clip hull, like Mod_MakeHull0
    std::vector<Node> m_nodes;
    std::vector<Leaf> m_leaves;
    std::vector<Model> m_models;
    std::vector<std::uint8_t> m_visibility;
    std::vector<BspEntity> m_entities;
    std::vector<SolidBrush> m_brushes;
    std::vector<Breakable> m_breakables;
    // By model: the origin of the first entity that uses it.
    std::vector<Vec3> m_modelOrigins;
    std::size_t m_visRowBytes = 0;
};

} // namespace cse::botbrain
