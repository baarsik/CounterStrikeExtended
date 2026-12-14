#pragma once

// Pure smoothed interpolation policy for other players, used by cl_extrap.cpp when cl_smoothinterp is on.
//
// The caller still samples the snapshot history at cl.time - ex_interp, the delay that each usercmd's lerp_msec
// reports to the server's lag compensation, so the delay stays truthful. Only the path between snapshots and the
// handling of late or missing snapshots change:
// - origins follow a monotone cubic through the snapshots instead of straight segments, so velocity is continuous
//   at each snapshot and the path never leaves the box spanned by a segment's endpoints on any axis;
// - past the newest snapshot (a late or lost packet) the origin coasts horizontally on the last velocity with an
//   exponential fade, up to a fixed distance, instead of moving 20% of an interval and freezing; vertical motion
//   still stops after 20% of an interval, as falls usually end on a floor the history has not shown yet;
// - when a newer snapshot moves the curve under an already drawn pose, the difference fades out instead of snapping.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace cse {
namespace interpolation {

using Vec3 = std::array<float, 3>;

// Coasting past the newest snapshot covers at most the last velocity times this many seconds.
constexpr float kExtrapolationTimeConstant = 0.05f;
// Coasting speed limit in units per second, the default sv_maxvelocity.
constexpr float kMaximumExtrapolationSpeed = 2000.0f;
// Horizontal coasting distance limit in units. A full coast at the 250 u/s run speed covers 12.5 units, so running
// players are not limited; knockback and boosts stop here instead of sliding through a stop the history missed.
constexpr float kMaximumCoastDistance = 16.0f;
// Vertical motion past the newest snapshot extrapolates this share of the last interval and then holds, as the
// classic path does, so a landing the history has not shown yet does not sink the model into the floor.
constexpr float kVerticalExtrapolationShare = 0.2f;
constexpr std::size_t kVerticalAxis = 2;
// A drawn pose that a newer snapshot revised fades into the new curve with this time constant in seconds. Longer
// fades are smoother but lag the path; at 10 ms the strafe simulation in tests/native/entity_interpolation stays
// closer to the true path than the classic path at every update rate, loss and jitter it covers.
constexpr float kCorrectionTimeConstant = 0.01f;
// Larger revisions snap like the classic path: teleports, respawns and badly mispredicted turns.
constexpr float kMaximumCorrectionDistance = 64.0f;
constexpr float kMaximumCorrectionDegrees = 45.0f;
// A player not drawn for this many seconds starts again without a correction.
constexpr double kStaleSeconds = 0.25;
constexpr float kHalfTurnDegrees = 180.0f;
constexpr float kFullTurnDegrees = 360.0f;
// Steffen's tangent limit: half of the slope through the outer samples.
constexpr float kSteffenSlopeShare = 0.5f;

struct Sample {
    float time = 0.0f;
    Vec3 origin{};
    Vec3 angles{};
};

// History around the target time. older and newer bracket it, or newer is the newest snapshot when the target is
// past it. before and after are their outer neighbours when the history has them.
struct Window {
    Sample before;
    Sample older;
    Sample newer;
    Sample after;
    bool hasBefore = false;
    bool hasAfter = false;
};

struct Pose {
    Vec3 origin{};
    Vec3 angles{};
};

// Per-player state for fading out revisions.
struct Correction {
    bool valid = false;
    // Client time, target time and newest snapshot time of the last pose drawn.
    double time = 0.0;
    float targetTime = 0.0f;
    float headTime = 0.0f;
    Pose drawn;
    // Difference between the drawn pose and the curve at offsetTime; it decays from there.
    Pose offset;
    double offsetTime = 0.0;
};

// The equivalent angle in [-180, 180].
inline float WrapDegrees(float degrees) {
    float wrapped = std::fmod(degrees, kFullTurnDegrees);
    if (wrapped > kHalfTurnDegrees) {
        wrapped -= kFullTurnDegrees;
    } else if (wrapped < -kHalfTurnDegrees) {
        wrapped += kFullTurnDegrees;
    }
    return wrapped;
}

inline float Sign(float value) {
    if (value > 0.0f) {
        return 1.0f;
    }
    if (value < 0.0f) {
        return -1.0f;
    }
    return 0.0f;
}

// Steffen's tangent at a sample between two segments of uneven length. It is zero where the path turns back and at
// most twice the smaller neighbouring slope, so the cubic on either side never overshoots its endpoints.
inline float MonotoneTangent(float slopeIn, float slopeOut, float intervalIn, float intervalOut) {
    const float through = (slopeIn * intervalOut + slopeOut * intervalIn) / (intervalIn + intervalOut);
    const float limit = (std::min)({std::fabs(slopeIn), std::fabs(slopeOut), kSteffenSlopeShare * std::fabs(through)});
    return (Sign(slopeIn) + Sign(slopeOut)) * limit;
}

// Cubic Hermite value at fraction t of a segment of the given length.
inline float Hermite(float start, float end, float startTangent, float endTangent, float interval, float t) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float startWeight = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float startTangentWeight = t3 - 2.0f * t2 + t;
    const float endWeight = -2.0f * t3 + 3.0f * t2;
    const float endTangentWeight = t3 - t2;
    return startWeight * start + startTangentWeight * interval * startTangent + endWeight * end
        + endTangentWeight * interval * endTangent;
}

inline float Length(const Vec3& vector) {
    return std::sqrt(vector[0] * vector[0] + vector[1] * vector[1] + vector[2] * vector[2]);
}

inline Pose Hold(const Sample& sample) {
    return Pose{sample.origin, sample.angles};
}

// The window around the slots a history search chose, in a ring of snapshots indexed modulo historyMask + 1 with
// the newest at headIndex and a zero time marking an empty slot. sampleAt(index) returns the slot at a masked index.
// older is the slot just before newer, or newer itself when only one pose is usable; their outer neighbours count
// only if their times continue the order, and the slot after the head is the oldest snapshot, never a newer one.
template <typename SampleAt>
Window HistoryWindow(int newerIndex, int olderIndex, int headIndex, int historyMask, SampleAt&& sampleAt) {
    const int newerSlot = newerIndex & historyMask;
    const int olderSlot = olderIndex & historyMask;
    Window window;
    window.older = sampleAt(olderSlot);
    window.newer = sampleAt(newerSlot);
    if (window.newer.time == 0.0f || newerSlot == olderSlot) {
        // An empty newest slot or a single usable pose holds the older pose, as the classic path does.
        window.newer = window.older;
        return window;
    }

    const Sample before = sampleAt((olderSlot - 1) & historyMask);
    if (before.time != 0.0f && before.time < window.older.time) {
        window.before = before;
        window.hasBefore = true;
    }
    if (newerSlot != (headIndex & historyMask)) {
        const Sample after = sampleAt((newerSlot + 1) & historyMask);
        if (after.time > window.newer.time) {
            window.after = after;
            window.hasAfter = true;
        }
    }
    return window;
}

// The pose at targetTime. Angles may leave [-180, 180]; the caller normalizes them.
inline Pose Evaluate(const Window& window, float targetTime) {
    const Sample& older = window.older;
    const Sample& newer = window.newer;
    const float interval = newer.time - older.time;
    if (!(interval > 0.0f)) {
        return Hold(newer);
    }

    const float fraction = (targetTime - older.time) / interval;
    if (!(fraction > 0.0f)) {
        return Hold(older);
    }

    Pose pose;
    if (fraction > 1.0f) {
        // Coast on the segment's velocity. Its derivative at the newest snapshot equals the curve's end tangent, so
        // the path stays smooth where it leaves the history. Angles hold: mouse turns are too abrupt to project.
        Vec3 velocity{};
        for (std::size_t axis = 0; axis < velocity.size(); ++axis) {
            velocity[axis] = (newer.origin[axis] - older.origin[axis]) / interval;
        }
        const float speed = Length(velocity);
        const float speedScale = speed > kMaximumExtrapolationSpeed ? kMaximumExtrapolationSpeed / speed : 1.0f;
        const float elapsed = targetTime - newer.time;
        const float coast = kExtrapolationTimeConstant * (1.0f - std::exp(-elapsed / kExtrapolationTimeConstant));
        Vec3 displacement{};
        for (std::size_t axis = 0; axis < kVerticalAxis; ++axis) {
            displacement[axis] = velocity[axis] * speedScale * coast;
        }
        const float horizontal = Length(displacement);
        if (horizontal > kMaximumCoastDistance) {
            for (std::size_t axis = 0; axis < kVerticalAxis; ++axis) {
                displacement[axis] *= kMaximumCoastDistance / horizontal;
            }
        }
        const float verticalTime = (std::min)(elapsed, kVerticalExtrapolationShare * interval);
        displacement[kVerticalAxis] = velocity[kVerticalAxis] * speedScale * verticalTime;
        for (std::size_t axis = 0; axis < displacement.size(); ++axis) {
            pose.origin[axis] = newer.origin[axis] + displacement[axis];
        }
        pose.angles = newer.angles;
        return pose;
    }

    const bool hasBefore = window.hasBefore && window.before.time < older.time;
    const bool hasAfter = window.hasAfter && window.after.time > newer.time;
    for (std::size_t axis = 0; axis < pose.origin.size(); ++axis) {
        const float slope = (newer.origin[axis] - older.origin[axis]) / interval;
        // A missing neighbour leaves the segment's own slope, so with neither the segment is a straight line.
        float startTangent = slope;
        if (hasBefore) {
            const float beforeInterval = older.time - window.before.time;
            const float beforeSlope = (older.origin[axis] - window.before.origin[axis]) / beforeInterval;
            startTangent = MonotoneTangent(beforeSlope, slope, beforeInterval, interval);
        }
        float endTangent = slope;
        if (hasAfter) {
            const float afterInterval = window.after.time - newer.time;
            const float afterSlope = (window.after.origin[axis] - newer.origin[axis]) / afterInterval;
            endTangent = MonotoneTangent(slope, afterSlope, interval, afterInterval);
        }
        pose.origin[axis] = Hermite(older.origin[axis], newer.origin[axis], startTangent, endTangent, interval,
            fraction);
        pose.angles[axis] = older.angles[axis] + WrapDegrees(newer.angles[axis] - older.angles[axis]) * fraction;
    }
    return pose;
}

// The difference between a drawn pose and a curve pose, or none when it is too large to fade.
inline Pose CorrectionOffset(const Pose& drawn, const Pose& curve) {
    Vec3 originError{};
    Vec3 angleError{};
    float largestAngleError = 0.0f;
    for (std::size_t axis = 0; axis < originError.size(); ++axis) {
        originError[axis] = drawn.origin[axis] - curve.origin[axis];
        angleError[axis] = WrapDegrees(drawn.angles[axis] - curve.angles[axis]);
        largestAngleError = (std::max)(largestAngleError, std::fabs(angleError[axis]));
    }
    Pose offset;
    offset.origin = Length(originError) <= kMaximumCorrectionDistance ? originError : Vec3{};
    offset.angles = largestAngleError <= kMaximumCorrectionDegrees ? angleError : Vec3{};
    return offset;
}

// The pose to draw at client time now. evaluate(targetTime) returns the curve's pose for the current history;
// headTime is the newest snapshot time, which changes whenever a snapshot arrives. Calling again with the same time
// and history returns the same pose.
template <typename EvaluateAt>
Pose Smooth(Correction& correction, double now, float targetTime, float headTime, EvaluateAt&& evaluate) {
    const Pose curve = evaluate(targetTime);
    if (!correction.valid || std::fabs(now - correction.time) > kStaleSeconds) {
        // First pose, a player not drawn for a while, or a clock that jumped (new connection, demo seek).
        correction.offset = Pose{};
        correction.offsetTime = now;
    } else if (now < correction.time) {
        // The client clock stepped back a little, as it does when it resyncs to bunched snapshots. The target time
        // follows the clock; fade the step back instead of drawing it.
        correction.offset = CorrectionOffset(correction.drawn, curve);
        correction.offsetTime = now;
    } else if (headTime != correction.headTime) {
        // The new snapshot may have moved the curve under the pose drawn last; carry that difference forward.
        correction.offset = CorrectionOffset(correction.drawn, evaluate(correction.targetTime));
        correction.offsetTime = correction.time;
    }

    const double elapsed = (std::max)(0.0, now - correction.offsetTime);
    const float decay = static_cast<float>(std::exp(-elapsed / kCorrectionTimeConstant));
    Pose drawn;
    for (std::size_t axis = 0; axis < drawn.origin.size(); ++axis) {
        drawn.origin[axis] = curve.origin[axis] + correction.offset.origin[axis] * decay;
        drawn.angles[axis] = curve.angles[axis] + correction.offset.angles[axis] * decay;
    }

    correction.valid = true;
    correction.time = now;
    correction.targetTime = targetTime;
    correction.headTime = headTime;
    correction.drawn = drawn;
    return drawn;
}

} // namespace interpolation
} // namespace cse
