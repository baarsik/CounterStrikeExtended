#include "cse_features.h"

#include <string>

#include "feature_hooks.h"
#include "info_value.h"
#include "rehlds/rehlds.h"

namespace {

using namespace cse::features;

constexpr char kSettingCvar[] = "cse_features";
constexpr int kMaxPlayers = 32;

cvar_t Setting = {const_cast<char*>(kSettingCvar), const_cast<char*>(""), 0, 0.0f, nullptr};
// The list from cse_set_features for this map, or empty.
std::string PluginSetting;
bool Decided = false;
// What the clients are told on this map, or empty.
std::string CurrentPolicy;

// HLTV proxies in the game.
struct Proxy {
    bool present = false;
    bool waiting = false; // Needs serverinfo with the policy.
};
Proxy Proxies[kMaxPlayers + 1];
// The serverinfo that the proxies got.
std::string SentServerinfo;
bool HltvWarned = false;

void Decide() {
    if (Decided) {
        return;
    }
    Decided = true;
    const std::string setting =
        PluginSetting.empty() ? std::string(g_engfuncs.pfnCVarGetString(kSettingCvar)) : PluginSetting;
    const PolicyResult result = MakePolicy(setting, CurrentPolicy);
    if (result == PolicyResult::Invalid) {
        // Without quotes the console ends the value at the first colon or comma.
        MF_Log("%s must be \"none\" or a list in quotes such as \"example_fog:1,example_sky:2\". "
               "This map allows no features. client-features.md describes the names.", kSettingCvar);
    } else if (result == PolicyResult::TooLong) {
        MF_Log("%s is too long. This map allows no features.", kSettingCvar);
    }
}

void ForgetMap() {
    Decided = false;
    CurrentPolicy.clear();
    HltvWarned = false;
    for (Proxy& proxy : Proxies) {
        proxy = {};
    }
}

int ReportedLevel(edict_t* player) {
    return ClientLevel(InfoValue(g_engfuncs.pfnGetInfoKeyBuffer(player), kClientKey));
}

// INDEXENT returns null for the last player until the game has created that player, which is after client_connect.
edict_t* PlayerEntity(int player) {
    edict_t* world = INDEXENT(0);
    return world ? world + player : nullptr;
}

std::string JoinPolicyCommand(int player) {
    // The entity's flags can still be those of the last player in the slot. Bots and proxies do not report a level.
    edict_t* entity = PlayerEntity(player);
    if (!entity || ReportedLevel(entity) == 0) {
        return {};
    }
    Decide();
    return CurrentPolicy.empty() ? std::string() : PolicyCommand(CurrentPolicy);
}

// The proxies pass on the serverinfo they have to their viewers. The engine sends its own to them when they join and
// whenever it changes, so each time they need one with the policy after it.
void UpdateProxies() {
    if (CurrentPolicy.empty()) {
        return;
    }
    // Entity 0 stands for serverinfo.
    const std::string serverinfo = g_engfuncs.pfnGetInfoKeyBuffer(INDEXENT(0));
    const bool changed = serverinfo != SentServerinfo;
    for (int player = 1; player <= gpGlobals->maxClients; ++player) {
        Proxy& proxy = Proxies[player];
        if (!proxy.present || !(proxy.waiting || changed)) {
            continue;
        }
        proxy.waiting = false;
        const std::string command = HltvServerinfoCommand(serverinfo, CurrentPolicy);
        if (!command.empty()) {
            g_engfuncs.pfnClientCommand(INDEXENT(player), const_cast<char*>("%s"), command.c_str());
        } else if (!HltvWarned) {
            HltvWarned = true;
            MF_Log("The feature list and serverinfo are too long for HLTV. "
                   "Its viewers can use no features on this map.");
        }
    }
    SentServerinfo = serverinfo;
}

// Natives.

bool HasArgument(AMX* amx, const cell* params) {
    if (params[0] < static_cast<cell>(sizeof(cell))) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Expected 1 argument");
        return false;
    }
    return true;
}

std::string TextArgument(AMX* amx, cell address) {
    int length = 0;
    const char* text = MF_GetAmxString(amx, address, 0, &length);
    return text ? text : "";
}

cell AMX_NATIVE_CALL SetFeatures(AMX* amx, cell* params) {
    if (!HasArgument(amx, params)) {
        return 0;
    }
    const std::string setting = TextArgument(amx, params[1]);
    std::string policy;
    const PolicyResult result = MakePolicy(setting, policy);
    if (result == PolicyResult::Invalid) {
        MF_LogError(amx, AMX_ERR_NATIVE,
                    "The features must be \"none\" or a list such as \"example_fog:1,example_sky:2\". "
                    "client-features.md describes the names");
        return 0;
    }
    if (result == PolicyResult::TooLong) {
        MF_LogError(amx, AMX_ERR_NATIVE, "The feature list is too long");
        return 0;
    }
    if (Decided) {
        return 0;
    }
    PluginSetting = result == PolicyResult::Unset ? std::string() : setting;
    return 1;
}

cell AMX_NATIVE_CALL FeatureAllowed(AMX* amx, cell* params) {
    if (!HasArgument(amx, params)) {
        return 0;
    }
    Policy policy;
    return ParsePolicy(CurrentPolicy, policy) &&
           OfferedVersion(policy, TextArgument(amx, params[1])) != 0;
}

cell AMX_NATIVE_CALL GetClientLevel(AMX* amx, cell* params) {
    if (!HasArgument(amx, params)) {
        return 0;
    }
    const cell index = params[1];
    if (index < 1 || index > gpGlobals->maxClients) {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid player index %d", static_cast<int>(index));
        return 0;
    }
    edict_t* player = PlayerEntity(index);
    if (!player || (player->v.flags & (FL_FAKECLIENT | FL_PROXY)) != 0) {
        return 0;
    }
    return ReportedLevel(player);
}

AMX_NATIVE_INFO Natives[] = {
    {"cse_set_features", SetFeatures},
    {"cse_feature_allowed", FeatureAllowed},
    {"cse_client_level", GetClientLevel},
    {nullptr, nullptr},
};

} // namespace

void FeaturesAttach() {
    MF_AddNatives(Natives);
    g_engfuncs.pfnCVarRegister(&Setting);
    RehldsSendOnJoin(JoinPolicyCommand);
}

void FeaturesDetach() {
    RehldsStopSending();
}

// The plugins' value stays: plugin_precache has already run.
void FeaturesServerActivate() {
    ForgetMap();
}

void FeaturesServerDeactivate() {
    ForgetMap();
    PluginSetting.clear();
}

void FeaturesStartFrame() {
    Decide();
    UpdateProxies();
}

// The engine drops what it has queued for a player right after this, so the proxy waits for the next server frame. That
// frame's data reaches it together with the end of the join data, before its viewers follow.
void FeaturesClientEnter(edict_t* entity) {
    Proxy& proxy = Proxies[ENTINDEX(entity)];
    proxy.present = (entity->v.flags & FL_PROXY) != 0;
    proxy.waiting = proxy.present;
}

void FeaturesClientLeave(edict_t* entity) {
    Proxies[ENTINDEX(entity)] = {};
}
