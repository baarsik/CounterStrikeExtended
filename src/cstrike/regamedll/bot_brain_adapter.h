#pragma once

// GameDLL side of the bot brain library. ReGameDLL calls these from the hooks
// in cse.patch; everything else about the library stays behind this file.

class CBaseEntity;
class CBasePlayer;
class CBot;
class CCSBot;
struct usercmd_s;

void BotBrain_RegisterCVars();
void BotBrain_ServerActivate();
void BotBrain_ServerDeactivate();

// Which bot plays, ZBot or bbot (bot_type), and whether it can. Every 0.3 s, before the
// game counts its bots: follows the settings, reads the map again once it was learned,
// kicks bbots whose model or map is missing, and in a game without bots ends the wait for
// one that learned the map.
void BotBrain_Frame();

// Whether a bot may join, asked before the game counts bots or adds one; it says why not,
// once a map and each time bbot is chosen, or always to somebody who adds a bot by hand.
bool BotBrain_BotMayJoin(bool byHand = false);

// Whether the bots in the game must go as a round starts, for bot_type says another
// type than theirs; not while one learns the map. Then BotBrain_KickBots.
bool BotBrain_RoundRestart();

// Kicks every bot and leaves bot_quota alone. They are gone in the next frame.
void BotBrain_KickBots();

// Learning the map has ended, whether or not it came to a .nav.
void BotBrain_MapLearned();

// The bot that learned the map left in the middle of it. The game goes on waiting for it,
// but a new bot_type does not.
void BotBrain_LearnerLeft();

// Whether bots take ZBot's profiles as at bot_difficulty 0: the learned bot was measured
// with those, and a bbot's level is in its skill.
bool BotBrain_EasiestProfiles();

// Whether the player is a bbot. It says nothing that a person hears or sees and does not
// listen to the radio, whatever bot_chatter says; bbots still tell each other what they know.
bool BotBrain_Silent(CBasePlayer *player);
// The same for code that knows the class only by its name.
bool BotBrain_Silent(CCSBot *bot);

// Lets the brain replace the command ZBot built for this bot. The command and
// its duration stay unchanged while ZBot plays with bot_brain off or the brain fails, but
// a learned bot's may last 1 ms longer, to make up for what the game rounds off.
void BotBrain_ExecuteCommand(CBot *bot, usercmd_s &cmd, unsigned char &msec);

// Whether the bot runs the learned policy and sends its commands on the
// brain's clock rather than ZBot's every 1/30 s.
bool BotBrain_SetsCommandRate(CBot *bot);

// Whether such a bot's next command is due: one every 10 ms, as a player's
// client sends them, or each frame when frames take longer.
bool BotBrain_CommandDue(CBot *bot);

// Hears the game events ZBot hears (GameEventType), to give bbots their skill as they
// spawn, and to reward learned bots for what came of their decisions while
// bot_brain_rollout records them.
void BotBrain_OnEvent(int event, CBaseEntity *entity, CBaseEntity *other);

// Whether ZBot, which still runs under a learned bot, must act as if this enemy were not
// in sight: the bot's skill has a reaction, and the bot has not noticed the enemy, or has
// no decision yet that could tell. Asked where ZBot takes an enemy in. Never so for ZBot's
// bots, for a bot without a reaction and while bot_brain_rollout records.
bool BotBrain_Overlooks(CCSBot *bot, CBasePlayer *enemy);

// Whether the bot may buy only weapons the learned policy was trained with
// (bot_brain_any_weapon 0). Asked at every step of its buying.
bool BotBrain_LimitsWeapons(CCSBot *bot);

// The command that buys such a bot a primary, or null when there is none to
// buy. attempt counts the bot's tries, from 0 at each spawn.
const char *BotBrain_PrimaryToBuy(CCSBot *bot, int attempt);

// Whether such a bot, after a try, still can pay a primary that is better than
// what it holds. It keeps what it has bought since it spawned.
bool BotBrain_WantsPrimary(CCSBot *bot);
const char *BotBrain_PistolToBuy();

// Whether such a bot drops the primary it holds for one on the ground.
bool BotBrain_TakesDropped(CCSBot *bot, int heldWeaponId, int droppedWeaponId);
