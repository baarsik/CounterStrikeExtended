#pragma once

#include <cstdint>

#include "map/hops.h"
#include "map/movement.h"
#include "vec3.h"

namespace cse::botbrain {

class Bsp;

// A gap is a running jump over a pit or past a wall's edge. As with hops one steering
// says what a player does on it, for the check of a graph's gaps and for the bot's route.

// A gap placed on a map.
struct GapPlan {
    Vec3 start;                    // where the run begins; feet positions
    Vec3 takeoff;
    Vec3 landing;
    bool ducks = false;            // as the arc comes down, which lifts the feet
};

enum class GapPhase : std::uint8_t {
    LineUp = 0,    // to the start
    Run,           // to the takeoff
    Air,
};

// Where a player is on a gap; empty at first.
struct GapProgress {
    GapPhase phase = GapPhase::LineUp;
    float phaseSeconds = 0.0f;
    bool leftGround = false;       // since it pressed jump
};

// A gap takes no longer than this, lining up included.
constexpr float GapSeconds = 5.0f;

// The frames that one update of a route may try, which bounds what it costs. On 25 maps 21 of
// 36,000 updates at a gap would have found a way with more.
constexpr int GapUpdateFrames = 2400;

// Finds how a player crosses a gap from the way it stands or runs now: from right where it
// is, or with the shortest run-up from which it lands. progress is where it begins. False
// when it lands from none, or when frameBudget is used up first: every frame it tries is one
// less of that.
bool ChooseGap(const Bsp &map, const PlayerMoveState &player, const MovementParams &params, const Vec3 &takeoff,
    const Vec3 &landing, GapPlan &plan, GapProgress &progress, int &frameBudget);

// Leads a player over a gap: to the start, along the line through takeoff and landing, and
// across. seconds is the time since the last call.
HopOutcome SteerGap(const GapPlan &plan, const PlayerMoveState &player, const MovementParams &params, float seconds,
    GapProgress &progress, HopSteps &steps);

// The share of starts by the takeoff from which a simulated player lands, and in seconds
// the time of the first, from a stand at the takeoff; 0 when that one misses. Every frame it
// takes is one less of frameBudget; with none left the result means nothing.
float TestGap(const Bsp &map, const Vec3 &takeoff, const Vec3 &landing, const MovementParams &params, float &seconds,
    int &frameBudget);

} // namespace cse::botbrain
