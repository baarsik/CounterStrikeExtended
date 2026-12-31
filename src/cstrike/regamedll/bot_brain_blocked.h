#pragma once

// Whether a learned bot holds movement keys and gets nowhere, or is carried to and fro, and which keys
// free it. No engine headers; the caller knows where the bot is, what it presses and where its way leads.

#include <array>
#include <cstddef>
#include <optional>

#include <botbrain/botbrain.h>

namespace cse::botbrain_blocked {

// How long a bot holds keys on one spot before it counts as blocked. With keys down, recorded people
// stayed within 16 units of one place for longer than this 6 (on public servers) to 10 times (professionals)
// an hour, for longer than a second twice to three times as often.
constexpr float BlockedSeconds = 1.5f;

// The movement keys held: 1 for forward and for right, -1 for back and for left.
struct MoveKeys {
    int forward = 0;
    int side = 0;
};

// The keys nearest to a movement in any direction, as a bot's route makes it; none for one that stands.
MoveKeys NearestKeys(float forward, float side);

// One command of a bot.
struct Moment {
    float time = 0.0f;
    bb_vec3 origin {};
    // Where the bot looks and, if it has a way, where that leads from here, in degrees.
    float viewYaw = 0.0f;
    bool hasWay = false;
    float wayYaw = 0.0f;
    // On a ladder a bot gets on by going up or down.
    bool climbs = false;
    // What it presses of itself.
    MoveKeys keys;
};

// Tells of a bot that holds its keys one way and is carried to and fro on one spot: it moves, so it does not
// count as blocked. The door of de_nuke that closes when it is touched does this to a bot that leans on its end:
// it takes the bot along, is stopped by it at the wall, swings open again and is touched again, in one recorded
// game for 35 s. In 17 hours of recorded people it told so twice.
class CarryTest {
public:
    void Reset();
    // Takes the bot's next command. Returns whether it is carried; the clock then starts anew.
    bool Follow(const Moment &moment);

private:
    bool m_known = false;
    float m_time = 0.0f;
    // Where the bot was when its clock started and which way it pressed, how long it held keys and how far it
    // went since, where it was last and when it last held keys.
    bb_vec3 m_place {};
    float m_yaw = 0.0f;
    float m_held = 0.0f;
    float m_walked = 0.0f;
    bb_vec3 m_last {};
    float m_keysTime = 0.0f;
};

// Whom a BlockTest frees: every bot that gets nowhere, or only one that is carried to and fro.
enum class Frees {
    Stuck,
    Carried,
};

// Watches one bot. One that is blocked or carried takes other keys for a moment, its view and its other buttons
// being left alone: first along its way, if it pressed elsewhere or was carried, then to the side nearer to that,
// to the other side and back, each until it has come away from the spot or for TrySeconds. Then its own keys
// count again, and the clock starts anew.
class BlockTest {
public:
    BlockTest() = default;

    explicit BlockTest(Frees frees) : m_frees(frees) {
    }

    void Reset();
    // Takes the bot's next command and returns the keys to press instead of its own, if any.
    std::optional<MoveKeys> Follow(const Moment &moment);

    // Whether its clock runs, and since when at the least.
    bool Counts() const {
        return m_held > 0.0f;
    }

    float Since() const {
        return m_time - m_held;
    }

private:
    static constexpr std::size_t MaxTries = 4;

    void Watch(const Moment &moment);
    void PlanTries(const Moment &moment, bool carried);

    Frees m_frees = Frees::Stuck;
    bool m_known = false;
    float m_time = 0.0f;
    // Where the bot was when its clock started, how long it held keys since, and when it last did.
    bb_vec3 m_place {};
    float m_held = 0.0f;
    float m_keysTime = 0.0f;
    CarryTest m_carry;
    // How far off the bot counts as free.
    float m_freeDistance = 0.0f;
    // The directions it is to try, in degrees, how many there are, the one under way and since when.
    std::array<float, MaxTries> m_tries {};
    std::size_t m_tryCount = 0;
    std::size_t m_try = 0;
    float m_trySince = 0.0f;
};

} // namespace cse::botbrain_blocked
