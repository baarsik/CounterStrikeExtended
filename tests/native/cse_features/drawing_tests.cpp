// Checks how a server's choice and the renderer decide together about soft smoke, volumetric fog, ambient occlusion and
// bloom, with the real feature table and the real client code. The renderer is a stand-in.
#include "cse_feature_drawing.h"

#include "ambient_occlusion.h"
#include "bloom.h"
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
using cse::EffectSupport;
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::Status;
using cse::features::Mode;

constexpr char kAmbientOcclusion[] = "ambient_occlusion";
constexpr char kBloom[] = "bloom";
constexpr char kSoftSmoke[] = "soft_smoke";
constexpr char kVolumetricFog[] = "volumetric_fog";
constexpr char kFogAllowed[] = "1,01";
constexpr char kFogRequired[] = "1,0!1";
constexpr char kMatchedFog[] = "1 1 200 190 170 500 15 90 15 100";
constexpr char kFreeFog[] = "1 2 200 100 50 400 0 500 300";

std::map<std::string, cvar_t*> variables;

// What the renderer can do of an effect that reads the depth of the scene.
struct EffectRenderer {
    EffectSupport support = EffectSupport::Yes;
    bool mayDraw = true;
    // The question creates what the effect needs, if that is still open.
    int supportQuestions = 0;
};
EffectRenderer smokeRenderer;
EffectRenderer occlusionRenderer;
EffectRenderer bloomRenderer;

// These effects follow the same rules. The policies are about this one only.
struct Effect {
    std::string name;
    const char* allowed;
    const char* required;
    EffectRenderer& renderer;
    bool (*isAllowed)();
};
const Effect kEffects[] = {
    {kSoftSmoke, "1,1", "1,!1", smokeRenderer, SoftSmoke_Allowed},
    {kAmbientOcclusion, "1,001", "1,00!1", occlusionRenderer, AmbientOcclusion_Allowed},
    {kBloom, "1,0001", "1,000!1", bloomRenderer, Bloom_Allowed},
};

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

cvar_t& Variable(const Effect& effect) {
    return *variables.at("cl_cse_" + effect.name);
}

void Join(const Effect& effect, const char* policy, EffectSupport support, float setting = 1.0f) {
    CL_ResetCseFeatures();
    effect.renderer.support = support;
    Variable(effect).value = setting;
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

FeatureState State(const std::string& feature) {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    assert(api != nullptr);
    FeatureState state{};
    state.size = sizeof(state);
    assert(api->State(feature.c_str(), &state));
    return state;
}

void RequireStatus(const Effect& effect, Status status) {
    const bool inUse = status == Status::On || status == Status::Required;
    assert(State(effect.name).status == static_cast<std::uint32_t>(status));
    assert(effect.isAllowed() == inUse);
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
    assert(!SoftSmoke_Allowed() && !VolumetricFog_Allowed() && !AmbientOcclusion_Allowed() && !Bloom_Allowed());
}

void TestAllowed(const Effect& effect) {
    Join(effect, effect.allowed, EffectSupport::Yes);
    RequireStatus(effect, Status::On);
    // No other effect is in use because of that.
    for (const Effect& other : kEffects) {
        assert(other.isAllowed() == (&other == &effect));
    }
    Join(effect, effect.allowed, EffectSupport::Yes, 0.0f);
    RequireStatus(effect, Status::TurnedOff);
    Join(effect, "1", EffectSupport::Yes);
    RequireStatus(effect, Status::Prohibited);
    for (const EffectSupport missing : {EffectSupport::No, EffectSupport::OnlyWithoutAntialiasing}) {
        Join(effect, effect.allowed, missing);
        RequireStatus(effect, Status::Renderer);
        assert(LeaveReason().empty());
    }

    // Through HLTV nothing is required.
    CL_ResetCseFeatures();
    effect.renderer.support = EffectSupport::Yes;
    CL_SetCseServerinfo((std::string("\\proxy\\10.0.0.1:27015\\cse\\") + effect.required).c_str());
    RequireStatus(effect, Status::On);
    CL_ResetCseFeatures();
    CL_AllowAllCseFeatures();
    RequireStatus(effect, Status::On);
}

// The options page asks all the time, and cse_status whenever the player likes.
void TestTurnedOffCreatesNothing(const Effect& effect) {
    EffectRenderer& renderer = effect.renderer;
    renderer.supportQuestions = 0;
    Join(effect, effect.allowed, EffectSupport::Yes, 0.0f);
    RequireStatus(effect, Status::TurnedOff);
    printStatus();
    // For the next map.
    Variable(effect).value = 1.0f;
    RequireStatus(effect, Status::Changed);
    printStatus();
    assert(renderer.supportQuestions == 0);

    // What is already known still comes first, and the question creates nothing then.
    renderer.mayDraw = false;
    for (const EffectSupport missing : {EffectSupport::No, EffectSupport::OnlyWithoutAntialiasing}) {
        Join(effect, effect.allowed, missing, 0.0f);
        RequireStatus(effect, Status::Renderer);
    }
    renderer.mayDraw = true;

    // A player who sees the effect waits while the map loads.
    renderer.supportQuestions = 0;
    Join(effect, effect.allowed, EffectSupport::Yes);
    assert(renderer.supportQuestions > 0);
    renderer.supportQuestions = 0;
    Join(effect, effect.required, EffectSupport::Yes, 0.0f);
    assert(renderer.supportQuestions > 0);
}

void TestRequired(const Effect& effect) {
    Join(effect, effect.required, EffectSupport::Yes, 0.0f);
    RequireStatus(effect, Status::Required);
    assert(LeaveReason().empty());
    // No size yet.
    Join(effect, effect.required, EffectSupport::Undecided);
    assert(LeaveReason().empty());
    const std::string start = "This server requires " + effect.name + ", which your renderer cannot draw";
    Join(effect, effect.required, EffectSupport::No);
    assert(LeaveReason() == start + ". Please choose another renderer in Options > Video.");
    Join(effect, effect.required, EffectSupport::OnlyWithoutAntialiasing);
    assert(LeaveReason() == start + " with this antialiasing. Please start the game with -nomsaa, or choose another "
                                    "renderer in Options > Video.");
}

// During the map the effect goes and the player stays, also where the server requires it.
void TestFailureDuringMap(const Effect& effect) {
    for (const char* const policy : {effect.allowed, effect.required}) {
        Join(effect, policy, EffectSupport::Yes);
        assert(effect.isAllowed());
        effect.renderer.support = EffectSupport::No;
        effect.renderer.mayDraw = false;
        RequireStatus(effect, Status::Renderer);
        assert(LeaveReason().empty() && State(effect.name).usesEffectQuality == 0);
        effect.renderer.mayDraw = true;
        Join(effect, policy, EffectSupport::Yes);
        assert(effect.isAllowed());
    }
}

void TestEffectQuality() {
    CL_ResetCseFeatures();
    fogPreparations = 0;
    smokeRenderer.supportQuestions = 0;
    occlusionRenderer.supportQuestions = 0;
    bloomRenderer.supportQuestions = 0;
    const std::map<std::string, bool*> renderers = {{kSoftSmoke, &smokeRenderer.mayDraw},
        {kVolumetricFog, &fogMayDraw}, {kAmbientOcclusion, &occlusionRenderer.mayDraw},
        {kBloom, &bloomRenderer.mayDraw}};
    for (const auto& [drawn, mayDraw] : renderers) {
        for (const auto& renderer : renderers) {
            *renderer.second = renderer.second == mayDraw;
        }
        for (const auto& renderer : renderers) {
            assert(State(renderer.first).usesEffectQuality == (renderer.first == drawn ? 1u : 0u));
        }
    }
    for (const auto& renderer : renderers) {
        *renderer.second = true;
    }
    assert(fogPreparations == 0 && smokeRenderer.supportQuestions == 0 && occlusionRenderer.supportQuestions == 0 &&
        bloomRenderer.supportQuestions == 0);
}

// Low leaves only bloom out, at once and only as long as the server does not require it.
void TestLowQuality() {
    cvar_t& quality = *variables.at("cl_effect_quality");
    for (const Effect& effect : kEffects) {
        const bool isBloom = effect.name == kBloom;
        Join(effect, effect.allowed, EffectSupport::Yes);
        quality.value = 0.0f;
        RequireStatus(effect, isBloom ? Status::LowQuality : Status::On);
        printStatus();
        quality.value = 1.0f;
        RequireStatus(effect, Status::On);

        quality.value = 0.0f;
        Join(effect, effect.required, EffectSupport::Yes, 0.0f);
        RequireStatus(effect, Status::Required);
        assert(LeaveReason().empty());
        // Everything is created although the quality is low, because the player can change it during the game.
        effect.renderer.supportQuestions = 0;
        Join(effect, effect.allowed, EffectSupport::Yes);
        assert(effect.renderer.supportQuestions > 0);
        // The other reasons come first.
        Join(effect, effect.allowed, EffectSupport::No);
        RequireStatus(effect, Status::Renderer);
        Join(effect, effect.allowed, EffectSupport::Yes, 0.0f);
        RequireStatus(effect, Status::TurnedOff);
        quality.value = 1.0f;
    }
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
    assert((calls == std::vector<std::string>{"start shade", "start glow", "start", "start fog"}));
    assert(shutdownCallback != nullptr);
    shutdownCallback();
    // The glow uses the renderer of the fog.
    assert((calls == std::vector<std::string>{"start shade", "start glow", "start", "start fog", "stop shade",
        "stop glow", "stop fog", "stop"}));
}
}

void AmbientOcclusion_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    assert(&session == kSession && &thread == kThread);
    calls.push_back("start shade");
}

void AmbientOcclusion_StopRenderer() {
    calls.push_back("stop shade");
}

cse::EffectSupport AmbientOcclusion_Support() {
    ++occlusionRenderer.supportQuestions;
    return occlusionRenderer.support;
}

bool AmbientOcclusion_MayDraw() {
    return occlusionRenderer.mayDraw;
}

void Bloom_StartRenderer(cse::render::GpuSession& session, cse::render::RenderThread& thread) {
    assert(&session == kSession && &thread == kThread);
    calls.push_back("start glow");
}

void Bloom_StopRenderer() {
    calls.push_back("stop glow");
}

cse::EffectSupport Bloom_Support() {
    ++bloomRenderer.supportQuestions;
    return bloomRenderer.support;
}

bool Bloom_MayDraw() {
    return bloomRenderer.mayDraw;
}

SoftSmokeSupport SoftSmoke_Support() {
    ++smokeRenderer.supportQuestions;
    return smokeRenderer.support;
}

bool SoftSmoke_MayDraw() {
    return smokeRenderer.mayDraw;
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
    for (const Effect& effect : kEffects) {
        TestAllowed(effect);
        TestTurnedOffCreatesNothing(effect);
        TestRequired(effect);
        TestFailureDuringMap(effect);
    }
    TestEffectQuality();
    TestLowQuality();
    TestMapWithoutFog();
    TestMapWithFog();
    TestFogWithLateLight();
    TestTurnedOffFogPreparesNothing();
    TestFogWithoutServer();
    TestRendererLifetime();
    return 0;
}
