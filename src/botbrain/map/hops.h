#pragma once

#include <cstdint>

#include "map/movement.h"
#include "vec3.h"

namespace cse::botbrain {

class Bsp;

// A hop is a jump or crouch jump onto something higher. One steering says what a
// player does on it, for the check of a graph's hops and for the bot's route, so
// what was checked is what a bot does.

// Where a hop begins.
enum class HopStart : std::uint8_t {
    RunUp = 0,     // 16 units before the takeoff
    AtWall,        // at the takeoff, jumping once the player touches the wall
    ShortRunUp,    // 8 units before the takeoff
};

constexpr int HopStartCount = 3;

// A hop placed on a map.
struct HopPlan {
    Vec3 start;                    // feet positions
    Vec3 takeoff;
    Vec3 landing;
    Vec3 aim;                      // on the ledge, in from the landing
    HopStart kind = HopStart::RunUp;
    bool ducks = false;
    bool low = false;              // no room to stand in from the ledge's edge
};

enum class HopPhase : std::uint8_t {
    LineUp = 0,    // to the start, until the legs are rested
    Run,           // toward the ledge, until the jump
    Air,
    Settle,        // in from the ledge's edge
};

// Where a player is on a hop; empty at first.
struct HopProgress {
    HopPhase phase = HopPhase::LineUp;
    float phaseSeconds = 0.0f;
    float linedUp = 0.0f;          // rested and still not running
    float stood = 0.0f;            // on the ledge, in from its edge
    int tries = 0;                 // jumps that came down on other ground
    int tooLow = 0;                // came to the edge on ground too low
    bool ducks = false;
    bool leftGround = false;       // since it pressed jump
    bool slipped = false;          // off the ledge as it went in
};

// What a player on a hop does next: move toward yaw (degrees) at speed.
struct HopSteps {
    float yaw = 0.0f;
    // The unit vector along yaw.
    Vec3 heading;
    float speed = 0.0f;
    bool jump = false;
    bool duck = false;
};

enum class HopOutcome { UnderWay, Landed, Failed };

// A jump has to get the feet this much above a ledge: the heights of the ground
// are samples, and frames cut the top of the arc.
constexpr float HopSpare = 1.0f;
// The jumps a bot tries before it goes another way.
constexpr int HopTries = 2;
// A hop takes no longer than this, tries and rests included.
constexpr float HopSeconds = 5.0f;

// How high the feet get by a jump with this much stamina to recover.
float HopReach(const MovementParams &params, float staminaMs, bool ducks);

// Seconds after a jump until the next one, ducking, gets the feet up by rise and
// HopSpare; 0 if at once. For a rise no jump reaches, until the legs are rested.
float HopRestSeconds(const MovementParams &params, float rise);

// Places a hop on the map; false when there is no room for that kind of start.
// Without a map a hop starts at its takeoff and aims at its landing.
bool PlanHop(const Bsp *map, const Vec3 &takeoff, const Vec3 &landing, HopStart kind, bool ducks, HopPlan &plan);

// Finds where a player begins a hop so that it lands from the way it stands or runs
// now: as planned, or with another start, or from right where it is. On a narrow
// ledge there may be no ground on the way to the planned start. False, with the plan
// as it was, when none does.
bool ChooseStart(const Bsp &map, const PlayerMoveState &player, const MovementParams &params, HopPlan &plan);

// Whether a player whose feet are here has got up to the ledge.
bool IsUp(const HopPlan &plan, const Vec3 &feet);

// Whether a player that rises got off the ground by a jump, just now. One that runs
// over the top of a ramp rises for a moment too.
bool HasJumped(const PlayerMoveState &player, const MovementParams &params);

// Leads a player over a hop: to the start, where it rests as long as the rise asks
// for, then at the ledge, up, and in from the edge. One that comes running at a low
// ledge goes on without the start. seconds is the time since the
// last call, mostTries 1 in the check and HopTries for a bot.
HopOutcome SteerHop(const HopPlan &plan, const PlayerMoveState &player, const MovementParams &params, float seconds,
    int mostTries, HopProgress &progress, HopSteps &steps);

// The share of starts from which a simulated player lands with one jump, and in
// seconds the time of the first, from a stand at the plan's start; 0 when that one
// misses. Every frame it takes is one less of frameBudget; with none left the
// result means nothing.
float TestHop(const Bsp &map, const HopPlan &plan, const MovementParams &params, float &seconds, int &frameBudget);

} // namespace cse::botbrain
