#include "cse_client_features.h"

#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cse_features.h"
#include "cvar.h"
#include "info.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace {

using cse::features::Feature;
using cse::features::FeatureTable;
using cse::features::Offer;
using cse::features::Policy;

constexpr char kVariablePrefix[] = "cl_cse_";
// HLTV adds this key to the serverinfo it relays.
constexpr char kHltvProxyKey[] = "proxy";

struct ClientFeature {
    const Feature* known = nullptr;
    std::string variableName;
    cvar_t variable{};
    // Set by the decision.
    bool turnedOff = false;
    int version = 0;
};

enum class PolicySource { Undecided, SinglePlayer, Missing, Invalid, Server };

struct Decision {
    PolicySource source = PolicySource::Undecided;
    bool throughHltv = false;
    Policy policy;
};

// Never freed: the engine keeps pointers to the variables and their names until it exits.
ClientFeature* clientFeatures = nullptr;
// Stays 0 on a dedicated server, which has no client to initialize.
std::size_t clientFeatureCount = 0;
Decision decision;

ClientFeature* FindFeature(std::string_view name) {
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        if (clientFeatures[index].known->name == name) {
            return &clientFeatures[index];
        }
    }
    return nullptr;
}

void ChooseVersions() {
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        ClientFeature& feature = clientFeatures[index];
        feature.turnedOff = feature.variable.value == 0.0f;
        if (feature.turnedOff) {
            feature.version = 0;
        } else if (decision.source == PolicySource::SinglePlayer) {
            feature.version = feature.known->maxVersion;
        } else {
            feature.version = cse::features::AllowedVersion(*feature.known, decision.policy, decision.throughHltv);
        }
    }
}

void ReadPolicy(std::string_view text) {
    decision.source =
        cse::features::ParsePolicy(text, decision.policy) ? PolicySource::Server : PolicySource::Invalid;
    ChooseVersions();
}

void PrintKnownFeature(const ClientFeature& feature) {
    const std::string name(feature.known->name);
    if (feature.version != 0) {
        Con_Printf("  %s: version %d\n", name.c_str(), feature.version);
    } else if (feature.turnedOff) {
        Con_Printf("  %s: turned off by %s\n", name.c_str(), feature.variable.name);
    } else {
        // The caller has checked the version, so only this reason is left.
        Con_Printf("  %s: not available through HLTV\n", name.c_str());
    }
}

void PrintServerPolicy() {
    Con_Printf("Server feature level: %d\n", decision.policy.level);
    if (decision.policy.offers.empty()) {
        Con_Printf("The server allows no features.\n");
    }
    for (const Offer& offer : decision.policy.offers) {
        const ClientFeature* feature = FindFeature(offer.name);
        if (feature == nullptr || offer.version < feature->known->minVersion) {
            Con_Printf("  %s: not supported by this client\n", offer.name.c_str());
        } else {
            PrintKnownFeature(*feature);
        }
    }
}

void PrintStatus() {
    if (decision.throughHltv) {
        Con_Printf("Watching through HLTV.\n");
    }
    switch (decision.source) {
        case PolicySource::Undecided:
            Con_Printf("No server has told this client its features yet.\n");
            break;
        case PolicySource::SinglePlayer:
            Con_Printf("Single-player: every feature of this client is allowed.\n");
            for (std::size_t index = 0; index < clientFeatureCount; ++index) {
                PrintKnownFeature(clientFeatures[index]);
            }
            break;
        case PolicySource::Missing:
            Con_Printf("The server has no feature policy, so no features are in use.\n");
            break;
        case PolicySource::Invalid:
            Con_Printf("The server's feature policy is not valid, so no features are in use.\n");
            break;
        case PolicySource::Server:
            PrintServerPolicy();
            break;
    }
}

} // namespace

void CL_InitCseFeatures() {
    const FeatureTable table = cse::features::Features();
    clientFeatures = new ClientFeature[table.size];
    clientFeatureCount = table.size;
    for (std::size_t index = 0; index < table.size; ++index) {
        ClientFeature& feature = clientFeatures[index];
        feature.known = &table.data[index];
        feature.variableName = std::string(kVariablePrefix).append(feature.known->name);
        // cvar_t predates const strings; the engine never writes through the initial name or value pointers.
        feature.variable.name = const_cast<char*>(feature.variableName.c_str());
        feature.variable.string = const_cast<char*>("1");
        feature.variable.flags = FCVAR_ARCHIVE | FCVAR_PRIVILEGED;
        Cvar_RegisterVariable(&feature.variable);
    }
    Cmd_AddCommand(const_cast<char*>("cse_status"), PrintStatus);
}

void CL_ResetCseFeatures() {
    decision = {};
}

void CL_AllowAllCseFeatures() {
    if (decision.source != PolicySource::Undecided) {
        return;
    }
    decision.source = PolicySource::SinglePlayer;
    ChooseVersions();
}

void CL_SetCsePolicy(const char* text) {
    if (decision.source != PolicySource::Undecided) {
        return;
    }
    ReadPolicy(text);
}

void CL_SetCseServerinfo(const char* info) {
    if (decision.source != PolicySource::Undecided) {
        return;
    }
    decision.throughHltv = *Info_ValueForKey(info, kHltvProxyKey) != '\0';
    if (decision.throughHltv) {
        const std::string_view policy = Info_ValueForKey(info, cse::features::kPolicyKey);
        if (!policy.empty()) {
            ReadPolicy(policy);
            return;
        }
    }
    // A server that allows features has said so before it sends serverinfo.
    decision.source = PolicySource::Missing;
    ChooseVersions();
}

int CL_CseFeatureVersion(std::string_view name) {
    if (decision.source == PolicySource::Undecided) {
        return 0;
    }
    const ClientFeature* feature = FindFeature(name);
    return feature == nullptr ? 0 : feature->version;
}
