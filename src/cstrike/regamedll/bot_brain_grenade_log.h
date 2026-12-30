#pragma once

// The log of learned bots' grenades, with bot_brain_grenade_log 1: a line for
// each burst, for each throw begun and not made, for the first refusal of each
// sort in a life, and for each life. tools/botbrain_grenades.py --log reads it;
// docs/bot-brain.md describes the lines. Every function does nothing while the
// log is off.

class CBaseEntity;
class CCSBot;

// Why a bot throws at all.
enum class GrenadePlan {
    // An enemy it saw took cover.
    Hidden,
    Smoke,
    // Ahead of itself, where enemies show up.
    Entry,
    // The same, where people threw from here.
    People,
    Count,
};

// Why it does not.
enum class GrenadeReason {
    // Before a throw is begun.
    NoneCarried,
    BombCarrier,
    Done,           // it has thrown ahead of itself this round
    Quiet,          // it saw an enemy a moment ago
    Contested,      // nothing to smoke for
    Rate,           // enemies seldom show up from where it is
    Place,          // no place enemies, or people's throws, favour from here
    Distance,
    Sight,          // it sees the enemy's place, or not the one to smoke
    Shared,         // a teammate threw there
    Reach,          // no enemy can be there yet
    Presence,       // enemies seldom are there at this time
    NoFlight,       // no throw from here goes off there, or none that is safe
    Narrow,         // one from where it will be, but not from places near that
    // Of a throw begun.
    Blocked,        // none does any more from where the bot has moved
    Enemy,          // an enemy came into sight
    TooLong,
    Ladder,
    Bomb,           // it gets away from the bomb
    Died,
    RoundOver,
    Count,
};

void GrenadeLog_RegisterCVars();
bool GrenadeLog_On();

// Logs what is left of the last map and forgets it.
void GrenadeLog_Reset();

// At each command of a living learned bot, before anything else here.
void GrenadeLog_Live(CCSBot *bot);

// The bot is asked whether it wants to throw, and a sort of throw is refused.
void GrenadeLog_Asked(CCSBot *bot);
void GrenadeLog_Refused(CCSBot *bot, GrenadePlan plan, GrenadeReason reason);

// Around the bot's buying of grenades.
void GrenadeLog_BeforeBuying(CCSBot *bot);
void GrenadeLog_AfterBuying(CCSBot *bot);

// The grenade leaves the hand to go off at burst, for a place at target, or a throw begun
// seconds ago is given up.
void GrenadeLog_Released(CCSBot *bot, GrenadePlan plan, int weaponId, const Vector &burst, const Vector &target);
void GrenadeLog_GivenUp(CCSBot *bot, GrenadePlan plan, int weaponId, GrenadeReason reason, float seconds, bool pinOut);

// The game's events, as ZBot's manager gets them: a flash passes its origin as other.
void GrenadeLog_OnEvent(int event, CBaseEntity *entity, CBaseEntity *other);

// At each server frame.
void GrenadeLog_Frame();
