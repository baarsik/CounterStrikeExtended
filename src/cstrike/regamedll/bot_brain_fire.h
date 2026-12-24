#pragma once

// Whom a learned bot's shots may hit besides those it aims at. No engine headers and
// no state; the caller knows who stands where.

#include <botbrain/botbrain.h>

namespace cse::botbrain_fire {

// What somebody attacks with: a slash or a stab hits all that a hull as big as a ducked
// player meets.
enum class Attack { Shot, Knife };

// How far an attack goes, and where it goes through a player on its way; end when it
// goes through none.
struct Reach {
    float through;
    float end;
};

// The reach of an attack with a weapon (WEAPON_*) that would go as far as range and hits
// a player at playerAt first: the rounds of rifles, the M249 and the Desert Eagle go
// on through one who is near enough, unless they hit a shield.
Reach ReachAtPlayer(int weaponId, float range, float playerAt, bool hitsShield);

// Whether an attack from a gun along direction, of length 1, passes through the box from
// low to high or so near it that the gun's spread or the knife's width takes it there,
// and that box begins before the end of its reach.
bool MayHit(Attack attack, const bb_vec3 &gun, const bb_vec3 &direction, const Reach &reach, const bb_vec3 &low,
    const bb_vec3 &high);

} // namespace cse::botbrain_fire
