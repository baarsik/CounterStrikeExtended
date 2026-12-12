#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "vec3.h"

namespace cse::botbrain {

class Bsp;

// A spot the mesh's generator found where a player is in cover, ZBot's
// hiding spot, with its flags (NavSpotInCover and the sniper flags).
struct NavSpot {
    Vec3 position;
    std::uint8_t flags = 0;
};

constexpr std::uint8_t NavSpotInCover = 0x01;
constexpr std::uint8_t NavSpotGoodSniper = 0x02;
constexpr std::uint8_t NavSpotIdealSniper = 0x04;

struct NavArea {
    std::uint32_t id = 0;
    std::uint8_t attributes = 0;
    Vec3 lo;    // north-west corner; lo.z is its height
    Vec3 hi;    // south-east corner; hi.z is its height
    float northEastZ = 0.0f;
    float southWestZ = 0.0f;
    Vec3 center;
    // Areas reachable from this one by walking, dropping or a ladder.
    std::vector<int> successors;
    std::vector<NavSpot> spots;

    // Ground height at x, y, interpolated between the corners like ZBot.
    float GroundZ(float x, float y) const;
};

// A ZBot navigation mesh (".nav", versions 1 to 5) with the ladder links ZBot
// builds from the map. The file is untrusted and fully validated.
class NavMesh {
public:
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);

    // Links the areas at the bottom and top of every func_ladder both ways,
    // as ZBot does when it loads a map.
    void AddLadders(const Bsp &bsp);

    // Size of the BSP file the mesh was generated for, 0 for old versions.
    std::uint32_t BspSize() const {
        return m_bspSize;
    }

    const std::vector<NavArea> &Areas() const {
        return m_areas;
    }

    // The area a player standing at position is on: the highest area under
    // the position within ZBot's step-down limit, or -1.
    int AreaAt(const Vec3 &position) const;

    // The area whose ground is closest to position, or -1 for an empty mesh.
    int NearestArea(const Vec3 &position) const;

private:
    void BuildGrid();
    template <typename Visit>
    void ForCells(float loX, float loY, float hiX, float hiY, Visit visit) const;

    std::vector<NavArea> m_areas;
    std::uint32_t m_bspSize = 0;

    // Area lookup grid, like ZBot's CNavAreaGrid.
    float m_gridX = 0.0f;
    float m_gridY = 0.0f;
    int m_gridWidth = 0;
    int m_gridHeight = 0;
    std::vector<std::vector<int>> m_cells;
};

// Shortest walking distances from every area to a goal, following the mesh's
// one-way links. Distances are between area centres, in world units.
class PathField {
public:
    static constexpr float Unreachable = std::numeric_limits<float>::infinity();

    void Build(const NavMesh &mesh, const std::vector<int> &goalAreas);

    bool Empty() const {
        return m_distance.empty();
    }

    float Distance(int area) const;

    // The successor of area on a shortest path to the goal; -1 at the goal or
    // when the goal cannot be reached.
    int NextArea(const NavMesh &mesh, int area) const;

private:
    std::vector<float> m_distance;
};

} // namespace cse::botbrain
