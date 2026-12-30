#pragma once

// What smoke and flashes hide from learned bots: tells the server's world of
// both, and counts for the log of bot_brain_nav_log what bots saw and shot.

#include <string>

#include <botbrain/botbrain.h>

class CBasePlayer;
class CCSBot;

void BotBrainSenses_RegisterCVars();

// Forgets counts and clouds, at a map's start and end.
void BotBrainSenses_Reset();

// Whether a flash has blinded the player, as far as learned bots go by it.
bool BotBrainSenses_Blind(const CBasePlayer *player);

// Tells world the clouds of smoke, at the first call of each server time. Call
// it before the frame's first coordinator update or decision.
void BotBrainSenses_Update(bb_world *world);

// How many flashes have hit learned bots since the last NewRound.
int BotBrainSenses_Blinded();

// Logs what bots saw and shot in the last round, nothing if nothing was counted,
// and starts afresh. BotBrainNav_NewRound and BotBrainNav_Stop call it after the
// round's other lines, with the map's name as the log writes it.
void BotBrainSenses_NewRound(const std::string &map);

// Counts for the log. For a learned bot that is alive, at the end of each of its
// commands outside the freeze period; breaks says whether that command shoots
// at something in the bot's way, heldShot whether a teammate in the line of fire
// kept it from a shot.
void BotBrainSenses_Count(CCSBot *bot, bool breaks, bool heldShot);
