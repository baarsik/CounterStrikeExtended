#include "precompiled.h"

#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "bot_brain_grenades.h"
#include "bot_brain_nav.h"
#include "bot_brain_senses.h"

namespace {

using namespace cse::botbrain_watch;

// What the navigation of learned bots prints: 0 nothing, 1 moves that failed,
// ways found blocked, bots that are stuck or crushed and how the moves of each
// round ended, 2 every move that landed as well. cvar_t takes writable strings.
char g_botBrainNavLogCVarName[] = "bot_brain_nav_log";
char g_botBrainNavLogCVarDefault[] = "0";
cvar_t cv_bot_brain_nav_log = { g_botBrainNavLogCVarName, g_botBrainNavLogCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots break what stands in their way (vent grates, windows,
// crates) where that is quicker; 0 leaves them the ways that others opened.
char g_botBrainNavBreakCVarName[] = "bot_brain_nav_break";
char g_botBrainNavBreakCVarDefault[] = "1";
cvar_t cv_bot_brain_nav_break = { g_botBrainNavBreakCVarName, g_botBrainNavBreakCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots tell each other where they could not get through, and
// plan around that for a while; with 0 each finds out for itself. Off by
// default: on servers it did not have bots stuck clearly less often.
char g_botBrainNavBlocksCVarName[] = "bot_brain_nav_blocks";
char g_botBrainNavBlocksCVarDefault[] = "0";
cvar_t cv_bot_brain_nav_blocks = { g_botBrainNavBlocksCVarName, g_botBrainNavBlocksCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots take turns on ladders: one waits before a ladder that its
// team uses, and makes way on it. With 0 they climb into each other.
char g_botBrainNavLaddersCVarName[] = "bot_brain_nav_ladders";
char g_botBrainNavLaddersCVarDefault[] = "1";
cvar_t cv_bot_brain_nav_ladders = { g_botBrainNavLaddersCVarName, g_botBrainNavLaddersCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots take the moves people were seen to make on a map
// (maps/<map>.bbways) where that is quicker.
char g_botBrainNavWaysCVarName[] = "bot_brain_nav_ways";
char g_botBrainNavWaysCVarDefault[] = "1";
cvar_t cv_bot_brain_nav_ways = { g_botBrainNavWaysCVarName, g_botBrainNavWaysCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots take the lifts of a map; off, as rides have not been proven
// on a map as it is. They keep from under them either way.
char g_botBrainNavRideCVarName[] = "bot_brain_nav_ride";
char g_botBrainNavRideCVarDefault[] = "0";
cvar_t cv_bot_brain_nav_ride = { g_botBrainNavRideCVarName, g_botBrainNavRideCVarDefault, 0, 0.0f, nullptr };
constexpr float LogProblems = 1.0f;
constexpr float LogLandings = 2.0f;
// Lines a map may print: a server that runs one map for days must not fill
// its disk. Landings are many more: 20 rounds of ten bots that make 50 moves
// each are 10,000.
constexpr int MaxNavLogLines = 4000;
constexpr int MaxNavLogLinesWithLandings = 20000;
constexpr std::size_t MaxNavLogLineLength = 1024;

// How the moves of one kind ended in the round under way.
struct MoveCount {
    int landed = 0;
    int ended = 0;
    // Of those that landed, together.
    float seconds = 0.0f;
};

// A brush whose state the world's navigation depends on.
struct Brush {
    uint32_t model = 0;
    EHANDLE entity;
};

std::array<MoveCount, BB_ROUTE_MOVES> g_moves;
std::vector<Brush> g_brushes;
std::vector<bb_brush_state> g_brushStates;
// When the world was last told of them; negative before the first time.
float g_updateTime = -1.0f;
// The last server frame that was counted; negative before the first.
float g_frameTime = -1.0f;
BotStays g_stays;
NoWays g_noWays;
RoundTally g_tally;
// Rounds whose line was printed.
int g_rounds = 0;
// The world of the map under way, and what gives its settings and the number of the server's start; null
// without a map.
const bb_world *g_world = nullptr;
LogPairs (*g_settings)() = nullptr;
uint32_t (*g_start)() = nullptr;
// The settings last printed, and whether the start was.
std::string g_settingsLine;
bool g_startLogged = false;
// The map's name as the log writes it. As a map ends the game may already have the
// next one's.
std::string g_mapName;
uint32_t g_mapCrc = 0;
// How many learned ways its navigation has.
int g_ways = 0;
int g_logLines = 0;
bool g_logFull = false;

bool Logs(float level) {
    return cv_bot_brain_nav_log.value >= level;
}

// Prints one line of the log within its limits.
void PrintLine(const std::string &line) {
    if (g_logFull) {
        return;
    }

    if (g_logLines >= (Logs(LogLandings) ? MaxNavLogLinesWithLandings : MaxNavLogLines)) {
        g_logFull = true;
        CONSOLE_ECHO("bot_brain: log full\n");
        return;
    }

    CONSOLE_ECHO("bot_brain: %s\n", line.substr(0, MaxLineLength).c_str());
    g_logLines++;
}

// Prints the settings if they are not those last printed, and once the number of the start. That has a line of
// its own, or no two games would have the same settings.
void LogSettings() {
    if (g_settings == nullptr) {
        return;
    }

    const std::string line = SettingsLine(g_mapName, g_settings());
    if (line != g_settingsLine) {
        g_settingsLine = line;
        PrintLine(line);
    }

    const uint32_t start = g_startLogged ? 0 : g_start();
    if (start != 0) {
        g_startLogged = true;
        PrintLine(StartLine(g_mapName, start));
    }
}

// Prints one line of the log, and before a map's first one which map it is and with
// what settings: the cvar may be set after the map has started.
void LogLine(const std::string &line) {
    if (g_logLines == 0) {
        PrintLine(MapLine(g_mapName, g_mapCrc, g_ways, bb_world_graph_id(g_world)));
        LogSettings();
    }

    PrintLine(line);
}

void LogNavigation(const char *format, ...) {
    char line[MaxNavLogLineLength];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    LogLine(line);
}

// A place as the log writes it, in whole units.
std::string PlaceText(float x, float y, float z) {
    return "(" + std::to_string(std::lround(x)) + " " + std::to_string(std::lround(y)) + " "
        + std::to_string(std::lround(z)) + ")";
}

std::string PlaceText(const bb_vec3 &place) {
    return PlaceText(place.x, place.y, place.z);
}

Vector FeetOf(const CBasePlayer *player) {
    const bool ducking = (player->pev->flags & FL_DUCKING) != 0;
    return player->pev->origin + (ducking ? VEC_DUCK_HULL_MIN_Z : VEC_HULL_MIN_Z);
}

bb_vec3 ToPlace(const Vector &place) {
    return { place.x, place.y, place.z };
}

// The breakable or door drawn with a brush model of the map, or null.
CBaseEntity *FindBrush(uint32_t model) {
    const std::string name = "*" + std::to_string(model);
    CBaseEntity *entity = nullptr;
    while ((entity = UTIL_FindEntityByString(entity, "model", name.c_str())) != nullptr) {
        if (FClassnameIs(entity->pev, "func_breakable") || FClassnameIs(entity->pev, "func_door")) {
            return entity;
        }
    }

    return nullptr;
}

bb_brush_state DescribeBrush(Brush &brush) {
    bb_brush_state state {};
    state.model = brush.model;
    CBaseEntity *entity = brush.entity;
    if (entity == nullptr) {
        state.flags = BB_BRUSH_GONE;
        return state;
    }

    const entvars_t *variables = entity->pev;
    const bool breakable = FClassnameIs(entity->pev, "func_breakable");
    if (variables->solid == SOLID_NOT) {
        state.flags |= BB_BRUSH_GONE;
    } else if (breakable && variables->takedamage == DAMAGE_YES && static_cast<CBreakable *>(entity)->IsBreakable()) {
        state.flags |= BB_BRUSH_BREAKABLE;
        state.health = variables->health;
    }

    state.origin = { variables->origin.x, variables->origin.y, variables->origin.z };
    state.velocity = { variables->velocity.x, variables->velocity.y, variables->velocity.z };
    return state;
}

// What an entity in the way of a bot is to a route.
bb_obstacle ObstacleKind(CBaseEntity *entity) {
    if (entity->IsPlayer() || (entity->pev->flags & FL_MONSTER) != 0) {
        return BB_OBSTACLE_PERSON;
    }

    const int state = entity->GetToggleState();
    const bool moves = entity->pev->velocity != g_vecZero || entity->pev->avelocity != g_vecZero;
    return state == TS_GOING_UP || state == TS_GOING_DOWN || moves ? BB_OBSTACLE_MOVING : BB_OBSTACLE_MAP;
}

// The entity a player's hull meets within half a player's width toward yaw (degrees);
// hit says whether it meets anything. Null for the world.
CBaseEntity *InFront(CCSBot *bot, float yaw, bool &hit) {
    // One cell of the generated navigation.
    constexpr float ProbeDistance = 16.0f;
    constexpr float DegreesToRadians = static_cast<float>(M_PI) / 180.0f;
    const Vector toward(std::cos(yaw * DegreesToRadians), std::sin(yaw * DegreesToRadians), 0.0f);
    TraceResult result;
    const int hull = (bot->pev->flags & FL_DUCKING) != 0 ? head_hull : human_hull;
    UTIL_TraceHull(bot->pev->origin, bot->pev->origin + toward * ProbeDistance, dont_ignore_monsters, hull,
        bot->edict(), &result);
    hit = result.flFraction < 1.0f || result.fStartSolid || result.fAllSolid;
    CBaseEntity *entity = hit && result.pHit != nullptr ? CBaseEntity::Instance(result.pHit) : nullptr;
    return entity != nullptr && !FClassnameIs(entity->pev, "worldspawn") ? entity : nullptr;
}

// Why a bot with this route need not get on; stands: for a reason of the host's.
StayExcuse Excuse(const CCSBot *bot, const bb_route_result &route, bool stands) {
    // Nearer to the end of its way than this, a bot is about where it should be.
    constexpr float ArrivedDistance = 100.0f;
    // A fight keeps a bot where it is, and so does waiting for its enemy to
    // show up again.
    constexpr float EnemySeconds = 5.0f;
    // One that breaks something, waits for its turn or takes a lift stands for it,
    // and its route gives up in time.
    constexpr uint32_t Stands = BB_ROUTE_BREAK | BB_ROUTE_WAIT | BB_ROUTE_RIDE;
    if (stands || (route.flags & Stands) != 0) {
        return StayExcuse::Stands;
    }

    if ((route.flags & BB_ROUTE_PATH) == 0) {
        return StayExcuse::NoWay;
    }

    // Not a number would be no arrival.
    if (!(route.remaining >= ArrivedDistance)) {
        return StayExcuse::Arrived;
    }

    if (CSGameRules()->IsFreezePeriod()) {
        return StayExcuse::Freeze;
    }

    const bool fights = bot->IsAttacking() || !(bot->GetTimeSinceLastSawEnemy() >= EnemySeconds);
    return fights ? StayExcuse::Fight : StayExcuse::None;
}

const char *StandsOn(CCSBot *bot) {
    // The game's waterlevel from the waist up.
    constexpr int DeepWater = 2;
    if (bot->IsOnLadder()) {
        return "ladder";
    }

    if ((bot->pev->flags & FL_ONGROUND) != 0) {
        return "ground";
    }

    return bot->pev->waterlevel >= DeepWater ? "water" : "air";
}

// Logs a stay that has just begun to count.
void LogStay(CCSBot *bot, const bb_world *world, const bb_route_result &route, const BotBrainNavWatch &watch,
    const BotStay &stay) {
    StayFacts facts;
    facts.goal = route.goal;
    const int region = bb_world_region(world, ToPlace(watch.destination));
    facts.holds = watch.sent != BotSent::Nowhere && region >= 0
        && bb_world_region(world, ToPlace(FeetOf(bot))) == region;
    facts.sent = watch.sent;
    facts.left = route.remaining;
    facts.next = route.next;
    facts.move = route.next_move;
    facts.on = StandsOn(bot);
    bool hit = false;
    // The trace leaves its result in the game's globals, where the log must not
    // change what the game may still read.
    const globalvars_t globals = *gpGlobals;
    CBaseEntity *entity = InFront(bot, route.path_yaw, hit);
    *gpGlobals = globals;
    if (entity != nullptr) {
        facts.front = entity->IsPlayer() ? "player" : STRING(entity->pev->classname);
    } else if (hit) {
        facts.front = "world";
    }

    g_tally.Stay();
    LogLine(StuckLine(g_mapName, stay, facts));
}

// Ends every stay, and prints what the round came to.
void EndRound(StayEnd how) {
    for (int bot = 1; bot <= MaxPlayers; bot++) {
        const StayNews news = g_stays.End(bot, how, gpGlobals->time);
        if (news.ended && Logs(LogProblems)) {
            LogLine(UnstuckLine(g_mapName, news));
        }
    }

    std::string moves;
    for (std::size_t move = 0; move < g_moves.size(); move++) {
        const MoveCount &count = g_moves[move];
        if (count.ended == 0) {
            continue;
        }

        constexpr std::size_t MaxCountLength = 96;
        char text[MaxCountLength];
        const float seconds = count.landed > 0 ? count.seconds / static_cast<float>(count.landed) : 0.0f;
        std::snprintf(text, sizeof(text), "%s %s %d/%d %.1f s", moves.empty() ? "" : ",",
            bb_route_move_name(static_cast<int32_t>(move)), count.landed, count.ended, seconds);
        moves += text;
    }

    g_moves = {};
    const int throws = BotBrainGrenades_TakeThrows();
    if (!Logs(LogProblems)) {
        g_tally.Clear();
        return;
    }

    if (!moves.empty()) {
        LogLine("moves " + g_mapName + moves);
    }

    g_tally.Throws(throws);
    g_tally.Blinded(BotBrainSenses_Blinded());
    const std::string round = g_tally.Line(g_mapName, g_rounds + 1);
    g_tally.Clear();
    if (!round.empty()) {
        g_rounds++;
        LogLine(round);
    }
}

} // namespace

void BotBrainNav_RegisterCVars() {
    CVAR_REGISTER(&cv_bot_brain_nav_break);
    CVAR_REGISTER(&cv_bot_brain_nav_blocks);
    CVAR_REGISTER(&cv_bot_brain_nav_ladders);
    CVAR_REGISTER(&cv_bot_brain_nav_log);
    CVAR_REGISTER(&cv_bot_brain_nav_ride);
    CVAR_REGISTER(&cv_bot_brain_nav_ways);
}

void BotBrainNav_Start(bb_world *world, LogPairs (*settings)(), uint32_t (*start)()) {
    BotBrainNav_Stop();
    g_world = world;
    g_settings = settings;
    g_start = start;
    g_mapName = LogWord(STRING(gpGlobals->mapname));
    g_mapCrc = bb_world_map_crc(world);
    g_ways = bb_world_ways(world);
    std::vector<uint32_t> models(bb_world_brushes(world, nullptr, 0));
    bb_world_brushes(world, models.data(), static_cast<uint32_t>(models.size()));
    for (const uint32_t model : models) {
        // One without an entity is never told of, and stays as the map has it: a
        // lift that is not there is not taken.
        CBaseEntity *entity = FindBrush(model);
        if (entity != nullptr) {
            Brush brush;
            brush.model = model;
            brush.entity = entity;
            g_brushes.push_back(brush);
        }
    }
}

bool BotBrainNav_Logs() {
    return Logs(LogProblems);
}

void BotBrainNav_Print(const char *line) {
    if (Logs(LogProblems)) {
        LogNavigation("%s", line);
    }
}

void BotBrainNav_Stop() {
    // No map ends as the server starts.
    if (g_settings != nullptr) {
        EndRound(StayEnd::Gone);
        BotBrainSenses_NewRound(g_mapName);
    }

    g_moves = {};
    g_stays.Clear();
    g_noWays.Clear();
    g_tally.Clear();
    g_rounds = 0;
    g_world = nullptr;
    g_settings = nullptr;
    g_start = nullptr;
    g_settingsLine.clear();
    g_startLogged = false;
    g_mapName.clear();
    g_brushes.clear();
    g_brushStates.clear();
    g_updateTime = -1.0f;
    g_frameTime = -1.0f;
    g_mapCrc = 0;
    g_ways = 0;
    g_logLines = 0;
    g_logFull = false;
}

void BotBrainNav_Frame() {
    if (g_frameTime == gpGlobals->time) {
        return;
    }

    g_frameTime = gpGlobals->time;
    if (Logs(LogProblems)) {
        g_tally.Frame(gpGlobals->time);
    }
}

void BotBrainNav_Update(bb_world *world, const bb_player_state *players, uint32_t count) {
    if (g_updateTime == gpGlobals->time) {
        return;
    }

    g_updateTime = gpGlobals->time;
    bb_world_set_players(world, players, count, gpGlobals->time);
    if (g_brushes.empty()) {
        return;
    }

    g_brushStates.clear();
    for (Brush &brush : g_brushes) {
        g_brushStates.push_back(DescribeBrush(brush));
    }

    bb_world_set_brushes(world, g_brushStates.data(), static_cast<uint32_t>(g_brushStates.size()));
}

void BotBrainNav_NewRound(bb_world *world) {
    bb_world_new_round(world);
    EndRound(StayEnd::Round);
    BotBrainSenses_NewRound(g_mapName);
    // Before a map's first line there is nothing to compare them with.
    if (Logs(LogProblems) && g_logLines > 0) {
        LogSettings();
    }
}

uint32_t BotBrainNav_MovementFlags(CCSBot *bot, const BotBrainNavCommand &last) {
    // How long after the last sight of an enemy, and after the last hit by
    // one, a bot minds its way again.
    constexpr float QuietSeconds = 1.0f;
    constexpr float HurtSeconds = 3.0f;
    const bool frozen = CSGameRules()->IsFreezePeriod() || last.stands;
    uint32_t flags = frozen ? static_cast<uint32_t>(BB_MOVEMENT_FROZEN) : 0u;
    // What a knife does not reach takes a gun.
    const bool needsGun = (last.routeFlags & BB_ROUTE_BREAK) != 0 && (last.routeFlags & BB_ROUTE_KNIFE) == 0;
    const bool hasGun = !bot->IsPrimaryWeaponEmpty() || !bot->IsPistolEmpty();
    if (cv_bot_brain_nav_break.value != 0.0f && (!needsGun || hasGun)) {
        flags |= BB_MOVEMENT_BREAKS;
    }

    if (cv_bot_brain_nav_blocks.value != 0.0f) {
        flags |= BB_MOVEMENT_SHARES_BLOCKS;
    }

    if (cv_bot_brain_nav_ladders.value != 0.0f && !last.zbotRuns) {
        flags |= BB_MOVEMENT_LADDER_TURNS;
    }

    if (cv_bot_brain_nav_ways.value != 0.0f && !last.ledElsewhere) {
        flags |= BB_MOVEMENT_WAYS;
    }

    // Hostages would stay behind.
    if (bot->GetHostageEscortCount() > 0) {
        flags |= BB_MOVEMENT_ESCORTS;
    } else if (cv_bot_brain_nav_ride.value != 0.0f) {
        flags |= BB_MOVEMENT_RIDES;
    }

    if (last.noShot) {
        flags |= BB_MOVEMENT_NO_SHOT;
    }

    // A bot that runs from the bomb has to get through, whoever shoots at it.
    const bool disturbed = bot->GetTimeSinceLastSawEnemy() < QuietSeconds || bot->GetTimeSinceAttacked() < HurtSeconds
        || last.handsFull;
    if (bot->IsAttacking() || (disturbed && !bot->IsEscapingFromBomb())) {
        flags |= BB_MOVEMENT_BUSY;
    }

    return flags;
}

void BotBrainNav_Errand(CCSBot *bot, const char *what, int mate) {
    if (!Logs(LogProblems)) {
        return;
    }

    const Vector feet = FeetOf(bot);
    const std::string whom = mate != 0 ? " mate " + std::to_string(mate) : std::string();
    LogNavigation("errand %s %d %s %s time %.1f%s", g_mapName.c_str(), bot->entindex(), what,
        PlaceText(feet.x, feet.y, feet.z).c_str(), gpGlobals->time, whom.c_str());
}

void BotBrainNav_Event(CCSBot *bot, const bb_route_event &event) {
    if (event.kind == BB_ROUTE_EVENT_NONE || event.move < 0 || event.move >= BB_ROUTE_MOVES) {
        return;
    }

    const bool landed = event.kind == BB_ROUTE_EVENT_LANDED;
    // One that waited in vain never began.
    const bool began = landed || event.cause != BB_ROUTE_CAUSE_WAITED;
    MoveCount &count = g_moves[static_cast<std::size_t>(event.move)];
    count.ended += began ? 1 : 0;
    if (landed) {
        count.landed++;
        count.seconds += event.seconds;
    }

    if (!Logs(landed ? LogLandings : LogProblems)) {
        return;
    }

    // Whether a fight may have got in the way.
    constexpr float EnemySeconds = 1.0f;
    LogLine(MoveLine(g_mapName, event, bot->GetTimeSinceLastSawEnemy() <= EnemySeconds));
}

void BotBrainNav_Died(CBasePlayer *victim) {
    const StayNews news = g_stays.End(victim->entindex(), StayEnd::Died, gpGlobals->time);
    if (news.ended && Logs(LogProblems)) {
        LogLine(UnstuckLine(g_mapName, news));
    }

    CBaseEntity *killer = CBaseEntity::Instance(victim->pev->dmg_inflictor);
    const bool byPlayer = killer != nullptr && killer->IsPlayer();
    if (byPlayer || (victim->m_bitsDamageType & DMG_CRUSH) == 0 || !Logs(LogProblems)) {
        return;
    }

    const Vector feet = FeetOf(victim);
    LogNavigation("crushed %s %s by %s", g_mapName.c_str(), PlaceText(feet.x, feet.y, feet.z).c_str(),
        LogWord(killer != nullptr ? STRING(killer->pev->classname) : "world").c_str());
}

bb_push BotBrainNav_Push(CCSBot *bot, const usercmd_t &cmd, const char *&className) {
    constexpr float RadiansToDegrees = 180.0f / static_cast<float>(M_PI);
    className = "world";
    bb_push push {};
    push.yaw = cmd.viewangles.y + std::atan2(-cmd.sidemove, cmd.forwardmove) * RadiansToDegrees;
    push.speed = std::sqrt(cmd.forwardmove * cmd.forwardmove + cmd.sidemove * cmd.sidemove);
    push.obstacle = BB_OBSTACLE_NONE;
    if (cv_bot_brain_nav_blocks.value == 0.0f || !(push.speed > 0.0f)) {
        return push;
    }

    const float yaw = push.yaw / RadiansToDegrees;
    const Vector toward(std::cos(yaw), std::sin(yaw), 0.0f);
    const float along = DotProduct(bot->pev->velocity, toward);
    if (along >= BB_PUSH_STUCK_SHARE * Q_min(push.speed, bot->pev->maxspeed)) {
        return push;
    }

    bool hit = false;
    CBaseEntity *entity = InFront(bot, push.yaw, hit);
    if (!hit) {
        return push;
    }

    push.obstacle = BB_OBSTACLE_MAP;
    if (entity != nullptr) {
        className = STRING(entity->pev->classname);
        push.obstacle = ObstacleKind(entity);
    }

    return push;
}

void BotBrainNav_Blocked(const bb_block &block, const char *className) {
    if (!Logs(LogProblems)) {
        return;
    }

    LogNavigation("blocked %s %s -> %s strikes %u for %.0f s by %s", g_mapName.c_str(),
        PlaceText(block.from).c_str(), PlaceText(block.to).c_str(), block.strikes, block.seconds,
        LogWord(className).c_str());
}

void BotBrainNav_Way(CCSBot *bot, BotSent sent, const Vector &destination, bool found) {
    if (!Logs(LogProblems)) {
        return;
    }

    const bb_vec3 to = ToPlace(destination);
    if (g_noWays.Follow(bot->entindex(), sent, to, found, gpGlobals->time)) {
        LogLine(NoWayLine(g_mapName, ToPlace(FeetOf(bot)), to, sent));
    }
}

void BotBrainNav_Watch(CCSBot *bot, const bb_world *world, const bb_route_result &route, const usercmd_t &cmd,
    const BotBrainNavWatch &watch) {
    if (!Logs(LogProblems)) {
        return;
    }

    const int index = bot->entindex();
    const float now = gpGlobals->time;
    BotStand stand;
    stand.time = now;
    stand.feet = ToPlace(FeetOf(bot));
    stand.excuse = Excuse(bot, route, watch.stands);
    stand.mover = watch.mover;
    stand.policyKeys = watch.policyKeys;
    stand.keys = cmd.forwardmove != 0.0f || cmd.sidemove != 0.0f;
    stand.zbotKeys = watch.zbotKeys;
    stand.throwing = watch.throwing;
    stand.clock = watch.stall;
    const StayNews news = g_stays.Follow(index, stand);
    if (news.ended) {
        LogLine(UnstuckLine(g_mapName, news));
    }

    if (news.began) {
        LogStay(bot, world, route, watch, news.stay);
    }

    if (!CSGameRules()->IsFreezePeriod()) {
        g_tally.Command(index, bot->m_iTeam == TERRORIST, now, watch.mover, watch.decided, watch.noWay);
    }
}
