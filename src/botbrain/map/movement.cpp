#include "map/movement.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "map/bsp.h"

namespace cse::botbrain {

namespace {

constexpr float DegreesToRadians = 3.14159265358979f / 180.0f;
// Half heights of the standing and ducking hulls.
constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;
// A duck started on the ground completes after this many seconds.
constexpr float TimeToDuck = 0.4f;
// Surfaces steeper than this are walls, not ground.
constexpr float MinGroundNormal = 0.7f;
// Players moving up faster than this are never on the ground.
constexpr float LeaveGroundSpeed = 180.0f;
// How far below the feet ground is looked for.
constexpr float GroundProbe = 2.0f;
// Velocity components below this stop.
constexpr float StopEpsilon = 0.1f;
// Speeds below this on the ground stop the player.
constexpr float MinWalkSpeed = 1.0f;
// Air strafing accelerates toward at most this speed.
constexpr float AirWishSpeedCap = 30.0f;
// Ledges are looked for this far ahead and this far down.
constexpr float EdgeLookAhead = 16.0f;
constexpr float EdgeDepth = 34.0f;
// What a jump sets the stamina to, in milliseconds, and how much of a jump
// or of running speed each millisecond of it takes (per cent per second).
constexpr float JumpStaminaMs = 1315.789429f;
constexpr float StaminaPercentPerMs = 0.019f;
constexpr float FullPercent = 100.0f;
// A long jump needs this much speed.
constexpr float LongJumpMinSpeed = 50.0f;
constexpr float BunnyhopCropFactor = 0.8f;
constexpr int MaxBumps = 4;
constexpr int MaxClipPlanes = 5;
constexpr float MillisecondsPerSecond = 1000.0f;

Hull HullFor(const PlayerMoveState &state) {
    return state.ducked ? Hull::Ducking : Hull::Standing;
}

float HalfHeightFor(const PlayerMoveState &state) {
    return state.ducked ? DuckingHalfHeight : StandingHalfHeight;
}

Vec3 ClipVelocity(const Vec3 &in, const Vec3 &normal, float overbounce) {
    const float backoff = Dot(in, normal) * overbounce;
    Vec3 out = in - normal * backoff;
    out.x = std::fabs(out.x) < StopEpsilon ? 0.0f : out.x;
    out.y = std::fabs(out.y) < StopEpsilon ? 0.0f : out.y;
    out.z = std::fabs(out.z) < StopEpsilon ? 0.0f : out.z;
    return out;
}

Vec3 Cross(const Vec3 &left, const Vec3 &right) {
    return Vec3(left.y * right.z - left.z * right.y, left.z * right.x - left.x * right.z,
        left.x * right.y - left.y * right.x);
}

float StaminaRatio(float staminaMs) {
    return (FullPercent - staminaMs * StaminaPercentPerMs) / FullPercent;
}

} // namespace

PlayerMoveState PlayerMover::Stand(const Vec3 &feet, bool ducked) const {
    PlayerMoveState state;
    state.ducked = ducked;
    state.origin = feet + Vec3(0.0f, 0.0f, HalfHeightFor(state));
    Categorize(state);
    return state;
}

float PlayerMover::FeetZ(const PlayerMoveState &state) {
    return state.origin.z - HalfHeightFor(state);
}

void PlayerMover::Categorize(PlayerMoveState &state) const {
    if (state.velocity.z > LeaveGroundSpeed) {
        state.onGround = false;
        return;
    }

    const Vec3 below = state.origin - Vec3(0.0f, 0.0f, GroundProbe);
    const TraceResult trace = m_map.Trace(state.origin, below, HullFor(state), m_mask, m_extra);
    state.onGround = trace.normal.z >= MinGroundNormal;
    if (state.onGround && !trace.startSolid && !trace.allSolid) {
        state.origin = trace.end;
    }
}

void PlayerMover::ClampVelocity(PlayerMoveState &state) const {
    const float limit = m_params.maxVelocity;
    state.velocity.x = std::clamp(state.velocity.x, -limit, limit);
    state.velocity.y = std::clamp(state.velocity.y, -limit, limit);
    state.velocity.z = std::clamp(state.velocity.z, -limit, limit);
}

void PlayerMover::Duck(PlayerMoveState &state, const MoveInput &input, float &forward, float &side) const {
    if (!input.duck && !state.ducking && !state.ducked) {
        return;
    }

    forward *= m_params.duckSpeedFactor;
    side *= m_params.duckSpeedFactor;
    if (input.duck) {
        if (!state.ducked && !state.ducking) {
            state.ducking = true;
            state.duckTime = 0.0f;
        }

        // A duck completes at once in the air: the feet come up instead.
        if (state.ducking && (state.duckTime >= TimeToDuck || !state.onGround)) {
            state.ducking = false;
            state.ducked = true;
            if (state.onGround) {
                state.origin.z -= StandingHalfHeight - DuckingHalfHeight;
                Categorize(state);
            }
        }

        return;
    }

    // Standing up needs room: on the ground the head rises, in the air the
    // feet drop.
    state.ducking = false;
    if (!state.ducked) {
        return;
    }

    const Vec3 standing =
        state.origin + Vec3(0.0f, 0.0f, state.onGround ? StandingHalfHeight - DuckingHalfHeight : 0.0f);
    const TraceResult trace = m_map.Trace(standing, standing, Hull::Standing, m_mask, m_extra);
    if (!trace.startSolid) {
        state.ducked = false;
        state.origin = standing;
        Categorize(state);
    }
}

void PlayerMover::Jump(PlayerMoveState &state) const {
    if (!state.onGround || state.jumpHeld) {
        state.jumpHeld = true;
        return;
    }

    state.onGround = false;
    if (m_params.bunnyhopSpeedFactor > 0.0f) {
        const float cap = m_params.bunnyhopSpeedFactor * m_params.maxSpeed;
        const float speed = Length(state.velocity);
        if (cap > 0.0f && speed > cap) {
            state.velocity = state.velocity * (cap / speed * BunnyhopCropFactor);
        }
    }

    const float speed = Length(state.velocity);
    if (m_params.longJump && state.ducking && speed > LongJumpMinSpeed) {
        const float yaw = std::atan2(state.velocity.y, state.velocity.x);
        state.velocity.x = std::cos(yaw) * m_params.longJumpSpeed;
        state.velocity.y = std::sin(yaw) * m_params.longJumpSpeed;
        state.velocity.z = m_params.longJumpUpSpeed;
    } else {
        state.velocity.z = m_params.jumpSpeed;
    }

    if (m_params.stamina && state.staminaMs > 0.0f) {
        state.velocity.z *= StaminaRatio(state.staminaMs);
    }

    if (m_params.stamina) {
        state.staminaMs = JumpStaminaMs;
    }

    state.velocity.z -= m_params.gravity * m_params.frameSeconds * 0.5f;
    ClampVelocity(state);
    state.jumpHeld = true;
}

void PlayerMover::Friction(PlayerMoveState &state) const {
    const float speed = Length(state.velocity);
    if (speed < StopEpsilon) {
        return;
    }

    const Vec3 ahead = state.velocity * (EdgeLookAhead / speed);
    const Vec3 start(state.origin.x + ahead.x, state.origin.y + ahead.y, state.origin.z - HalfHeightFor(state));
    const Vec3 stop = start - Vec3(0.0f, 0.0f, EdgeDepth);
    const TraceResult trace = m_map.Trace(start, stop, HullFor(state), m_mask, m_extra);
    const float friction = trace.fraction >= 1.0f ? m_params.friction * m_params.edgeFriction : m_params.friction;
    const float control = std::max(speed, m_params.stopSpeed);
    const float newSpeed = std::max(speed - friction * control * m_params.frameSeconds, 0.0f);
    state.velocity = state.velocity * (newSpeed / speed);
}

PlayerMover::FlyResult PlayerMover::FlyMove(PlayerMoveState &state) const {
    FlyResult result;
    std::array<Vec3, MaxClipPlanes> planes {};
    int planeCount = 0;
    Vec3 original = state.velocity;
    const Vec3 primal = state.velocity;
    float timeLeft = m_params.frameSeconds;
    float allFraction = 0.0f;
    for (int bump = 0; bump < MaxBumps; bump++) {
        if (state.velocity.x == 0.0f && state.velocity.y == 0.0f && state.velocity.z == 0.0f) {
            break;
        }

        const Vec3 end = state.origin + state.velocity * timeLeft;
        const TraceResult trace = m_map.Trace(state.origin, end, HullFor(state), m_mask, m_extra);
        allFraction += trace.fraction;
        if (trace.allSolid) {
            state.velocity = Vec3();
            return result;
        }

        if (trace.fraction > 0.0f) {
            state.origin = trace.end;
            original = state.velocity;
            planeCount = 0;
        }

        if (trace.fraction >= 1.0f) {
            break;
        }

        result.blockedFloor = result.blockedFloor || trace.normal.z > MinGroundNormal;
        result.blockedWall = result.blockedWall || trace.normal.z == 0.0f;
        timeLeft -= timeLeft * trace.fraction;
        if (planeCount >= MaxClipPlanes) {
            state.velocity = Vec3();
            break;
        }

        planes[static_cast<std::size_t>(planeCount)] = trace.normal;
        planeCount++;
        if (planeCount == 1 && !state.onGround) {
            const Vec3 clipped = ClipVelocity(original, planes[0], 1.0f);
            state.velocity = clipped;
            original = clipped;
            continue;
        }

        int plane = 0;
        for (; plane < planeCount; plane++) {
            state.velocity = ClipVelocity(original, planes[static_cast<std::size_t>(plane)], 1.0f);
            int other = 0;
            for (; other < planeCount; other++) {
                if (other != plane && Dot(state.velocity, planes[static_cast<std::size_t>(other)]) < 0.0f) {
                    break;
                }
            }

            if (other == planeCount) {
                break;
            }
        }

        if (plane == planeCount) {
            if (planeCount != 2) {
                state.velocity = Vec3();
                break;
            }

            const Vec3 crease = Cross(planes[0], planes[1]);
            state.velocity = crease * Dot(crease, state.velocity);
        }

        if (Dot(state.velocity, primal) <= 0.0f) {
            state.velocity = Vec3();
            break;
        }
    }

    if (allFraction == 0.0f) {
        state.velocity = Vec3();
    }

    return result;
}

void PlayerMover::WalkMove(PlayerMoveState &state, const Vec3 &wishDir, float wishSpeed) const {
    if (m_params.stamina && state.staminaMs > 0.0f) {
        const float ratio = StaminaRatio(state.staminaMs);
        state.velocity.x *= ratio;
        state.velocity.y *= ratio;
    }

    state.velocity.z = 0.0f;
    const float current = Dot(state.velocity, wishDir);
    const float add = wishSpeed - current;
    if (add > 0.0f) {
        const float accel = std::min(m_params.accelerate * m_params.frameSeconds * wishSpeed, add);
        state.velocity = state.velocity + wishDir * accel;
    }

    state.velocity.z = 0.0f;
    if (Length(state.velocity) < MinWalkSpeed) {
        state.velocity = Vec3();
        return;
    }

    const Vec3 dest(state.origin.x + state.velocity.x * m_params.frameSeconds,
        state.origin.y + state.velocity.y * m_params.frameSeconds, state.origin.z);
    const TraceResult direct = m_map.Trace(state.origin, dest, HullFor(state), m_mask, m_extra);
    if (direct.fraction >= 1.0f) {
        state.origin = direct.end;
        return;
    }

    // Blocked: slide along what blocks, and try again a step up; keep
    // whichever went further.
    const Vec3 original = state.origin;
    const Vec3 originalVelocity = state.velocity;
    FlyMove(state);
    const Vec3 down = state.origin;
    const Vec3 downVelocity = state.velocity;

    state.origin = original;
    state.velocity = originalVelocity;
    const Vec3 up = original + Vec3(0.0f, 0.0f, m_params.stepSize);
    const TraceResult raise = m_map.Trace(original, up, HullFor(state), m_mask, m_extra);
    if (!raise.startSolid && !raise.allSolid) {
        state.origin = raise.end;
    }

    FlyMove(state);
    const Vec3 lowered = state.origin - Vec3(0.0f, 0.0f, m_params.stepSize);
    const TraceResult settle = m_map.Trace(state.origin, lowered, HullFor(state), m_mask, m_extra);
    if (settle.normal.z < MinGroundNormal) {
        state.origin = down;
        state.velocity = downVelocity;
        return;
    }

    if (!settle.startSolid && !settle.allSolid) {
        state.origin = settle.end;
    }

    const float downDistance =
        (down.x - original.x) * (down.x - original.x) + (down.y - original.y) * (down.y - original.y);
    const float upDistance = (state.origin.x - original.x) * (state.origin.x - original.x)
        + (state.origin.y - original.y) * (state.origin.y - original.y);
    if (downDistance > upDistance) {
        state.origin = down;
        state.velocity = downVelocity;
    } else {
        state.velocity.z = downVelocity.z;
    }
}

void PlayerMover::AirMove(PlayerMoveState &state, const Vec3 &wishDir, float wishSpeed) const {
    const float capped = std::min(wishSpeed, AirWishSpeedCap);
    const float current = Dot(state.velocity, wishDir);
    const float add = capped - current;
    if (add > 0.0f) {
        const float accel = std::min(m_params.airAccelerate * wishSpeed * m_params.frameSeconds, add);
        state.velocity = state.velocity + wishDir * accel;
    }

    FlyMove(state);
}

void PlayerMover::Step(PlayerMoveState &state, const MoveInput &input) const {
    const float frameMs = m_params.frameSeconds * MillisecondsPerSecond;
    state.staminaMs = std::max(state.staminaMs - frameMs, 0.0f);
    if (state.ducking) {
        state.duckTime += m_params.frameSeconds;
    }

    Categorize(state);
    if (!state.onGround) {
        state.fallSpeed = std::max(state.fallSpeed, -state.velocity.z);
    }

    // Movement keys reach at most maxSpeed together before a duck slows them.
    float forward = input.forward;
    float side = input.side;
    const float keys = std::sqrt(forward * forward + side * side);
    if (keys > m_params.maxSpeed && keys > 0.0f) {
        forward *= m_params.maxSpeed / keys;
        side *= m_params.maxSpeed / keys;
    }

    Duck(state, input, forward, side);

    const float gravityHalfStep = m_params.gravity * m_params.frameSeconds * 0.5f;
    state.velocity.z -= gravityHalfStep;
    ClampVelocity(state);
    if (input.jump) {
        Jump(state);
    } else {
        state.jumpHeld = false;
    }

    if (state.onGround) {
        state.velocity.z = 0.0f;
        Friction(state);
    }

    ClampVelocity(state);
    const float yaw = input.yaw * DegreesToRadians;
    const bool hasHeading = Length2D(input.heading) > 0.0f;
    const Vec3 forwardDir = hasHeading ? input.heading : Vec3(std::cos(yaw), std::sin(yaw), 0.0f);
    const Vec3 rightDir(forwardDir.y, -forwardDir.x, 0.0f);
    const Vec3 wish = forwardDir * forward + rightDir * side;
    float wishSpeed = Length(wish);
    const Vec3 wishDir = wishSpeed > 0.0f ? wish * (1.0f / wishSpeed) : Vec3();
    wishSpeed = std::min(wishSpeed, m_params.maxSpeed);
    if (state.onGround) {
        WalkMove(state, wishDir, wishSpeed);
    } else {
        AirMove(state, wishDir, wishSpeed);
    }

    Categorize(state);
    ClampVelocity(state);
    state.velocity.z -= gravityHalfStep;
    ClampVelocity(state);
    state.landingSpeed = 0.0f;
    if (state.onGround) {
        state.velocity.z = 0.0f;
        state.landingSpeed = state.fallSpeed;
        state.fallSpeed = 0.0f;
    }
}

} // namespace cse::botbrain
