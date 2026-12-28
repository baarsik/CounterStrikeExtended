// The parts of the AMXX SDK that features.cpp uses. The module's own build checks it against the real SDK.
#pragma once

#include "cvardef.h"

#include <cstdint>

using cell = std::int32_t;
struct AMX;
using AMX_NATIVE = cell (*)(AMX* amx, cell* params);

#define AMX_NATIVE_CALL

constexpr int AMX_ERR_NATIVE = 10;
constexpr int FL_FAKECLIENT = 1 << 13;
constexpr int FL_PROXY = 1 << 20;

struct AMX_NATIVE_INFO {
    const char* name;
    AMX_NATIVE func;
};

struct edict_t {
    struct {
        int flags;
    } v;
};

struct EngineFunctions {
    edict_t* (*pfnPEntityOfEntIndex)(int index);
    char* (*pfnGetInfoKeyBuffer)(edict_t* entity);
    char* (*pfnInfoKeyValue)(char* info, const char* key);
    void (*pfnSetKeyValue)(char* info, const char* key, const char* value);
    void (*pfnCVarRegister)(cvar_t* variable);
    const char* (*pfnCVarGetString)(const char* name);
};

struct Globals {
    int maxClients;
};

extern EngineFunctions g_engfuncs;
extern Globals* gpGlobals;

inline edict_t* INDEXENT(int index) {
    return g_engfuncs.pfnPEntityOfEntIndex(index);
}

int MF_AddNatives(const AMX_NATIVE_INFO* natives);
char* MF_GetAmxString(AMX* amx, cell address, int buffer, int* length);
void MF_Log(const char* format, ...);
void MF_LogError(AMX* amx, int error, const char* format, ...);
