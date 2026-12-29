#ifndef CSEXTENDED_INFO_VALUE_H
#define CSEXTENDED_INFO_VALUE_H

#include <string>

#include "amxxmodule.h"

// Copies the value, because the engine may reuse its result buffer. A missing buffer or value reads as empty.
inline std::string InfoValue(char* info, const char* key) {
    const char* value = info ? g_engfuncs.pfnInfoKeyValue(info, key) : nullptr;
    return value ? value : "";
}

// The entity's flags do not tell this before the player has entered the game.
inline bool IsHltvProxy(char* info) {
    return InfoValue(info, "*hltv") == "1";
}

#endif
