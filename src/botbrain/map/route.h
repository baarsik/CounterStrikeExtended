#pragma once

#include <cstddef>
#include <limits>
#include <vector>

#include "map/navgraph.h"
#include "vec3.h"

namespace cse::botbrain {

// Where a bot is and how it moves, each time its route is updated.
struct RouteInput {
    Vec3 feet;
    Vec3 velocity;
    bool onGround = false;
    bool onLadder = false;
    float time = 0.0f;
    // How far along the route the goal for the policy lies.
    float reach = 0.0f;
    MovementParams movement;
};

// What the route asks of the bot.
struct RouteOutput {
    bool hasPath = false;
    // The point reach along the route from the bot, or its end.
    Vec3 goal;
    // How far the route still runs, along it; negative without one.
    float remaining = -1.0f;
    // Toward the next point of the route (degrees), with a path.
    float pathYaw = 0.0f;
    // While a special move is under way, the route moves the bot: toward
    // moveYaw (degrees) at moveSpeed, with jump and duck.
    bool steering = false;
    float moveYaw = 0.0f;
    float moveSpeed = 0.0f;
    bool jump = false;
    // Duck: in a crouch jump's arc, and where standing does not fit, steering
    // or not.
    bool duck = false;
    // Climbing a ladder, the route also aims the view (degrees).
    bool aims = false;
    float pitch = 0.0f;
    float yaw = 0.0f;
};

// A bot's way to a goal over a NavGraph: planned for how the bot can move,
// pulled tight, and replanned when the goal moves or the bot strays. Walking
// is left to the bot, which is given a goal ahead on the route; jumps, crouch
// jumps, gaps, drops and ladders the route steers through itself, from
// their takeoff to their landing.
class Route {
public:
    void SetGoal(const Vec3 &goal);
    void Clear();

    bool HasGoal() const {
        return m_hasGoal;
    }

    void Update(const NavGraph &graph, const RouteInput &input, RouteOutput &output);

    const std::vector<NavWaypoint> &Points() const {
        return m_points;
    }

    // The point of Points() the bot heads for; Points().size() past the end.
    std::size_t Next() const {
        return m_next;
    }

private:
    void Plan(const NavGraph &graph, const RouteInput &input);
    void Advance(const RouteInput &input);
    void Steer(const RouteInput &input, RouteOutput &output);

    bool m_hasGoal = false;
    Vec3 m_goal;
    Vec3 m_plannedGoal;
    std::vector<NavWaypoint> m_points;
    // The point the bot heads for: m_points[m_next], reached from the one before.
    std::size_t m_next = 0;
    // When the route was last planned; long ago before the first time.
    float m_plannedAt = std::numeric_limits<float>::lowest();
    // A special move under way, and since when.
    bool m_special = false;
    float m_specialSince = 0.0f;
    bool m_leftGround = false;
    // Special moves that failed lately, their takeoff and landing, and when;
    // the route plans around them for a while.
    struct Failure {
        Vec3 takeoff;
        Vec3 landing;
        float time = 0.0f;
    };
    std::vector<Failure> m_failures;
};

} // namespace cse::botbrain
