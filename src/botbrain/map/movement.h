#pragma once

#include "map/bsp.h"
#include "vec3.h"

namespace cse::botbrain {

// How players move on a server: Half-Life's and Counter-Strike's movement
// variables and ReGameDLL's switches, with their defaults. Servers change
// them (sv_gravity, sv_maxspeed, jump_height, sv_enablebunnyhopping, ...),
// and a player's speed depends on the weapon in hand.
struct MovementParams {
    // Units per second squared: sv_gravity times the player's gravity factor.
    float gravity = 800.0f;
    // The player's speed limit: the weapon's maxspeed under sv_maxspeed.
    float maxSpeed = 250.0f;
    float accelerate = 5.0f;
    float airAccelerate = 10.0f;
    float friction = 4.0f;
    // Friction multiplies by this near a ledge.
    float edgeFriction = 2.0f;
    float stopSpeed = 75.0f;
    float stepSize = 18.0f;
    // Upward speed of a jump: sqrt(2 * 800 * jump_height), jump_height 45.
    float jumpSpeed = 268.328157f;
    // Speed of movement keys while ducked or ducking.
    float duckSpeedFactor = 0.333f;
    // A jump crops speed above this many times maxSpeed to 0.8 of it
    // (PM_PreventMegaBunnyJumping); 0 when sv_enablebunnyhopping lets it be.
    float bunnyhopSpeedFactor = 1.2f;
    // Counter-Strike's jump stamina: a jump sets it to this many
    // milliseconds, and while it lasts jumps are lower and running slower.
    bool stamina = true;
    // Half-Life's long jump module, with its forward and upward speeds.
    bool longJump = false;
    float longJumpSpeed = 560.0f;
    float longJumpUpSpeed = 299.332591f;
    // Falls faster than this hurt (PM_PLAYER_MAX_SAFE_FALL_SPEED).
    float maxSafeFallSpeed = 580.0f;
    float maxVelocity = 2000.0f;
    float frameSeconds = 0.01f;

    // How high a standing jump lifts the feet, ignoring the frame steps.
    float JumpHeight() const {
        return gravity > 0.0f ? jumpSpeed * jumpSpeed / (2.0f * gravity) : 0.0f;
    }

    // How far a player falls before landing hurts.
    float SafeFallHeight() const {
        return gravity > 0.0f ? maxSafeFallSpeed * maxSafeFallSpeed / (2.0f * gravity) : 0.0f;
    }
};

// A player's movement state: origin is the centre of its hull, as in the
// engine.
struct PlayerMoveState {
    Vec3 origin;
    Vec3 velocity;
    bool onGround = false;
    bool ducked = false;
    // Seconds into a duck on the ground, which completes at TimeToDuck.
    float duckTime = 0.0f;
    bool ducking = false;
    // Jump stamina left, in milliseconds (the engine's fuser2).
    float staminaMs = 0.0f;
    bool jumpHeld = false;
    // The fastest the player fell since it last stood, for fall damage.
    float fallSpeed = 0.0f;
    float landingSpeed = 0.0f;
};

// One frame of input: movement keys as the engine scales them (forward and
// side in units per second) along yaw in degrees.
struct MoveInput {
    float yaw = 0.0f;
    // The unit vector along yaw where the caller knows it: unlike sines and
    // cosines, it is the same on every platform.
    Vec3 heading;
    float forward = 0.0f;
    float side = 0.0f;
    bool jump = false;
    bool duck = false;
};

// Half-Life's player movement (pm_shared) on dry ground and in the air,
// against a map's collision: walking with friction and steps, jumping with
// Counter-Strike's stamina, air strafing, ducking on the ground and in the
// air, and gravity. Ladders, water and moving platforms are left out. The
// mask says which brush entities collide (Navigation: doors open), and extra, if
// given, one more: it has to outlive the mover.
class PlayerMover {
public:
    PlayerMover(const Bsp &map, const MovementParams &params, TraceMask mask = TraceMask::Movement,
        const ExtraBrush *extra = nullptr)
        : m_map(map), m_params(params), m_mask(mask), m_extra(extra) {
    }

    // Places a standing player with its feet at feet and settles it.
    PlayerMoveState Stand(const Vec3 &feet, bool ducked = false) const;

    // Advances state by one frame of params.frameSeconds.
    void Step(PlayerMoveState &state, const MoveInput &input) const;

    // Feet height of a player state.
    static float FeetZ(const PlayerMoveState &state);

    const MovementParams &Params() const {
        return m_params;
    }

private:
    struct FlyResult {
        bool blockedFloor = false;
        bool blockedWall = false;
    };

    void Categorize(PlayerMoveState &state) const;
    void Duck(PlayerMoveState &state, const MoveInput &input, float &forward, float &side) const;
    void Jump(PlayerMoveState &state) const;
    void Friction(PlayerMoveState &state) const;
    void WalkMove(PlayerMoveState &state, const Vec3 &wishDir, float wishSpeed) const;
    void AirMove(PlayerMoveState &state, const Vec3 &wishDir, float wishSpeed) const;
    FlyResult FlyMove(PlayerMoveState &state) const;
    void ClampVelocity(PlayerMoveState &state) const;

    const Bsp &m_map;
    MovementParams m_params;
    TraceMask m_mask;
    const ExtraBrush *m_extra;
};

} // namespace cse::botbrain
