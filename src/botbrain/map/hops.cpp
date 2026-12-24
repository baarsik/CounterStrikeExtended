#include "map/hops.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "map/bsp.h"

namespace cse::botbrain {

namespace {

constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;
// Ducking in the air lifts the feet by the difference of the hulls.
constexpr float DuckLift = StandingHalfHeight - DuckingHalfHeight;
constexpr float StepHeight = 18.0f;
constexpr float MinGroundNormal = 0.7f;
constexpr float DegreesPerRadian = 57.2957795f;
constexpr float MillisecondsPerSecond = 1000.0f;
// What a jump sets the stamina to, in milliseconds, and the share of a jump's
// speed that each millisecond of it takes.
constexpr float JumpStaminaMs = 1315.789429f;
constexpr float StaminaSharePerMs = 0.00019f;

// How far before the takeoff the run-ups start.
constexpr float RunUpDistance = 16.0f;
constexpr float ShortRunUpDistance = 8.0f;
// The place to come to rest on is looked for this far in from the landing, on
// ground at most so much above and below that.
constexpr std::array<float, 4> AimDistances = { 16.0f, 12.0f, 8.0f, 4.0f };
constexpr float AimAbove = 4.0f;
constexpr float AimBelow = 8.0f;

// A player walks to a place at so many times what is left a second, but no
// slower than the least speed, and faster from a stand: friction near a ledge
// holds one that asks for little.
constexpr float StartSlowdown = 5.0f;
constexpr float LeastStartSpeed = 60.0f;
constexpr float StandSpeed = 20.0f;
constexpr float FromStandSpeed = 150.0f;
// It is at the start this near it, and there brakes against more than so much
// speed by pressing back.
constexpr float StartDistance = 4.0f;
constexpr float BrakeAbove = 60.0f;
constexpr float BrakeSpeed = 100.0f;
// The run begins from ground at most this far below the start, this near the line
// through takeoff and ledge, between so far before the start and past it, and
// without more speed than this across the line or back along it.
constexpr float StartBelow = 6.0f;
constexpr float LineDistance = 8.0f;
constexpr float LineBefore = 24.0f;
constexpr float LinePast = 6.0f;
constexpr float MostStraySpeed = 60.0f;
// Rested legs that do not get there within this long run from any place this
// near the line and the takeoff, and after twice that not at all: longer than a
// landing from any start takes to line up.
constexpr float HopLineUpSeconds = 1.0f;
constexpr float LateLineDistance = 20.0f;
constexpr float LatePast = 8.0f;
constexpr float MostLineUps = 2.0f;
// A player that comes at this speed or more along the line and passes the takeoff
// no further from it than that needs no start for a low ledge.
constexpr float PassingSpeed = 60.0f;

// On the run it presses toward the aim as if at the first speed, and across at what
// takes it back onto the line within the time and stops its drift.
constexpr float RunShare = 100.0f;
constexpr float BackOnLineSeconds = 0.2f;

// The jump comes this near the takeoff, or this far past it where the wall is to
// stop the player before; or when after a moment it hardly gets on, or in any
// case after a time.
constexpr float JumpLead = 2.0f;
constexpr float WallPast = 14.0f;
constexpr float BlockedSeconds = 0.12f;
constexpr float BlockedSpeed = 30.0f;
constexpr float RunSeconds = 0.5f;
// So often a player may come to the edge on ground from which it is too high.
constexpr int MostTooLow = 3;

// Off the ground this near the aim a player presses nothing. Once it is above the
// ledge it presses for a speed of so many times what is left a second, so it brakes
// before a narrow top's far edge; for a change smaller than the last not at all.
constexpr float AimReached = 2.0f;
constexpr float AirSlowdown = 8.0f;
constexpr float LeastAirChange = 30.0f;
// It has got up this near the landing and no further below it. Ground it stands
// on elsewhere counts once the jump has had time to leave the ground.
constexpr float LandingDistance = 48.0f;
constexpr float LandingBelow = 4.5f;
constexpr float LeaveSeconds = 0.06f;
// It goes on to the aim at so many times what is left a second, and is in from the
// edge this near it, or about past it. Somebody may stand there: after a time any
// place will do.
constexpr float SettleDistance = 6.0f;
constexpr float SettleSlowdown = 10.0f;
constexpr float SettleSeconds = 1.0f;
// It has landed when it stood for this long; this far below the landing it has
// slipped off.
constexpr float LandedSeconds = 0.1f;
constexpr float SlipDistance = 8.0f;

// Running up a ramp, as steep as any a player walks on, gives less speed up than
// this; a jump keeps more of it for so long that a bot is seen in it.
constexpr float MostRampRise = 150.0f;

// The check: from the start, from this far behind it and from as far beside it,
// at this speed. A server moves bots about 30 times a second, or less often.
constexpr float TestDistance = 32.0f;
constexpr float TestSpeed = 240.0f;
constexpr float TestFrameSeconds = 1.0f / 30.0f;
constexpr float LongTestFrameSeconds = 0.04f;
constexpr float TestSeconds = 3.0f;
// More frames than such a try has.
constexpr int ChooseFrames = 1000;

float YawOf(const Vec3 &direction) {
    return std::atan2(direction.y, direction.x) * DegreesPerRadian;
}

// The horizontal unit vector from one place to another, zero without one.
Vec3 DirectionOf(const Vec3 &from, const Vec3 &to) {
    const Vec3 across(to.x - from.x, to.y - from.y, 0.0f);
    const float length = Length2D(across);
    return length > 0.0f ? across * (1.0f / length) : Vec3();
}

void Face(const Vec3 &direction, HopSteps &steps) {
    steps.yaw = YawOf(direction);
    steps.heading = DirectionOf(Vec3(), direction);
}

// The ground at place on which a player stands, at most so much above and below
// it.
bool FindGround(const Bsp &map, const Vec3 &place, float above, float below, Vec3 &feet) {
    const Vec3 middle = place + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const TraceResult ground = map.Trace(middle + Vec3(0.0f, 0.0f, above), middle - Vec3(0.0f, 0.0f, below),
        Hull::Standing, TraceMask::Navigation);
    if (ground.startSolid || ground.fraction >= 1.0f || ground.normal.z < MinGroundNormal) {
        return false;
    }

    feet = ground.end - Vec3(0.0f, 0.0f, StandingHalfHeight);
    return true;
}

// Whether a player gets straight from one place to another over steps.
bool Passes(const Bsp &map, const Vec3 &from, const Vec3 &to) {
    const Vec3 raised(0.0f, 0.0f, DuckingHalfHeight + StepHeight);
    const TraceResult way = map.Trace(from + raised, to + raised, Hull::Ducking, TraceMask::Navigation);
    return !way.startSolid && way.fraction >= 1.0f;
}

float RunUpOf(HopStart kind) {
    switch (kind) {
    case HopStart::RunUp:
        return RunUpDistance;
    case HopStart::ShortRunUp:
        return ShortRunUpDistance;
    case HopStart::AtWall:
        break;
    }

    return 0.0f;
}

// A player as its hop sees it, along the direction from the takeoff to the aim.
struct HopView {
    Vec3 feet;
    Vec3 velocity;
    bool onGround = false;
    float staminaMs = 0.0f;
    Vec3 along;
    Vec3 left;
    float past = 0.0f;           // beyond the takeoff
    float aside = 0.0f;          // off the line, to the left
    float speedAlong = 0.0f;
    float speedAcross = 0.0f;    // to the left
};

HopView ViewHop(const HopPlan &plan, const PlayerMoveState &player) {
    HopView view;
    view.feet = Vec3(player.origin.x, player.origin.y, PlayerMover::FeetZ(player));
    view.velocity = player.velocity;
    view.onGround = player.onGround;
    view.staminaMs = player.staminaMs;
    view.along = DirectionOf(plan.takeoff, plan.aim);
    view.left = Vec3(-view.along.y, view.along.x, 0.0f);
    const Vec3 beyond = view.feet - plan.takeoff;
    view.past = Dot(beyond, view.along);
    view.aside = Dot(beyond, view.left);
    view.speedAlong = Dot(view.velocity, view.along);
    view.speedAcross = Dot(view.velocity, view.left);
    return view;
}

void Enter(HopPhase phase, HopProgress &progress) {
    progress.phase = phase;
    progress.phaseSeconds = 0.0f;
    progress.linedUp = 0.0f;
    progress.stood = 0.0f;
}

// Whether a player comes running at the takeoff of a ledge that it gets on without
// ducking: it jumps as it comes.
bool RunsAtTakeoff(const HopPlan &plan, const HopView &view, const MovementParams &params) {
    if (view.speedAlong < PassingSpeed || view.past > -JumpLead
        || plan.landing.z - view.feet.z + HopSpare > HopReach(params, view.staminaMs, false)) {
        return false;
    }

    const float asideThere = view.aside - view.speedAcross * view.past / view.speedAlong;
    return std::fabs(asideThere) <= LateLineDistance;
}

// Whether the run may begin.
bool IsLinedUp(const HopPlan &plan, const HopView &view, const MovementParams &params, const HopProgress &progress) {
    if (progress.tries == 0 && RunsAtTakeoff(plan, view, params)) {
        return true;
    }

    if (progress.linedUp > HopLineUpSeconds && std::fabs(view.aside) <= LateLineDistance && view.past <= LatePast) {
        return true;
    }

    const float startPast = Dot(plan.start - plan.takeoff, view.along);
    return view.feet.z >= plan.start.z - StartBelow && std::fabs(view.aside) <= LineDistance
        && view.past >= startPast - LineBefore && view.past <= startPast + LinePast
        && std::fabs(view.speedAcross) <= MostStraySpeed && view.speedAlong >= -MostStraySpeed;
}

// Moves the player to the start and has it stand there.
void GoToStart(const HopPlan &plan, const HopView &view, float maxSpeed, HopSteps &steps) {
    const Vec3 toStart = plan.start - view.feet;
    const float left = Length2D(toStart);
    const float speed = Length2D(view.velocity);
    if (left <= StartDistance) {
        const bool brakes = speed > BrakeAbove;
        Face(brakes ? -view.velocity : toStart, steps);
        steps.speed = brakes ? std::min(BrakeSpeed, maxSpeed) : 0.0f;
        return;
    }

    const float least = speed < StandSpeed ? FromStandSpeed : LeastStartSpeed;
    Face(toStart, steps);
    steps.speed = std::min(std::max(StartSlowdown * left, least), maxSpeed);
}

// Runs at the ledge and jumps, or goes back for another run where that would be
// in vain. False when it came too low too often.
bool RunAndJump(const HopPlan &plan, const HopView &view, const MovementParams &params, HopProgress &progress,
    HopSteps &steps) {
    const float across = -view.aside / BackOnLineSeconds - view.speedAcross;
    Face(view.along * RunShare + view.left * across, steps);
    steps.speed = params.maxSpeed;
    const float jumpsAt = plan.kind == HopStart::AtWall ? WallPast : -JumpLead;
    const bool blocked = progress.phaseSeconds > BlockedSeconds && view.speedAlong < BlockedSpeed;
    if (!view.onGround || !(view.past >= jumpsAt || blocked || progress.phaseSeconds > RunSeconds)) {
        return true;
    }

    const float needed = plan.landing.z - view.feet.z + HopSpare;
    if (needed > HopReach(params, view.staminaMs, true)) {
        progress.tooLow++;
        Enter(HopPhase::LineUp, progress);
        GoToStart(plan, view, params.maxSpeed, steps);
        return progress.tooLow < MostTooLow;
    }

    steps.jump = true;
    progress.leftGround = false;
    progress.ducks = plan.ducks || needed > HopReach(params, view.staminaMs, false);
    Enter(HopPhase::Air, progress);
    return true;
}

// Presses toward the aim, and once above the ledge so that the player comes down there.
void SteerInAir(const HopPlan &plan, const HopView &view, float maxSpeed, bool above, HopSteps &steps) {
    const Vec3 toAim = plan.aim - view.feet;
    const Vec3 change = above ? toAim * AirSlowdown - view.velocity : toAim;
    Face(change, steps);
    steps.speed = Length2D(change) > (above ? LeastAirChange : AimReached) ? maxSpeed : 0.0f;
}

// Goes in from the edge, ducked only where the top has no room to stand, or where the
// player slipped when it stood up: on an edge that slopes, the ducking hull stands
// where the other does not. Whether the player has landed for good.
bool SettleOn(const HopPlan &plan, const HopView &view, float maxSpeed, float seconds, HopProgress &progress,
    HopSteps &steps) {
    const Vec3 toAim = plan.aim - view.feet;
    const float left = Length2D(toAim);
    const bool isIn =
        left <= SettleDistance || Dot(toAim, view.along) <= AimReached || progress.phaseSeconds > SettleSeconds;
    Face(toAim, steps);
    steps.duck = (plan.low || progress.slipped) && !isIn;
    if (left > AimReached) {
        // Ducked it is slow, and friction at the edge would hold it.
        steps.speed =
            steps.duck ? maxSpeed : std::min(std::max(SettleSlowdown * left, LeastStartSpeed), maxSpeed);
    }

    progress.stood = view.onGround && isIn ? progress.stood + seconds : 0.0f;
    return progress.stood > LandedSeconds;
}

// Whether a player that begins in this state lands with one jump, and after how
// long.
bool Lands(const PlayerMover &mover, const HopPlan &plan, PlayerMoveState state, float &seconds, int &frameBudget) {
    const MovementParams &params = mover.Params();
    const int frames = static_cast<int>(std::lround(TestSeconds / params.frameSeconds));
    HopProgress progress;
    for (int frame = 0; frame <= frames && frameBudget > 0; frame++) {
        frameBudget--;
        HopSteps steps;
        const HopOutcome outcome =
            SteerHop(plan, state, params, frame == 0 ? 0.0f : params.frameSeconds, 1, progress, steps);
        if (outcome != HopOutcome::UnderWay) {
            seconds = static_cast<float>(frame) * params.frameSeconds;
            return outcome == HopOutcome::Landed;
        }

        MoveInput input;
        input.yaw = steps.yaw;
        input.heading = steps.heading;
        input.forward = steps.speed;
        input.jump = steps.jump;
        input.duck = steps.duck;
        mover.Step(state, input);
    }

    return false;
}

} // namespace

float HopReach(const MovementParams &params, float staminaMs, bool ducks) {
    if (params.gravity <= 0.0f) {
        return std::numeric_limits<float>::infinity();
    }

    const float tired = params.stamina ? std::clamp(staminaMs, 0.0f, JumpStaminaMs) : 0.0f;
    const float share = 1.0f - StaminaSharePerMs * tired;
    return params.JumpHeight() * share * share + (ducks ? DuckLift : 0.0f);
}

float HopRestSeconds(const MovementParams &params, float rise) {
    const float jump = rise + HopSpare - DuckLift;
    const float height = params.JumpHeight();
    if (!params.stamina || params.gravity <= 0.0f || jump <= 0.0f) {
        return 0.0f;
    }

    // The share of a rested jump's speed that is enough, and the stamina that
    // leaves it.
    const float share = height > jump ? std::sqrt(jump / height) : 1.0f;
    const float staminaMs = (1.0f - share) / StaminaSharePerMs;
    return std::max(JumpStaminaMs - staminaMs, 0.0f) / MillisecondsPerSecond;
}

bool PlanHop(const Bsp *map, const Vec3 &takeoff, const Vec3 &landing, HopStart kind, bool ducks, HopPlan &plan) {
    plan = HopPlan();
    plan.start = takeoff;
    plan.takeoff = takeoff;
    plan.landing = landing;
    plan.aim = landing;
    plan.kind = kind;
    plan.ducks = ducks;
    if (map == nullptr) {
        return true;
    }

    plan.low = true;

    const Vec3 along = DirectionOf(takeoff, landing);
    const float runUp = RunUpOf(kind);
    if (runUp > 0.0f
        && !(FindGround(*map, takeoff - along * runUp, StepHeight, StepHeight, plan.start)
            && Passes(*map, plan.start, takeoff))) {
        return false;
    }

    for (const float distance : AimDistances) {
        Vec3 aim;
        if (FindGround(*map, landing + along * distance, AimAbove, AimBelow, aim) && Passes(*map, landing, aim)) {
            plan.aim = aim;
            plan.low = false;
            break;
        }
    }

    return true;
}

bool ChooseStart(const Bsp &map, const PlayerMoveState &player, const MovementParams &params, HopPlan &plan) {
    MovementParams usual = params;
    usual.frameSeconds = TestFrameSeconds;
    const PlayerMover mover(map, usual, TraceMask::Navigation);
    const auto lands = [&](const HopPlan &candidate) {
        float unused = 0.0f;
        int frameBudget = ChooseFrames;
        return Lands(mover, candidate, player, unused, frameBudget);
    };
    if (lands(plan)) {
        return true;
    }

    const Vec3 feet(player.origin.x, player.origin.y, PlayerMover::FeetZ(player));
    for (const Vec3 &takeoff : { plan.takeoff, feet }) {
        for (const HopStart kind : { HopStart::AtWall, HopStart::ShortRunUp, HopStart::RunUp }) {
            HopPlan other;
            if (PlanHop(&map, takeoff, plan.landing, kind, plan.ducks, other) && lands(other)) {
                plan = other;
                return true;
            }
        }
    }

    // Right up from where it stands, for who has no room to run at all.
    HopPlan standing = plan;
    standing.start = feet;
    standing.takeoff = feet;
    standing.kind = HopStart::RunUp;
    if (lands(standing)) {
        plan = standing;
        return true;
    }

    return false;
}

bool IsUp(const HopPlan &plan, const Vec3 &feet) {
    return plan.landing.z - feet.z <= LandingBelow && Length2D(feet - plan.landing) <= LandingDistance;
}

bool HasJumped(const PlayerMoveState &player, const MovementParams &params) {
    if (player.onGround || player.velocity.z <= 0.0f || params.gravity <= 0.0f) {
        return false;
    }

    // As long as it rises after one the legs have hardly begun to recover.
    const float risingMs = params.jumpSpeed / params.gravity * MillisecondsPerSecond;
    return params.stamina ? player.staminaMs >= JumpStaminaMs - risingMs : player.velocity.z > MostRampRise;
}

HopOutcome SteerHop(const HopPlan &plan, const PlayerMoveState &player, const MovementParams &params, float seconds,
    int mostTries, HopProgress &progress, HopSteps &steps) {
    const HopView view = ViewHop(plan, player);
    steps = HopSteps();
    progress.phaseSeconds += seconds;
    const float below = plan.landing.z - view.feet.z;
    if (progress.phase == HopPhase::Settle && !view.onGround && below > SlipDistance) {
        progress.slipped = true;
        Enter(HopPhase::Air, progress);
    }

    progress.leftGround = progress.leftGround || !view.onGround;
    if (progress.phase == HopPhase::Air && view.onGround) {
        if (IsUp(plan, view.feet)) {
            Enter(HopPhase::Settle, progress);
        } else if (progress.phaseSeconds > LeaveSeconds) {
            // One that never left the ground was no try: a player with a grenade in hand
            // does not jump, nor does one under another's feet.
            if (progress.leftGround) {
                progress.tries++;
            }

            if (progress.tries >= mostTries) {
                return HopOutcome::Failed;
            }

            Enter(HopPhase::LineUp, progress);
        }
    }

    if (progress.phase == HopPhase::Settle) {
        const bool landed = SettleOn(plan, view, params.maxSpeed, seconds, progress, steps);
        return landed ? HopOutcome::Landed : HopOutcome::UnderWay;
    }

    if (progress.phase == HopPhase::Air) {
        SteerInAir(plan, view, params.maxSpeed, below < 0.0f, steps);
        steps.duck = progress.ducks;
        return HopOutcome::UnderWay;
    }

    // It fell off what the hop starts from.
    if (view.onGround && view.feet.z < std::min(plan.start.z, plan.takeoff.z) - StepHeight) {
        return HopOutcome::Failed;
    }

    if (progress.phase == HopPhase::LineUp) {
        // Legs that have nothing left to recover need no rest, whatever the rise.
        const float needed = plan.landing.z - plan.takeoff.z + HopSpare;
        const bool rested = view.staminaMs <= 0.0f || needed <= HopReach(params, view.staminaMs, true);
        progress.linedUp += rested ? seconds : 0.0f;
        if (!view.onGround || !rested || !IsLinedUp(plan, view, params, progress)) {
            GoToStart(plan, view, params.maxSpeed, steps);
            return progress.linedUp > MostLineUps * HopLineUpSeconds ? HopOutcome::Failed : HopOutcome::UnderWay;
        }

        Enter(HopPhase::Run, progress);
    }

    return RunAndJump(plan, view, params, progress, steps) ? HopOutcome::UnderWay : HopOutcome::Failed;
}

float TestHop(const Bsp &map, const HopPlan &plan, const MovementParams &params, float &seconds, int &frameBudget) {
    MovementParams usual = params;
    usual.frameSeconds = TestFrameSeconds;
    MovementParams longer = params;
    longer.frameSeconds = LongTestFrameSeconds;
    const PlayerMover mover(map, usual, TraceMask::Navigation);
    const PlayerMover slower(map, longer, TraceMask::Navigation);
    seconds = 0.0f;
    if (!Lands(mover, plan, mover.Stand(plan.start), seconds, frameBudget)) {
        seconds = 0.0f;
        return 0.0f;
    }

    int starts = 1;
    int landed = 1;
    // Where there is ground on that side of the start, whether a player lands that
    // comes running from there.
    const auto comesFrom = [&](const PlayerMover &from, const Vec3 &side, float staminaMs) {
        Vec3 feet;
        if (!FindGround(map, plan.start + side * TestDistance, StepHeight, StepHeight, feet)
            || !Passes(map, feet, plan.start)) {
            return false;
        }

        PlayerMoveState state = from.Stand(feet);
        state.velocity = -side * TestSpeed;
        state.staminaMs = staminaMs;
        float unused = 0.0f;
        starts++;
        landed += Lands(from, plan, state, unused, frameBudget) ? 1 : 0;
        return true;
    };
    const Vec3 along = DirectionOf(plan.takeoff, plan.landing);
    const Vec3 left(-along.y, along.x, 0.0f);
    comesFrom(slower, -along, 0.0f);
    if (!comesFrom(mover, left, JumpStaminaMs)) {
        comesFrom(mover, -left, JumpStaminaMs);
    }

    return static_cast<float>(landed) / static_cast<float>(starts);
}

} // namespace cse::botbrain
