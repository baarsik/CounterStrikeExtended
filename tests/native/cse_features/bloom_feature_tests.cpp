// Checks what the server's file, the player and the renderer decide together about bloom, with the real feature table,
// the reader of cse_features.json and the client code. The renderer is a stand-in.
#include "cse_client_features.h"

#include "client.h"
#include "cmd.h"
#include "conprint.h"
#include "cse_client_features_api.h"
#include "cse_feature_file.h"
#include "cvar.h"
#include "host.h"

#include <cassert>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

client_static_t cls;

namespace {
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::Status;
using cse::features::Decision;
using cse::features::FeatureTable;
using cse::features::Message;

constexpr char kBloom[] = "bloom";
constexpr char kVariable[] = "cl_cse_bloom";
constexpr int kNumber = 4;
constexpr bool kOwnServer = true;
constexpr bool kModule = false;

std::map<std::string, cvar_t*> variables;
Drawing drawing = Drawing::Full;
bool isHost = false;
xcommand_t printStatus = nullptr;
std::string consoleText;

Drawing DrawBloom(const cse::fog::Fog*, bool) {
    return drawing;
}

FeatureState State() {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    assert(api != nullptr);
    FeatureState state{};
    state.size = sizeof(state);
    assert(api->State(kBloom, &state));
    return state;
}

void RequireState(Status status, bool fixedByServer) {
    const FeatureState state = State();
    const bool inUse = status == Status::On || status == Status::Required;
    assert(state.status == static_cast<std::uint32_t>(status));
    assert(state.fixedByServer == (fixedByServer ? 1u : 0u));
    assert(state.version == (inUse ? 1u : 0u) && CL_CseFeatureVersion(kBloom) == (inUse ? 1 : 0));
}

void RequireInStatusCommand(const std::string& text) {
    consoleText.clear();
    printStatus();
    assert(consoleText.find("  bloom: " + text + "\n") != std::string::npos);
}

Decision DecideOn(const std::string& text, bool ownServer, const std::string& map = "de_dust2") {
    const FeatureTable table = cse::features::Features();
    std::vector<Message> messages;
    const auto file = cse::features::ReadFeatureFile(text, table, messages);
    // There can be notes about features that the text does not name.
    assert(file != nullptr);
    return cse::features::Decide(file.get(), table, ownServer, {}, {map, {}, 0});
}

std::string FileText(const std::string& mode) {
    return "{\"features\": {\"bloom\": \"" + mode + "\"}}";
}

// A client joins the server that has decided this.
void Join(const Decision& decision, Drawing renderer = Drawing::Full, float setting = 1.0f) {
    CL_ResetCseFeatures();
    drawing = renderer;
    variables.at(kVariable)->value = setting;
    if (AllowsAnything(decision.policy)) {
        CL_SetCsePolicy(WritePolicy(decision.policy).c_str(), "");
    }
    CL_SetCseServerinfo("\\pmove\\1");
}

void JoinPolicy(const char* policy) {
    CL_ResetCseFeatures();
    drawing = Drawing::Full;
    variables.at(kVariable)->value = 1.0f;
    CL_SetCsePolicy(policy, "");
    CL_SetCseServerinfo("\\pmove\\1");
}

std::string LeaveReason() {
    const char* reason = CL_CseLeaveReason();
    return reason == nullptr ? "" : reason;
}

// The number is what servers and clients of every version understand by bloom.
void TestTable() {
    const FeatureTable table = cse::features::Features();
    assert(table.size >= static_cast<std::size_t>(kNumber));
    const cse::features::Feature& feature = table.data[kNumber - 1];
    assert(feature.number == kNumber && feature.name == kBloom);
    assert(feature.minVersion == 1 && feature.maxVersion == 1);
    assert(feature.hltv && !feature.fog && feature.allowedByDefault && feature.reason.empty());
}

// Without a choice of the owner our own server allows bloom, and the module does not. The file says what it can change.
void TestDefaults() {
    const FeatureTable table = cse::features::Features();
    const std::string created = cse::features::DefaultFeatureFile(table);
    const std::string note = "It can make a player beside a lamp easier or harder to see.\n";
    assert(created.find(note + "    \"bloom\": \"default\"") != std::string::npos);
    for (const std::string& text : {created, std::string("{}"), FileText("default")}) {
        const Decision own = DecideOn(text, kOwnServer);
        assert(ChoiceOf(own.policy, kNumber).version == 1 && !own.required);
        Join(own);
        RequireState(Status::On, false);
        Join(own, Drawing::Full, 0.0f);
        RequireState(Status::TurnedOff, false);

        const Decision byModule = DecideOn(text, kModule);
        assert(ChoiceOf(byModule.policy, kNumber).version == 0 && !byModule.required);
        Join(byModule);
        RequireState(Status::Prohibited, true);
    }
    // A file from before this feature stays valid, and one note shows the line to add.
    std::vector<Message> messages;
    const std::string older = "{\"features\": {\"soft_smoke\": \"allow\", \"volumetric_fog\": \"off\","
                              " \"ambient_occlusion\": \"allow\"}}";
    assert(cse::features::ReadFeatureFile(older, table, messages) != nullptr);
    assert(messages.size() == 1 && !messages[0].mistake && messages[0].line == 0);
    assert(messages[0].text.find("\"bloom\": \"default\"") != std::string::npos);
}

// The owner's choice counts the same on our own server and with the module.
void TestChoices() {
    for (const bool ownServer : {kOwnServer, kModule}) {
        Join(DecideOn(FileText("off"), ownServer));
        RequireState(Status::Prohibited, true);
        RequireInStatusCommand("not allowed by the server");

        const Decision allowed = DecideOn(FileText("allow"), ownServer);
        assert(!allowed.required);
        Join(allowed);
        RequireState(Status::On, false);
        RequireInStatusCommand("version 1");
        Join(allowed, Drawing::Full, 0.0f);
        RequireState(Status::TurnedOff, false);
        RequireInStatusCommand("turned off by cl_cse_bloom");

        // Players without this feature cannot join, and the setting of the others does not count.
        const Decision required = DecideOn(FileText("require"), ownServer);
        assert(required.required);
        Join(required, Drawing::Full, 0.0f);
        RequireState(Status::Required, true);
        RequireInStatusCommand("version 1, required by the server");
        assert(LeaveReason().empty());
    }

    const std::string text = "{\"features\": {\"bloom\": \"allow\"},"
                             " \"maps\": {\"aim_*\": {\"features\": {\"bloom\": \"off\"}}}}";
    Join(DecideOn(text, kModule, "aim_headshot"));
    RequireState(Status::Prohibited, true);
    Join(DecideOn(text, kModule));
    RequireState(Status::On, false);
}

void TestWithoutServer() {
    CL_ResetCseFeatures();
    drawing = Drawing::Full;
    RequireState(Status::NoServer, false);
    for (const bool wanted : {true, false}) {
        CL_ResetCseFeatures();
        variables.at(kVariable)->value = wanted ? 1.0f : 0.0f;
        CL_AllowAllCseFeatures();
        RequireState(wanted ? Status::On : Status::TurnedOff, false);
    }
    // A server that knows nothing about these features.
    CL_ResetCseFeatures();
    variables.at(kVariable)->value = 1.0f;
    CL_SetCseServerinfo("\\pmove\\1");
    RequireState(Status::Prohibited, true);
}

// The setting applies from the next map in both directions.
void TestChangeDuringMap() {
    const Decision allowed = DecideOn(FileText("allow"), kModule);
    Join(allowed);
    variables.at(kVariable)->value = 0.0f;
    assert(State().status == static_cast<std::uint32_t>(Status::Changed) && State().version == 1);
    Join(allowed, Drawing::Full, 0.0f);
    variables.at(kVariable)->value = 1.0f;
    assert(State().status == static_cast<std::uint32_t>(Status::Changed) && State().version == 0);
}

// Servers can have a newer version of the feature.
void TestVersions() {
    JoinPolicy("1,0002");
    RequireState(Status::On, false);
    JoinPolicy("1,000!2");
    RequireState(Status::Prohibited, true);
    assert(LeaveReason() == "This server requires a newer CounterStrikeExtended. Please update your game.");
}

void TestRenderer() {
    const std::string start = "This server requires bloom, which your renderer cannot draw";
    struct Missing {
        Drawing renderer;
        std::string leaveReason;
    };
    const Missing cases[] = {
        {Drawing::None, start + ". Please choose another renderer in Options > Video."},
        {Drawing::OnlyWithoutAntialiasing, start + " with this antialiasing. Please start the game with -nomsaa, or "
                                                   "choose another renderer in Options > Video."},
    };
    for (const Missing& missing : cases) {
        Join(DecideOn(FileText("allow"), kModule), missing.renderer);
        RequireState(Status::Renderer, false);
        assert(LeaveReason().empty());
        Join(DecideOn(FileText("require"), kModule), missing.renderer);
        RequireState(Status::Renderer, true);
        assert(LeaveReason() == missing.leaveReason);
        // The host of a game stays in it.
        isHost = true;
        consoleText.clear();
        Join(DecideOn(FileText("require"), kOwnServer), missing.renderer);
        assert(LeaveReason().empty() && consoleText == "Warning: " + missing.leaveReason + "\n");
        isHost = false;
    }
    Join(DecideOn(FileText("allow"), kModule), Drawing::OnlyWithoutAntialiasing);
    RequireInStatusCommand(
        "this renderer cannot draw it with this antialiasing, -nomsaa turns antialiasing off");
}

// The rest of the map has no glow, and nobody has to leave.
void TestFailureDuringMap() {
    for (const char* const mode : {"allow", "require"}) {
        const bool required = std::string(mode) == "require";
        const Decision decision = DecideOn(FileText(mode), kModule);
        Join(decision);
        RequireState(required ? Status::Required : Status::On, required);
        drawing = Drawing::None;
        RequireState(Status::Renderer, required);
        assert(LeaveReason().empty());
        Join(decision);
        RequireState(required ? Status::Required : Status::On, required);
    }
}

// Low leaves bloom out at once, unless the server requires it, which would otherwise be easy to avoid.
void TestLowQuality() {
    const Decision allowed = DecideOn(FileText("allow"), kModule);
    Join(allowed, Drawing::OnlyHighQuality);
    RequireState(Status::LowQuality, false);
    RequireInStatusCommand("left out by cl_effect_quality 0");
    assert(LeaveReason().empty());
    drawing = Drawing::Full;
    RequireState(Status::On, false);

    // A change of the player's setting shows first, but gives no glow.
    drawing = Drawing::OnlyHighQuality;
    variables.at(kVariable)->value = 0.0f;
    RequireState(Status::Changed, false);
    Join(allowed, Drawing::OnlyHighQuality, 0.0f);
    RequireState(Status::TurnedOff, false);

    Join(DecideOn(FileText("require"), kModule), Drawing::OnlyHighQuality, 0.0f);
    RequireState(Status::Required, true);
    assert(LeaveReason().empty());
}

// Viewers through HLTV may use it, and nothing is forced on them.
void TestHltv() {
    for (const bool wanted : {true, false}) {
        CL_ResetCseFeatures();
        drawing = Drawing::Full;
        variables.at(kVariable)->value = wanted ? 1.0f : 0.0f;
        CL_SetCseServerinfo("\\proxy\\10.0.0.1:27015\\cse\\1,000!1");
        RequireState(wanted ? Status::On : Status::TurnedOff, false);
        assert(LeaveReason().empty());
    }
}

// In a demo the viewer's own setting counts too.
void TestDemo() {
    cls.demoplayback = TRUE;
    const Decision required = DecideOn(FileText("require"), kModule);
    Join(required, Drawing::Full, 0.0f);
    RequireState(Status::TurnedOff, false);
    Join(required, Drawing::None);
    RequireState(Status::Renderer, false);
    assert(LeaveReason().empty());
    cls.demoplayback = FALSE;
}
}

qboolean Host_IsServerActive() {
    return isHost ? TRUE : FALSE;
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
    const bool added = variables.emplace(variable->name, variable).second;
    assert(added);
}

void Cmd_AddCommand(char*, xcommand_t function) {
    printStatus = function;
}

void Con_Printf(const char* format, ...) {
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    consoleText += text;
}

int main() {
    TestTable();
    CL_InitCseFeatures();
    const cvar_t& variable = *variables.at(kVariable);
    assert(std::string(variable.string) == "1" && variable.flags == (FCVAR_ARCHIVE | FCVAR_PRIVILEGED));
    CL_SetCseDrawingCheck(kBloom, DrawBloom);
    TestDefaults();
    TestChoices();
    TestWithoutServer();
    TestChangeDuringMap();
    TestVersions();
    TestRenderer();
    TestFailureDuringMap();
    TestLowQuality();
    TestHltv();
    TestDemo();
    return 0;
}
