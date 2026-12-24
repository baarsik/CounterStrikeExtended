#pragma once

// Whom a learned bot's shots may hit besides those it aims at. No engine headers and
// no state; the caller knows who stands where.

#include <botbrain/botbrain.h>

namespace cse::botbrain_fire {

// What somebody attacks with: a slash or a stab hits all that a hull as big as a ducked
// player meets.
enum class Attack { Shot, Knife };

// Whether an attack from a gun along direction, of length 1, passes through the box from
// low to high or so near it that the gun's spread or the knife's width takes it there,
// and that box begins nearer than reach along the attack: how far that goes, or where
// it hits the one it is meant for.
bool MayHit(Attack attack, const bb_vec3 &gun, const bb_vec3 &direction, float reach, const bb_vec3 &low,
    const bb_vec3 &high);

} // namespace cse::botbrain_fire
