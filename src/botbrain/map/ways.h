#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "map/movement.h"
#include "vec3.h"

namespace cse::botbrain {

class Bsp;

// How a learned way leaves the ground.
enum class WayStyle : std::uint8_t {
    WalkOff = 0,   // off the takeoff's edge
    Jump,
    JumpDuck,      // a jump, ducking as the arc comes down
};

// The longest run-up of a way, and the top speed it is learned at.
constexpr float WayRunUp = 48.0f;
constexpr float WaySpeed = 250.0f;

// A move over the map that players made and the generator does not find.
struct NavWay {
    Vec3 takeoff;              // feet positions
    Vec3 landing;
    WayStyle style = WayStyle::WalkOff;
    float runUp = WayRunUp;    // how far before the takeoff the run-up starts
    float minSpeed = WaySpeed; // the slowest top speed it was crossed with
    std::uint32_t people = 0;  // how many were seen to make it
};

// The run-up begins this near its start, whatever the way.
constexpr float WayStartReach = 8.0f;

// A way placed on a map: where its run-up starts and how near a player must get
// to that, whether standing does not fit there, and whether a player that comes
// running along the way crosses it without a stop at the start.
struct WayPlan {
    NavWay way;
    Vec3 start;
    float reach = WayStartReach;
    bool crouched = false;
    bool runsIn = false;
};

// Where a player is on a way.
struct WayProgress {
    bool begun = false;
    bool running = false;
    bool jumped = false;
    bool leftGround = false;
};

// What a player on a way does next: move toward yaw (degrees) at speed.
struct WaySteps {
    float yaw = 0.0f;
    float speed = 0.0f;
    bool jump = false;
    bool duck = false;
};

enum class WayOutcome { UnderWay, Landed, Failed };

// A way takes no longer than this, from the first step toward its start on.
constexpr float WaySeconds = 3.0f;

// Landing faster than this costs a player health on a Counter-Strike server, and
// no way is worth that. MovementParams' limit is higher: from that on the
// movement code plays the sound of a bad fall.
constexpr float WaySafeFallSpeed = 500.0f;

// Leads a player over a way: to the start, unless it comes running along the
// way, then at full speed to the takeoff and on to the landing. The check and
// the bot's route both do what this says, so what was checked is what a bot
// does. progress is empty at first and belongs to the player.
WayOutcome SteerWay(const WayPlan &plan, const Vec3 &feet, const Vec3 &velocity, bool onGround, float maxSpeed,
    WayProgress &progress, WaySteps &steps);

// Finds where the run-up of a way starts. False when there is no ground, no
// room, or no direction to run in.
bool PlanWay(const Bsp &map, const NavWay &way, WayPlan &plan);

// Whether a simulated player lands unhurt from everywhere about the start,
// standing and running. seconds is its time from standing at the start; runsIn says whether it
// also lands when it does not stop there.
bool CrossesWay(const Bsp &map, const WayPlan &plan, const MovementParams &params, float &seconds, bool &runsIn);

// What checking all the ways of a map may take, in frames of simulated players:
// somewhat more than a full file of ways people made.
constexpr int WayFrameBudget = 2600000;

// Plans a way that a player crosses with every top speed from its slowest on, by
// a check of both ends. False when there is none, or when frameBudget, from which
// it takes the frames the check needs, runs out.
bool CheckWay(const Bsp &map, const NavWay &way, WayPlan &plan, float &seconds, int &frameBudget);

// Finds the longest run-up with which a player crosses the way, and the slowest
// top speed. False when there is none.
bool FindRunUp(const Bsp &map, NavWay &way);

// Who of a team is about to run up to which learned way, so that its bots do not
// push each other away from the start: one that comes while it is another's turn
// goes elsewhere.
class WayTurns {
public:
    // Whether the run-up that starts at start is the entity's now. A turn ends
    // soon when it is not asked for again; an entity has one.
    bool Take(int entity, int team, const Vec3 &start, float time);
    void Release(int entity);

    void Clear() {
        m_turns.clear();
    }

private:
    struct Turn {
        int entity = 0;
        int team = 0;
        Vec3 start;
        float askedAt = 0.0f;
    };

    std::vector<Turn> m_turns;
};

// The most ways of one map.
constexpr std::size_t MaxNavWays = 128;

// Reads a .bbways file, which must be of the map with this CRC. On failure ways
// is empty and error says why.
bool LoadWays(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::vector<NavWay> &ways,
    std::string &error);

// The file that holds the ways, at most MaxNavWays, learned from a number of
// recordings.
std::vector<std::uint8_t> SerializeWays(std::uint32_t mapCrc, std::uint32_t recordings,
    const std::vector<NavWay> &ways);

} // namespace cse::botbrain
