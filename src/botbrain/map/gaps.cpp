#include "map/gaps.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "map/bsp.h"
#include "map/navgraph.h"

namespace cse::botbrain {

namespace {

constexpr float DegreesPerRadian = 57.2957795f;
constexpr float StepHeight = 18.0f;

// How long the run-ups are. From a stand a player runs 230 units a second after about 50
// units, 245 after 90.
constexpr std::array<float, 4> RunUps = { 24.0f, 48.0f, 72.0f, 96.0f };

// It walks to the start at so many times what is left a second, but no slower than this,
// which is what friction at a ledge lets it get away with. It is there this near it.
constexpr float StartSlowdown = 8.0f;
constexpr float LeastStartSpeed = 150.0f;
constexpr float StartDistance = 8.0f;
constexpr float StartBrakeSeconds = 0.15f;
// The run begins this near the line through takeoff and landing, without more speed than
// this across it or back along it.
constexpr float LineDistance = 6.0f;
constexpr float MostStraySpeed = 60.0f;
// On the run and in the air it presses along the line as if at the first speed, and across
// at what takes it back onto the line within the time and stops its drift.
constexpr float RunShare = 100.0f;
constexpr float BackOnLineSeconds = 0.2f;
// The jump comes this near the takeoff.
constexpr float JumpLead = 2.0f;
// A run that has not come to the takeoff by then is held up.
constexpr float RunSeconds = 1.5f;
// In the air it aims for a little in from the landing, and presses nothing while it comes
// down this near that.
constexpr float AimIn = 8.0f;
constexpr float AimSlack = 12.0f;
constexpr float LeastFallSeconds = 0.05f;
// It has crossed this near the landing. Ground elsewhere counts once the jump has had time
// to leave the ground.
constexpr float LandingDistance = 48.0f;
constexpr float LandingHeight = 20.0f;
constexpr float LeaveSeconds = 0.06f;

// The check of a graph's gap: at about 30 moves a second and at fewer, which is quick and strict.
constexpr float TestFrameSeconds = 1.0f / 30.0f;
constexpr float LongTestFrameSeconds = 0.04f;
constexpr float TestSeconds = 4.0f;
constexpr float TestAside = 24.0f;
// A bot has little time to choose: a way to a start that takes longer than this counts as none.
constexpr float ChooseLineUpSeconds = 1.5f;
// And no choice may take more frames, at the 10 ms of a bot's moves. On 25 maps that cost 1 of 280 ways over.
constexpr int ChooseFrames = 1600;

// A player as its gap sees it, along the line from the takeoff to the landing.
struct GapView {
    Vec3 feet;
    Vec3 along;
    Vec3 left;
    float length = 0.0f;
    float past = 0.0f;           // beyond the takeoff
    float aside = 0.0f;          // off the line, to the left
    float speedAlong = 0.0f;
    float speedAcross = 0.0f;    // to the left
};

GapView ViewGap(const GapPlan &plan, const PlayerMoveState &player) {
    GapView view;
    view.feet = Vec3(player.origin.x, player.origin.y, PlayerMover::FeetZ(player));
    const Vec3 across(plan.landing.x - plan.takeoff.x, plan.landing.y - plan.takeoff.y, 0.0f);
    view.length = Length2D(across);
    view.along = view.length > 0.0f ? across * (1.0f / view.length) : Vec3();
    view.left = Vec3(-view.along.y, view.along.x, 0.0f);
    const Vec3 beyond = view.feet - plan.takeoff;
    view.past = Dot(beyond, view.along);
    view.aside = Dot(beyond, view.left);
    view.speedAlong = Dot(player.velocity, view.along);
    view.speedAcross = Dot(player.velocity, view.left);
    return view;
}

void Press(const Vec3 &direction, float speed, HopSteps &steps) {
    const float length = Length2D(direction);
    steps.heading = length > 0.0f ? Vec3(direction.x / length, direction.y / length, 0.0f) : Vec3();
    steps.yaw = std::atan2(direction.y, direction.x) * DegreesPerRadian;
    steps.speed = length > 0.0f ? speed : 0.0f;
}

void Enter(GapPhase phase, GapProgress &progress) {
    progress.phase = phase;
    progress.phaseSeconds = 0.0f;
    progress.leftGround = false;
}

// Seconds until the feet of a falling or rising player are at a height.
float SecondsToHeight(float height, float feet, float speed, float gravity) {
    const float discriminant = speed * speed + 2.0f * gravity * (feet - height);
    if (gravity <= 0.0f || discriminant <= 0.0f) {
        return LeastFallSeconds;
    }

    return std::max((speed + std::sqrt(discriminant)) / gravity, LeastFallSeconds);
}

// Presses for where the player comes down: on over the gap, and back once it would fly past
// the landing.
void SteerOver(const GapPlan &plan, const GapView &view, const PlayerMoveState &player, const MovementParams &params,
    HopSteps &steps) {
    const float left = SecondsToHeight(plan.landing.z, view.feet.z, player.velocity.z, params.gravity);
    const float beyond = view.past + view.speedAlong * left - (view.length + AimIn);
    const float across = -view.aside / BackOnLineSeconds - view.speedAcross;
    if (beyond > AimSlack) {
        Press(view.along * -RunShare, params.maxSpeed, steps);
    } else {
        Press(view.along * RunShare + view.left * across, params.maxSpeed, steps);
    }

    steps.duck = plan.ducks && player.velocity.z < 0.0f;
}

enum class Trial {
    NoJump = 0,    // it failed before it jumped, where a duck in the air changes nothing
    Missed,
    Crossed,
};

// Whether a player that begins in this state crosses, and after how long.
Trial Crosses(const PlayerMover &mover, const GapPlan &plan, PlayerMoveState state, GapProgress progress,
    float lineUpSeconds, float &seconds, int &frameBudget) {
    const MovementParams &params = mover.Params();
    const int frames = static_cast<int>(std::lround(TestSeconds / params.frameSeconds));
    for (int frame = 0; frame <= frames && frameBudget > 0; frame++) {
        frameBudget--;
        HopSteps steps;
        const HopOutcome outcome =
            SteerGap(plan, state, params, frame == 0 ? 0.0f : params.frameSeconds, progress, steps);
        if (outcome != HopOutcome::UnderWay) {
            seconds = static_cast<float>(frame) * params.frameSeconds;
            if (outcome == HopOutcome::Landed) {
                return Trial::Crossed;
            }

            break;
        }

        if (progress.phase == GapPhase::LineUp && progress.phaseSeconds > lineUpSeconds) {
            break;
        }

        MoveInput input;
        input.yaw = steps.yaw;
        input.heading = steps.heading;
        input.forward = steps.speed;
        input.jump = steps.jump;
        input.duck = steps.duck;
        mover.Step(state, input);
    }

    return progress.phase == GapPhase::Air ? Trial::Missed : Trial::NoJump;
}

// Finds a way over for a player in this state: at once, then by each run-up there is ground
// for, then from a stand at the takeoff, each without a duck first.
bool Choose(const Bsp &map, const PlayerMover &mover, const PlayerMoveState &player, const Vec3 &takeoff,
    const Vec3 &landing, float lineUpSeconds, GapPlan &plan, GapProgress &progress, float &seconds, int &frameBudget) {
    plan = GapPlan();
    plan.start = takeoff;
    plan.takeoff = takeoff;
    plan.landing = landing;
    progress = GapProgress();
    const GapView view = ViewGap(plan, player);
    const auto crosses = [&]() {
        for (const bool ducks : { landing.z > takeoff.z, true }) {
            plan.ducks = ducks;
            const Trial trial = Crosses(mover, plan, player, progress, lineUpSeconds, seconds, frameBudget);
            if (trial == Trial::Crossed) {
                return true;
            }

            if (trial == Trial::NoJump || landing.z > takeoff.z) {
                break;
            }
        }

        return false;
    };
    // One that comes running needs no start, nor does one that has jumped.
    if (!player.onGround || view.speedAlong > MostStraySpeed) {
        Enter(player.onGround ? GapPhase::Run : GapPhase::Air, progress);
        if (crosses()) {
            return true;
        }
    }

    Enter(GapPhase::LineUp, progress);
    for (const float runUp : RunUps) {
        if (!WalksStraight(map, takeoff, takeoff - view.along * runUp, runUp, plan.start)) {
            break;
        }

        if (crosses()) {
            return true;
        }
    }

    // Where there is no room to run up, as on a sill, a jump from a stand may do: down over
    // a gap it carries far enough.
    plan.start = takeoff;
    return crosses();
}

} // namespace

bool ChooseGap(const Bsp &map, const PlayerMoveState &player, const MovementParams &params, const Vec3 &takeoff,
    const Vec3 &landing, GapPlan &plan, GapProgress &progress) {
    // In the steps the bot will move in: longer ones say yes to run-ups that end in the gap.
    const PlayerMover mover(map, params, TraceMask::Navigation);
    float unused = 0.0f;
    int frameBudget = ChooseFrames;
    return Choose(map, mover, player, takeoff, landing, ChooseLineUpSeconds, plan, progress, unused, frameBudget);
}

HopOutcome SteerGap(const GapPlan &plan, const PlayerMoveState &player, const MovementParams &params, float seconds,
    GapProgress &progress, HopSteps &steps) {
    const GapView view = ViewGap(plan, player);
    steps = HopSteps();
    progress.phaseSeconds += seconds;
    progress.leftGround = progress.leftGround || !player.onGround;
    if (progress.phase == GapPhase::Air) {
        const bool stands = player.onGround && progress.leftGround;
        if (stands && std::fabs(view.feet.z - plan.landing.z) <= LandingHeight
            && Length2D(view.feet - plan.landing) <= LandingDistance) {
            return HopOutcome::Landed;
        }

        if (player.onGround && progress.phaseSeconds > LeaveSeconds) {
            return HopOutcome::Failed;
        }

        SteerOver(plan, view, player, params, steps);
        return HopOutcome::UnderWay;
    }

    // It fell off what the run begins on.
    if (view.feet.z < std::min(plan.start.z, plan.takeoff.z) - StepHeight) {
        return HopOutcome::Failed;
    }

    if (progress.phase == GapPhase::LineUp) {
        const Vec3 toStart = plan.start - view.feet;
        const float left = Length2D(toStart);
        const bool there = left <= StartDistance && std::fabs(view.aside) <= LineDistance;
        const bool calm =
            std::fabs(view.speedAcross) <= MostStraySpeed && view.speedAlong >= -MostStraySpeed;
        if (!player.onGround || !there || !calm) {
            if (there) {
                // It brakes.
                Press(player.velocity * -1.0f, LeastStartSpeed, steps);
            } else {
                // Against what it is still moving by, which would carry it off a ledge.
                const Vec3 wanted = toStart - player.velocity * StartBrakeSeconds;
                Press(wanted, std::min(std::max(StartSlowdown * left, LeastStartSpeed), params.maxSpeed), steps);
            }

            return HopOutcome::UnderWay;
        }

        Enter(GapPhase::Run, progress);
    }

    if (progress.phaseSeconds > RunSeconds) {
        return HopOutcome::Failed;
    }

    const float across = -view.aside / BackOnLineSeconds - view.speedAcross;
    Press(view.along * RunShare + view.left * across, params.maxSpeed, steps);
    if (player.onGround && view.past >= -JumpLead) {
        steps.jump = true;
        Enter(GapPhase::Air, progress);
    }

    return HopOutcome::UnderWay;
}

float TestGap(const Bsp &map, const Vec3 &takeoff, const Vec3 &landing, const MovementParams &params, float &seconds,
    int &frameBudget) {
    MovementParams usual = params;
    usual.frameSeconds = TestFrameSeconds;
    MovementParams longer = params;
    longer.frameSeconds = LongTestFrameSeconds;
    const PlayerMover mover(map, usual, TraceMask::Navigation);
    const PlayerMover slower(map, longer, TraceMask::Navigation);
    GapPlan plan;
    GapProgress progress;
    seconds = 0.0f;
    const PlayerMoveState stand = mover.Stand(takeoff);
    if (!Choose(map, mover, stand, takeoff, landing, TestSeconds, plan, progress, seconds, frameBudget)) {
        seconds = 0.0f;
        return 0.0f;
    }

    int starts = 1;
    int landed = 1;
    const Vec3 along = ViewGap(plan, stand).along;
    const Vec3 left(-along.y, along.x, 0.0f);
    for (const Vec3 &side : { left, left * -1.0f }) {
        Vec3 feet;
        if (!WalksStraight(map, takeoff, takeoff + side * TestAside - along * TestAside, TestAside * 2.0f, feet)) {
            continue;
        }

        GapPlan other;
        float unused = 0.0f;
        starts++;
        const PlayerMoveState start = slower.Stand(feet);
        const bool lands =
            Choose(map, slower, start, takeoff, landing, TestSeconds, other, progress, unused, frameBudget);
        landed += lands ? 1 : 0;
    }

    return static_cast<float>(landed) / static_cast<float>(starts);
}

} // namespace cse::botbrain
