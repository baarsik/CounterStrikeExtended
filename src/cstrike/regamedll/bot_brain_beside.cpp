#include "bot_brain_beside.h"

#include <algorithm>

namespace cse::botbrain_beside {

namespace {

// How wide a player is, and how wide a way is that two do not pass each other in at ease.
constexpr float BodyWidth = 32.0f;
constexpr float OpeningWidth = 100.0f;
// A way goes on when a body can move so far along it, to both sides.
constexpr float AlongReach = 64.0f;
static_assert(WayReach >= OpeningWidth - BodyWidth && WayReach >= AlongReach, "looks as far as it judges");

// All of the cost within the first distance, none from the second on. In doors bots were 60
// to 130 units from a slow teammate as much too often as nearer, over three times as often as
// people, and a cost that ends at once would be met by one step back.
constexpr float FullDistance = 60.0f;
constexpr float FreeDistance = 130.0f;
// On open ground people stood 60 to 130 units apart nearly two thirds as often as bots, so
// that costs nothing there, and what is nearer half: there are most of people's own.
constexpr float OpenGroundShare = 0.5f;
// Two that both run faster than this leave together or pass each other, which people
// do as much as bots.
constexpr float RunningSpeed = 100.0f;
// The team leaves its spawn together. From 8 to 15 s on, as it gets to the first doors,
// bots differ from people the most.
constexpr float OpeningSeconds = 6.0f;
// Whoever fights stands where the fight allows.
constexpr float FightSeconds = 0.5f;

} // namespace

bool AtOpening(const std::array<float, WayDirections> &ways) {
    constexpr std::size_t HalfTurn = WayDirections / 2;
    constexpr std::size_t QuarterTurn = WayDirections / 4;
    // The way on need not be square to the narrowest line across.
    const auto goesOn = [&ways](std::size_t direction) {
        return std::max({ ways[(direction + WayDirections - 1) % WayDirections], ways[direction % WayDirections],
                   ways[(direction + 1) % WayDirections] })
            >= AlongReach;
    };
    for (std::size_t across = 0; across < HalfTurn; across++) {
        const float width = ways[across] + BodyWidth + ways[across + HalfTurn];
        if (width < OpeningWidth && goesOn(across + QuarterTurn) && goesOn(across + QuarterTurn + HalfTurn)) {
            return true;
        }
    }

    return false;
}

float ShareOfCost(const Beside &beside) {
    const bool bothRun = beside.speed > RunningSpeed && beside.mateSpeed > RunningSpeed;
    const bool opening = beside.sinceLive >= 0.0f && beside.sinceLive < OpeningSeconds;
    const bool fights = beside.sinceEnemy < FightSeconds;
    if (bothRun || opening || fights) {
        return 0.0f;
    }

    if (!beside.atOpening) {
        return beside.distance < FullDistance ? OpenGroundShare : 0.0f;
    }

    return std::clamp((FreeDistance - beside.distance) / (FreeDistance - FullDistance), 0.0f, 1.0f);
}

bool PolicyAnswers(cse::botbrain_watch::BotMover mover, bool policyLeads) {
    using cse::botbrain_watch::BotMover;
    return policyLeads && (mover == BotMover::Policy || mover == BotMover::Unstick || mover == BotMover::WalkOn);
}

} // namespace cse::botbrain_beside
