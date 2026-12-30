// Checks what the server's file, the player and the renderer decide together about volumetric fog, with the real
// feature table, the reader of cse_features.json and the client code. The renderer is a stand-in.
#include "cse_client_features.h"

#include "client.h"
#include "cmd.h"
#include "conprint.h"
#include "cse_client_features_api.h"
#include "cse_feature_file.h"
#include "cvar.h"
#include "host.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

client_static_t cls;

namespace {
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::Status;
using cse::features::Decision;
using cse::fog::FlatFog;
using cse::fog::Kind;

constexpr char kVolumetricFog[] = "volumetric_fog";
constexpr char kVariable[] = "cl_cse_volumetric_fog";
constexpr int kNumber = 2;
constexpr bool kOwnServer = true;
constexpr bool kModule = false;
const FlatFog kMapFog{{10, 20, 30}, 0.002f};

std::map<std::string, cvar_t*> variables;
bool gpuRenderer = true;

// Matched fog can be replaced by flat fog, free fog cannot. Without fog there is nothing to draw.
Drawing DrawFog(const cse::fog::Fog* fog, bool) {
    if (gpuRenderer) {
        return Drawing::Full;
    }
    return fog != nullptr && fog->kind == Kind::Free ? Drawing::None : Drawing::Flat;
}

bool HasGpuRenderer() {
    return gpuRenderer;
}

FeatureState State() {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    assert(api != nullptr);
    FeatureState state{};
    state.size = sizeof(state);
    assert(api->State(kVolumetricFog, &state));
    return state;
}

void RequireState(Status status, bool fixedByServer) {
    const FeatureState state = State();
    const bool inUse = status == Status::On || status == Status::Required;
    assert(state.status == static_cast<std::uint32_t>(status));
    assert(state.fixedByServer == (fixedByServer ? 1u : 0u));
    assert(state.version == (inUse ? 1u : 0u) && CL_CseFeatureVersion(kVolumetricFog) == (inUse ? 1 : 0));
}

Decision DecideOn(const std::string& text, bool ownServer, const std::optional<FlatFog>& mapFog = std::nullopt) {
    const cse::features::FeatureTable table = cse::features::Features();
    std::vector<cse::features::Message> messages;
    const auto file = cse::features::ReadFeatureFile(text, table, messages);
    // There can be notes about features that the text does not name.
    assert(file != nullptr);
    return cse::features::Decide(file.get(), table, ownServer, {}, {"de_dust2", mapFog, 0});
}

std::string FileText(const std::string& show, const std::string& feature, const std::string& kind = "matched") {
    return "{\"features\": {\"volumetric_fog\": \"" + feature + "\"}, \"fog\": {\"show\": \"" + show +
        "\", \"kind\": \"" + kind + "\"}}";
}

// A client joins the server that has decided this.
void Join(const Decision& decision, bool withGpuRenderer = true, float setting = 1.0f) {
    CL_ResetCseFeatures();
    gpuRenderer = withGpuRenderer;
    variables.at(kVariable)->value = setting;
    const std::string line = decision.fog ? WriteFogLine(*decision.fog) : std::string();
    if (AllowsAnything(decision.policy) || !line.empty()) {
        CL_SetCsePolicy(WritePolicy(decision.policy).c_str(), line.c_str());
    }
    CL_SetCseServerinfo("\\pmove\\1");
}

// The number is what servers and clients of every version understand by volumetric fog.
void TestTable() {
    const cse::features::FeatureTable table = cse::features::Features();
    assert(table.size >= static_cast<std::size_t>(kNumber));
    const cse::features::Feature& feature = table.data[kNumber - 1];
    assert(feature.number == kNumber && feature.name == kVolumetricFog);
    assert(feature.minVersion == 1 && feature.maxVersion == 1);
    assert(feature.hltv && feature.fog && feature.allowedByDefault);
}

// Without a choice of the owner, our own server allows volumetric fog and the module does not.
void TestDefaults() {
    const std::string created = cse::features::DefaultFeatureFile(cse::features::Features());
    assert(created.find("\"volumetric_fog\": \"default\"") != std::string::npos);
    for (const std::string& text : {created, std::string("{}")}) {
        assert(ChoiceOf(DecideOn(text, kOwnServer).policy, kNumber).version == 1);
        assert(!DecideOn(text, kOwnServer, kMapFog).required);
        assert(ChoiceOf(DecideOn(text, kModule).policy, kNumber).version == 0);
    }
    // The file that a server creates needs no notes. One from before this feature does not name it.
    const cse::features::FeatureTable table = cse::features::Features();
    std::vector<cse::features::Message> messages;
    assert(cse::features::ReadFeatureFile(created, table, messages) != nullptr && messages.empty());
    assert(cse::features::ReadFeatureFile("{\"features\": {\"soft_smoke\": \"allow\"}}", table, messages) != nullptr);
    // One note for each feature that is missing, in the order of the table.
    assert(messages.size() == table.size - 1 && !messages[0].mistake && messages[0].line == 0);
    assert(messages[0].text.find("\"volumetric_fog\": \"default\"") != std::string::npos);
    // Then a map's own fog is matched fog on our own server.
    Join(DecideOn(created, kOwnServer, kMapFog));
    RequireState(Status::On, false);
    assert(!CL_IsCseFogLocked());
}

// The table "Setup" in section 3 of the specification, for our players.
void TestSetups() {
    struct Setup {
        const char* show;
        const char* feature;
        bool mapHasFog;
        Status status;
        bool locked;
        bool refusesOthers;
    };
    for (const Setup& setup : {
             Setup{"on", "off", false, Status::Prohibited, true, false},
             Setup{"on", "allow", false, Status::On, true, false},
             Setup{"on", "require", false, Status::Required, true, true},
             Setup{"map", "off", true, Status::Prohibited, false, false},
             Setup{"map", "allow", true, Status::On, false, false},
             Setup{"map", "require", true, Status::Required, true, true},
             Setup{"map", "allow", false, Status::NoFog, false, false},
             Setup{"map", "require", false, Status::NoFog, false, true},
             Setup{"off", "allow", true, Status::NoFog, false, false},
             Setup{"off", "require", true, Status::NoFog, false, true},
         }) {
        const std::string text = FileText(setup.show, setup.feature);
        const Decision decision =
            DecideOn(text, kModule, setup.mapHasFog ? std::optional<FlatFog>(kMapFog) : std::nullopt);
        assert(decision.required == setup.refusesOthers);
        Join(decision);
        RequireState(setup.status, setup.status == Status::Prohibited || setup.refusesOthers);
        assert(CL_IsCseFogLocked() == setup.locked && CL_CseLeaveReason() == nullptr);
    }
}

// Every other line of the options page.
void TestReasons() {
    const Decision allowed = DecideOn(FileText("on", "allow"), kModule);
    CL_ResetCseFeatures();
    RequireState(Status::NoServer, false);
    Join(allowed, true, 0.0f);
    RequireState(Status::TurnedOffFlatFog, false);
    variables.at(kVariable)->value = 1.0f;
    assert(State().status == static_cast<std::uint32_t>(Status::Changed) && State().version == 0);
    // The player can turn off the map's own fog completely, so nothing is said about flat fog.
    Join(DecideOn(FileText("map", "allow"), kModule, kMapFog), true, 0.0f);
    RequireState(Status::TurnedOff, false);
    // The player's setting does not count.
    Join(DecideOn(FileText("on", "require"), kModule), true, 0.0f);
    RequireState(Status::Required, true);
}

void TestWithoutGpuRenderer() {
    for (const char* kind : {"matched", "free"}) {
        Join(DecideOn(FileText("on", "allow", kind), kModule), false);
        RequireState(Status::RendererFlatFog, false);
        assert(CL_CseLeaveReason() == nullptr);
        // Nothing to draw on a map without fog, so nobody has to leave.
        Join(DecideOn(FileText("map", "require", kind), kModule), false);
        RequireState(Status::Renderer, true);
        assert(CL_CseLeaveReason() == nullptr);
    }
    Join(DecideOn(FileText("on", "require"), kModule), false);
    RequireState(Status::RendererFlatFog, true);
    assert(CL_CseLeaveReason() == nullptr && CL_IsCseFogLocked());
    Join(DecideOn(FileText("on", "require", "free"), kModule), false);
    assert(CL_CseLeaveReason() != nullptr);
    assert(std::string(CL_CseLeaveReason()) == "This server requires volumetric_fog, which your renderer cannot draw. "
                                               "Please choose another renderer in Options > Video.");
}

// Viewers through HLTV may use it, and nothing is forced on them.
void TestHltv() {
    CL_ResetCseFeatures();
    gpuRenderer = true;
    variables.at(kVariable)->value = 1.0f;
    CL_SetCseServerinfo("\\proxy\\10.0.0.1:27015\\cse\\1,0!1\\csefog\\1 1 200 190 170 500 15 90 15 100");
    RequireState(Status::On, false);
    assert(!CL_IsCseFogLocked());
}

// The row Effect quality is there outside a game and on every server.
void TestEffectQuality() {
    for (const bool usable : {true, false}) {
        CL_ResetCseFeatures();
        gpuRenderer = usable;
        assert(State().usesEffectQuality == (usable ? 1u : 0u));
        Join(DecideOn(FileText("on", "off"), kModule), usable);
        assert(State().usesEffectQuality == (usable ? 1u : 0u));
    }
}
}

qboolean Host_IsServerActive() {
    return FALSE;
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
    const bool added = variables.emplace(variable->name, variable).second;
    assert(added);
}

void Cmd_AddCommand(char*, xcommand_t) {
}

void Con_Printf(const char*, ...) {
}

int main() {
    TestTable();
    CL_InitCseFeatures();
    CL_SetCseDrawingCheck(kVolumetricFog, DrawFog, HasGpuRenderer);
    TestDefaults();
    TestSetups();
    TestReasons();
    TestWithoutGpuRenderer();
    TestHltv();
    TestEffectQuality();
    return 0;
}
