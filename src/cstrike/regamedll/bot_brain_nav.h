#pragma once

// What the routes of learned bots tell the server: how their moves ended, what
// they found blocked, where bots got stuck and what crushed them, as lines in
// the console with bot_brain_nav_log, and what the server tells them: when a
// round begins, what is broken, where lifts are, who is on a ladder or a lift,
// what a bot can do and what it runs into.

#include <botbrain/botbrain.h>

class CCSBot;

void BotBrainNav_RegisterCVars();

// Begins a map with world, which may be null, once its entities have spawned:
// finds those of the world's brushes. The counts and the log start again.
void BotBrainNav_Start(bb_world *world);
void BotBrainNav_Stop();

// Tells world how its brushes are and, for ladders and lifts, where the count
// players are, at the first call of each server time. Call it before routes are
// updated.
void BotBrainNav_Update(bb_world *world, const bb_player_state *players, uint32_t count);

// Players are being put at their spawns: tells world, and logs how the moves
// of the last round ended. Call it once a round.
void BotBrainNav_NewRound(bb_world *world);

// What a bot's last command came to, as far as its route has to know.
struct BotBrainNavCommand {
    // The bb_route_flags of what the route asked for.
    uint32_t routeFlags = 0;
    // A teammate in the line of fire kept the bot from shooting at what it
    // breaks.
    bool noShot = false;
    // The bot is not free to go where its route wants: ZBot runs it, it throws
    // a grenade, or it waits for its team.
    bool handsFull = false;
    // ZBot runs the bot, which then takes no turns on ladders.
    bool zbotRuns = false;
    // Something else than its route moves the bot, so it takes no learned way:
    // its hands are full, or ZBot moves it to the bomb or away from it.
    bool ledElsewhere = false;
};

// The bb_movement_flags of a bot for its route.
uint32_t BotBrainNav_MovementFlags(CCSBot *bot, const BotBrainNavCommand &last);

// Counts and logs how a move of the bot's route ended; ignores no event.
void BotBrainNav_Event(CCSBot *bot, const bb_route_event &event);

// Logs a learned bot that a lift, a door or the like has just crushed to death.
void BotBrainNav_Died(CBasePlayer *victim);

// What a command of a bot pushes toward, for bb_route_push, before the game runs
// it. Looks for what stands there, with one trace, only where the bot hardly
// moves; className is that entity's class, "world" without one.
bb_push BotBrainNav_Push(CCSBot *bot, const usercmd_t &cmd, const char *&className);

// Logs a way that bots plan around from now on, or for longer.
void BotBrainNav_Blocked(const bb_block &block, const char *className);

// Logs a bot that stays where it is although its route leads on. For a learned
// bot that is alive, at the end of each of its commands: route is what its
// route asked for, empty while the bot should stand, and cmd what it does.
void BotBrainNav_WatchForStuck(CCSBot *bot, const bb_route_result &route, const usercmd_t &cmd);
