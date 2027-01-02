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
    MessagesAttach();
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

void CseKeyValue(edict_t* entity, KeyValueData* data) {
    FeaturesKeyValue(entity, data);
    RETURN_META(MRES_IGNORED);
}

void CseServerActivate(edict_t*, int, int) {
    FeaturesServerActivate();
    StatsServerActivate();
    FormsServerActivate();
    HudServerActivate();
    RETURN_META(MRES_IGNORED);
}

// The extension messages register here, after the game and the plugins, so that all other messages keep their numbers.
// This can take the last free number: see CseUserMessageRegistered.
void CseServerActivated(edict_t*, int, int) {
    FeaturesServerActivated();
    StatsServerActivated();
    HudServerActivated();
    MessagesServerActivated();
    ConfigPending = QueueConfig();
    RETURN_META(MRES_IGNORED);
}

void CseServerDeactivate() {
    ConfigPending = false;
    FeaturesServerDeactivate();
    MessagesServerDeactivate();
    StatsServerDeactivate();
    FormsServerDeactivate();
    HudServerDeactivate();
    RETURN_META(MRES_IGNORED);
}

// The messages come last, because they fill only what the others leave of a player's reliable buffer.
void CseStartFrame() {
    if (ConfigPending) {
        ConfigPending = false;
        g_engfuncs.pfnServerExecute();
    }
    FeaturesStartFrame();
    StatsStartFrame();
    FormsStartFrame();
    HudStartFrame();
    MessagesStartFrame();
    RETURN_META(MRES_IGNORED);
}

// The features refuse first: their text tells the player what to do.
BOOL CseClientConnect(edict_t* entity, const char* name, const char* address, char* rejectReason) {
    MessagesClientConnect(entity);
    if (const char* refusal = FeaturesClientRefusal(entity, address)) {
        std::snprintf(rejectReason, kRejectReasonBytes, "%s", refusal);
        RETURN_META_VALUE(MRES_SUPERCEDE, FALSE);
    }
    return FormsClientConnect(entity, name, address, rejectReason);
}

void CseClientEnter(edict_t* entity) {
    FeaturesClientEnter(entity);
    MessagesClientEnter(entity);
    StatsClientEnter(entity);
    FormsClientEnter(entity);
    HudClientEnter(entity);
    RETURN_META(MRES_IGNORED);
}

void CseClientLeave(edict_t* entity) {
    FeaturesClientLeave(entity);
    MessagesClientLeave(entity);
    StatsClientLeave(entity);
    FormsClientLeave(entity);
    HudClientLeave(entity);
    RETURN_META(MRES_IGNORED);
}

void CseClientCommand(edict_t* entity) {
    if (MessagesClientCommand(entity) || HudClientCommand(entity)) {
        RETURN_META(MRES_SUPERCEDE);
    }
    FormsClientCommand(entity);
}

void CseCvarReply(const edict_t* entity, int request, const char* name, const char* value) {
    HudCvarReply(entity, request, name, value);
    StatsCvarReply(entity, request, name, value);
}

// Once all message numbers are in use, ReHLDS also refuses names that it knows. The game registers VoiceMask and ReqState
// again on every map, and the server would end when it sends them with the number 0. Known messages keep their number.
int CseUserMessageRegistered(const char* name, int) {
    if (name && META_RESULT_STATUS < MRES_OVERRIDE && META_RESULT_ORIG_RET(int) == 0) {
        if (const int known = GET_USER_MSG_ID(PLID, name, nullptr)) {
            RETURN_META_VALUE(MRES_OVERRIDE, known);
        }
    }
    RETURN_META_VALUE(MRES_IGNORED, 0);
}

// The server HUD only observes game messages; extended stats runs last and sets the Metamod result. The HUD sees
// the end first, before extended stats can send its own corrections from the post hook. The fog also goes out before
// those, because they are messages of their own.
void CseMessageBegin(int destination, int type, const float* origin, edict_t* entity) {
    FeaturesMessageBegin(destination, type, entity);
    HudMessageBegin(destination, type, entity);
    StatsMessageBegin(destination, type, origin, entity);
}

void CseMessageEnd() {
    HudMessageEnd();
    FeaturesMessageEnd();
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
