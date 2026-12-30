#include "precompiled.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "bot_brain_grenade_log.h"

namespace {

// Whether learned bots' grenades are logged. cvar_t takes writable strings.
char g_logCVarName[] = "bot_brain_grenade_log";
char g_logCVarDefault[] = "0";
cvar_t cv_bot_brain_grenade_log = { g_logCVarName, g_logCVarDefault, 0, 0.0f, nullptr };

constexpr std::size_t PlanCount = static_cast<std::size_t>(GrenadePlan::Count);
constexpr std::size_t ReasonCount = static_cast<std::size_t>(GrenadeReason::Count);
constexpr std::array<const char *, PlanCount> PlanNames = { "hidden", "smoke", "entry", "people" };
constexpr std::array<const char *, ReasonCount> ReasonNames = { "none-carried", "bomb-carrier", "done", "quiet",
    "contested", "rate", "place", "distance", "sight", "shared", "reach", "presence", "no-flight", "narrow", "blocked",
    "enemy", "too-long", "ladder", "bomb", "died", "round-over" };

// The kinds in the order the log counts them.
struct LoggedKind {
    int weaponId;
    const char *name;
};

constexpr std::array<LoggedKind, 3> Kinds = { { { WEAPON_HEGRENADE, "explosive" }, { WEAPON_FLASHBANG, "flash" },
    { WEAPON_SMOKEGRENADE, "smoke" } } };
using KindCounts = std::array<int, Kinds.size()>;

// An enemy near a burst this long after it still counts, as for people's
// throws in tools/botbrain_grenades.py.
constexpr float WatchSeconds = 6.0f;
constexpr float WatchIntervalSeconds = 0.1f;
// A flash blinds this far (the game's radius of 1500 for its damage of 4)
// whoever has it within this angle of the view.
constexpr float FlashRadius = 1500.0f;
constexpr float FlashHalfAngleCosine = 0.5f;
// A grenade is older than this only when its burst was missed.
constexpr float LongestFlightSeconds = 10.0f;
constexpr float NobodyNear = -1.0f;
constexpr std::size_t MaxLineLength = 700;

struct Release {
    GrenadePlan plan = GrenadePlan::Hidden;
    int weaponId = 0;
    float time = 0.0f;
    Vector from;
    float speed = 0.0f;
    Vector burst;
    Vector target;
};

// One life of a bot in one round.
struct GrenadeLife {
    bool open = false;
    int spawns = -1;
    float round = 0.0f;
    bool terrorist = false;
    float since = 0.0f;
    float until = 0.0f;
    int money = 0;
    KindCounts carried {};
    KindCounts thrown {};
    int asked = 0;
    std::array<std::array<int, ReasonCount>, PlanCount> refused {};
};

struct BotLog {
    GrenadeLife life;
    // Bought since the last life ended: bots buy before the round is under way.
    KindCounts beforeBuying {};
    KindCounts bought {};
    std::optional<int> moneyBeforeBuying;
    std::vector<Release> releases;
};

// A burst until WatchSeconds after it.
struct LoggedBurst {
    std::string text;
    int team = 0;
    Vector place;
    float time = 0.0f;
    float round = 0.0f;
    float least = NobodyNear;
    float nextLook = 0.0f;
    std::string seenBy;
};

// By entity index.
std::array<BotLog, MAX_CLIENTS + 1> g_bots;
std::vector<LoggedBurst> g_bursts;
// As the map ends the game may already have the next one's name.
std::string g_mapName;

const char *NameOf(GrenadePlan plan) {
    return PlanNames[static_cast<std::size_t>(plan)];
}

const char *NameOf(GrenadeReason reason) {
    return ReasonNames[static_cast<std::size_t>(reason)];
}

const char *KindName(int weaponId) {
    const auto kind = std::find_if(Kinds.begin(), Kinds.end(),
        [weaponId](const LoggedKind &other) { return other.weaponId == weaponId; });
    return kind != Kinds.end() ? kind->name : "none";
}

const char *SideName(bool terrorist) {
    return terrorist ? "T" : "CT";
}

template <typename... Values>
std::string Text(const char *format, Values... values) {
    std::array<char, MaxLineLength> text {};
    std::snprintf(text.data(), text.size(), format, values...);
    return text.data();
}

void PrintLine(const std::string &line) {
    CONSOLE_ECHO("bot_brain: grenade %s\n", line.substr(0, MaxLineLength).c_str());
}

float RoundSeconds() {
    return gpGlobals->time - CSGameRules()->m_fRoundStartTime;
}

BotLog *LogOf(CBaseEntity *bot) {
    const int index = bot->entindex();
    return GrenadeLog_On() && index > 0 && index < static_cast<int>(g_bots.size()) ? &g_bots[index] : nullptr;
}

KindCounts CarriedBy(CCSBot *bot) {
    KindCounts counts {};
    for (CBasePlayerItem *item = bot->m_rgpPlayerItems[GRENADE_SLOT]; item != nullptr; item = item->m_pNext) {
        for (std::size_t kind = 0; kind < Kinds.size(); kind++) {
            const int ammo = static_cast<CBasePlayerWeapon *>(item)->m_iPrimaryAmmoType;
            if (item->m_iId == Kinds[kind].weaponId && ammo >= 0 && ammo < MAX_AMMO_SLOTS) {
                counts[kind] = bot->m_rgAmmo[ammo];
            }
        }
    }

    return counts;
}

std::string CountsText(const KindCounts &counts) {
    return Text("%d %d %d", counts[0], counts[1], counts[2]);
}

// How far the nearest living enemy of team is from place, NobodyNear when none
// lives.
float NearestEnemy(int team, const Vector &place) {
    float nearest = NobodyNear;
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player) || !player->IsAlive() || player->m_iTeam == team
            || (player->m_iTeam != TERRORIST && player->m_iTeam != CT)) {
            continue;
        }

        const float distance = (player->pev->origin - place).Length();
        nearest = nearest < 0.0f ? distance : std::min(nearest, distance);
    }

    return nearest;
}

// Whether a flash at place goes off before the player's eyes.
bool SeesFlash(CBasePlayer *player, const Vector &place) {
    const Vector eye = player->pev->origin + player->pev->view_ofs;
    const Vector gap = place - eye;
    const float distance = gap.Length();
    if (distance > FlashRadius) {
        return false;
    }

    UTIL_MakeVectors(player->pev->v_angle);
    TraceResult trace;
    UTIL_TraceLine(eye, place, ignore_monsters, player->edict(), &trace);
    return trace.flFraction >= 1.0f && DotProduct(gpGlobals->v_forward, gap) >= FlashHalfAngleCosine * distance;
}

void EndLife(BotLog &log) {
    GrenadeLife &life = log.life;
    if (!life.open) {
        return;
    }

    std::string refused;
    for (std::size_t plan = 0; plan < PlanCount; plan++) {
        for (std::size_t reason = 0; reason < ReasonCount; reason++) {
            if (life.refused[plan][reason] > 0) {
                refused += Text("%s%s/%s:%d", refused.empty() ? "" : ",", PlanNames[plan], ReasonNames[reason],
                    life.refused[plan][reason]);
            }
        }
    }

    // The refusals come last: a line too long for them keeps the rest.
    PrintLine("life " + g_mapName
        + Text(" %s lived %.1f money %d bought ", SideName(life.terrorist), life.until - life.since,
            log.moneyBeforeBuying.value_or(life.money))
        + CountsText(log.bought) + " carried " + CountsText(life.carried) + " threw " + CountsText(life.thrown)
        + Text(" asked %d refused ", life.asked) + (refused.empty() ? "-" : refused));
    life = GrenadeLife();
    log.bought = {};
    log.moneyBeforeBuying.reset();
}

void EndBurst(const LoggedBurst &burst, float later) {
    PrintLine(burst.text + Text(" least %.0f later %.0f", burst.least, later) + burst.seenBy);
}

// Where the bot's grenade, about to go off, is: false when it is not found.
bool FindGrenade(CBaseEntity *thrower, bool explosive, Vector &place) {
    CBaseEntity *entity = nullptr;
    while ((entity = UTIL_FindEntityByClassname(entity, "grenade")) != nullptr) {
        CGrenade *grenade = static_cast<CGrenade *>(entity);
        // An explosive has no model any more as it tells of its burst.
        if (grenade->pev->owner == thrower->edict() && !grenade->m_bIsC4 && !grenade->m_bDetonated
            && FStringNull(grenade->pev->model) == explosive && grenade->pev->dmgtime <= gpGlobals->time) {
            place = grenade->pev->origin;
            return true;
        }
    }

    return false;
}

} // namespace

void GrenadeLog_RegisterCVars() {
    CVAR_REGISTER(&cv_bot_brain_grenade_log);
}

bool GrenadeLog_On() {
    return cv_bot_brain_grenade_log.value != 0.0f;
}

void GrenadeLog_Reset() {
    for (const LoggedBurst &burst : g_bursts) {
        EndBurst(burst, NobodyNear);
    }

    g_bursts.clear();
    for (BotLog &log : g_bots) {
        EndLife(log);
        log = BotLog();
    }

    g_mapName.clear();
}

void GrenadeLog_Live(CCSBot *bot) {
    BotLog *log = LogOf(bot);
    if (log == nullptr) {
        return;
    }

    if (g_mapName.empty()) {
        g_mapName = STRING(gpGlobals->mapname);
    }

    GrenadeLife &life = log->life;
    const float round = CSGameRules()->m_fRoundStartTime;
    if (life.open && (life.spawns != bot->m_iNumSpawns || life.round != round)) {
        EndLife(*log);
    }

    if (CSGameRules()->IsFreezePeriod()) {
        return;
    }

    if (!life.open) {
        life = GrenadeLife();
        life.open = true;
        life.spawns = bot->m_iNumSpawns;
        life.round = round;
        life.terrorist = bot->m_iTeam == TERRORIST;
        life.since = gpGlobals->time;
        life.money = bot->m_iAccount;
    }

    life.until = gpGlobals->time;
    const KindCounts carried = CarriedBy(bot);
    for (std::size_t kind = 0; kind < Kinds.size(); kind++) {
        life.carried[kind] = std::max(life.carried[kind], carried[kind]);
    }
}

void GrenadeLog_Asked(CCSBot *bot) {
    BotLog *log = LogOf(bot);
    if (log != nullptr) {
        log->life.asked++;
    }
}

void GrenadeLog_Refused(CCSBot *bot, GrenadePlan plan, GrenadeReason reason) {
    BotLog *log = LogOf(bot);
    if (log == nullptr) {
        return;
    }

    int &count = log->life.refused[static_cast<std::size_t>(plan)][static_cast<std::size_t>(reason)];
    // A bot is asked twice a second: the first time is told, the life's line counts
    // the rest.
    if (count == 0) {
        PrintLine("refused " + g_mapName
            + Text(" %s %s at %.1f reason %s", NameOf(plan), SideName(bot->m_iTeam == TERRORIST), RoundSeconds(),
                NameOf(reason)));
    }

    count++;
}

void GrenadeLog_BeforeBuying(CCSBot *bot) {
    BotLog *log = LogOf(bot);
    if (log != nullptr) {
        log->beforeBuying = CarriedBy(bot);
        log->moneyBeforeBuying = bot->m_iAccount;
    }
}

void GrenadeLog_AfterBuying(CCSBot *bot) {
    BotLog *log = LogOf(bot);
    if (log == nullptr) {
        return;
    }

    const KindCounts carried = CarriedBy(bot);
    for (std::size_t kind = 0; kind < Kinds.size(); kind++) {
        log->bought[kind] += std::max(carried[kind] - log->beforeBuying[kind], 0);
    }
}

void GrenadeLog_Released(CCSBot *bot, GrenadePlan plan, int weaponId, const Vector &burst, const Vector &target) {
    BotLog *log = LogOf(bot);
    if (log == nullptr) {
        return;
    }

    for (std::size_t kind = 0; kind < Kinds.size(); kind++) {
        log->life.thrown[kind] += Kinds[kind].weaponId == weaponId ? 1 : 0;
    }

    Release release;
    release.plan = plan;
    release.weaponId = weaponId;
    release.time = gpGlobals->time;
    release.from = bot->pev->origin;
    release.speed = static_cast<float>(bot->pev->velocity.Length2D());
    release.burst = burst;
    release.target = target;
    log->releases.push_back(release);
}

void GrenadeLog_GivenUp(CCSBot *bot, GrenadePlan plan, int weaponId, GrenadeReason reason, float seconds, bool pinOut) {
    if (LogOf(bot) == nullptr) {
        return;
    }

    PrintLine("given-up " + g_mapName
        + Text(" %s %s %s at %.1f after %.1f pin %d reason %s", NameOf(plan), KindName(weaponId),
            SideName(bot->m_iTeam == TERRORIST), RoundSeconds(), seconds, pinOut ? 1 : 0, NameOf(reason)));
}

void GrenadeLog_OnEvent(int event, CBaseEntity *entity, CBaseEntity *other) {
    const bool explosive = event == EVENT_HE_GRENADE_EXPLODED;
    const bool flash = event == EVENT_FLASHBANG_GRENADE_EXPLODED;
    if ((!explosive && !flash && event != EVENT_SMOKE_GRENADE_EXPLODED) || !GrenadeLog_On() || entity == nullptr
        || !entity->IsPlayer()) {
        return;
    }

    BotLog *log = LogOf(entity);
    if (log == nullptr) {
        return;
    }

    const int weaponId = explosive ? WEAPON_HEGRENADE : flash ? WEAPON_FLASHBANG : WEAPON_SMOKEGRENADE;
    std::vector<Release> &releases = log->releases;
    const float now = gpGlobals->time;
    releases.erase(std::remove_if(releases.begin(), releases.end(),
                       [now](const Release &release) { return now - release.time > LongestFlightSeconds; }),
        releases.end());
    const auto release = std::find_if(releases.begin(), releases.end(),
        [weaponId](const Release &thrown) { return thrown.weaponId == weaponId; });
    Vector place;
    if (release == releases.end()) {
        return;
    }

    const Release thrown = *release;
    releases.erase(release);
    if (flash) {
        place = *reinterpret_cast<const Vector *>(other);
    } else if (!FindGrenade(entity, explosive, place)) {
        return;
    }

    CBasePlayer *thrower = static_cast<CBasePlayer *>(entity);
    LoggedBurst burst;
    burst.team = thrower->m_iTeam;
    burst.place = place;
    burst.time = now;
    burst.round = CSGameRules()->m_fRoundStartTime;
    burst.nextLook = now + WatchIntervalSeconds;
    burst.least = NearestEnemy(burst.team, place);
    burst.text = "burst " + g_mapName
        + Text(" %s %s %s at %.1f from %.0f %.0f %.0f to %.0f %.0f %.0f enemy %.0f", NameOf(thrown.plan),
            KindName(weaponId), SideName(burst.team == TERRORIST), RoundSeconds(), thrown.from.x, thrown.from.y,
            thrown.from.z, place.x, place.y, place.z, burst.least);
    PrintLine("landed " + g_mapName
        + Text(" %s %s %s at %.1f speed %.0f off-plan %.0f off-place %.0f", NameOf(thrown.plan), KindName(weaponId),
            SideName(burst.team == TERRORIST), RoundSeconds(), thrown.speed, (place - thrown.burst).Length(),
            (place - thrown.target).Length()));
    int mates = 0;
    bool self = false;
    for (int index = 1; flash && index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player) || !player->IsAlive() || player->m_iTeam != burst.team
            || !SeesFlash(player, place)) {
            continue;
        }

        self = self || player == thrower;
        mates += player != thrower ? 1 : 0;
    }

    burst.seenBy = Text(" mates %d self %d", mates, self ? 1 : 0);
    g_bursts.push_back(burst);
}

void GrenadeLog_Frame() {
    if (!GrenadeLog_On()) {
        return;
    }

    const float now = gpGlobals->time;
    const bool freeze = CSGameRules()->IsFreezePeriod();
    for (std::size_t index = 1; index < g_bots.size(); index++) {
        BotLog &log = g_bots[index];
        if (!log.life.open) {
            continue;
        }

        CBasePlayer *player = UTIL_PlayerByIndex(static_cast<int>(index));
        if (freeze || !UTIL_IsValidPlayer(player) || !player->IsAlive()) {
            EndLife(log);
        }
    }

    for (LoggedBurst &burst : g_bursts) {
        const bool over = burst.round != CSGameRules()->m_fRoundStartTime;
        const bool last = over || now - burst.time >= WatchSeconds;
        if (!last && now < burst.nextLook) {
            continue;
        }

        // The next round's enemies tell nothing of this burst.
        const float enemy = over ? NobodyNear : NearestEnemy(burst.team, burst.place);
        burst.nextLook = now + WatchIntervalSeconds;
        if (enemy >= 0.0f) {
            burst.least = burst.least < 0.0f ? enemy : std::min(burst.least, enemy);
        }

        if (last) {
            EndBurst(burst, enemy);
            // Taken off below.
            burst.team = 0;
        }
    }

    g_bursts.erase(std::remove_if(g_bursts.begin(), g_bursts.end(),
                       [](const LoggedBurst &burst) { return burst.team == 0; }),
        g_bursts.end());
}
