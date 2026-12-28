#pragma once

// Which enemies ZBot, which still runs under a bbot, must overlook, since the bbot has
// a reaction and has not noticed them. No engine headers; the caller knows the game.

#include <cstdint>

#include <botbrain/botbrain.h>

namespace cse::bbot {

// Whether a known enemy, as bb_bot_known_enemies gave it, is noticed and in sight now.
// Not when the decision that found it so is too old to go by.
bool IsNoticed(const bb_known_enemy &enemy, float now);

// Another player as ZBot comes across it.
struct EnemySight {
    int entityIndex;
    bool sameTeam;
    bool alive;
    // It is the enemy ZBot has, and ZBot saw it when it last looked.
    bool wasInSight;
};

// Whether a bot with a reaction overlooks an enemy; noticed has bit entity index - 1 of
// each it has noticed and sees now. The library lists no dead: one that died is seen
// to fall if it was in sight until then. It takes no teammate for an enemy, though the
// game does in a free-for-all; those ZBot sees as ever.
bool Overlooks(const EnemySight &enemy, std::uint32_t noticed);

} // namespace cse::bbot
