// Checks how a server's choice and the renderer decide together about soft smoke, with the real feature table and the
// real client code. The renderer is a stand-in.
#include "cse_feature_drawing.h"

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

std::map<std::string, cvar_t*> variables;
SoftSmokeSupport support = SoftSmokeSupport::Yes;
bool mayDraw = true;
// The question creates what soft smoke needs, if that is still open.
int supportQuestions = 0;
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

FeatureState State() {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    assert(api != nullptr);
    FeatureState state{};
    state.size = sizeof(state);
    assert(api->State(kSoftSmoke, &state));
    return state;
}

void RequireStatus(Status status) {
    assert(State().status == static_cast<std::uint32_t>(status));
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
    assert(file != nullptr && messages.empty());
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
    assert(!SoftSmoke_Allowed());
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
    for (const bool drawn : {true, false}) {
        mayDraw = drawn;
        assert(State().usesEffectQuality == (drawn ? 1u : 0u));
    }
}

void TestRendererLifetime() {
    calls.clear();
    CL_StartCseFeatureDrawing();
    assert(calls == std::vector<std::string>{"start"} && shutdownCallback != nullptr);
    shutdownCallback();
    assert((calls == std::vector<std::string>{"start", "stop"}));
}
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
    TestRendererLifetime();
    return 0;
}
