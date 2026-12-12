#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "map/movement.h"
#include "vec3.h"

namespace cse::botbrain {

class Bsp;

// How a navigation link is crossed.
enum class NavMove : std::uint8_t {
    Walk = 0,      // walking, stepping up or down a step, on slopes
    Crouch,        // walking ducked, where standing does not fit
    Drop,          // walking off a ledge and falling
    Jump,          // a standing jump onto something higher
    CrouchJump,    // a jump, ducking at the top to lift the feet
    Gap,           // a running jump across a gap
    Ladder,        // climbing a ladder, up or down
};

constexpr int NavMoveCount = 7;

// Area flags.
enum NavFlag : std::uint8_t {
    NavCrouchOnly = 1u << 0,   // standing does not fit
    NavWater = 1u << 1,        // the feet are in water
    NavHazard = 1u << 2,       // slime, lava or a trigger_hurt
};

// A way from one area to another. Links keep what they ask of a player,
// not whether a player can: a jump records how high the feet must rise, a gap
// how far and how much lower the landing is, so the same graph serves any
// gravity, jump height and running speed (NavAbility).
struct NavLink {
    int target = -1;
    NavMove move = NavMove::Walk;
    Vec3 from;            // feet where the move starts
    Vec3 to;              // feet where it ends
    float rise = 0.0f;    // how much higher the feet end (Jump, CrouchJump, Ladder up)
    float fall = 0.0f;    // how much lower the feet end (Drop, Gap, Ladder down)
    // Gap: the horizontal distance the origin must cover in the air.
    float span = 0.0f;
    // Clear room above the takeoff: a jump or gap arc must stay under it.
    float headroom = 0.0f;
    // Walk and Crouch: the ends of the stretch of boundary crossed, as feet
    // positions on it; other moves: both from.
    Vec3 edgeA;
    Vec3 edgeB;
};

// A rectangle of ground on one plane: z = baseZ + slopeX (x - lo.x) +
// slopeY (y - lo.y) between lo and hi.
struct NavNode {
    Vec3 lo;
    Vec3 hi;
    float baseZ = 0.0f;
    float slopeX = 0.0f;
    float slopeY = 0.0f;
    Vec3 center;          // feet at the middle
    std::uint8_t flags = 0;
    std::vector<NavLink> links;

    float GroundZ(float x, float y) const {
        return baseZ + slopeX * (x - lo.x) + slopeY * (y - lo.y);
    }
};

// What a player can do now, from the server's movement variables and its
// own state.
struct NavAbility {
    float gravity = 800.0f;
    // Upward speed of its jump: lower while jump stamina lasts.
    float jumpSpeed = 268.328157f;
    // The horizontal speed it can take off at: its maxspeed, or more for a
    // player that strafes and bunnyhops into a jump.
    float runSpeed = 250.0f;
    float walkSpeed = 250.0f;
    // How far it may fall: the safe fall height, or more if it would take
    // the damage.
    float maxFall = 210.25f;
    bool crouchJump = true;
    bool ladders = true;

    // A player's ability under the given movement variables.
    static NavAbility From(const MovementParams &params);

    // How high a jump lifts the feet, frame by frame as the engine moves.
    float JumpRise() const;
    // How long from takeoff until the feet are drop units below where they
    // started (negative: above), falling; a negative result if never.
    float AirSeconds(float drop) const;
};

// One step of a path: the area entered, how, the link's ends, and for walks
// the boundary crossed.
struct NavStep {
    int area = -1;
    NavMove move = NavMove::Walk;
    Vec3 from;
    Vec3 to;
    Vec3 edgeA;
    Vec3 edgeB;
};

// A point a smoothed path passes, and how it is reached from the one
// before: Walk along the ground (ducked where an area is crouch only), or the
// special move of a link, whose takeoff is the point before.
struct NavWaypoint {
    Vec3 point;
    NavMove move = NavMove::Walk;
};

// How the graph is generated.
struct NavBuildParams {
    // Spacing of the ground samples; a player's origin is sampled at each.
    float cellSize = 16.0f;
    // The highest climb and the farthest drop a link may ask for.
    float maxRise = 120.0f;
    float maxDrop = 1024.0f;
    // The longest gap a running jump may cross, and the fastest run-up
    // tried for one.
    float maxGap = 384.0f;
    float maxGapSpeed = 384.0f;
    // The longest side of an area, in cells.
    int maxAreaCells = 16;
    // Movement for checking gaps and for link costs.
    MovementParams movement;
};

// Navigation generated from a map's collision hulls alone: where a player
// can stand (standing or ducked), and every way between such places a player
// can take: walking, steps, drops, jumps, crouch jumps, gaps and ladders.
// Ground samples merge into rectangular areas on one plane.
class NavGraph {
public:
    // Generates the graph for map. Doors count as open.
    void Build(const Bsp &map, const NavBuildParams &params);

    const std::vector<NavNode> &Areas() const {
        return m_areas;
    }

    // The area a player's feet stand on: the highest area whose ground is
    // at most a step above the feet and less than a player's height below,
    // or -1.
    int AreaAt(const Vec3 &feet) const;

    // The area under feet, or the nearest one by its centre within
    // maxDistance; -1 if none.
    int NearestArea(const Vec3 &feet, float maxDistance) const;

    // Whether a player with ability can take link.
    static bool Allows(const NavLink &link, const NavAbility &ability);

    // How many seconds link takes from its start to its end.
    static float LinkSeconds(const NavLink &link, const NavAbility &ability);

    // The quickest path for ability from feet to goal, as the areas entered
    // after the first; false when there is none. The path's last step is
    // in goal's area. Special moves (not walking) that start and end at one
    // of avoid's pairs of feet positions are left out.
    bool FindPath(const Vec3 &start, const Vec3 &goal, const NavAbility &ability, std::vector<NavStep> &path,
        const std::vector<std::pair<Vec3, Vec3>> &avoid = {}) const;

    // The path from start to goal pulled tight: the fewest points on the
    // ground between which a straight walk stays on the path's areas, with
    // each special move's takeoff and landing kept. The first point is start
    // and the last goal.
    static void Smooth(const Vec3 &start, const Vec3 &goal, const std::vector<NavStep> &path,
        std::vector<NavWaypoint> &points);

    // Seconds to the goal area from every area for ability, by the links
    // that lead there (infinite where they do not).
    void TimesTo(int goalArea, const NavAbility &ability, std::vector<float> &seconds) const;

    std::size_t CellCount() const {
        return m_cellCount;
    }

private:
    struct Column {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };

    struct Sample {
        float feetZ = 0.0f;
        int area = -1;
    };

    int ColumnAt(float x, float y) const;

    std::vector<NavNode> m_areas;
    float m_originX = 0.0f;
    float m_originY = 0.0f;
    float m_cellSize = 16.0f;
    int m_width = 0;
    int m_height = 0;
    std::vector<Column> m_columns;
    std::vector<Sample> m_samples;
    std::size_t m_cellCount = 0;
};

} // namespace cse::botbrain
