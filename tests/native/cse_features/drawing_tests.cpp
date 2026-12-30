// Checks how a server's choice and the renderer decide together about soft smoke and volumetric fog, with the real
// feature table and the real client code. The renderer is a stand-in.
#include "cse_feature_drawing.h"

#include "ambient_occlusion.h"
#include "client.h"
#include "cmd.h"
#include "conprint.h"
#include "cse_client_features.h"
#include "cse_client_features_api.h"
#include "cse_feature_file.h"
#include "cvar.h"
#include "host.h"
#include "render/backend.h"
#include "soft_smoke.h"
#include "volumetric_fog.h"

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

client_static_t cls;

namespace {
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::Status;
using cse::features::Mode;

constexpr char kSoftSmoke[] = "soft_smoke";
constexpr char kRequired[] = "1,!1";
constexpr char kVolumetricFog[] = "volumetric_fog";
constexpr char kFogAllowed[] = "1,01";
constexpr char kFogRequired[] = "1,0!1";
constexpr char kMatchedFog[] = "1 1 200 190 170 500 15 90 15 100";
constexpr char kFreeFog[] = "1 2 200 100 50 400 0 500 300";

std::map<std::string, cvar_t*> variables;
SoftSmokeSupport support = SoftSmokeSupport::Yes;
bool mayDraw = true;
// The question creates what soft smoke needs, if that is still open.
int supportQuestions = 0;
// Whether there is a GPU renderer without a known failure, and whether volumetric fog can be prepared on it.
bool fogMayDraw = true;
bool fogIsDrawn = false;
bool fogPrepares = true;
int fogPreparations = 0;
xcommand_t printStatus = nullptr;
void (*shutdownCallback)() = nullptr;
std::vector<std::string> calls;

// Any addresses: nothing here uses the objects.
std::uint64_t sessionStorage;
std::uint64_t threadStorage;
cse::render::GpuSession* const kSession = reinterpret_cast<cse::render::GpuSession*>(&sessionStorage);
cse::render::RenderThread* const kThread = reinterpret_cast<cse::render::RenderThread*>(&threadStorage);

void Join(const char* policy, SoftSmokeSupport rendererSupport, float setting = 1.0f) {
    CL_ResetCseFeatures();
    support = rendererSupport;
    variables.at("cl_cse_soft_smoke")->value = setting;
    CL_SetCsePolicy(policy, "");
    CL_SetCseServerinfo("\\pmove\\1");
}

void JoinWithFog(const char* policy, const char* fogLine, float setting = 1.0f) {
    CL_ResetCseFeatures();
    fogPreparations = 0;
    variables.at("cl_cse_volumetric_fog")->value = setting;
    CL_SetCsePolicy(policy, fogLine);
    CL_SetCseServerinfo("\\pmove\\1");
}

FeatureState State(const char* feature = kSoftSmoke) {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    assert(api != nullptr);
    FeatureState state{};
    state.size = sizeof(state);
    assert(api->State(feature, &state));
    return state;
}

void RequireStatus(Status status) {
    assert(State().status == static_cast<std::uint32_t>(status));
}

void RequireFogStatus(Status status, bool allowed) {
    assert(State(kVolumetricFog).status == static_cast<std::uint32_t>(status));
    assert(VolumetricFog_Allowed() == allowed);
}

std::string LeaveReason() {
    const char* reason = CL_CseLeaveReason();
    return reason == nullptr ? "" : reason;
}

// The number is what servers and clients of every version understand by soft smoke.
void TestTable() {
    const cse::features::FeatureTable table = cse::features::Features();
    assert(table.size >= 1);
    const cse::features::Feature& feature = table.data[0];
    assert(feature.number == 1 && feature.name == kSoftSmoke && feature.minVersion == 1 && feature.maxVersion == 1);
    assert(feature.hltv && !feature.fog && feature.allowedByDefault);
}

cse::features::Choice ServerChoice(const std::string& text, bool ownServer) {
    const cse::features::FeatureTable table = cse::features::Features();
    std::vector<cse::features::Message> messages;
    const auto file = cse::features::ReadFeatureFile(text, table, messages);
    // There can be notes about features that the text does not name.
    assert(file != nullptr);
    const auto decision = cse::features::Decide(file.get(), table, ownServer, {}, {});
    return ChoiceOf(decision.policy, 1);
}

// Without a choice of the owner, our own server allows soft smoke and the module does not.
void TestDefaults() {
    const std::string created = cse::features::DefaultFeatureFile(cse::features::Features());
    assert(created.find("\"soft_smoke\": \"default\"") != std::string::npos);
    assert(ServerChoice(created, true).version == 1 && !ServerChoice(created, true).required);
    assert(ServerChoice(created, false).version == 0);
    const std::string chosen = "{\"features\": {\"soft_smoke\": \"allow\"}}";
    assert(ServerChoice(chosen, true).version == 1 && ServerChoice(chosen, false).version == 1);
}

void TestVariables() {
    CL_InitCseFeatureDrawing();
    CL_InitCseFeatures();
    const cvar_t* quality = variables.at("cl_effect_quality");
    assert(std::string(quality->string) == "1" && quality->flags == (FCVAR_ARCHIVE | FCVAR_PRIVILEGED));
    assert(CL_HighEffectQuality());
    variables.at("cl_effect_quality")->value = 0.0f;
    assert(!CL_HighEffectQuality());
    variables.at("cl_effect_quality")->value = 1.0f;
    assert(CL_HighEffectQuality());
    assert(!SoftSmoke_Allowed() && !VolumetricFog_Allowed());
}

void TestAllowed() {
    Join("1,1", SoftSmokeSupport::Yes);
    RequireStatus(Status::On);
    assert(SoftSmoke_Allowed());
    Join("1,1", SoftSmokeSupport::Yes, 0.0f);
    RequireStatus(Status::TurnedOff);
    assert(!SoftSmoke_Allowed());
    Join("1", SoftSmokeSupport::Yes);
    RequireStatus(Status::Prohibited);
    assert(!SoftSmoke_Allowed());
    for (const SoftSmokeSupport missing : {SoftSmokeSupport::No, SoftSmokeSupport::OnlyWithoutAntialiasing}) {
        Join("1,1", missing);
        RequireStatus(Status::Renderer);
        assert(!SoftSmoke_Allowed() && LeaveReason().empty());
    }

    CL_ResetCseFeatures();
    support = SoftSmokeSupport::Yes;
    CL_SetCseServerinfo("\\proxy\\10.0.0.1:27015\\cse\\1,!1");
    RequireStatus(Status::On);
    assert(SoftSmoke_Allowed());
    CL_ResetCseFeatures();
    CL_AllowAllCseFeatures();
    assert(SoftSmoke_Allowed());
}

// The options page asks all the time, and cse_status whenever the player likes.
void TestTurnedOffCreatesNothing() {
    supportQuestions = 0;
    Join("1,1", SoftSmokeSupport::Yes, 0.0f);
    RequireStatus(Status::TurnedOff);
    printStatus();
    // For the next map.
    variables.at("cl_cse_soft_smoke")->value = 1.0f;
    RequireStatus(Status::Changed);
    printStatus();
    assert(supportQuestions == 0);

    // What is already known still comes first, and the question creates nothing then.
    mayDraw = false;
    for (const SoftSmokeSupport missing : {SoftSmokeSupport::No, SoftSmokeSupport::OnlyWithoutAntialiasing}) {
        Join("1,1", missing, 0.0f);
        RequireStatus(Status::Renderer);
    }
    mayDraw = true;

    // A player who sees soft smoke waits while the map loads.
    supportQuestions = 0;
    Join("1,1", SoftSmokeSupport::Yes);
    assert(supportQuestions > 0);
    supportQuestions = 0;
    Join(kRequired, SoftSmokeSupport::Yes, 0.0f);
    assert(supportQuestions > 0);
}

void TestRequired() {
    Join(kRequired, SoftSmokeSupport::Yes, 0.0f);
    RequireStatus(Status::Required);
    assert(SoftSmoke_Allowed() && LeaveReason().empty());
    // No size yet.
    Join(kRequired, SoftSmokeSupport::Undecided);
    assert(LeaveReason().empty());
    Join(kRequired, SoftSmokeSupport::No);
    assert(LeaveReason() == "This server requires soft_smoke, which your renderer cannot draw. "
                            "Please choose another renderer in Options > Video.");
    Join(kRequired, SoftSmokeSupport::OnlyWithoutAntialiasing);
    assert(LeaveReason() == "This server requires soft_smoke, which your renderer cannot draw with this antialiasing. "
                            "Please start the game with -nomsaa, or choose another renderer in Options > Video.");
}

void TestEffectQuality() {
    CL_ResetCseFeatures();
    fogPreparations = 0;
    for (const bool drawn : {true, false}) {
        mayDraw = drawn;
        fogMayDraw = !drawn;
        assert(State().usesEffectQuality == (drawn ? 1u : 0u));
        assert(State(kVolumetricFog).usesEffectQuality == (drawn ? 0u : 1u));
    }
    mayDraw = true;
    fogMayDraw = true;
    assert(fogPreparations == 0);
}

// Every answer about a map without fog. Nothing is prepared for it, and nobody has to leave.
void TestMapWithoutFog() {
    for (const bool renderer : {true, false}) {
        fogMayDraw = renderer;
        for (const char* const policy : {kFogAllowed, kFogRequired}) {
            JoinWithFog(policy, "");
            RequireFogStatus(renderer ? Status::NoFog : Status::Renderer, false);
            assert(LeaveReason().empty() && fogPreparations == 0);
        }
    }
    fogMayDraw = true;
}

void TestMapWithFog() {
    struct Renderer {
        bool mayDraw;
        bool prepares;
    };
    for (const char* const line : {kMatchedFog, kFreeFog}) {
        for (const Renderer& renderer : {Renderer{true, true}, Renderer{true, false}, Renderer{false, false}}) {
            fogMayDraw = renderer.mayDraw;
            fogPrepares = renderer.prepares;
            const bool drawn = renderer.mayDraw && renderer.prepares;
            JoinWithFog(kFogAllowed, line);
            // Prepared before the map starts, and not without a renderer.
            assert((fogPreparations > 0) == renderer.mayDraw);
            RequireFogStatus(drawn ? Status::On : Status::RendererFlatFog, drawn);
            assert(LeaveReason().empty());
            JoinWithFog(kFogRequired, line, 0.0f);
            assert((fogPreparations > 0) == renderer.mayDraw);
            RequireFogStatus(drawn ? Status::Required : Status::RendererFlatFog, drawn);
            // Flat fog hides as much as matched fog, so only free fog is a reason to leave.
            const bool leaves = !drawn && line == kFreeFog;
            assert(LeaveReason() == (leaves ? "This server requires volumetric_fog, which your renderer cannot draw. "
                                              "Please choose another renderer in Options > Video." : ""));
        }
    }
    fogMayDraw = true;
    fogPrepares = true;
}

// What the radar goes by. The feature is in use all the time.
void TestFogWithLateLight() {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    JoinWithFog(kFogAllowed, kFreeFog);
    for (const bool drawn : {false, true}) {
        fogIsDrawn = drawn;
        cse::clientfeatures::FogState fog{};
        fog.size = sizeof(fog);
        assert(api->Fog(&fog) && fog.drawnAsVolumetric == (drawn ? 1u : 0u));
        RequireFogStatus(Status::On, true);
    }
    fogIsDrawn = false;
}

void TestTurnedOffFogPreparesNothing() {
    for (const char* const line : {kMatchedFog, kFreeFog}) {
        JoinWithFog(kFogAllowed, line, 0.0f);
        RequireFogStatus(Status::TurnedOffFlatFog, false);
        printStatus();
        variables.at("cl_cse_volumetric_fog")->value = 1.0f;
        RequireFogStatus(Status::Changed, false);
        JoinWithFog("1", line);
        RequireFogStatus(Status::Prohibited, false);
        assert(fogPreparations == 0);
    }
}

void TestFogWithoutServer() {
    CL_ResetCseFeatures();
    RequireFogStatus(Status::NoServer, false);
    fogPreparations = 0;
    CL_AllowAllCseFeatures();
    RequireFogStatus(Status::NoFog, false);
    assert(fogPreparations == 0);
}

void TestRendererLifetime() {
    calls.clear();
    CL_StartCseFeatureDrawing();
    assert((calls == std::vector<std::string>{"start shade", "start", "start fog"}) && shutdownCallback != nullptr);
    shutdownCallback();
    assert((calls == std::vector<std::string>{"start shade", "start", "start fog", "stop shade", "stop fog", "stop"}));
}
}

void AmbientOcclusion_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    assert(&session == kSession && &thread == kThread);
    calls.push_back("start shade");
}

void AmbientOcclusion_StopRenderer() {
    calls.push_back("stop shade");
}

SoftSmokeSupport SoftSmoke_Support() {
    ++supportQuestions;
    return support;
}

bool SoftSmoke_MayDraw() {
    return mayDraw;
}

void SoftSmoke_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    assert(&session == kSession && &thread == kThread);
    calls.push_back("start");
}

void SoftSmoke_StopRenderer() {
    calls.push_back("stop");
}

bool VolumetricFog_CanDraw() {
    if (!fogMayDraw) {
        return false;
    }
    ++fogPreparations;
    return fogPrepares;
}

bool VolumetricFog_MayDraw() {
    return fogMayDraw;
}

bool VolumetricFog_IsDrawn() {
    return fogIsDrawn;
}

void VolumetricFog_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    assert(&session == kSession && &thread == kThread);
    calls.push_back("start fog");
}

void VolumetricFog_StopRenderer() {
    calls.push_back("stop fog");
}

namespace cse::render {

GpuSession* BackendGpuSession() {
    return kSession;
}

RenderThread* BackendRenderThread() {
    return kThread;
}

void SetBackendShutdownCallback(void (*callback)()) {
    shutdownCallback = callback;
}

} // namespace cse::render

qboolean Host_IsServerActive() {
    return FALSE;
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
    const bool added = variables.emplace(variable->name, variable).second;
    assert(added);
}

void Cmd_AddCommand(char* name, xcommand_t function) {
    assert(std::string(name) == "cse_status");
    printStatus = function;
}

void Con_Printf(const char*, ...) {
}

int main() {
    TestTable();
    TestDefaults();
    TestVariables();
    TestAllowed();
    TestTurnedOffCreatesNothing();
    TestRequired();
    TestEffectQuality();
    TestMapWithoutFog();
    TestMapWithFog();
    TestFogWithLateLight();
    TestTurnedOffFogPreparesNothing();
    TestFogWithoutServer();
    TestRendererLifetime();
    return 0;
}
