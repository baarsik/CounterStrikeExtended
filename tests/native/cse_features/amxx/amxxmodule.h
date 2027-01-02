// The parts of the AMXX SDK, Metamod and the Half-Life SDK that module.cpp, forms.cpp and the features use. The
// module's own build checks them against the real ones.
#pragma once

#include "cvardef.h"

#include <cstddef>
#include <cstdint>

using cell = std::int32_t;
using BOOL = int;
struct AMX;
using AMX_NATIVE = cell (*)(AMX* amx, cell* params);

#define AMX_NATIVE_CALL

constexpr int AMX_ERR_NATIVE = 10;
constexpr int AMXX_GAME_OK = 0;
constexpr int AMXX_GAME_BAD = 1;
constexpr int FL_FAKECLIENT = 1 << 13;
constexpr int FL_PROXY = 1 << 20;
constexpr int MSG_ONE = 1;
constexpr int FALSE = 0;
constexpr int TRUE = 1;

struct AMX_NATIVE_INFO {
    const char* name;
    AMX_NATIVE func;
};

struct edict_t {
    int free;
    struct {
        // An offset in the SDK. Only the stand-in for the engine reads it.
        const char* classname;
        int flags;
        float origin[3];
        float rendercolor[3];
    } v;
};

struct KeyValueData {
    const char* szClassName;
    const char* szKeyName;
    const char* szValue;
    std::int32_t fHandled;
};

struct enginefuncs_t {
    edict_t* (*pfnPEntityOfEntIndex)(int index);
    int (*pfnIndexOfEdict)(const edict_t* entity);
    edict_t* (*pfnFindEntityByString)(edict_t* previous, const char* field, const char* value);
    void (*pfnRemoveEntity)(edict_t* entity);
    char* (*pfnGetInfoKeyBuffer)(edict_t* entity);
    char* (*pfnInfoKeyValue)(char* info, const char* key);
    const char* (*pfnGetPlayerAuthId)(edict_t* entity);
    // Variadic in the SDK; the module uses this form only.
    void (*pfnClientCommand)(edict_t* entity, char* format, const char* command);
    void (*pfnServerCommand)(char* command);
    void (*pfnServerExecute)();
    void (*pfnAddServerCommand)(const char* name, void (*function)());
    void (*pfnCVarRegister)(cvar_t* variable);
    float (*pfnCVarGetFloat)(const char* name);
    cvar_t* (*pfnCVarGetPointer)(const char* name);
    const char* (*pfnCmd_Argv)(int index);
    int (*pfnCmd_Argc)();
    int (*pfnRegUserMsg)(const char* name, int size);
    void (*pfnMessageBegin)(int destination, int type, const float* origin, edict_t* entity);
    void (*pfnMessageEnd)();
    void (*pfnWriteByte)(int value);
};

struct Globals {
    int maxClients;
    float time;
    const char* mapname;
};

extern enginefuncs_t g_engfuncs;
extern Globals* gpGlobals;

#define STRING(text) (text)

inline edict_t* INDEXENT(int index) {
    return g_engfuncs.pfnPEntityOfEntIndex(index);
}

inline int ENTINDEX(const edict_t* entity) {
    return g_engfuncs.pfnIndexOfEdict(entity);
}

// Metamod.
enum META_RES { MRES_UNSET, MRES_IGNORED, MRES_HANDLED, MRES_OVERRIDE, MRES_SUPERCEDE };
extern META_RES metaResult;
// What a post hook sees: the highest result of the hooks before it, and what the engine has returned.
extern META_RES metaStatus;
extern int metaEngineResult;
#define META_RESULT_STATUS metaStatus
#define META_RESULT_ORIG_RET(type) static_cast<type>(metaEngineResult)

#define RETURN_META(result) \
    do { \
        metaResult = result; \
        return; \
    } while (0)
#define RETURN_META_VALUE(result, value) \
    do { \
        metaResult = result; \
        return value; \
    } while (0)

constexpr int PLID = 0;
int GET_USER_MSG_ID(int plugin, const char* name, int* size);
void GET_HOOK_TABLES(int plugin, enginefuncs_t** engine, void* game, void* newGame);

// AMXX.
enum ForwardParameter { ET_IGNORE, FP_CELL, FP_STRING, FP_DONE };

int MF_AddNatives(const AMX_NATIVE_INFO* natives);
char* MF_BuildPathname(const char* format, ...);
cell* MF_GetAmxAddr(AMX* amx, cell address);
char* MF_GetAmxString(AMX* amx, cell address, int buffer, int* length);
const char* MF_GetLocalInfo(const char* name, const char* fallback);
void MF_Log(const char* format, ...);
void MF_LogError(AMX* amx, int error, const char* format, ...);
void MF_PrintSrvConsole(const char* format, ...);
int MF_IsPlayerIngame(int player);
int MF_IsPlayerBot(int player);
int MF_IsPlayerHLTV(int player);
edict_t* MF_GetPlayerEdict(int player);
int MF_RegisterForward(const char* name, ...);
int MF_ExecuteForward(int forward, ...);
float amx_ctof(cell value);

// moduleconfig.h names these for the SDK, which declares them.
int CseCheckGame(const char* game);
void CseDetach();
void CseKeyValue(edict_t* entity, KeyValueData* data);
void CseServerActivate(edict_t* entities, int count, int clients);
void CseServerActivated(edict_t* entities, int count, int clients);
void CseServerDeactivate();
void CseStartFrame();
BOOL CseClientConnect(edict_t* entity, const char* name, const char* address, char* rejectReason);
void CseClientEnter(edict_t* entity);
void CseClientLeave(edict_t* entity);
void CseClientCommand(edict_t* entity);
void CseMessageBegin(int destination, int type, const float* origin, edict_t* entity);
void CseMessageEnd();
int CseUserMessageRegistered(const char* name, int size);
