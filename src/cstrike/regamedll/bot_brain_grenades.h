#pragma once

// Grenades for bots the learned policy moves: what they buy, and when and
// where they throw. ZBot buys a grenade one round in three and throws it,
// once its safe time is over, as far along its path as it sees; players buy
// them whenever they can afford them and throw them where enemies are. This
// game sense is the host's: the policy moves and aims, and for a throw
// planned here the bot stands, turns to the planned view and throws.

#include <botbrain/botbrain.h>

class CCSBot;

// Forgets every plan and the throws teams made, for a new map.
void BotBrainGrenades_Reset();

// For a learned bot that is alive, at each of its commands before it runs:
// buys its grenades while it can, puts away a grenade ZBot took out on its
// own, and plans throws and gives them up. world gives where enemies show up.
// While it climbs a ladder it plans none, and gives up one whose pin is in.
void BotBrainGrenades_Update(CCSBot *bot, const bb_world *world, bool climbs);

// How many planned throws bots have let go of since the last call, for the log.
int BotBrainGrenades_TakeThrows();

// Whether the bot carries out a throw planned here.
bool BotBrainGrenades_Throwing(CCSBot *bot);

// While the bot carries out a throw planned here, makes cmd stand still,
// turn from view toward the planned view over seconds, take the pin out and
// let go of fire on that view, and returns true; otherwise leaves cmd alone.
// While it climbs a ladder, only holds on to a grenade whose pin is out: the
// view, the jumps and the ducks are the climb's.
bool BotBrainGrenades_Command(CCSBot *bot, const Vector &view, float seconds, bool climbs, usercmd_t &cmd);
