#include "cse_server_policy.h"

#include "common.h"
#include "conprint.h"
#include "cse_features.h"
#include "cvar.h"
#include "info.h"

#include <string>

namespace {

using cse::features::PolicyResult;

// cvar_t predates const strings; the engine never writes through the initial name or value pointers.
cvar_t sv_cse_features = { const_cast<char*>("sv_cse_features"), const_cast<char*>(""), 0, 0.0f, nullptr };

bool decided = false;
// The setting at the decision or at the last change after it.
std::string knownSetting;
// The policy of this map, or empty.
std::string policy;
bool hltvWarned = false;

// The hook also runs when a config sets the same value again.
void OnSettingChanged(cvar_t* variable) {
    if (!decided || knownSetting == variable->string) {
        return;
    }
    knownSetting = variable->string;
    Con_Printf("sv_cse_features applies from the next map.\n");
}

cvarhook_t settingHook = { OnSettingChanged, nullptr, nullptr };

} // namespace

void SV_InitCsePolicy() {
    Cvar_RegisterVariable(&sv_cse_features);
    Cvar_HookVariable(sv_cse_features.name, &settingHook);
}

void SV_ClearCsePolicy() {
    policy.clear();
    hltvWarned = false;
    decided = false;
}

void SV_DecideCsePolicy() {
    if (decided) {
        return;
    }
    decided = true;
    knownSetting = sv_cse_features.string;

    const PolicyResult result = cse::features::MakePolicy(knownSetting, policy);
    if (result == PolicyResult::Invalid) {
        // Without quotes the console ends the value at the first colon or comma.
        Con_Printf("sv_cse_features must be \"none\" or a list in quotes such as "
                   "\"example_fog:1,example_sky:2\". This map allows no features. "
                   "client-features.md describes the names.\n");
    } else if (result == PolicyResult::TooLong) {
        Con_Printf("sv_cse_features is too long. This map allows no features.\n");
    }
}

std::string SV_CsePolicyCommand(const char* userinfo) {
    if (policy.empty() || cse::features::ClientLevel(Info_ValueForKey(userinfo, cse::features::kClientKey)) == 0) {
        return {};
    }
    return cse::features::PolicyCommand(policy);
}

std::string SV_CseHltvServerinfoCommand() {
    if (policy.empty()) {
        return {};
    }
    std::string command = cse::features::HltvServerinfoCommand(Info_Serverinfo(), policy);
    if (command.empty() && !hltvWarned) {
        hltvWarned = true;
        Con_Printf("sv_cse_features and serverinfo are too long for HLTV. "
                   "Its viewers can use no features on this map.\n");
    }
    return command;
}
