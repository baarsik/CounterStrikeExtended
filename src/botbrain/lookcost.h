#pragma once

#include "features.h"

namespace cse::botbrain {

// How far, in degrees, a turn that decisions kept going one way had swept
// before the last one, and has with it.
struct Sweep {
    float before = 0.0f;
    float now = 0.0f;
};

// What a recorded bot pays, in kills, for how it looks around in one decision
// while no enemy is in sight, so that self-play teaches it to look as players do.
float LookCost(const Features &features, bool holdsGrenade, const Sweep &sweep);

} // namespace cse::botbrain
