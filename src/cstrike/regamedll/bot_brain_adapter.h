#pragma once

// GameDLL side of the bot brain library. ReGameDLL calls these from the hooks
// in cse.patch; everything else about the library stays behind this file.

class CBaseEntity;
class CBot;
struct usercmd_s;

void BotBrain_RegisterCVars();
void BotBrain_ServerActivate();
void BotBrain_ServerDeactivate();

// Lets the brain replace the command ZBot built for this bot. The command and
// its duration stay unchanged while bot_brain is off or the brain fails.
void BotBrain_ExecuteCommand(CBot *bot, usercmd_s &cmd, unsigned char &msec);

// Whether the bot runs the learned policy and sends its commands on the
// brain's clock rather than ZBot's every 1/30 s.
bool BotBrain_SetsCommandRate(CBot *bot);

// Whether such a bot's next command is due: one every 10 ms, as a player's
// client sends them, or each frame when frames take longer.
bool BotBrain_CommandDue(CBot *bot);

// Hears the game events ZBot hears (GameEventType), to reward learned bots
// for what came of their decisions while bot_brain_rollout records them.
void BotBrain_OnEvent(int event, CBaseEntity *entity, CBaseEntity *other);
