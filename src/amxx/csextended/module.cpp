#include <cstdio>
#include <cstring>

#include "feature_hooks.h"

#ifdef snprintf
#undef snprintf
#endif

namespace {

constexpr int ConfigCommandBytes = 512;
bool ConfigPending = false;

bool QueueConfig() {
    const char* directory = MF_GetLocalInfo("amxx_configsdir", "addons/amxmodx/configs");
    if (std::strpbrk(directory, "\"\r\n;")) {
        return false;
    }

    char command[ConfigCommandBytes];
    const int count = std::snprintf(command, sizeof(command), "exec \"%s/csextended.cfg\"\n", directory);
    if (count <= 0 || static_cast<std::size_t>(count) >= sizeof(command)) {
        return false;
    }
    g_engfuncs.pfnServerCommand(command);
    return true;
}

} // namespace

void CseAttach() {
    FeaturesAttach();
    StatsAttach();
    FormsAttach();
    HudAttach();
}

void CseDetach() {
    FeaturesDetach();
}

void CsePluginsLoaded() {
    FormsPluginsLoaded();
    HudPluginsLoaded();
}

void CsePluginsUnloading() {
    FormsPluginsUnloading();
    HudPluginsUnloading();
}

int CseCheckGame(const char* game) {
    if (game && (std::strcmp(game, "cstrike") == 0 || std::strcmp(game, "czero") == 0)) {
        return AMXX_GAME_OK;
    }
    return AMXX_GAME_BAD;
}

void CseServerActivate(edict_t*, int, int) {
    FeaturesServerActivate();
    StatsServerActivate();
    FormsServerActivate();
    HudServerActivate();
    RETURN_META(MRES_IGNORED);
}

void CseServerActivated(edict_t*, int, int) {
    StatsServerActivated();
    HudServerActivated();
    ConfigPending = QueueConfig();
    RETURN_META(MRES_IGNORED);
}

void CseServerDeactivate() {
    ConfigPending = false;
    FeaturesServerDeactivate();
    StatsServerDeactivate();
    FormsServerDeactivate();
    HudServerDeactivate();
    RETURN_META(MRES_IGNORED);
}

void CseStartFrame() {
    if (ConfigPending) {
        ConfigPending = false;
        g_engfuncs.pfnServerExecute();
    }
    FeaturesStartFrame();
    StatsStartFrame();
    FormsStartFrame();
    HudStartFrame();
    RETURN_META(MRES_IGNORED);
}

void CseClientEnter(edict_t* entity) {
    FeaturesClientEnter(entity);
    StatsClientEnter(entity);
    FormsClientEnter(entity);
    HudClientEnter(entity);
    RETURN_META(MRES_IGNORED);
}

void CseClientLeave(edict_t* entity) {
    FeaturesClientLeave(entity);
    StatsClientLeave(entity);
    FormsClientLeave(entity);
    HudClientLeave(entity);
    RETURN_META(MRES_IGNORED);
}

void CseClientCommand(edict_t* entity) {
    if (HudClientCommand(entity)) {
        RETURN_META(MRES_SUPERCEDE);
    }
    FormsClientCommand(entity);
}

void CseCvarReply(const edict_t* entity, int request, const char* name, const char* value) {
    HudCvarReply(entity, request, name, value);
    StatsCvarReply(entity, request, name, value);
}

// The server HUD only observes game messages; extended stats runs last and sets the Metamod result. The HUD sees
// the end first, before extended stats can send its own corrections from the post hook.
void CseMessageBegin(int destination, int type, const float* origin, edict_t* entity) {
    HudMessageBegin(destination, type, entity);
    StatsMessageBegin(destination, type, origin, entity);
}

void CseMessageEnd() {
    HudMessageEnd();
    StatsMessageEnd();
}

void CseWriteByte(int value) {
    HudWriteByte(value);
    StatsWriteByte(value);
}

void CseWriteShort(int value) {
    HudWriteShort(value);
    StatsWriteShort(value);
}

void CseWriteCoord(float value) {
    HudWriteCoord(value);
    RETURN_META(MRES_IGNORED);
}

void CseWriteString(const char* text) {
    HudWriteString(text);
    RETURN_META(MRES_IGNORED);
}
