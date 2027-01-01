#pragma once

// What the routes of learned bots tell the server: how their moves ended, what
// they found blocked, where bots got stuck and what crushed them, as lines in
// the console with bot_brain_nav_log, and what the server tells them: when a
// round begins, what is broken, where lifts are, who is on a ladder or a lift,
// what a bot can do and what it runs into. Nothing the log keeps is read back into
// a bot's command.

#include <botbrain/botbrain.h>

#include "bot_brain_watch.h"

class CCSBot;

void BotBrainNav_RegisterCVars();

// Whether bot_brain_nav_log asks for more than nothing.
bool BotBrainNav_Logs();

// Prints a line of others in the log, if it is on, within the log's limits.
void BotBrainNav_Print(const char *line);

// Begins a map with world, which may be null, once its entities have spawned:
// finds those of the world's brushes. The counts and the log start again. settings
// gives the settings a game's log names, asked for as the log begins and at each
// new round. start gives, at the same times, the number that the server took from the
// clock for the seeds of its bots, or 0 while they use none; the log names it once a map.
void BotBrainNav_Start(bb_world *world, cse::botbrain_watch::LogPairs (*settings)(), uint32_t (*start)());
// Ends the map, whose world must still be there: logs what the last round came to, also
// what bots saw in it.
void BotBrainNav_Stop();

// Counts a server frame for the log, at the first call of each server time. Call it in
// every frame, before the commands of the bots.
void BotBrainNav_Frame();

// Tells world how its brushes are and, for ladders and lifts, where the count
// players are, at the first call of each server time. Call it before routes are
// updated.
void BotBrainNav_Update(bb_world *world, const bb_player_state *players, uint32_t count);

// Players are being put at their spawns: tells world, and logs how the moves
// of the last round ended, what it came to and what bots saw in it. A second call for
// the same round finds nothing to log.
void BotBrainNav_NewRound(bb_world *world);

// What a bot's last command came to, as far as its route has to know.
struct BotBrainNavCommand {
    // The bb_route_flags of what the route asked for.
    uint32_t routeFlags = 0;
    // A teammate in the line of fire kept the bot from shooting at what it
    // breaks.
    bool noShot = false;
    // The bot is not free to go where its route wants: ZBot runs it, it throws
    // a grenade, it waits for its team or for hostages, or it talks to one.
    bool handsFull = false;
    // The bot stands to talk to a hostage or to wait for some, or ZBot has it plant,
    // defuse or throw: its route begins no move meanwhile, and none fails for that. One
    // it was on is over once it stands on the ground, except on a ladder or a lift.
    bool stands = false;
    // ZBot runs the bot, which then takes no turns on ladders.
    bool zbotRuns = false;
    // Something else than its route moves the bot, so it takes no learned way:
    // its hands are full, or ZBot moves it to the bomb or away from it.
    bool ledElsewhere = false;
};

// The bb_movement_flags of a bot for its route.
uint32_t BotBrainNav_MovementFlags(CCSBot *bot, const BotBrainNavCommand &last);

// Logs what a bot does about the hostages: fetch, rescue or none as its role
// changes, talk and gives-up-talking beside one, waits and walks-on as it waits for
// those that follow it. Also helps as it sets out to back up a teammate, whose entity
// index is mate, and stops-helping.
void BotBrainNav_Errand(CCSBot *bot, const char *what, int mate = 0);

// Counts and logs how a move of the bot's route ended; ignores no event.
void BotBrainNav_Event(CCSBot *bot, const bb_route_event &event);

// Ends the stay of a learned bot that has just died, and logs one that a lift, a door
// or the like has crushed to death.
void BotBrainNav_Died(CBasePlayer *victim);

// What a command of a bot pushes toward, for bb_route_push, before the game runs
// it. Looks for what stands there, with one trace, only where the bot hardly
// moves; className is that entity's class, "world" without one.
bb_push BotBrainNav_Push(CCSBot *bot, const usercmd_t &cmd, const char *&className);

// Logs a way that bots plan around from now on, or for longer.
void BotBrainNav_Blocked(const bb_block &block, const char *className);

// Tells the log whether a route was found to where a learned bot is sent, a feet
// position, each time it looked for one.
void BotBrainNav_Way(CCSBot *bot, cse::botbrain_watch::BotSent sent, const Vector &destination, bool found);

// What the log has to know of a bot's command besides the command and its route.
struct BotBrainNavWatch {
    cse::botbrain_watch::BotMover mover = cse::botbrain_watch::BotMover::Policy;
    // Whether the policy and ZBot pressed movement keys.
    bool policyKeys = false;
    bool zbotKeys = false;
    // It carries out a planned throw.
    bool throwing = false;
    // It stands for a reason its route knows nothing of.
    bool stands = false;
    // The policy made a decision for it.
    bool decided = false;
    // Where it is sent, by whom, and whether there is no way there.
    bool noWay = false;
    cse::botbrain_watch::BotSent sent = cse::botbrain_watch::BotSent::Nowhere;
    Vector destination;
    cse::botbrain_watch::StallClock stall;
};

// Logs a bot that stays where it is although its route leads on, and counts the
// command for its round. For a learned bot that is alive, at the end of each of its
// commands: route is what its route asked for and cmd what it does.
void BotBrainNav_Watch(CCSBot *bot, const bb_world *world, const bb_route_result &route, const usercmd_t &cmd,
    const BotBrainNavWatch &watch);
