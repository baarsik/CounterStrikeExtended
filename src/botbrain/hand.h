#pragma once

#include <array>
#include <cstddef>

#include "features.h"
#include "model.h"
#include "scaled_network.h"

namespace cse::botbrain {

// How fast the view turns, in degrees per second.
struct TurnRates {
    float yaw = 0.0f;
    float pitch = 0.0f;
};

// The hand that turns the view to a look and holds it there, as people's do: two
// networks learned from them give the next yaw rate and, knowing it, the next
// pitch rate, a decision at a time. All of it must do as tools/botbrain_hand.py.
constexpr int HandPastRates = 4;
constexpr int HandWayScales = 3;
constexpr int HandBusySpans = 3;
constexpr int HandInputCount = 2 * HandWayScales + 2 * HandPastRates + 7 + 3 + 6 + 2 * HandBusySpans;

// What a hand is told of the look at a decision.
struct HandTurn {
    // Degrees left to the look's end, to the left and down.
    float yaw = 0.0f;
    float pitch = 0.0f;
    // Seconds since the look before was left, and until the turn should be over, 0 once it should.
    float since = 0.0f;
    float until = 0.0f;
    // Degrees from where the turn began to its end.
    float size = 0.0f;
    // The bot's speed over the ground, forward and to the left, as features hold them.
    float speed = 0.0f;
    float forward = 0.0f;
    float left = 0.0f;
};

// What a hand remembers of how the view turned.
class HandMemory {
public:
    // Takes in the rates of a decision, whoever turned the view.
    void Moved(const TurnRates &rates);

private:
    friend class HandModel;

    // Seconds without yaw, without pitch and without either.
    std::array<float, 3> m_still {};
    // The latest first.
    std::array<TurnRates, HandPastRates> m_past {};
    // How much the view turned over some seconds, on a scale for rates.
    std::array<TurnRates, HandBusySpans> m_busy {};
};

class HandModel {
public:
    // Reads both networks; null or what is wrong, as ScaledNetwork::Read.
    const char *Read(ValueReader &reader);

    bool Loaded() const {
        return m_pitch.Loaded();
    }

    // Draws the rates of a decision. The model must be loaded.
    TurnRates Draw(const HandMemory &memory, const HandTurn &turn, Random &random) const;

private:
    ScaledNetwork m_yaw;
    ScaledNetwork m_pitch;
};

// The speed to have between two decisions of these mean rates: one that both can
// have without turning back or, where either is still, moving.
TurnRates SpeedBetween(const TurnRates &before, const TurnRates &after);

} // namespace cse::botbrain
