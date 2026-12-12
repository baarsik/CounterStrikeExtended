#include "map/route.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cse::botbrain {

namespace {

// A route is replanned when its goal moves this far, when the bot strays
// this far from it or falls this far below it, and every few seconds, so it
// stays the quickest way from where the bot is. Without a way, planning is
// tried again after a pause.
constexpr float GoalMoveDistance = 64.0f;
constexpr float StrayDistance = 96.0f;
constexpr float FallDistance = 72.0f;
constexpr float ReplanSeconds = 3.0f;
constexpr float RetrySeconds = 1.0f;
// A walking point is reached this near it.
constexpr float ArriveDistance = 24.0f;
constexpr float ArriveHeight = 48.0f;
// A special move starts this near its takeoff.
constexpr float TakeoffDistance = 48.0f;
constexpr float TakeoffHeight = 40.0f;
// A jump onto something higher is taken this near the takeoff, a gap jump
// once the bot is at its takeoff.
constexpr float JumpDistance = 20.0f;
constexpr float GapLead = 2.0f;
// Before a gap's takeoff the bot heads for the line through it this far
// ahead of itself.
constexpr float GapLineLead = 32.0f;
// A special move ends on the ground this near its landing, or fails after
// some seconds.
constexpr float LandingDistance = 48.0f;
constexpr float LandingHeight = 20.0f;
constexpr float MoveSeconds = 2.5f;
constexpr float LadderSeconds = 8.0f;
// A failed move is planned around this long: planned again at once, a bot
// that could not make a jump tried the same one for good.
constexpr float FailureSeconds = 20.0f;
// Looking this far up or down on a ladder climbs it that way.
constexpr float LadderPitch = 60.0f;
// Ducked ground ahead this far on the route is ducked for already.
constexpr float CrouchLookahead = 32.0f;
constexpr float DegreesPerRadian = 57.2957795f;

float YawTo(const Vec3 &from, const Vec3 &to) {
    return std::atan2(to.y - from.y, to.x - from.x) * DegreesPerRadian;
}

// The fraction along the segment from a to b of the point nearest p, on the
// ground plane.
float Along(const Vec3 &a, const Vec3 &b, const Vec3 &p) {
    const Vec3 segment(b.x - a.x, b.y - a.y, 0.0f);
    const float lengthSquared = Dot(segment, segment);
    return lengthSquared > 0.0f ? Dot(Vec3(p.x - a.x, p.y - a.y, 0.0f), segment) / lengthSquared : 1.0f;
}

bool Special(NavMove move) {
    return move != NavMove::Walk && move != NavMove::Crouch;
}

} // namespace

void Route::SetGoal(const Vec3 &goal) {
    m_hasGoal = true;
    m_goal = goal;
}

void Route::Clear() {
    m_hasGoal = false;
    m_points.clear();
    m_next = 0;
    m_special = false;
    m_plannedAt = std::numeric_limits<float>::lowest();
    m_failures.clear();
}

void Route::Plan(const NavGraph &graph, const RouteInput &input) {
    m_points.clear();
    m_next = 0;
    m_plannedAt = input.time;
    m_plannedGoal = m_goal;
    m_failures.erase(std::remove_if(m_failures.begin(), m_failures.end(),
                         [&](const Failure &failure) {
                             return input.time - failure.time > FailureSeconds || input.time < failure.time;
                         }),
        m_failures.end());
    std::vector<std::pair<Vec3, Vec3>> avoid;
    for (const Failure &failure : m_failures) {
        avoid.push_back({ failure.takeoff, failure.landing });
    }

    std::vector<NavStep> path;
    if (!graph.FindPath(input.feet, m_goal, NavAbility::From(input.movement), path, avoid)) {
        return;
    }

    NavGraph::Smooth(input.feet, m_goal, path, m_points);
    m_next = std::min<std::size_t>(1, m_points.size());
}

void Route::Advance(const RouteInput &input) {
    while (m_next < m_points.size() && !Special(m_points[m_next].move)) {
        const Vec3 &from = m_points[m_next - 1].point;
        const Vec3 &to = m_points[m_next].point;
        const bool near = Length2D(input.feet - to) <= ArriveDistance && std::fabs(input.feet.z - to.z) <= ArriveHeight;
        if (!near && Along(from, to, input.feet) < 1.0f) {
            break;
        }

        m_next++;
    }
}

void Route::Steer(const RouteInput &input, RouteOutput &output) {
    const NavMove move = m_points[m_next].move;
    const Vec3 &takeoff = m_points[m_next - 1].point;
    const Vec3 &landing = m_points[m_next].point;
    if (!m_special) {
        if (Length2D(input.feet - takeoff) > TakeoffDistance || std::fabs(input.feet.z - takeoff.z) > TakeoffHeight) {
            return;
        }

        m_special = true;
        m_specialSince = input.time;
        m_leftGround = false;
    }

    m_leftGround = m_leftGround || !input.onGround || input.onLadder;
    const bool landed = input.onGround && !input.onLadder && std::fabs(input.feet.z - landing.z) <= LandingHeight
        && Length2D(input.feet - landing) <= LandingDistance;
    if (landed && (m_leftGround || move == NavMove::Ladder || landing.z <= takeoff.z)) {
        m_special = false;
        m_next++;
        return;
    }

    const float limit = move == NavMove::Ladder ? LadderSeconds : MoveSeconds;
    const bool fell = input.onGround && m_leftGround && input.feet.z < landing.z - FallDistance;
    if (input.time - m_specialSince > limit || fell) {
        // Failed: plan again from wherever the bot is now, another way.
        m_failures.push_back({ takeoff, landing, input.time });
        m_special = false;
        m_points.clear();
        m_next = 0;
        m_plannedAt = std::numeric_limits<float>::lowest();
        return;
    }

    Vec3 direction(landing.x - takeoff.x, landing.y - takeoff.y, 0.0f);
    const float length = Length2D(direction);
    direction = length > 0.0f ? direction * (1.0f / length) : Vec3();
    output.steering = true;
    output.moveYaw = YawTo(input.feet, landing);
    output.moveSpeed = input.movement.maxSpeed;
    const float past = Dot(Vec3(input.feet.x - takeoff.x, input.feet.y - takeoff.y, 0.0f), direction);
    switch (move) {
    case NavMove::Jump:
    case NavMove::CrouchJump:
        output.jump = input.onGround && (Length2D(input.feet - takeoff) <= JumpDistance || past >= 0.0f);
        output.duck = move == NavMove::CrouchJump && !input.onGround;
        break;
    case NavMove::Gap:
        // Onto the line through the takeoff and straight across, jumping at
        // the takeoff, and ducking over a higher landing as the arc comes
        // down.
        if (length > 0.0f) {
            const Vec3 onLine = takeoff + direction * std::min(past + GapLineLead, 0.0f);
            output.moveYaw = past < 0.0f && Length2D(onLine - input.feet) > GapLead ? YawTo(input.feet, onLine)
                                                                                     : YawTo(Vec3(), direction);
        }

        output.jump = input.onGround && past >= -GapLead;
        output.duck = !input.onGround && input.velocity.z < 0.0f && landing.z > takeoff.z;
        break;
    case NavMove::Ladder:
        if (input.onLadder) {
            output.aims = true;
            output.yaw = output.moveYaw;
            output.pitch = landing.z > input.feet.z ? -LadderPitch : LadderPitch;
        }

        break;
    default:
        break;
    }
}

void Route::Update(const NavGraph &graph, const RouteInput &input, RouteOutput &output) {
    output = RouteOutput();
    if (!m_hasGoal) {
        return;
    }

    if (!m_special) {
        const float since = input.time - m_plannedAt;
        bool replan = Length(m_goal - m_plannedGoal) > GoalMoveDistance
            || since >= (m_points.empty() ? RetrySeconds : ReplanSeconds);
        if (!replan && m_next > 0 && m_next < m_points.size()) {
            const Vec3 &from = m_points[m_next - 1].point;
            const Vec3 &to = m_points[m_next].point;
            const float fraction = std::clamp(Along(from, to, input.feet), 0.0f, 1.0f);
            const Vec3 nearest = from + (to - from) * fraction;
            replan = Length2D(input.feet - nearest) > StrayDistance
                || (input.onGround && input.feet.z < std::min(from.z, to.z) - FallDistance);
        }

        if (replan) {
            Plan(graph, input);
        }

        Advance(input);
    }

    if (m_points.empty()) {
        return;
    }

    if (m_next < m_points.size() && Special(m_points[m_next].move)) {
        Steer(input, output);
        if (m_points.empty()) {
            return;
        }

        Advance(input);
    }

    // The goal: reach along the route from the bot's place on it.
    output.hasPath = true;
    Vec3 point = m_points.back().point;
    float remaining = Length(point - input.feet);
    if (m_next < m_points.size()) {
        const Vec3 &from = m_points[m_next - 1].point;
        const Vec3 &to = m_points[m_next].point;
        const float fraction =
            Special(m_points[m_next].move) ? 0.0f : std::clamp(Along(from, to, input.feet), 0.0f, 1.0f);
        point = from + (to - from) * fraction;
        remaining = 0.0f;
        float left = input.reach;
        bool placed = false;
        Vec3 goal = m_points.back().point;
        for (std::size_t index = m_next; index < m_points.size(); index++) {
            const float step = Length(m_points[index].point - point);
            if (!placed && step >= left) {
                goal = step > 0.0f ? point + (m_points[index].point - point) * (left / step) : point;
                placed = true;
            }

            left -= step;
            remaining += step;
            point = m_points[index].point;
        }

        point = goal;
    }

    output.goal = point;
    output.remaining = remaining;
    output.pathYaw = YawTo(input.feet, m_next < m_points.size() ? m_points[m_next].point : m_points.back().point);

    // Duck where standing does not fit, and just before.
    if (!output.duck) {
        const auto crouchOnly = [&graph](const Vec3 &feet) {
            const int area = graph.AreaAt(feet);
            return area >= 0 && (graph.Areas()[static_cast<std::size_t>(area)].flags & NavCrouchOnly) != 0;
        };
        Vec3 ahead = input.feet;
        if (m_next < m_points.size()) {
            const Vec3 toward = m_points[m_next].point - input.feet;
            const float distance = Length2D(toward);
            ahead = distance > CrouchLookahead ? input.feet + toward * (CrouchLookahead / distance)
                                               : m_points[m_next].point;
        }

        output.duck = crouchOnly(input.feet) || crouchOnly(ahead);
    }
}

} // namespace cse::botbrain
