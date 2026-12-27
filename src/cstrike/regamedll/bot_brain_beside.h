#pragma once

// When a recorded learned bot pays for being in a teammate's way, and how much. No engine
// headers; the caller knows where everybody is and how far a body can move.

#include <array>
#include <cstddef>

#include "bot_brain_watch.h"

namespace cse::botbrain_beside {

// Directions over the ground, evenly round, in which the caller looks how far a player's
// body can move, and how far it looks, in units.
constexpr std::size_t WayDirections = 16;
constexpr float WayReach = 68.0f;

// Whether a body that can move so far in each direction stands in a door, a corridor or
// another way that is narrow and goes on to both sides.
bool AtOpening(const std::array<float, WayDirections> &ways);

// A bot and one living teammate of it.
struct Beside {
    // Between the two, in units.
    float distance = 0.0f;
    // How fast each of them moves over the ground, in units per second.
    float speed = 0.0f;
    float mateSpeed = 0.0f;
    // Whether either of them is at an opening.
    bool atOpening = false;
    // Seconds since the round's freeze period ended, negative while that is not known.
    float sinceLive = -1.0f;
    // Seconds since the bot last had an enemy in sight.
    float sinceEnemy = 0.0f;
};

// The share of the full cost that the bot pays for this moment, 0 to 1.
float ShareOfCost(const Beside &beside);

// Whether the bot is where the policy took it, and so pays: the policy moves it, or ZBot or
// the route frees it from what the policy walked it into. policyLeads tells that no rule
// runs it to a bomb or a hostage, from which it is freed in the same way.
bool PolicyAnswers(cse::botbrain_watch::BotMover mover, bool policyLeads);

} // namespace cse::botbrain_beside
