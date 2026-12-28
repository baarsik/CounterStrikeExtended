#include "cse_server_policy.h"

#include "common.h"
#include "conprint.h"
#include "cse_features.h"
#include "cvar.h"
#include "info.h"

#include <cstddef>
#include <cstring>
#include <string>

namespace {

using cse::features::kPolicyKey;
using cse::features::PolicyResult;

// Left free for the "proxy" key that HLTV adds to the serverinfo it relays.
constexpr std::size_t kHltvProxyKeyBytes = 40;
constexpr std::size_t kServerinfoLimit = SERVERINFO_BUFFER_SIZE - 1 - kHltvProxyKeyBytes;

// cvar_t predates const strings; the engine never writes through the initial name or value pointers.
cvar_t sv_cse_features = { const_cast<char*>("sv_cse_features"), const_cast<char*>(""), 0, 0.0f, nullptr };

bool decided = false;
// The setting at the decision or at the last change after it.
std::string knownSetting;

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
    cse::features::RemovePolicyKey(Info_Serverinfo());
    decided = false;
}

void SV_PublishCsePolicy() {
    if (decided) {
        return;
    }
    decided = true;
    knownSetting = sv_cse_features.string;

    char* info = Info_Serverinfo();
    if (*Info_ValueForKey(info, kPolicyKey)) {
        return;
    }

    std::string value;
    const PolicyResult result = cse::features::MakePolicy(knownSetting, std::strlen(info), kServerinfoLimit, value);
    if (!value.empty()) {
        Info_SetValueForKey(info, kPolicyKey, value.c_str(), SERVERINFO_BUFFER_SIZE);
    }
    if (result == PolicyResult::Invalid) {
        // Without quotes the console ends the value at the first colon or comma.
        Con_Printf("sv_cse_features must be \"none\" or a list in quotes such as "
                   "\"example_fog:1,example_sky:2\". This map allows no features. "
                   "client-features.md describes the names.\n");
    } else if (result == PolicyResult::NoRoom) {
        Con_Printf("sv_cse_features does not fit into serverinfo. This map allows no features.\n");
    }
}
