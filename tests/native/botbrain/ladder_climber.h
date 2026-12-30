#pragma once

// A simulated player on a map's ladders, by the rules of the game's player
// movement, for the bot brain fixtures: PlayerMover leaves ladders out.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "map/bsp.h"
#include "map/movement.h"
#include "map/navgraph.h"
#include "map/route.h"
#include "vec3.h"

namespace botbrain_fixture {

constexpr float ClimberHalfWidth = 16.0f;
constexpr float StandingClimberHalfHeight = 36.0f;
constexpr float DuckedClimberHalfHeight = 18.0f;

// The box of a func_ladder in the world, and its brush model.
struct LadderBox {
    cse::botbrain::Vec3 mins;
    cse::botbrain::Vec3 maxs;
    int model = -1;
};

inline std::vector<LadderBox> LadderBoxes(const cse::botbrain::Bsp &map) {
    std::vector<LadderBox> boxes;
    for (const cse::botbrain::BspEntity &entity : map.Entities()) {
        LadderBox box;
        if (entity.ClassName() == "func_ladder" && map.ModelBounds(entity.BrushModel(), box.mins, box.maxs)) {
            box.mins = box.mins + entity.Origin();
            box.maxs = box.maxs + entity.Origin();
            box.model = entity.BrushModel();
            boxes.push_back(box);
        }
    }

    return boxes;
}

// The side of the box on which the line from origin to its middle enters it,
// or zero from inside: the face a climber climbs.
inline cse::botbrain::Vec3 LadderFace(const LadderBox &box, const cse::botbrain::Vec3 &origin) {
    using cse::botbrain::Vec3;
    const Vec3 middle = (box.mins + box.maxs) * 0.5f;
    Vec3 face;
    float enters = 0.0f;
    for (int axis = 0; axis < 3; axis++) {
        const float half = (box.maxs[axis] - box.mins[axis]) * 0.5f;
        const float offset = origin[axis] - middle[axis];
        if (std::fabs(offset) <= half) {
            continue;
        }

        const float fraction = 1.0f - half / std::fabs(offset);
        if (fraction > enters) {
            enters = fraction;
            const float side = offset < 0.0f ? -1.0f : 1.0f;
            face = Vec3(axis == 0 ? side : 0.0f, axis == 1 ? side : 0.0f, axis == 2 ? side : 0.0f);
        }
    }

    return face;
}

// Whether a player's hull at origin touches the ladder, as the game tests it: with the brush
// itself, which a ladder that leans fills only a part of its box with.
inline bool TouchesLadder(const cse::botbrain::Bsp &map, const LadderBox &box, const cse::botbrain::Vec3 &origin,
    bool ducked, cse::botbrain::TraceMask mask) {
    using namespace cse::botbrain;
    const float half = ducked ? DuckedClimberHalfHeight : StandingClimberHalfHeight;
    const bool inBox = origin.x >= box.mins.x - ClimberHalfWidth && origin.x <= box.maxs.x + ClimberHalfWidth
        && origin.y >= box.mins.y - ClimberHalfWidth && origin.y <= box.maxs.y + ClimberHalfWidth
        && origin.z >= box.mins.z - half && origin.z <= box.maxs.z + half;
    const ExtraBrush brush { box.model, Vec3() };
    return inBox && map.Trace(origin, origin, ducked ? Hull::Ducking : Hull::Standing, mask, &brush).startSolid;
}

// The face of the ladder a climber climbs, as LadderFace, but of the brush itself: that of a
// ladder that leans is not upright.
inline cse::botbrain::Vec3 ClimbedFace(const cse::botbrain::Bsp &map, const LadderBox &box,
    const cse::botbrain::Vec3 &origin, cse::botbrain::TraceMask mask) {
    using namespace cse::botbrain;
    const Vec3 middle = (box.mins + box.maxs) * 0.5f;
    const ExtraBrush brush { box.model, Vec3() };
    const TraceResult hit = map.Trace(origin, middle, Hull::Point, mask, &brush);
    const bool found = !hit.startSolid && hit.fraction < map.Trace(origin, middle, Hull::Point, mask).fraction;
    return found ? hit.normal : LadderFace(box, origin);
}

// Moves the player along its velocity for a frame, sliding along what it hits.
inline void ClimbSlide(const cse::botbrain::Bsp &map, cse::botbrain::TraceMask mask, float seconds,
    cse::botbrain::PlayerMoveState &state) {
    using namespace cse::botbrain;
    constexpr int MaxBumps = 4;
    const Hull hull = state.ducked ? Hull::Ducking : Hull::Standing;
    Vec3 velocity = state.velocity;
    float left = seconds;
    for (int bump = 0; bump < MaxBumps && Length(velocity) > 0.0f; bump++) {
        const TraceResult move = map.Trace(state.origin, state.origin + velocity * left, hull, mask);
        if (move.startSolid) {
            break;
        }

        state.origin = move.end;
        if (move.fraction >= 1.0f) {
            break;
        }

        left *= 1.0f - move.fraction;
        velocity = velocity - move.normal * Dot(velocity, move.normal);
    }

    state.velocity = velocity;
}

// Where a player looks (degrees), and how fast its view was turned by a route.
struct ClimberView {
    float pitch = 0.0f;
    float yaw = 0.0f;
    // Degrees a second, the fastest so far.
    float fastestPitch = 0.0f;
    float fastestYaw = 0.0f;

    // Looks where the route aims it, for one command.
    void Follow(const cse::botbrain::RouteOutput &output, float seconds) {
        constexpr float FullTurn = 360.0f;
        if (!output.aims) {
            return;
        }

        fastestPitch = std::max(fastestPitch, std::fabs(output.pitch - pitch) / seconds);
        fastestYaw = std::max(fastestYaw, std::fabs(std::remainder(output.yaw - yaw, FullTurn)) / seconds);
        pitch = output.pitch;
        yaw = output.yaw;
    }
};

// Moves a player that touches one of the ladders by the game's rules for one
// frame: ladders read the movement keys as bits, those nearest to the way it
// moves as seen from its view, as the game's host presses them. The keys push
// where the view looks and to its sides, and what of that goes into the ladder's
// face becomes speed up, what goes away from it speed down.
// Without a key the player stands still. A jump throws it off. False when
// PlayerMover::Step has to move the player this frame: it touches none, or jumped
// off.
inline bool ClimbStep(const cse::botbrain::Bsp &map, const std::vector<LadderBox> &ladders, const ClimberView &looks,
    const cse::botbrain::MoveInput &keys, float frameSeconds, cse::botbrain::PlayerMoveState &state,
    cse::botbrain::TraceMask mask = cse::botbrain::TraceMask::Movement) {
    using namespace cse::botbrain;
    constexpr float KeySpeed = 200.0f;
    constexpr float JumpSpeed = 270.0f;
    constexpr float DuckedShare = 1.0f / 3.0f;
    constexpr float GroundProbe = 2.0f;
    constexpr float LeaveGroundSpeed = 180.0f;
    constexpr float MinGroundNormal = 0.7f;
    constexpr float RadiansPerDegree = 3.14159265f / 180.0f;
    const Vec3 origin = state.origin;
    const bool ducked = state.ducked;
    const auto touched = std::find_if(ladders.begin(), ladders.end(),
        [&map, &origin, ducked, mask](const LadderBox &box) { return TouchesLadder(map, box, origin, ducked, mask); });
    if (touched == ladders.end()) {
        return false;
    }

    // Ground this near below stops a slow player: one that climbs slower than
    // LeaveGroundSpeed is put back onto it each frame.
    const Hull hull = state.ducked ? Hull::Ducking : Hull::Standing;
    state.onGround = false;
    if (state.velocity.z <= LeaveGroundSpeed) {
        const TraceResult ground = map.Trace(origin, origin - Vec3(0.0f, 0.0f, GroundProbe), hull, mask);
        state.onGround = ground.normal.z >= MinGroundNormal;
        if (state.onGround && !ground.startSolid) {
            state.origin = ground.end;
        }
    }

    // Off the ground a duck lifts the feet at once, and standing up lowers them;
    // on the ground standing up lifts the middle. Ducking there takes a while,
    // which is left out.
    if (keys.duck != state.ducked && !(keys.duck && state.onGround)) {
        const Hull other = keys.duck ? Hull::Ducking : Hull::Standing;
        const float lift = state.onGround ? StandingClimberHalfHeight - DuckedClimberHalfHeight : 0.0f;
        const Vec3 place = state.origin + Vec3(0.0f, 0.0f, lift);
        if (!map.Trace(place, place, other, mask).startSolid) {
            state.origin = place;
            state.ducked = keys.duck;
            state.ducking = false;
        }
    }

    const Vec3 face = ClimbedFace(map, *touched, state.origin, mask);
    if (keys.jump) {
        // PlayerMover does the rest, but no jump: that is for players on the
        // ground beside a ladder.
        state.velocity = face * JumpSpeed;
        state.jumpHeld = true;
        return false;
    }

    state.velocity = Vec3();
    if (keys.forward > 0.0f) {
        // A key is held for a share of the way of at least the sine of 22.5 degrees.
        static constexpr float LeastShare = 0.38f;
        const auto pressed = [](float share) {
            return std::fabs(share) > LeastShare ? std::copysign(1.0f, share) : 0.0f;
        };
        const float turn = (keys.yaw - looks.yaw) * RadiansPerDegree;
        const float yaw = looks.yaw * RadiansPerDegree;
        const float tilt = looks.pitch * RadiansPerDegree;
        const Vec3 ahead(std::cos(tilt) * std::cos(yaw), std::cos(tilt) * std::sin(yaw), -std::sin(tilt));
        const Vec3 left(-std::sin(yaw), std::cos(yaw), 0.0f);
        const Vec3 view = ahead * pressed(std::cos(turn)) + left * pressed(std::sin(turn));
        const float away = Dot(view, face);
        const float speed = state.ducked ? KeySpeed * DuckedShare : KeySpeed;
        // Along the face, down it for what goes away from it; nothing becomes speed up on a
        // ladder's top or bottom.
        const float flat = std::sqrt(face.x * face.x + face.y * face.y);
        const float slope = flat > 0.0f ? face.z / flat : 0.0f;
        const Vec3 climb = Vec3(-face.x * slope, -face.y * slope, flat) * away;
        state.velocity = (view - face * away - climb) * speed;
        const float middle = state.ducked ? DuckedClimberHalfHeight : StandingClimberHalfHeight;
        const Vec3 below = state.origin - Vec3(0.0f, 0.0f, middle + 1.0f);
        constexpr int Solid = -2;
        if (away > 0.0f && map.PointContents(below) == Solid) {
            state.velocity = state.velocity + face * KeySpeed;
        }
    }

    ClimbSlide(map, mask, frameSeconds, state);
    return true;
}

// How a simulated player fared that a route led over one ladder link.
struct ClimbResult {
    // The quickest way between the link's ends is the link itself.
    bool planned = false;
    bool landed = false;
    float seconds = 0.0f;
    // How far its feet rose above the higher one of start and link's ends, and
    // how fast it fell.
    float rise = 0.0f;
    float fallSpeed = 0.0f;
    // Where its feet were at the end.
    cse::botbrain::Vec3 feet;
    // Its view, and how fast the route turned it.
    ClimberView view;
};

// Leads a player that stands at start and looks along yaw (degrees) by a route to
// the ladder link's end.
inline ClimbResult ClimbLink(const cse::botbrain::Bsp &map, const std::vector<LadderBox> &ladders,
    const cse::botbrain::NavGraph &graph, const cse::botbrain::NavLink &link, const cse::botbrain::Vec3 &start,
    const cse::botbrain::MovementParams &params = {}, float yaw = 0.0f) {
    using namespace cse::botbrain;
    constexpr float LimitSeconds = 15.0f;
    constexpr float Reach = 64.0f;
    ClimbResult result;
    result.view.yaw = yaw;
    const PlayerMover mover(map, params, TraceMask::Navigation);
    PlayerMoveState state = mover.Stand(start);
    bool onLadder = false;
    NavLive live;
    live.brushes = graph.WholeBrushes();
    Route route;
    route.SetGoal(link.to);
    // Any time but 0.
    float time = 1.0f;
    for (; time < 1.0f + LimitSeconds; time += params.frameSeconds) {
        RouteInput input;
        input.feet = Vec3(state.origin.x, state.origin.y, PlayerMover::FeetZ(state));
        input.velocity = state.velocity;
        input.onGround = state.onGround;
        input.onLadder = onLadder;
        input.time = time;
        input.reach = Reach;
        input.movement = params;
        input.pitch = result.view.pitch;
        input.yaw = result.view.yaw;
        RouteOutput output;
        route.Update(graph, input, output, &map, &live);
        result.feet = input.feet;
        result.rise = std::max(result.rise, input.feet.z - std::max({ start.z, link.from.z, link.to.z }));
        result.fallSpeed = std::max(result.fallSpeed, -input.velocity.z);
        if (output.event.kind != BB_ROUTE_EVENT_NONE) {
            result.landed = output.event.kind == BB_ROUTE_EVENT_LANDED;
            result.seconds = output.event.seconds;
            return result;
        }

        if (!result.planned) {
            const std::vector<NavWaypoint> &points = route.Points();
            const auto special = std::find_if(points.begin(), points.end(),
                [](const NavWaypoint &point) { return point.move != NavMove::Walk && point.move != NavMove::Crouch; });
            const auto same = [](const Vec3 &left, const Vec3 &right) { return Length(left - right) < 1.0f; };
            result.planned = special != points.end() && special->move == NavMove::Ladder
                && same(special->point, link.to) && same((special - 1)->point, link.from);
            if (!result.planned) {
                return result;
            }
        }

        MoveInput keys;
        if (output.steering) {
            keys.yaw = output.moveYaw;
            keys.forward = output.moveSpeed;
            keys.jump = output.jump;
        } else if (output.hasPath) {
            keys.yaw = output.pathYaw;
            keys.forward = params.maxSpeed;
        }

        keys.duck = output.duck;
        result.view.Follow(output, params.frameSeconds);
        onLadder = ClimbStep(map, ladders, result.view, keys, params.frameSeconds, state, TraceMask::Navigation);
        if (!onLadder) {
            mover.Step(state, keys);
        }
    }

    return result;
}

} // namespace botbrain_fixture
