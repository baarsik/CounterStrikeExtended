#pragma once

// The little of the game that the grenade rules of learned bots touch, for
// running src/cstrike/regamedll/bot_brain_grenades.cpp and
// bot_brain_grenade_log.cpp in a test: names and meanings are ReGameDLL's, the
// world is one map without entities, and fake_game.cpp moves time and bots.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

constexpr int MAX_CLIENTS = 32;
constexpr int MAX_AMMO_SLOTS = 32;
constexpr int MAX_ITEM_TYPES = 6;
constexpr int PRIMARY_WEAPON_SLOT = 1;
constexpr int GRENADE_SLOT = 4;
constexpr int TERRORIST = 1;
constexpr int CT = 2;
constexpr int WEAPON_HEGRENADE = 4;
constexpr int WEAPON_SMOKEGRENADE = 9;
constexpr int WEAPON_FLASHBANG = 25;
constexpr int CONTENTS_SKY = -6;
constexpr int IN_ATTACK = 1 << 0;
constexpr int IN_JUMP = 1 << 1;
constexpr int IN_DUCK = 1 << 2;
constexpr int IN_ATTACK2 = 1 << 11;
constexpr bool MUST_EQUIP = true;

constexpr int FL_ONGROUND = 1 << 9;
constexpr int FL_DUCKING = 1 << 14;

enum IGNORE_MONSTERS { ignore_monsters = 1 };

enum { point_hull = 0, human_hull = 1, large_hull = 2, head_hull = 3 };

enum GameEventType {
    EVENT_FLASHBANG_GRENADE_EXPLODED = 1,
    EVENT_HE_GRENADE_EXPLODED,
    EVENT_SMOKE_GRENADE_EXPLODED,
    EVENT_PLAYER_DIED,
};

class Vector {
public:
    Vector() = default;
    Vector(float xValue, float yValue, float zValue) : x(xValue), y(yValue), z(zValue) {
    }

    Vector operator+(const Vector &other) const {
        return Vector(x + other.x, y + other.y, z + other.z);
    }

    Vector operator-(const Vector &other) const {
        return Vector(x - other.x, y - other.y, z - other.z);
    }

    Vector operator*(float scale) const {
        return Vector(x * scale, y * scale, z * scale);
    }

    bool operator==(const Vector &other) const {
        return x == other.x && y == other.y && z == other.z;
    }

    float Length() const {
        return std::sqrt(x * x + y * y + z * z);
    }

    float Length2D() const {
        return std::sqrt(x * x + y * y);
    }

    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline const Vector g_vecZero;

inline float DotProduct(const Vector &left, const Vector &right) {
    return left.x * right.x + left.y * right.y + left.z * right.z;
}

struct cvar_t {
    char *name;
    char *string;
    int flags;
    float value;
    cvar_t *next;
};

class CBaseEntity;

struct edict_t {
    CBaseEntity *entity = nullptr;
};

struct TraceResult {
    int fAllSolid = 0;
    float flFraction = 1.0f;
    Vector vecEndPos;
    Vector vecPlaneNormal;
};

struct entvars_t {
    Vector origin;
    Vector velocity;
    Vector view_ofs { 0.0f, 0.0f, 17.0f };
    Vector v_angle;
    float health = 100.0f;
    float maxspeed = 250.0f;
    float dmgtime = 0.0f;
    int flags = FL_ONGROUND;
    int model = 0;
    edict_t *owner = nullptr;
};

struct usercmd_t {
    Vector viewangles;
    float forwardmove = 0.0f;
    float sidemove = 0.0f;
    float upmove = 0.0f;
    unsigned short buttons = 0;
};

class CBaseEntity {
public:
    CBaseEntity() {
        m_edict.entity = this;
    }

    virtual ~CBaseEntity() = default;
    CBaseEntity(const CBaseEntity &) = delete;
    CBaseEntity &operator=(const CBaseEntity &) = delete;

    edict_t *edict() const {
        return const_cast<edict_t *>(&m_edict);
    }

    // As the game's, not const.
    int entindex() {
        return m_index;
    }

    virtual bool IsPlayer() {
        return false;
    }

    entvars_t m_vars;
    entvars_t *pev = &m_vars;
    int m_index = 0;

private:
    edict_t m_edict;
};

class CGrenade : public CBaseEntity {
public:
    bool m_bIsC4 = false;
    bool m_bDetonated = false;
};

class CBasePlayerItem : public CBaseEntity {
public:
    int m_iId = 0;
    CBasePlayerItem *m_pNext = nullptr;
};

class CBasePlayerWeapon : public CBasePlayerItem {
public:
    int m_iPrimaryAmmoType = 0;
    float m_flStartThrow = 0.0f;
    float m_flNextPrimaryAttack = 0.0f;
    float m_flTimeWeaponIdle = 0.0f;
};

class CBasePlayer : public CBaseEntity {
public:
    bool IsPlayer() override {
        return true;
    }

    virtual bool IsBot() {
        return false;
    }

    bool IsAlive() const {
        return m_alive;
    }

    bool CanPlayerBuy(bool) const {
        return m_canBuy;
    }

    int m_iTeam = 0;
    int m_iAccount = 0;
    int m_iNumSpawns = 1;
    float m_flNextAttack = 0.0f;
    CBasePlayerItem *m_rgpPlayerItems[MAX_ITEM_TYPES] = {};
    CBasePlayerItem *m_pActiveItem = nullptr;
    int m_rgAmmo[MAX_AMMO_SLOTS] = {};
    bool m_alive = true;
    bool m_canBuy = false;
};

class CCSBot : public CBasePlayer {
public:
    CCSBot();

    bool IsBot() override {
        return true;
    }

    bool IsBuying() const {
        return false;
    }

    void ClientCommand(const char *command);
    void SelectItem(const char *className);
    void EquipBestWeapon(bool mustEquip);
    bool IsUsingGrenade() const;

    bool IsThrowingGrenade() const {
        return false;
    }

    CBasePlayer *GetEnemy() const {
        return m_enemy;
    }

    bool IsEnemyVisible() const {
        return m_enemyVisible;
    }

    float GetTimeSinceLastSawEnemy() const;

    const Vector &GetLastKnownEnemyPosition() const {
        return m_enemyPlace;
    }

    bool IsVisible(const Vector *place);

    bool IsEscapingFromBomb() const {
        return false;
    }

    bool IsDefusingBomb() const {
        return false;
    }

    bool IsCarryingBomb() const {
        return m_carriesBomb;
    }

    // Hands the bot count of the grenades of weaponId.
    void Give(int weaponId, int count);
    void Take(int weaponId);

    CBasePlayer *m_enemy = nullptr;
    bool m_enemyVisible = false;
    float m_sawEnemyAt = -1000.0f;
    Vector m_enemyPlace;
    bool m_carriesBomb = false;

private:
    // An explosive, a flash and a smoke, and the gun it holds otherwise.
    CBasePlayerWeapon m_grenades[3];
    CBasePlayerWeapon m_gun;
};

class CHalfLifeMultiplay {
public:
    bool IsFreezePeriod() const {
        return m_freeze;
    }

    float m_fRoundStartTime = 0.0f;
    bool m_freeze = false;
};

class CCSBotManager {
public:
    bool IsBombPlanted() const {
        return m_planted;
    }

    bool m_planted = false;
};

struct globalvars_t {
    float time = 0.0f;
    int maxClients = MAX_CLIENTS;
    int mapname = 0;
    Vector v_forward;
};

extern globalvars_t *gpGlobals;
extern cvar_t *g_psv_gravity;

CHalfLifeMultiplay *CSGameRules();
CCSBotManager *TheCSBots();

void UTIL_TraceLine(const Vector &from, const Vector &to, IGNORE_MONSTERS monsters, edict_t *ignore,
    TraceResult *trace);
void UTIL_TraceHull(const Vector &from, const Vector &to, IGNORE_MONSTERS monsters, int hull, edict_t *ignore,
    TraceResult *trace);
void UTIL_MakeVectors(const Vector &angles);
float UTIL_VecToYaw(const Vector &direction);
int UTIL_PointContents(const Vector &point);
CBasePlayer *UTIL_PlayerByIndex(int index);
CBaseEntity *UTIL_FindEntityByClassname(CBaseEntity *after, const char *className);

inline float UTIL_WeaponTimeBase() {
    return 0.0f;
}

inline bool UTIL_IsValidPlayer(CBaseEntity *entity) {
    return entity != nullptr && entity->IsPlayer();
}

inline double NormalizeAngle(double angle) {
    return std::remainder(angle, 360.0);
}

inline bool FStringNull(int text) {
    return text == 0;
}

void FakeRegisterCVar(cvar_t *cvar);
void FakeEcho(const char *format, ...);
#define CVAR_REGISTER(cvar) FakeRegisterCVar(cvar)
#define CONSOLE_ECHO FakeEcho
#define STRING(offset) (static_cast<void>(offset), FakeMapName())
const char *FakeMapName();

// What a test sets and reads.
struct FakeGame {
    globalvars_t globals;
    CHalfLifeMultiplay rules;
    CCSBotManager manager;
    // By entity index.
    std::vector<CBasePlayer *> players = std::vector<CBasePlayer *>(MAX_CLIENTS + 1, nullptr);
    std::vector<CGrenade *> grenades;
    std::vector<cvar_t *> cvars;
    std::vector<std::string> lines;
    long traces = 0;
};

FakeGame &TheGame();

// Loads the map traces go through.
bool FakeLoadMap(const std::vector<std::uint8_t> &bsp);

void FakeSetCVar(const std::string &name, float value);

// Runs what the game would after a bot's command of seconds: the view turns, the
// pin comes out while fire is held, and the grenade is gone once it is let go
// of. Returns the weapon id of a grenade thrown, or 0. The caller moves the bot.
int FakeRunCommand(CCSBot &bot, const usercmd_t &cmd, float seconds);
