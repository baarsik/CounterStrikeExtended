#pragma once

// Whom a learned bot's shots may hit besides those it aims at. No engine headers; the
// caller knows who stands where.

#include <cstddef>

#include <botbrain/botbrain.h>

namespace cse::botbrain_fire {

// What somebody attacks with: a slash or a stab hits all that a hull as big as a ducked
// player meets.
enum class Attack { Shot, Knife };

// A slash goes 48 units and hits with a hull that is up to 29 from its middle to a corner; and somebody about to
// step into it.
constexpr float SlashRange = 80.0f;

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

// A living player near a line of fire, by the box that he fills.
struct Body {
    bb_vec3 low;
    bb_vec3 high;
    bool mate;
};

// Whether an attack from a gun along direction, of length 1, meets a teammate's body or passes close by it, and no
// enemy's before that. Walls are not looked at: with one before him there is nobody to aim at either.
bool MateBlocks(Attack attack, const bb_vec3 &gun, const bb_vec3 &direction, const Body *bodies, std::size_t count);

// Watches one bot's trigger. No press begins with a teammate in the line of fire. A burst that runs as one comes
// into it goes on for a moment, as people's do, and by then he is mostly through. A slash hits at once, so
// none does.
class MateGuard {
public:
    // Takes what the bot attacks with, whether its next command would and whether a teammate is in its line, and
    // returns whether it may.
    bool Lets(Attack attack, bool presses, bool mateInLine, float time);

private:
    bool m_fires = false;
    // Whether one was in the line at the last command that would have fired, and since when.
    bool m_inLine = false;
    float m_inLineSince = 0.0f;
};

} // namespace cse::botbrain_fire
