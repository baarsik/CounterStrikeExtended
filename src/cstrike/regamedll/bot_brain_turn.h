#pragma once

// How far rules may turn a learned bot's view. No engine headers; the caller knows
// the time and the angles.

#include <array>

namespace cse::botbrain_turn {

// Keeps rules that turn a bot toward something from spinning it: one good turn after
// another, or one after the policy's, took bots all the way round within a second.
class TurnLimit {
public:
    void Reset();

    // The view turned this many degrees, the short way, with a command at time,
    // whoever turned it.
    void Turned(float time, float degrees);

    // Whether a rule may turn the view these degrees, the short way: together with
    // what it turned that way in the last second they do not take it past the limit.
    bool Allows(float time, float degrees) const;

private:
    // The last second in stretches, so that it takes any number of commands.
    static constexpr int Stretches = 32;

    std::array<float, Stretches> m_turned {};
    // The stretch of the last turn, counted from time 0.
    long m_last = 0;
};

} // namespace cse::botbrain_turn
