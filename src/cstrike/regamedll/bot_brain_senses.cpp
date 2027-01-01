#include "precompiled.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#include "bot_brain_nav.h"
#include "bot_brain_senses.h"

namespace {

// Whether learned bots lose sight of enemies to smoke and flashes, as people and
// ZBot do; with 0 they see through both. cvar_t takes writable strings.
char g_botBrainSensesCVarName[] = "bot_brain_senses";
char g_botBrainSensesCVarDefault[] = "1";
cvar_t cv_bot_brain_senses = { g_botBrainSensesCVarName, g_botBrainSensesCVarDefault, 0, 0.0f, nullptr };

// A round's counts over all learned bots.
struct RoundCounts {
    int flashes = 0;
    float blindSeconds = 0.0f;
    // The most clouds at once.
    int clouds = 0;
    // With an enemy in the open that smoke or a flash hides and none in sight,
    // and how much of that the bots stood.
    float hiddenSeconds = 0.0f;
    float stoodSeconds = 0.0f;
    int shots = 0;
    // Those while hidden, long after the bot last saw anybody. A shot through a
    // wall at an enemy just lost there counts too if smoke hides another then.
    int lateShots = 0;
    // How often a teammate in the line of fire kept a bot from shooting, and how
    // often with an enemy in sight then.
    int heldShots = 0;
    int heldSighted = 0;
};

// What a bot sees of its enemies.
enum class Sight {
    // The map hides them all.
    None,
    // The map leaves some in the open, but smoke or a flash hides those.
    Hidden,
    Seen,
};

// One life of a learned bot, as of its last command.
struct Life {
    // Bots and lives are told apart by these.
    int botId = -1;
    int spawns = -1;
    float lastTime = 0.0f;
    float blindSince = 0.0f;
    // To find shots: what the bot held, its clip, and whether the command was to
    // break something.
    EHANDLE weapon;
    int clip = -1;
    bool broke = false;
    bool heldShot = false;
    Sight sight = Sight::None;
    // When sight was looked up; negative before the first time.
    float sightTime = -1.0f;
    // When the bot last saw an enemy; negative while it has seen none.
    float seenTime = -1.0f;
};

RoundCounts g_counts;
// By entity index.
std::array<Life, MAX_CLIENTS + 1> g_lives;
// When the world was last told of the clouds; negative before the first time.
float g_updateTime = -1.0f;

// What the bot sees by the game's own rules, whatever the cvar says: the
// library, which decides what the policy is told, has no part in it.
Sight LookForEnemies(CCSBot *bot) {
    const bool blind = bot->IsBlind();
    const Vector eye = bot->pev->origin + bot->pev->view_ofs;
    Sight sight = Sight::None;
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player) || !player->IsAlive() || player->m_iTeam == bot->m_iTeam
            || (player->m_iTeam != TERRORIST && player->m_iTeam != CT)) {
            continue;
        }

        const Vector &origin = player->pev->origin;
        const Vector knees = origin + Vector(0.0f, 0.0f, 0.5f * player->pev->mins.z);
        for (const Vector &point : { origin + player->pev->view_ofs, origin, knees }) {
            TraceResult trace;
            UTIL_TraceLine(eye, point, ignore_monsters, ignore_glass, bot->edict(), &trace);
            if (trace.flFraction < 1.0f) {
                continue;
            }

            if (!blind && !TheBots->IsLineBlockedBySmoke(&eye, &point)) {
                return Sight::Seen;
            }

            sight = Sight::Hidden;
        }
    }

    return sight;
}

// Whether the bot's last command fired its gun; takes note of what it holds now.
bool Fired(CCSBot *bot, Life &life) {
    CBasePlayerItem *item = bot->m_pActiveItem;
    const bool isWeapon = item != nullptr && item->IsWeapon();
    const int clip = isWeapon ? static_cast<CBasePlayerWeapon *>(item)->m_iClip : -1;
    CBaseEntity *const held = life.weapon;
    const bool fired = isWeapon && held == item && clip >= 0 && clip < life.clip;
    life.weapon = item;
    life.clip = clip;
    return fired;
}

} // namespace

void BotBrainSenses_RegisterCVars() {
    CVAR_REGISTER(&cv_bot_brain_senses);
}

void BotBrainSenses_Reset() {
    g_counts = {};
    g_lives.fill(Life {});
    g_updateTime = -1.0f;
}

bool BotBrainSenses_Blind(const CBasePlayer *player) {
    return cv_bot_brain_senses.value != 0.0f && player->IsBlind();
}

void BotBrainSenses_Update(bb_world *world) {
    if (g_updateTime == gpGlobals->time || TheBots == nullptr) {
        return;
    }

    g_updateTime = gpGlobals->time;
    std::array<Vector, BB_MAX_SMOKES> centers;
    float radius = 0.0f;
    const int count = TheBots->GetSmokeClouds(centers.data(), static_cast<int>(centers.size()), radius);
    g_counts.clouds = std::max(g_counts.clouds, count);
    if (cv_bot_brain_senses.value == 0.0f) {
        bb_world_set_smoke(world, nullptr, 0);
        return;
    }

    std::array<bb_smoke, BB_MAX_SMOKES> clouds {};
    for (int index = 0; index < count; index++) {
        const Vector &center = centers[static_cast<std::size_t>(index)];
        clouds[static_cast<std::size_t>(index)] = { { center.x, center.y, center.z }, radius };
    }

    bb_world_set_smoke(world, clouds.data(), static_cast<uint32_t>(count));
}

int BotBrainSenses_Blinded() {
    return g_counts.flashes;
}

void BotBrainSenses_NewRound(const std::string &map) {
    const RoundCounts counts = g_counts;
    g_counts = {};
    if (counts.flashes == 0 && counts.blindSeconds == 0.0f && counts.clouds == 0 && counts.hiddenSeconds == 0.0f
        && counts.shots == 0 && counts.heldShots == 0) {
        return;
    }

    constexpr std::size_t MaxLineLength = 256;
    char line[MaxLineLength];
    std::snprintf(line, sizeof(line),
        "senses %s blinded %d %.1f s clouds %d hidden %.1f s stood %.1f s shots %d late %d held %d sighted %d",
        map.c_str(), counts.flashes, counts.blindSeconds, counts.clouds, counts.hiddenSeconds, counts.stoodSeconds,
        counts.shots, counts.lateShots, counts.heldShots, counts.heldSighted);
    BotBrainNav_Print(line);
}

void BotBrainSenses_Count(CCSBot *bot, bool breaks, bool heldShot) {
    // Between two commands of a bot that is alive and counted.
    constexpr float MaxCommandGap = 0.5f;
    // How often to look for enemies while the map hides them all. Otherwise each
    // command does: a sight lost since the last look would make a shot late.
    constexpr float LookSeconds = 0.1f;
    constexpr float StandingSpeed = 20.0f;
    // A bot fires for half a second at an enemy it has lost; two of its decisions
    // and some slack more.
    constexpr float LateSeconds = 0.6f;
    const int index = bot->entindex();
    if (index < 1 || index >= static_cast<int>(g_lives.size())) {
        return;
    }

    Life &life = g_lives[static_cast<std::size_t>(index)];
    const float now = gpGlobals->time;
    if (life.botId != static_cast<int>(bot->GetID()) || life.spawns != bot->m_iNumSpawns) {
        life = Life {};
        life.botId = static_cast<int>(bot->GetID());
        life.spawns = bot->m_iNumSpawns;
        life.lastTime = now;
    }

    const float gap = now - life.lastTime;
    const float elapsed = gap >= 0.0f && gap <= MaxCommandGap ? gap : 0.0f;
    life.lastTime = now;
    if (bot->IsBlind()) {
        if (bot->m_blindStartTime != life.blindSince) {
            life.blindSince = bot->m_blindStartTime;
            g_counts.flashes++;
        }

        g_counts.blindSeconds += elapsed;
    }

    // The game runs a command after this, so it was the last one that fired.
    const bool fired = Fired(bot, life) && !life.broke;
    life.broke = breaks;
    const bool heldAnew = heldShot && !life.heldShot;
    life.heldShot = heldShot;
    if (!BotBrainNav_Logs()) {
        life.sight = Sight::None;
        return;
    }

    if (fired || heldAnew || life.sight != Sight::None || life.sightTime < 0.0f
        || now - life.sightTime >= LookSeconds) {
        life.sight = LookForEnemies(bot);
        life.sightTime = now;
    }

    if (life.sight == Sight::Seen) {
        life.seenTime = now;
    }

    const bool hidden = life.sight == Sight::Hidden;
    if (hidden) {
        g_counts.hiddenSeconds += elapsed;
        if (bot->pev->velocity.Length2D() < StandingSpeed) {
            g_counts.stoodSeconds += elapsed;
        }
    }

    if (heldAnew) {
        g_counts.heldShots++;
        g_counts.heldSighted += life.sight == Sight::Seen ? 1 : 0;
    }

    if (fired) {
        g_counts.shots++;
        if (hidden && (life.seenTime < 0.0f || now - life.seenTime > LateSeconds)) {
            g_counts.lateShots++;
        }
    }
}
