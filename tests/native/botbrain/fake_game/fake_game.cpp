#include "precompiled.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../../../src/cstrike/regamedll/bot_brain_senses.h"
#include "map/bsp.h"

namespace {

using cse::botbrain::Bsp;
using cse::botbrain::Vec3;

constexpr float DegreesToRadians = 3.14159265358979f / 180.0f;
constexpr float Gravity = 800.0f;
constexpr float DrawSeconds = 0.75f;
constexpr float PinSeconds = 0.5f;
constexpr int GunId = 28;
constexpr int GrenadeIds[] = { WEAPON_HEGRENADE, WEAPON_FLASHBANG, WEAPON_SMOKEGRENADE };
constexpr const char *GrenadeClasses[] = { "weapon_hegrenade", "weapon_flashbang", "weapon_smokegrenade" };
constexpr const char *BuyCommands[] = { "hegren", "flash", "sgren" };
constexpr int MostCarried[] = { 1, 2, 1 };
constexpr int Prices[] = { 300, 200, 300 };

char g_gravityName[] = "sv_gravity";
char g_gravityDefault[] = "800";
cvar_t g_gravity = { g_gravityName, g_gravityDefault, 0, Gravity, nullptr };
Bsp g_map;

Vec3 ToVec3(const Vector &value) {
    return Vec3(value.x, value.y, value.z);
}

} // namespace

FakeGame &TheGame() {
    static FakeGame game;
    return game;
}

globalvars_t *gpGlobals = &TheGame().globals;
cvar_t *g_psv_gravity = &g_gravity;

CHalfLifeMultiplay *CSGameRules() {
    return &TheGame().rules;
}

CCSBotManager *TheCSBots() {
    return &TheGame().manager;
}

bool FakeLoadMap(const std::vector<std::uint8_t> &bsp) {
    std::string error;
    return g_map.Load(bsp.data(), bsp.size(), error);
}

void UTIL_TraceLine(const Vector &from, const Vector &to, IGNORE_MONSTERS monsters, edict_t *ignore,
    TraceResult *trace) {
    UTIL_TraceHull(from, to, monsters, point_hull, ignore, trace);
}

void UTIL_TraceHull(const Vector &from, const Vector &to, IGNORE_MONSTERS, int hull, edict_t *, TraceResult *trace) {
    TheGame().traces++;
    // The numbers of hulls are the map format's.
    const cse::botbrain::TraceResult result = g_map.Trace(ToVec3(from), ToVec3(to),
        static_cast<cse::botbrain::Hull>(hull), cse::botbrain::TraceMask::Navigation);
    // The library stops a hull that starts in something solid, the engine lets it through.
    trace->fAllSolid = result.allSolid ? 1 : 0;
    trace->flFraction = result.startSolid ? 1.0f : result.fraction;
    trace->vecEndPos = from + (to - from) * trace->flFraction;
    trace->vecPlaneNormal = Vector(result.normal.x, result.normal.y, result.normal.z);
}

void UTIL_MakeVectors(const Vector &angles) {
    const float pitch = angles.x * DegreesToRadians;
    const float yaw = angles.y * DegreesToRadians;
    gpGlobals->v_forward = Vector(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch));
}

float UTIL_VecToYaw(const Vector &direction) {
    return std::atan2(direction.y, direction.x) / DegreesToRadians;
}

int UTIL_PointContents(const Vector &point) {
    return g_map.PointContents(ToVec3(point));
}

CBasePlayer *UTIL_PlayerByIndex(int index) {
    return TheGame().players[static_cast<std::size_t>(index)];
}

CBaseEntity *UTIL_FindEntityByClassname(CBaseEntity *after, const char *className) {
    const std::vector<CGrenade *> &grenades = TheGame().grenades;
    if (std::strcmp(className, "grenade") != 0) {
        return nullptr;
    }

    bool passed = after == nullptr;
    for (CGrenade *grenade : grenades) {
        if (passed) {
            return grenade;
        }

        passed = grenade == after;
    }

    return nullptr;
}

const char *FakeMapName() {
    return "room";
}

void FakeRegisterCVar(cvar_t *cvar) {
    cvar->value = static_cast<float>(std::atof(cvar->string));
    TheGame().cvars.push_back(cvar);
}

void FakeSetCVar(const std::string &name, float value) {
    for (cvar_t *cvar : TheGame().cvars) {
        if (name == cvar->name) {
            cvar->value = value;
            return;
        }
    }

    std::fprintf(stderr, "no cvar %s\n", name.c_str());
    std::abort();
}

void FakeEcho(const char *format, ...) {
    constexpr std::size_t MaxLine = 1024;
    char text[MaxLine];
    va_list values;
    va_start(values, format);
    std::vsnprintf(text, sizeof(text), format, values);
    va_end(values);
    TheGame().lines.push_back(text);
}

bool BotBrainSenses_Blind(const CBasePlayer *) {
    return false;
}

CCSBot::CCSBot() {
    m_gun.m_iId = GunId;
    m_pActiveItem = &m_gun;
    m_rgpPlayerItems[PRIMARY_WEAPON_SLOT] = &m_gun;
    for (int kind = 0; kind < 3; kind++) {
        m_grenades[kind].m_iId = GrenadeIds[kind];
        m_grenades[kind].m_iPrimaryAmmoType = kind + 1;
    }
}

void CCSBot::Give(int weaponId, int count) {
    for (int kind = 0; kind < 3; kind++) {
        if (GrenadeIds[kind] == weaponId) {
            m_rgAmmo[kind + 1] = count;
        }
    }

    CBasePlayerItem **link = &m_rgpPlayerItems[GRENADE_SLOT];
    for (int kind = 0; kind < 3; kind++) {
        if (m_rgAmmo[kind + 1] > 0) {
            *link = &m_grenades[kind];
            link = &m_grenades[kind].m_pNext;
        }
    }

    *link = nullptr;
}

void CCSBot::Take(int weaponId) {
    for (int kind = 0; kind < 3; kind++) {
        if (GrenadeIds[kind] == weaponId) {
            Give(weaponId, m_rgAmmo[kind + 1] - 1);
        }
    }
}

void CCSBot::ClientCommand(const char *command) {
    for (int kind = 0; kind < 3; kind++) {
        if (std::strcmp(command, BuyCommands[kind]) == 0 && m_rgAmmo[kind + 1] < MostCarried[kind]
            && m_iAccount >= Prices[kind]) {
            m_iAccount -= Prices[kind];
            Give(GrenadeIds[kind], m_rgAmmo[kind + 1] + 1);
        }
    }
}

void CCSBot::SelectItem(const char *className) {
    for (int kind = 0; kind < 3; kind++) {
        if (std::strcmp(className, GrenadeClasses[kind]) == 0 && m_rgAmmo[kind + 1] > 0) {
            m_pActiveItem = &m_grenades[kind];
            m_grenades[kind].m_flStartThrow = 0.0f;
            m_flNextAttack = DrawSeconds;
        }
    }
}

void CCSBot::EquipBestWeapon(bool) {
    m_pActiveItem = &m_gun;
}

bool CCSBot::IsUsingGrenade() const {
    return m_pActiveItem != &m_gun;
}

float CCSBot::GetTimeSinceLastSawEnemy() const {
    return gpGlobals->time - m_sawEnemyAt;
}

bool CCSBot::IsVisible(const Vector *place) {
    TraceResult trace;
    UTIL_TraceLine(pev->origin + pev->view_ofs, *place, ignore_monsters, edict(), &trace);
    return trace.flFraction >= 1.0f;
}

int FakeRunCommand(CCSBot &bot, const usercmd_t &cmd, float seconds) {
    bot.pev->v_angle = cmd.viewangles;
    CBasePlayerWeapon *weapon = static_cast<CBasePlayerWeapon *>(bot.m_pActiveItem);
    bot.m_flNextAttack = std::fmax(bot.m_flNextAttack - seconds, 0.0f);
    weapon->m_flTimeWeaponIdle -= seconds;
    if (!bot.IsUsingGrenade() || bot.m_flNextAttack > 0.0f) {
        return 0;
    }

    if ((cmd.buttons & IN_ATTACK) != 0) {
        if (weapon->m_flStartThrow == 0.0f) {
            weapon->m_flStartThrow = gpGlobals->time;
            weapon->m_flTimeWeaponIdle = PinSeconds;
        }

        return 0;
    }

    if (weapon->m_flStartThrow == 0.0f || weapon->m_flTimeWeaponIdle > 0.0f) {
        return 0;
    }

    weapon->m_flStartThrow = 0.0f;
    const int thrown = weapon->m_iId;
    bot.Take(thrown);
    return thrown;
}
