#include "cse_features.h"

#include <cstddef>
#include <cstring>
#include <string>

#include "feature_hooks.h"
#include "info_value.h"

namespace {

using namespace cse::features;

constexpr char kSettingCvar[] = "cse_features";
// The stock server's serverinfo has 256 bytes, including the final zero.
constexpr std::size_t kServerinfoLimit = 255;

cvar_t Setting = {const_cast<char*>(kSettingCvar), const_cast<char*>(""), 0, 0.0f, nullptr};
// The list from cse_set_features for this map, or empty.
std::string PluginSetting;
bool Decided = false;

// Entity 0 stands for serverinfo. A null entity would return localinfo instead.
char* Serverinfo() {
    edict_t* world = INDEXENT(0);
    return world ? g_engfuncs.pfnGetInfoKeyBuffer(world) : nullptr;
}

void ClearPolicy() {
    if (char* info = Serverinfo()) {
        RemovePolicyKey(info);
    }
}

void PublishPolicy() {
    char* info = Serverinfo();
    if (!info) {
        return;
    }
    const std::string setting =
        PluginSetting.empty() ? std::string(g_engfuncs.pfnCVarGetString(kSettingCvar)) : PluginSetting;
    std::string value;
    const PolicyResult result = MakePolicy(setting, std::strlen(info), kServerinfoLimit, value);
    if (!value.empty()) {
        // The engine replaces a key that is still there, but can remove a longer key such as "cse_other" with it.
        RemovePolicyKey(info);
        g_engfuncs.pfnSetKeyValue(info, kPolicyKey, value.c_str());
    }
    if (result == PolicyResult::Invalid) {
        // Without quotes the console ends the value at the first colon or comma.
        MF_Log("%s must be \"none\" or a list in quotes such as \"example_fog:1,example_sky:2\". "
               "This map allows no features.", kSettingCvar);
    } else if (result == PolicyResult::NoRoom) {
        MF_Log("The feature list does not fit into serverinfo. This map allows no features.");
    }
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
    // Checks the list alone. Whether serverinfo has room for it is known only at the decision.
    std::string value;
    const PolicyResult result = MakePolicy(setting, 0, kServerinfoLimit, value);
    if (result == PolicyResult::Invalid) {
        MF_LogError(amx, AMX_ERR_NATIVE,
                    "The features must be \"none\" or a list such as \"example_fog:1,example_sky:2\"");
        return 0;
    }
    if (result == PolicyResult::NoRoom) {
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
    return ParsePolicy(InfoValue(Serverinfo(), kPolicyKey), policy) &&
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
    // INDEXENT returns null for the last player until the game has created that player, which is after client_connect.
    edict_t* world = INDEXENT(0);
    if (!world) {
        return 0;
    }
    edict_t* player = world + index;
    if ((player->v.flags & (FL_FAKECLIENT | FL_PROXY)) != 0) {
        return 0;
    }
    return ClientLevel(InfoValue(g_engfuncs.pfnGetInfoKeyBuffer(player), kClientKey));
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
}

// AMXX can load the module at any map start, so a key from before that is removed here. The plugins' value stays:
// plugin_precache has already run.
void FeaturesServerActivate() {
    ClearPolicy();
    Decided = false;
}

void FeaturesServerDeactivate() {
    ClearPolicy();
    PluginSetting.clear();
    Decided = false;
}

void FeaturesStartFrame() {
    if (Decided) {
        return;
    }
    Decided = true;
    PublishPolicy();
}
