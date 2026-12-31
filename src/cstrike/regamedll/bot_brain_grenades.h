#pragma once

// Grenades for bots the learned policy moves: what they buy, and when and
// where they throw. ZBot buys a grenade one round in three and throws it,
// once its safe time is over, as far along its path as it sees; players buy
// them whenever they can afford them and throw them where enemies are. This
// game sense is the host's: the policy moves and aims, and for a throw
// planned here the bot stands, turns to the planned view and throws.

#include <botbrain/botbrain.h>

class CBaseEntity;
class CCSBot;

// What the rules for throws cannot see for themselves of a bot at a command; only
// bot_brain_grenade_run goes by it.
struct BotBrainGrenadeFacts {
    // The bot has noticed an enemy that it sees, by its brain.
    bool seesEnemy = false;
    // Its policy has its movement and would have it move.
    bool wantsToMove = false;
    // Its route leads on, that way (degrees), and runs so far yet.
    bool hasWay = false;
    float wayYaw = 0.0f;
    float wayLeft = 0.0f;
};

// Who moves a bot that throws.
enum class BotBrainGrenadeFeet {
    Own,        // whoever does otherwise
    Stand,
    Run,
};

void BotBrainGrenades_RegisterCVars();

// Forgets every plan and the throws teams made, for a new map.
void BotBrainGrenades_Reset();

// For a learned bot that is alive, at each of its commands before it runs:
// buys its grenades while it can, puts away a grenade ZBot took out on its
// own, and plans throws and gives them up. world gives where enemies show up, how
// often they are where, and where people threw; shared, which may be null, what
// the bot's team saw. While it climbs a ladder it plans none, and gives up one
// whose pin is in.
void BotBrainGrenades_Update(CCSBot *bot, const bb_world *world, const bb_coordinator *shared, bool climbs,
    const BotBrainGrenadeFacts &facts = {});

// Gives up what is planned for a bot that no learned policy moves any more, as after a change of
// bot_brain: from now on the grenade in its hand is ZBot's.
void BotBrainGrenades_Drop(CCSBot *bot);

// For the log of bot_brain_grenade_log: the game's events, as ZBot's manager gets
// them, and each server frame.
void BotBrainGrenades_OnEvent(int event, CBaseEntity *entity, CBaseEntity *other);
void BotBrainGrenades_Frame();

// How many planned throws bots have let go of since the last call, for the log.
int BotBrainGrenades_TakeThrows();

// Whether the bot carries out a throw planned here.
bool BotBrainGrenades_Throwing(CCSBot *bot);

// Whether ZBot must leave alone the grenade in the bot's hand, which is out for a throw
// planned here: with bot_brain_grenade_run. Otherwise ZBot lines up a throw of its own once
// it recognizes an enemy or its safe time ends, and moves the bot meanwhile.
bool BotBrainGrenades_KeepsFromZBot(CCSBot *bot);

// How the bot moves while it carries out a throw planned here, and with Run which way
// (degrees). Always Own with bot_brain_grenade_run 0.
BotBrainGrenadeFeet BotBrainGrenades_Feet(CCSBot *bot, float &yaw);

// While the bot carries out a throw planned here, makes cmd neither jump nor duck,
// turn from view toward the planned view over seconds, take the pin out and
// let go of fire on that view, and returns true; otherwise leaves cmd alone.
// While it climbs a ladder, only holds on to a grenade whose pin is out: the
// view, the jumps and the ducks are the climb's.
bool BotBrainGrenades_Command(CCSBot *bot, const Vector &view, float seconds, bool climbs, usercmd_t &cmd);
