#include "precompiled.h"

#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "bot_brain_nav.h"

namespace {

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
// (maps/<map>.bbways) where that is quicker. Off by default: they land, but
// nobody has measured whether bots that take them move like people and win as
// often.
char g_botBrainNavWaysCVarName[] = "bot_brain_nav_ways";
char g_botBrainNavWaysCVarDefault[] = "0";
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
constexpr int MaxNavLogLines = 2000;
constexpr int MaxNavLogLinesWithLandings = 20000;
constexpr std::size_t MaxNavLogLineLength = 1024;

// How the moves of one kind ended in the round under way.
struct MoveCount {
    int landed = 0;
    int ended = 0;
    // Of those that landed, together.
    float seconds = 0.0f;
};

// A bot's stay near one place.
struct Stay {
    Vector place;
    float since = 0.0f;
    float lastTime = 0.0f;
    // How much of the stay movement keys were down.
    float pressedSeconds = 0.0f;
    bool known = false;
    // Logged; the bot has to leave the place before it is again.
    bool reported = false;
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
// By entity index.
std::array<Stay, MAX_CLIENTS + 1> g_stays;
uint32_t g_mapCrc = 0;
// How many learned ways its navigation has.
int g_ways = 0;
int g_logLines = 0;
bool g_logFull = false;

bool Logs(float level) {
    return cv_bot_brain_nav_log.value >= level;
}

// Prints one line of the log, and before a map's first one which map it is:
// the cvar may be set after the map has started.
void LogNavigation(const char *format, ...) {
    if (g_logFull) {
        return;
    }

    if (g_logLines >= (Logs(LogLandings) ? MaxNavLogLinesWithLandings : MaxNavLogLines)) {
        g_logFull = true;
        CONSOLE_ECHO("bot_brain: log full\n");
        return;
    }

    if (g_logLines == 0) {
        CONSOLE_ECHO("bot_brain: map %s crc %08x ways %d\n", STRING(gpGlobals->mapname), g_mapCrc, g_ways);
        g_logLines++;
    }

    char line[MaxNavLogLineLength];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    CONSOLE_ECHO("bot_brain: %s\n", line);
    g_logLines++;
}

// A place as the log writes it, in whole units.
std::string PlaceText(float x, float y, float z) {
    return "(" + std::to_string(std::lround(x)) + " " + std::to_string(std::lround(y)) + " "
        + std::to_string(std::lround(z)) + ")";
}

std::string PlaceText(const bb_vec3 &place) {
    return PlaceText(place.x, place.y, place.z);
}

const char *CauseName(int32_t cause) {
    switch (cause) {
    case BB_ROUTE_CAUSE_TIME:
        return "time";
    case BB_ROUTE_CAUSE_WAITED:
        return "waited";
    case BB_ROUTE_CAUSE_TURNED_BACK:
        return "turned-back";
    case BB_ROUTE_CAUSE_JUMPED_OFF:
        return "jumped-off";
    default:
        return "unknown";
    }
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

// Whether a bot with this route should be getting on.
bool ShouldGetOn(const CCSBot *bot, const bb_route_result &route) {
    // Nearer to the end of its way than this, a bot is about where it should be.
    constexpr float ArrivedDistance = 100.0f;
    // A fight keeps a bot where it is, and so does waiting for its enemy to
    // show up again.
    constexpr float EnemySeconds = 5.0f;
    // One that breaks something, waits for its turn or takes a lift stands for it,
    // and its route gives up in time.
    constexpr uint32_t Stands = BB_ROUTE_BREAK | BB_ROUTE_WAIT | BB_ROUTE_RIDE;
    return (route.flags & BB_ROUTE_PATH) != 0 && (route.flags & Stands) == 0
        && route.remaining >= ArrivedDistance && !CSGameRules()->IsFreezePeriod() && !bot->IsAttacking()
        && bot->GetTimeSinceLastSawEnemy() >= EnemySeconds;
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

void BotBrainNav_Start(bb_world *world) {
    BotBrainNav_Stop();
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

void BotBrainNav_Stop() {
    g_moves = {};
    g_stays = {};
    g_brushes.clear();
    g_brushStates.clear();
    g_updateTime = -1.0f;
    g_mapCrc = 0;
    g_ways = 0;
    g_logLines = 0;
    g_logFull = false;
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
    if (!moves.empty() && Logs(LogProblems)) {
        LogNavigation("moves %s%s", STRING(gpGlobals->mapname), moves.c_str());
    }
}

uint32_t BotBrainNav_MovementFlags(CCSBot *bot, const BotBrainNavCommand &last) {
    // How long after the last sight of an enemy, and after the last hit by
    // one, a bot minds its way again.
    constexpr float QuietSeconds = 1.0f;
    constexpr float HurtSeconds = 3.0f;
    uint32_t flags = CSGameRules()->IsFreezePeriod() ? static_cast<uint32_t>(BB_MOVEMENT_FROZEN) : 0u;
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
    if (cv_bot_brain_nav_ride.value != 0.0f && bot->GetHostageEscortCount() == 0) {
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
    const char *enemy = bot->GetTimeSinceLastSawEnemy() <= EnemySeconds ? "yes" : "no";
    const std::string cause = landed ? "" : std::string(" ") + CauseName(event.cause);
    LogNavigation("%s %s %s -> %s %s%s after %.1f s enemy %s", landed ? "landed" : "failed",
        STRING(gpGlobals->mapname), PlaceText(event.from).c_str(), PlaceText(event.to).c_str(),
        bb_route_move_name(event.move), cause.c_str(), event.seconds, enemy);
}

void BotBrainNav_Died(CBasePlayer *victim) {
    CBaseEntity *killer = CBaseEntity::Instance(victim->pev->dmg_inflictor);
    const bool byPlayer = killer != nullptr && killer->IsPlayer();
    if (byPlayer || (victim->m_bitsDamageType & DMG_CRUSH) == 0 || !Logs(LogProblems)) {
        return;
    }

    const bool ducking = (victim->pev->flags & FL_DUCKING) != 0;
    const Vector feet = victim->pev->origin + (ducking ? VEC_DUCK_HULL_MIN_Z : VEC_HULL_MIN_Z);
    LogNavigation("crushed %s %s by %s", STRING(gpGlobals->mapname), PlaceText(feet.x, feet.y, feet.z).c_str(),
        killer != nullptr ? STRING(killer->pev->classname) : "world");
}

bb_push BotBrainNav_Push(CCSBot *bot, const usercmd_t &cmd, const char *&className) {
    // One cell of the generated navigation, half a player's width.
    constexpr float ProbeDistance = 16.0f;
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

    TraceResult result;
    const int hull = (bot->pev->flags & FL_DUCKING) != 0 ? head_hull : human_hull;
    UTIL_TraceHull(bot->pev->origin, bot->pev->origin + toward * ProbeDistance, dont_ignore_monsters, hull,
        bot->edict(), &result);
    if (result.flFraction >= 1.0f && !result.fStartSolid && !result.fAllSolid) {
        return push;
    }

    push.obstacle = BB_OBSTACLE_MAP;
    CBaseEntity *entity = result.pHit != nullptr ? CBaseEntity::Instance(result.pHit) : nullptr;
    if (entity != nullptr && !FClassnameIs(entity->pev, "worldspawn")) {
        className = STRING(entity->pev->classname);
        push.obstacle = ObstacleKind(entity);
    }

    return push;
}

void BotBrainNav_Blocked(const bb_block &block, const char *className) {
    if (!Logs(LogProblems)) {
        return;
    }

    LogNavigation("blocked %s %s -> %s strikes %u for %.0f s by %s", STRING(gpGlobals->mapname),
        PlaceText(block.from).c_str(), PlaceText(block.to).c_str(), block.strikes, block.seconds, className);
}

void BotBrainNav_WatchForStuck(CCSBot *bot, const bb_route_result &route, const usercmd_t &cmd) {
    // A bot within a player's width of one place for longer than anything
    // that frees blocked bots takes is one nothing helped.
    constexpr float StuckRadius = 32.0f;
    constexpr float StuckSeconds = 5.0f;
    // Between two commands of a bot that is alive and watched.
    constexpr float MaxCommandGap = 0.5f;
    constexpr float PushingShare = 0.5f;
    if (!Logs(LogProblems)) {
        return;
    }

    const int index = bot->entindex();
    if (index < 1 || index >= static_cast<int>(g_stays.size())) {
        return;
    }

    Stay &stay = g_stays[static_cast<std::size_t>(index)];
    const bool ducking = (bot->pev->flags & FL_DUCKING) != 0;
    const Vector feet = bot->pev->origin + (ducking ? VEC_DUCK_HULL_MIN_Z : VEC_HULL_MIN_Z);
    const float now = gpGlobals->time;
    const float elapsed = now - stay.lastTime;
    if (!stay.known || elapsed < 0.0f || elapsed > MaxCommandGap || (feet - stay.place).Length() > StuckRadius) {
        stay = Stay {};
        stay.known = true;
        stay.place = feet;
        stay.since = now;
        stay.lastTime = now;
        return;
    }

    stay.lastTime = now;
    if (!ShouldGetOn(bot, route)) {
        // The time starts again; the place too, unless it was logged.
        stay.since = now;
        stay.pressedSeconds = 0.0f;
        if (!stay.reported) {
            stay.place = feet;
        }

        return;
    }

    if (cmd.forwardmove != 0.0f || cmd.sidemove != 0.0f) {
        stay.pressedSeconds += elapsed;
    }

    const float stayed = now - stay.since;
    if (stay.reported || stayed < StuckSeconds) {
        return;
    }

    stay.reported = true;
    LogNavigation("stuck %s %s %s %.1f s to %s", STRING(gpGlobals->mapname),
        PlaceText(stay.place.x, stay.place.y, stay.place.z).c_str(),
        stay.pressedSeconds >= PushingShare * stayed ? "pushing" : "standing", stayed, PlaceText(route.goal).c_str());
}
