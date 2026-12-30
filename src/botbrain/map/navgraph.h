#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "map/brushes.h"
#include "map/bsp.h"
#include "map/hops.h"
#include "map/ladders.h"
#include "map/movement.h"
#include "map/movers.h"
#include "map/ways.h"
#include "vec3.h"

namespace cse::botbrain {

// How a navigation link is crossed.
enum class NavMove : std::uint8_t {
    Walk = 0,      // walking, stepping up or down a step, on slopes
    Crouch,        // walking ducked, where standing does not fit
    Drop,          // walking off a ledge and falling
    Jump,          // a standing jump onto something higher
    CrouchJump,    // a jump, ducking at the top to lift the feet
    Gap,           // a running jump across a gap
    Ladder,        // climbing a ladder, up or down
    Way,           // a move learned from players
    Ride,          // by lift, from beside one of its stops to beside the other
    Teleport,      // into a trigger that puts the player somewhere else
};

constexpr int NavMoveCount = 10;

// Whether a move is a hop: a jump onto something higher.
constexpr bool IsHop(NavMove move) {
    return move == NavMove::Jump || move == NavMove::CrouchJump;
}

// "walk", "crouch", "drop", "jump", "crouchjump", "gap", "ladder", "way",
// "ride" or "teleport" by the move's number, "unknown" for any other.
const char *MoveName(NavMove move);

// Area flags.
enum NavFlag : std::uint8_t {
    NavCrouchOnly = 1u << 0,   // standing does not fit
    NavWater = 1u << 1,        // the feet are in water
    NavHazard = 1u << 2,       // slime, lava or a trigger_hurt
    NavConditional = 1u << 3,  // no spawn reaches it without breaking something, a learned way or a ride
    NavUnderMover = 1u << 4,   // a pit under a lift
};

// What can be closed: a link, by its area and its place among the area's
// links, or a brush model, when area is BrushArea and link its number. None
// when link is negative. Keys hold for one build of a graph.
constexpr int BrushArea = -1;
struct NavKey {
    int area = BrushArea;
    int link = -1;
};

constexpr bool operator==(const NavKey &left, const NavKey &right) {
    return left.area == right.area && left.link == right.link;
}

constexpr bool operator<(const NavKey &left, const NavKey &right) {
    return left.area != right.area ? left.area < right.area : left.link < right.link;
}

// Something that opens only seconds from now; infinite: not in this plan.
struct NavDelay {
    NavKey key;
    float seconds = 0.0f;
};

// Adds a delay in key order. Of two for one key the longer stays.
void AddDelay(std::vector<NavDelay> &delays, const NavKey &key, float seconds);

// What a search takes into account besides the graph.
struct NavQuery {
    // How the map's brushes are; null when nothing is known, as if all were
    // whole and nothing could break them.
    const NavBrushes *brushes = nullptr;
    // Ascending by key, no duplicates (AddDelay).
    std::vector<NavDelay> delays;
};

// The most brushes that can stand in the way of one link.
constexpr int MaxLinkBrushes = 2;
// Brush models, ascending, 0 for none.
using NavModels = std::array<int, MaxLinkBrushes>;

// Bots break what a player would bother to: nothing with more health, which
// takes a knife over five seconds.
constexpr float MaxBreakHealth = 200.0f;
// The health a knife's slashes take in a second, the slowest way to break
// something: 15 every 0.4 s.
constexpr float SlashHealthPerSecond = 37.5f;

// What a search counts for breaking a brush of this health, in seconds:
// turning to it, slashing it, and the price of being heard.
float BreakCost(float health);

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
    // positions on it; Teleport: both the middle of the trigger; other moves:
    // both from.
    Vec3 edgeA;
    Vec3 edgeB;
    // What stands in the way while it is whole.
    NavModels breaks {};
    // Ladder, Way and Ride: which of the graph's Ladders(), Ways() or Movers()
    // it is.
    int record = -1;
    // Way and Ride: how long it takes from a stand at from, for a ride with the
    // mover waiting there. Jump and CrouchJump, if simulated players tried it: how
    // long that took, and what those that missed cost; 0 for one not tried.
    float seconds = 0.0f;
    // Way: the slowest top speed that crosses it, and whether it needs the jump
    // it was checked with.
    float minSpeed = 0.0f;
    bool jumps = false;
    // Ride: the mover's stop it starts from.
    std::uint8_t stop = 0;
    // Jump and CrouchJump: where the player begins it.
    HopStart hopStart = HopStart::RunUp;
};

// What a hop that no simulated player lands costs, in seconds: as much as a move
// stays closed to a bot that failed it.
constexpr float HopUnfitSeconds = 20.0f;

// What trying the hops of one map may take, in frames of simulated players: twice
// what the greediest map at hand does.
constexpr int HopFrameBudget = 240000;

// What became of the hops that were tried: how many landed from every start, from
// some and from none, and of the last how many the graph left out.
struct NavHopCounts {
    int always = 0;
    int sometimes = 0;
    int never = 0;
    int erased = 0;
    int frames = 0;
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
    // The breakable its ground is part of, 0 for none, and those that must be
    // gone for the ground to be there.
    int support = 0;
    NavModels needs {};
    // The mover that comes down to it or stands on it, by its place in the
    // graph's Movers(), or -1.
    int under = -1;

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
    // It breaks what stands in its way.
    bool breaks = false;
    // It takes learned ways.
    bool ways = false;
    // It takes lifts.
    bool rides = false;
    // Hostages follow it, which cannot take every way.
    bool escorts = false;

    // A player's ability under the given movement variables.
    static NavAbility From(const MovementParams &params);

    // How high a jump lifts the feet, frame by frame as the engine moves.
    float JumpRise() const;
    // How long from takeoff until the feet are drop units below where they
    // started (negative: above), falling; a negative result if never.
    float AirSeconds(float drop) const;
};

// One step of a path: the area entered, how, the link's ends, for walks the
// boundary crossed, the link taken, and of what stands in its way what was not
// gone when the path was planned.
struct NavStep {
    int area = -1;
    NavMove move = NavMove::Walk;
    Vec3 from;
    Vec3 to;
    Vec3 edgeA;
    Vec3 edgeB;
    NavKey key;
    NavModels breaks {};
};

// A point a smoothed path passes, and how it is reached from the one
// before: Walk along the ground (ducked where an area is crouch only), or the
// special move of the link key names, whose takeoff is the point before. With
// breaks it is an obstacle, which key names for walks too: the player has to
// break those before it gets from the point before to this one.
struct NavWaypoint {
    Vec3 point;
    NavMove move = NavMove::Walk;
    NavKey key;
    NavModels breaks {};
};

// What stops a straight walk.
enum class WalkStop {
    Nothing,
    Wall,
    Ledge,    // it would fall off, or down a slope too steep to stand on
};

// Walks a player's body, standing or ducked, from feet straight toward a place, up and down
// steps and slopes, as far as it comes and no farther than most units; end is where its feet
// are then. What players can break is a wall too, unless brushes tells that it is gone.
WalkStop WalkStraight(const Bsp &map, const Vec3 &feet, const Vec3 &place, float most, Hull body, Vec3 &end,
    const NavBrushes *brushes = nullptr);

// Whether nothing stops a ducked one.
bool WalksStraight(const Bsp &map, const Vec3 &feet, const Vec3 &place, float most, Vec3 &end,
    const NavBrushes *brushes = nullptr);

// Whether a player at feet walks straight to a place on the ground.
bool IsWalkClear(const Bsp &map, const Vec3 &feet, const Vec3 &place, const NavBrushes *brushes = nullptr);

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
    // Learned ways to add. Those a simulated player does not cross on the map,
    // or that begin or end on no ground of the graph, are left out.
    std::vector<NavWay> ways;
    // Keeps the ground no spawn reaches.
    bool keepUnreached = false;
    // Hops left when so many frames are spent are not tried; 0 tries none.
    int hopFrameBudget = HopFrameBudget;
};

// Navigation generated from a map's collision hulls alone: where a player
// can stand (standing or ducked), and every way between such places a player
// can take: walking, steps, drops, jumps, crouch jumps, gaps and ladders, lifts
// and teleports, and the moves learned from players that it is given. Ground
// samples merge into rectangular areas on one plane. Simulated players try the
// jumps onto something higher: between two areas the graph takes the one that most
// of them land, says what their misses cost, and leaves out what nobody lands where
// there is another way.
//
// The graph holds both states of what players can break: the ground on top of
// a crate and the floor beneath it, and the ways through a grate, which name
// what stands in them. Which of them is there, NavBrushes tells, and where the
// lifts are.
class NavGraph {
public:
    // Generates the graph for map. Doors count as open.
    void Build(const Bsp &map, const NavBuildParams &params);

    const std::vector<NavNode> &Areas() const {
        return m_areas;
    }

    // What players can break, in ascending model order, as the map has it.
    const std::vector<Breakable> &Breakables() const {
        return m_breakables;
    }

    // The map's ladders, in the order of its entities.
    const std::vector<LadderShape> &Ladders() const {
        return m_ladders;
    }

    // The learned ways the graph has links for.
    const std::vector<WayPlan> &Ways() const {
        return m_ways;
    }

    // The lifts that bots ride or keep from under, in the order of the map's
    // entities.
    const std::vector<NavMover> &Movers() const {
        return m_movers;
    }

    // Whether a player in one area keeps out of another for the lift over it.
    bool KeepsFrom(const NavNode &node, const NavNode &target, const NavBrushes *brushes) const;

    // Whether a link takes players further in no time: a straight line to the
    // goal then says nothing of the least time to it.
    bool HasTeleports() const {
        return m_hasTeleports;
    }

    // How the tries of the last build went.
    const NavHopCounts &HopCounts() const {
        return m_hopCounts;
    }

    // A checksum of the areas and of all links but those of learned ways.
    std::uint32_t Id() const;

    // Adds a learned way that takes this long as a link, after the build. False
    // when it begins or ends on no ground of the graph, or both in one area.
    bool AddWay(const WayPlan &plan, float seconds);

    // Takes the way last added out again; there must be one.
    void RemoveLastWay();

    // The breakable that is this brush model, or null.
    const Breakable *FindBreakable(int model) const;

    // The brushes as a round begins: the breakables whole, and breakable at the
    // map's health, and the movers at their first stops.
    NavBrushes WholeBrushes() const;

    // The area a player's feet stand on: the highest area whose ground is
    // at most a step above the feet and less than a player's height below,
    // or -1. Only ground that is there counts: without brushes, all of the map
    // is whole.
    int AreaAt(const Vec3 &feet, const NavBrushes *brushes = nullptr) const;

    // The area under feet, or the nearest one by its centre within
    // maxDistance; -1 if none. NavConditional ground counts only within a step
    // of the feet or where something broke, so a place beside a sealed room
    // does not move into it.
    int NearestArea(const Vec3 &feet, float maxDistance, const NavBrushes *brushes = nullptr) const;

    // BreakCost for a brush as it is now; infinite for one that bots do not
    // break: nothing is known of it, a player cannot, it has too much health,
    // or it explodes.
    float BreakSeconds(int model, const NavBrushes *brushes) const;

    // Whether a player with ability can take link. What stands in its way is
    // for the search to say.
    static bool Allows(const NavLink &link, const NavAbility &ability);

    // How many seconds link takes from its start to its end.
    static float LinkSeconds(const NavLink &link, const NavAbility &ability);

    // LinkSeconds of one of node's links, with what a ducked player loses at
    // the edge of a drop, which depends on node. The searches count this.
    static float LinkSecondsFrom(const NavNode &node, const NavLink &link, const NavAbility &ability);

    // How long after a jump a player's legs get it up the hop link, and how long it
    // flies over the jump link; 0 for other links.
    static float RestSeconds(const NavLink &link, const NavAbility &ability);
    static float FlightSeconds(const NavLink &link, const NavAbility &ability);

    // How long a player that jumped over the link into waits before the hop next for
    // legs that get it up there, besides the flight and the walk between the two; 0
    // for any other links. FindPath counts this too.
    static float RestSeconds(const NavLink &into, const NavLink &next, const NavAbility &ability);

    // What FindPath adds for a link that hostages cannot follow a player over: they
    // walk, climb steps and get onto ledges under 40 units. A price and not a ban, as
    // the player goes there alone where there is no other way.
    static float EscortSeconds(const NavLink &link, const NavAbility &ability);

    // FindPath looks for the areas a path starts and ends in this far around.
    static constexpr float EndReach = 64.0f;
    // The speed FindPath estimates the rest of a way with: no move covers
    // ground faster than a run at this.
    static constexpr float FastestSpeed = 1000.0f;

    // The quickest path for ability from feet to goal, as the areas entered
    // after the first; false when there is none. The path's last step is
    // in goal's area. A link query delays is left no sooner than it opens,
    // which costs nothing where the path comes to it later than that; one
    // with an infinite delay is left out. Delays for keys the graph does not
    // have, and negative ones, count for nothing. What stands in a link's way
    // costs BreakSeconds once, and its delay counts as the link's; a player
    // that breaks nothing does not take the link before all of it is gone. A ride
    // costs RideWait too, and its mover's delay counts as the link's. Nobody is
    // led into a pit under a mover, nor onto the ground one comes down to while it
    // is known to be away. A jump right after another is left no sooner than the
    // player's legs are rested enough for it, and a link that hostages cannot take
    // costs a player they follow EscortSeconds too.
    bool FindPath(const Vec3 &start, const Vec3 &goal, const NavAbility &ability, std::vector<NavStep> &path,
        const NavQuery &query = {}) const;

    // The path from start to goal pulled tight: the fewest points on the
    // ground between which a straight walk stays on the path's areas, with
    // each special move's takeoff and landing kept, and the ends of the first
    // link in whose way each brush stands. The first point is start and the
    // last goal. With map no walk between two points runs into the corner of a
    // wall, unless every way the path has does; brushes as in WalksStraight.
    static void Smooth(const Vec3 &start, const Vec3 &goal, const std::vector<NavStep> &path,
        std::vector<NavWaypoint> &points, const Bsp *map = nullptr, const NavBrushes *brushes = nullptr);

    // Seconds to the goal area from every area for ability, by the links
    // that lead there (infinite where they do not) with nothing broken and no
    // lift taken, and without rests between jumps.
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

    // Drops the areas that are not in reached, with the links to them.
    void DropGround(const std::vector<std::uint8_t> &reached);
    // Drops the hops nobody landed where ability has another way: from what the
    // spawns reach without them, to what reaches a spawn without them.
    void DropHops(const std::vector<int> &spawns, const NavAbility &ability);
    void AddLearned(const Bsp &map, const NavBuildParams &params);
    // What a learned way costs at least: more than a hop between the same areas where it
    // runs up in the way of another one, else nothing.
    float LeastWaySeconds(const NavBuildParams &params, const WayPlan &plan) const;
    // The area whose ground is nearest a place, within a step above or below it,
    // in its column or else in one beside it; -1 for none. Ground that is only
    // there with something broken does not count.
    int AreaNear(const Vec3 &feet) const;
    void KeepConditional(std::vector<std::uint8_t> &reached, const NavAbility &ability);
    // Links the ground beside the stops of the movers that players can ride.
    void AddRides();
    int ColumnAt(float x, float y) const;
    // Whether an area's ground is there now.
    bool Exists(int area, const NavBrushes *brushes) const;
    // The sample AreaAt finds, or null.
    const Sample *SampleAt(const Vec3 &feet, const NavBrushes *brushes) const;
    float SecondsToBreak(const NavLink &link, const NavLink *into, const NavAbility &ability, const NavQuery &query,
        float &opens) const;

    std::vector<NavNode> m_areas;
    std::vector<Breakable> m_breakables;
    std::vector<LadderShape> m_ladders;
    std::vector<WayPlan> m_ways;
    std::vector<NavMover> m_movers;
    // With teleports no distance tells how long a way takes at least.
    bool m_hasTeleports = false;
    float m_originX = 0.0f;
    float m_originY = 0.0f;
    float m_cellSize = 16.0f;
    int m_width = 0;
    int m_height = 0;
    std::vector<Column> m_columns;
    std::vector<Sample> m_samples;
    std::size_t m_cellCount = 0;
    NavHopCounts m_hopCounts;
};

} // namespace cse::botbrain
