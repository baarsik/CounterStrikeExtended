#include "cse_client_features.h"

#include "client.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cse_client_features_api.h"
#include "cse_features.h"
#include "cvar.h"
#include "host.h"
#include "info.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using cse::clientfeatures::ClientFeaturesApi;
using cse::clientfeatures::FeatureCvarPrefix;
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::FeatureStateMinimumSize;
using cse::clientfeatures::FogState;
using cse::clientfeatures::FogStateMinimumSize;
using cse::clientfeatures::Status;
using cse::features::Choice;
using cse::features::Feature;
using cse::features::FeatureTable;
using cse::features::Policy;
using cse::fog::Fog;

constexpr std::size_t kVariablePrefixLength = sizeof(FeatureCvarPrefix) - 1;
// HLTV adds this key to the serverinfo it relays.
constexpr char kHltvProxyKey[] = "proxy";
constexpr char kUpdateGame[] = "This server requires a newer CounterStrikeExtended. Please update your game.";

struct ClientFeature {
    const Feature* known = nullptr;
    std::string variableName;
    cvar_t variable{};
    // Set by the decision.
    bool turnedOff = false;
    bool required = false;
    // What the server offers, and what this client uses of it if nothing else is in the way.
    int offered = 0;
    int version = 0;
};

enum class PolicySource { Undecided, SinglePlayer, Missing, Invalid, Server };

struct Decision {
    PolicySource source = PolicySource::Undecided;
    bool throughHltv = false;
    // In demos and through HLTV the viewer's own settings count.
    bool enforced = false;
    Policy policy;
    // Locked only if this client has to obey.
    std::optional<Fog> fog;
    // Whether the server has set the fog, or else the map has it.
    bool fogFromServer = false;
    std::string leaveReason;
};

struct NamedCheck {
    std::string feature;
    DrawingCheck check;
    EffectQualityCheck usesQuality;
};

// Never freed: the engine keeps pointers to the variables and their names until it exits.
ClientFeature* clientFeatures = nullptr;
// Stays 0 on a dedicated server, which has no client to initialize.
std::size_t clientFeatureCount = 0;
std::vector<NamedCheck> drawingChecks;
bool (*isFogVolumetric)() = nullptr;
void (*printStatusEnd)() = nullptr;
Decision decision;

ClientFeature* FindFeature(std::string_view name) {
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        if (clientFeatures[index].known->name == name) {
            return &clientFeatures[index];
        }
    }
    return nullptr;
}

ClientFeature* FindFeature(int number) {
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        if (clientFeatures[index].known->number == number) {
            return &clientFeatures[index];
        }
    }
    return nullptr;
}

bool IsTurnedOff(const ClientFeature& feature) {
    return feature.variable.value == 0.0f;
}

const NamedCheck* FindCheck(std::string_view name) {
    for (const NamedCheck& named : drawingChecks) {
        if (named.feature == name) {
            return &named;
        }
    }
    return nullptr;
}

Drawing DrawingOf(const ClientFeature& feature) {
    const NamedCheck* named = FindCheck(feature.known->name);
    if (named == nullptr || named->check == nullptr) {
        return Drawing::Full;
    }
    // The options page and cse_status also ask about a feature that this player has turned off.
    const bool mayCreate = feature.required || !feature.turnedOff;
    return named->check(CL_CseFog(), mayCreate);
}

bool UsesEffectQuality(const Feature& feature) {
    const NamedCheck* named = FindCheck(feature.name);
    return named != nullptr && named->usesQuality != nullptr && named->usesQuality();
}

// The first reason that applies counts, in the order of the options page.
Status StatusOf(const ClientFeature& feature) {
    if (decision.source == PolicySource::Undecided) {
        return Status::NoServer;
    }
    if (feature.version == 0) {
        const bool lostThroughHltv = decision.throughHltv && !feature.known->hltv && feature.offered != 0;
        return lostThroughHltv ? Status::Hltv : Status::Prohibited;
    }
    const Drawing drawing = DrawingOf(feature);
    const bool leftOut = drawing == Drawing::OnlyHighQuality;
    if (drawing != Drawing::Full && !leftOut) {
        return feature.known->fog && decision.fog ? Status::RendererFlatFog : Status::Renderer;
    }
    if (!feature.required) {
        if (IsTurnedOff(feature) != feature.turnedOff) {
            return Status::Changed;
        }
        if (feature.turnedOff) {
            return feature.known->fog && decision.fogFromServer ? Status::TurnedOffFlatFog : Status::TurnedOff;
        }
        if (leftOut) {
            return Status::LowQuality;
        }
    }
    if (feature.known->fog && !decision.fog) {
        return Status::NoFog;
    }
    return feature.required ? Status::Required : Status::On;
}

int VersionInUse(const ClientFeature& feature) {
    if (!feature.required && feature.turnedOff) {
        // Also if the player has turned it on since the map started.
        return 0;
    }
    switch (StatusOf(feature)) {
        case Status::On:
        case Status::Required:
            return feature.version;
        case Status::Changed:
            // Only the next map uses the new setting.
            if (DrawingOf(feature) == Drawing::OnlyHighQuality) {
                return 0;
            }
            return feature.known->fog && !decision.fog ? 0 : feature.version;
        default:
            return 0;
    }
}

// Whether the feature counts as in use for the whole map, whatever the effect quality and the fog are now.
bool IsInUse(const ClientFeature& feature) {
    if (decision.source == PolicySource::Undecided) {
        // The versions are still those of the last server.
        return false;
    }
    if (feature.version == 0 || (!feature.required && feature.turnedOff)) {
        return false;
    }
    const Drawing drawing = DrawingOf(feature);
    return drawing == Drawing::Full || drawing == Drawing::OnlyHighQuality;
}

void ChooseVersions() {
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        ClientFeature& feature = clientFeatures[index];
        feature.turnedOff = IsTurnedOff(feature);
        if (decision.source == PolicySource::SinglePlayer) {
            feature.required = false;
            feature.offered = feature.known->maxVersion;
            feature.version = feature.known->maxVersion;
            continue;
        }
        const Choice choice = cse::features::ChoiceOf(decision.policy, feature.known->number);
        feature.required = decision.enforced && choice.required;
        feature.offered = choice.version;
        feature.version = cse::features::AllowedVersion(*feature.known, decision.policy, decision.throughHltv);
        if (feature.required && feature.offered > feature.known->maxVersion) {
            // An older version is not what the server requires.
            feature.version = 0;
        }
    }
}

// Asks the renderer about every feature that this player gets to see, which can take a moment, before the map starts.
void PrepareDrawing() {
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        VersionInUse(clientFeatures[index]);
    }
}

// Why this client cannot do what the server requires, or empty.
std::string RequirementProblem(int number, const Choice& choice) {
    const ClientFeature* feature = FindFeature(number);
    if (feature == nullptr || choice.version > feature->known->maxVersion) {
        return kUpdateGame;
    }
    const std::string name(feature->known->name);
    if (choice.version < feature->known->minVersion) {
        return "This server requires an old version of " + name +
            " that your game no longer supports. The server needs to be updated.";
    }
    switch (DrawingOf(*feature)) {
        case Drawing::Full:
        case Drawing::Flat:
        case Drawing::OnlyHighQuality:
            break;
        case Drawing::None:
            return "This server requires " + name +
                ", which your renderer cannot draw. Please choose another renderer in Options > Video.";
        case Drawing::OnlyWithoutAntialiasing:
            return "This server requires " + name + ", which your renderer cannot draw with this antialiasing. "
                "Please start the game with -nomsaa, or choose another renderer in Options > Video.";
    }
    return {};
}

void CheckRequirements() {
    if (!decision.enforced) {
        return;
    }
    const bool isHost = Host_IsServerActive() != 0;
    for (std::size_t index = 0; index < decision.policy.choices.size(); ++index) {
        const Choice& choice = decision.policy.choices[index];
        if (!choice.required) {
            continue;
        }
        const std::string problem = RequirementProblem(static_cast<int>(index) + 1, choice);
        if (problem.empty()) {
            continue;
        }
        if (!isHost) {
            decision.leaveReason = problem;
            return;
        }
        // The host of a game stays in it.
        Con_Printf("Warning: %s\n", problem.c_str());
    }
}

void ReadPolicy(std::string_view text, std::string_view fogLine) {
    decision.enforced = !decision.throughHltv && !cls.demoplayback;
    if (!cse::features::ParsePolicy(text, decision.policy)) {
        // The fog line of such a server could mean something else too. The game's own fog message still counts.
        decision.source = PolicySource::Invalid;
        ChooseVersions();
        return;
    }
    decision.source = PolicySource::Server;
    if (!fogLine.empty()) {
        Fog fog;
        if (cse::fog::ParseFogLine(fogLine, fog)) {
            decision.fogFromServer = fog.locked;
            fog.locked = fog.locked && decision.enforced;
            decision.fog = fog;
        } else {
            Con_Printf("The server's fog settings are not valid and are ignored.\n");
        }
    }
    ChooseVersions();
    CheckRequirements();
    if (decision.leaveReason.empty()) {
        PrepareDrawing();
    }
}

void PrintFeature(const ClientFeature& feature) {
    const std::string name(feature.known->name);
    const char* const variable = feature.variable.name;
    const int version = VersionInUse(feature);
    std::string text;
    switch (StatusOf(feature)) {
        case Status::NoServer:
        case Status::Prohibited:
            text = "not allowed by the server";
            if (feature.offered > feature.known->maxVersion) {
                text = "the server requires version " + std::to_string(feature.offered) + ", which is too new";
            } else if (feature.offered != 0) {
                text = "the server offers only version " + std::to_string(feature.offered) + ", which is too old";
            }
            break;
        case Status::Hltv:
            text = "not available through HLTV";
            break;
        case Status::Renderer:
            text = "this renderer cannot draw it";
            if (DrawingOf(feature) == Drawing::OnlyWithoutAntialiasing) {
                text += " with this antialiasing, -nomsaa turns antialiasing off";
            }
            break;
        case Status::RendererFlatFog:
            text = "this renderer cannot draw it, flat fog instead";
            break;
        case Status::Changed:
            text = version != 0 ? "version " + std::to_string(version) : "off";
            text.append(", ").append(variable).append(" has changed and applies from the next map");
            break;
        case Status::TurnedOff:
            text = std::string("turned off by ") + variable;
            break;
        case Status::TurnedOffFlatFog:
            text = std::string("turned off by ") + variable + ", flat fog instead";
            break;
        case Status::LowQuality:
            text = "left out by cl_effect_quality 0";
            break;
        case Status::NoFog:
            text = "allowed, but the server sent no fog for this map";
            break;
        case Status::On:
        case Status::Required:
            text = "version " + std::to_string(version);
            break;
    }
    if (cse::features::ChoiceOf(decision.policy, feature.known->number).required) {
        text += decision.enforced ? ", required by the server" : ", required only for players on the server";
    }
    Con_Printf("  %s: %s\n", name.c_str(), text.c_str());
}

void PrintFeatures() {
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        PrintFeature(clientFeatures[index]);
    }
    for (std::size_t index = 0; index < decision.policy.choices.size(); ++index) {
        const Choice& choice = decision.policy.choices[index];
        const int number = static_cast<int>(index) + 1;
        if (choice.version != 0 && FindFeature(number) == nullptr) {
            Con_Printf("  feature %d: not known to this client%s\n", number,
                choice.required ? ", required by the server" : "");
        }
    }
}

void PrintFog() {
    if (!decision.fog) {
        return;
    }
    const Fog& fog = *decision.fog;
    Con_Printf("Fog: %s, color %d %d %d, density %g, %s\n", fog.kind == cse::fog::Kind::Free ? "free" : "matched",
        fog.color[0], fog.color[1], fog.color[2], static_cast<double>(fog.density) / cse::fog::kDensityScale,
        fog.locked ? "cannot be turned off" : "gl_fog 0 turns it off");
}

void PrintStatus() {
    if (decision.throughHltv) {
        Con_Printf("Watching through HLTV.\n");
    }
    switch (decision.source) {
        case PolicySource::Undecided:
            Con_Printf("No server has told this client its features yet.\n");
            return;
        case PolicySource::SinglePlayer:
            Con_Printf("Single-player: every feature of this client is allowed.\n");
            break;
        case PolicySource::Missing:
            Con_Printf("The server has no feature policy, so no features are in use.\n");
            break;
        case PolicySource::Invalid:
            Con_Printf("The server's feature policy is not valid, so no features are in use.\n");
            break;
        case PolicySource::Server:
            Con_Printf("Server feature level: %d\n", decision.policy.level);
            if (!cse::features::AllowsAnything(decision.policy)) {
                Con_Printf("The server allows no features.\n");
            }
            break;
    }
    PrintFeatures();
    PrintFog();
    if (printStatusEnd != nullptr) {
        printStatusEnd();
    }
}

// The service for the client library and the options page.

std::uint32_t CSE_ABI_CALL Count() {
    return static_cast<std::uint32_t>(clientFeatureCount);
}

const char* CSE_ABI_CALL Name(std::uint32_t index) {
    // The variable's name ends with the feature's, followed by a zero.
    return index < clientFeatureCount ? clientFeatures[index].variableName.c_str() + kVariablePrefixLength : nullptr;
}

bool CSE_ABI_CALL State(const char* name, FeatureState* state) {
    const ClientFeature* feature = name != nullptr ? FindFeature(name) : nullptr;
    if (feature == nullptr || state == nullptr || state->size < FeatureStateMinimumSize) {
        return false;
    }
    const Status status = StatusOf(*feature);
    state->version = static_cast<std::uint32_t>(VersionInUse(*feature));
    state->status = static_cast<std::uint32_t>(status);
    const bool prohibited = status == Status::Prohibited || status == Status::Hltv;
    state->fixedByServer = status != Status::NoServer && (feature->required || prohibited) ? 1 : 0;
    if (state->size >= sizeof(FeatureState)) {
        state->usesEffectQuality = UsesEffectQuality(*feature->known) ? 1 : 0;
    }
    return true;
}

bool CSE_ABI_CALL ServerFog(FogState* state) {
    if (!decision.fog || state == nullptr || state->size < FogStateMinimumSize) {
        return false;
    }
    const Fog& fog = *decision.fog;
    state->locked = fog.locked ? 1 : 0;
    state->kind = static_cast<std::uint32_t>(fog.kind);
    std::copy(fog.color.begin(), fog.color.end(), state->color);
    state->density = static_cast<float>(static_cast<double>(fog.density) / cse::fog::kDensityScale);
    state->light = fog.light;
    state->skyColor = fog.skyColor;
    state->skyBrightness = fog.skyBrightness;
    state->tint = fog.tint;
    state->base = fog.base;
    state->falloff = fog.falloff;
    state->sun = fog.sun;
    state->hasSunAngle = fog.hasSunAngle ? 1 : 0;
    state->sunYaw = fog.sunYaw;
    state->sunPitch = fog.sunPitch;
    if (state->size >= sizeof(FogState)) {
        state->drawnAsVolumetric = isFogVolumetric != nullptr && isFogVolumetric() ? 1 : 0;
    }
    return true;
}

ClientFeaturesApi api{
    sizeof(ClientFeaturesApi), cse::clientfeatures::ClientFeaturesVersion, Count, Name, State, ServerFog};

void* CreateClientFeatures() {
    return &api;
}
EXPOSE_INTERFACE_FN(CreateClientFeatures, ClientFeaturesApi, cse::clientfeatures::ClientFeaturesInterface);

} // namespace

void CL_InitCseFeatures() {
    const FeatureTable table = cse::features::Features();
    clientFeatures = new ClientFeature[table.size];
    clientFeatureCount = table.size;
    for (std::size_t index = 0; index < table.size; ++index) {
        ClientFeature& feature = clientFeatures[index];
        feature.known = &table.data[index];
        feature.variableName = std::string(FeatureCvarPrefix).append(feature.known->name);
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
    PrepareDrawing();
}

void CL_SetCsePolicy(const char* text, const char* fogLine) {
    if (decision.source != PolicySource::Undecided) {
        return;
    }
    ReadPolicy(text, fogLine);
}

void CL_SetCseServerinfo(const char* info) {
    if (decision.source != PolicySource::Undecided) {
        return;
    }
    decision.throughHltv = *Info_ValueForKey(info, kHltvProxyKey) != '\0';
    if (decision.throughHltv) {
        const std::string policy = Info_ValueForKey(info, cse::features::kPolicyKey);
        if (!policy.empty()) {
            ReadPolicy(policy, Info_ValueForKey(info, cse::features::kFogKey));
            return;
        }
    }
    // A server that allows features has said so before it sends serverinfo.
    decision.source = PolicySource::Missing;
    ChooseVersions();
}

const char* CL_CseLeaveReason() {
    return decision.leaveReason.empty() ? nullptr : decision.leaveReason.c_str();
}

int CL_CseFeatureVersion(std::string_view name) {
    const ClientFeature* feature = FindFeature(name);
    return feature == nullptr ? 0 : VersionInUse(*feature);
}

Policy CL_CseFeaturesInUse() {
    Policy used;
    used.level = cse::features::kLevel;
    for (std::size_t index = 0; index < clientFeatureCount; ++index) {
        const ClientFeature& feature = clientFeatures[index];
        if (!IsInUse(feature)) {
            continue;
        }
        const std::size_t number = static_cast<std::size_t>(feature.known->number);
        if (used.choices.size() < number) {
            used.choices.resize(number);
        }
        used.choices[number - 1].version = feature.version;
    }
    return used;
}

bool CL_IsOnCseServer() {
    return decision.source == PolicySource::Server && decision.enforced;
}

const Fog* CL_CseFog() {
    return decision.fog ? &*decision.fog : nullptr;
}

bool CL_IsCseFogLocked() {
    return decision.fog && decision.fog->locked;
}

void CL_SetCseDrawingCheck(std::string_view feature, DrawingCheck check, EffectQualityCheck usesQuality) {
    for (NamedCheck& named : drawingChecks) {
        if (named.feature == feature) {
            named.check = check;
            named.usesQuality = usesQuality;
            return;
        }
    }
    drawingChecks.push_back({std::string(feature), check, usesQuality});
}

void CL_SetCseFogCheck(bool (*isVolumetric)()) {
    isFogVolumetric = isVolumetric;
}

void CL_SetCseStatusEnd(void (*print)()) {
    printStatusEnd = print;
}
