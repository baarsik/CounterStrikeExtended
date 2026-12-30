// Checks which features our client uses with a server, when it leaves, and what the client library and the options page
// learn about it. Links the production info string functions and invented features: example_smoke (1, versions 1-2),
// example_fog (2, decides how fog looks), example_radar (3, not through HLTV) and example_sky (8, versions 2-3).
#include "cse_client_features.h"

#include "client.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cse_client_features_api.h"
#include "cse_features.h"
#include "cvar.h"
#include "host.h"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

client_static_t cls;

namespace {
using cse::clientfeatures::ClientFeaturesApi;
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::FeatureStateMinimumSize;
using cse::clientfeatures::FogState;
using cse::clientfeatures::FogStateMinimumSize;
using cse::clientfeatures::Status;

constexpr std::size_t kConsoleLineBytes = 1024;
constexpr char kServerinfo[] = "\\*gamedir\\cstrike\\pmove\\1";
constexpr char kSmoke[] = "example_smoke";
constexpr char kFog[] = "example_fog";
constexpr char kRadar[] = "example_radar";
constexpr char kSky[] = "example_sky";
constexpr char kLockedFog[] = "1 1 200 190 170 500 15 90 15 100";
constexpr char kMapFog[] = "0 1 10 20 30 800 15 90 15 100";
constexpr char kFreeFog[] = "1 2 200 190 170 400 -64 500 300 45 -30";
constexpr char kUpdateGame[] = "This server requires a newer CounterStrikeExtended. Please update your game.";

std::string console;
std::map<std::string, cvar_t*> variables;
std::map<std::string, xcommand_t> commands;
bool serverActive = false;
Drawing smokeDrawing = Drawing::Full;
Drawing matchedFogDrawing = Drawing::Full;
Drawing freeFogDrawing = Drawing::Full;
// Only those that may create something.
int smokeChecks = 0;
bool smokeUsesQuality = false;

Drawing DrawSmoke(const cse::fog::Fog*, bool mayCreate) {
    smokeChecks += mayCreate ? 1 : 0;
    return smokeDrawing;
}

bool SmokeUsesQuality() {
    return smokeUsesQuality;
}

// Like volumetric fog: matched fog can always be replaced, and without fog there is nothing to draw.
Drawing DrawFog(const cse::fog::Fog* fog, bool) {
    if (fog == nullptr) {
        return Drawing::Full;
    }
    return fog->kind == cse::fog::Kind::Free ? freeFogDrawing : matchedFogDrawing;
}

const ClientFeaturesApi& Api() {
    static const ClientFeaturesApi* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    assert(api != nullptr);
    return *api;
}

void Set(const char* feature, float value) {
    variables.at(std::string("cl_cse_") + feature)->value = value;
}

// A new connection of a player whose settings and renderer allow everything.
void StartMap() {
    CL_ResetCseFeatures();
    cls.demoplayback = false;
    serverActive = false;
    for (const char* feature : {kSmoke, kFog, kRadar, kSky}) {
        Set(feature, 1.0f);
    }
    smokeDrawing = Drawing::Full;
    matchedFogDrawing = Drawing::Full;
    freeFogDrawing = Drawing::Full;
}

// The server's messages, in their order.
void Receive(const char* policy, const char* fogLine = "") {
    CL_SetCsePolicy(policy, fogLine);
    CL_SetCseServerinfo(kServerinfo);
}

void Join(const char* policy, const char* fogLine = "") {
    StartMap();
    Receive(policy, fogLine);
}

void PlayDemo(const char* policy, const char* fogLine = "") {
    StartMap();
    cls.demoplayback = true;
    Receive(policy, fogLine);
}

void JoinHltv(const std::string& keys) {
    StartMap();
    CL_SetCseServerinfo(("\\proxy\\10.0.0.1:27015" + keys).c_str());
}

void RequireVersions(int smoke, int fog, int radar) {
    assert(CL_CseFeatureVersion(kSmoke) == smoke);
    assert(CL_CseFeatureVersion(kFog) == fog);
    assert(CL_CseFeatureVersion(kRadar) == radar);
}

// Checks what the options page gets to know.
void RequireState(const char* feature, Status status, int version, bool fixedByServer) {
    FeatureState state{};
    state.size = sizeof(state);
    assert(Api().State(feature, &state));
    assert(state.status == static_cast<std::uint32_t>(status));
    assert(state.version == static_cast<std::uint32_t>(version));
    assert(state.fixedByServer == (fixedByServer ? 1u : 0u));
    assert(CL_CseFeatureVersion(feature) == version);
}

bool GetFog(FogState& state) {
    state = {};
    state.size = sizeof(state);
    return Api().Fog(&state);
}

void RequireNoFog() {
    FogState state;
    assert(!GetFog(state) && !CL_IsCseFogLocked());
}

void RequireFog(bool locked) {
    FogState state;
    assert(GetFog(state) && state.locked == (locked ? 1u : 0u) && CL_IsCseFogLocked() == locked);
}

std::string CseStatus() {
    console.clear();
    commands.at("cse_status")();
    return console;
}

// The dedicated server clears the client state too, but has no client.
void TestBeforeInit() {
    CL_ResetCseFeatures();
    RequireVersions(0, 0, 0);
    assert(Api().Count() == 0 && Api().Name(0) == nullptr);
    RequireNoFog();
    // The renderer starts before the client does.
    CL_SetCseDrawingCheck(kSmoke, DrawSmoke, SmokeUsesQuality);
}

void TestRegistration() {
    CL_InitCseFeatures();
    CL_SetCseDrawingCheck(kFog, DrawFog);
    assert(variables.size() == 4 && commands.size() == 1);
    for (const char* name :
        {"cl_cse_example_smoke", "cl_cse_example_fog", "cl_cse_example_radar", "cl_cse_example_sky"}) {
        const cvar_t* variable = variables.at(name);
        assert(std::string(variable->string) == "1");
        // A server must not turn off what the player has turned on, or the other way round.
        assert(variable->flags == (FCVAR_ARCHIVE | FCVAR_PRIVILEGED));
    }
    RequireVersions(0, 0, 0);
}

void TestService() {
    assert(Api().Count() == 4 && std::string(Api().Name(0)) == kSmoke && std::string(Api().Name(3)) == kSky);
    assert(Api().Name(4) == nullptr);

    Join("1,2", kFreeFog);
    FeatureState feature{};
    feature.size = sizeof(feature);
    assert(!Api().State("unknown", &feature) && !Api().State(nullptr, &feature) && !Api().State(kSmoke, nullptr));
    feature.size = FeatureStateMinimumSize - 1;
    assert(!Api().State(kSmoke, &feature) && feature.version == 0);

    // A caller from before usesEffectQuality still gets the rest, and nothing is written past its size.
    constexpr std::uint32_t untouched = 0xabcdef01;
    static_assert(FeatureStateMinimumSize == 16);
    smokeUsesQuality = true;
    for (const std::uint32_t size : {FeatureStateMinimumSize, static_cast<std::uint32_t>(sizeof(feature)) - 1}) {
        feature = {};
        feature.size = size;
        feature.usesEffectQuality = untouched;
        assert(Api().State(kSmoke, &feature) && feature.size == size);
        assert(feature.version == 2 && feature.status == static_cast<std::uint32_t>(Status::On));
        assert(feature.fixedByServer == 0 && feature.usesEffectQuality == untouched);
    }
    feature.size = sizeof(feature);
    assert(Api().State(kSmoke, &feature) && feature.usesEffectQuality == 1);
    smokeUsesQuality = false;

    // The same for the fog and drawnAsVolumetric. Without a check the fog is flat.
    static_assert(FogStateMinimumSize == 68);
    FogState fog{};
    fog.size = FogStateMinimumSize - 1;
    assert(!Api().Fog(&fog) && !Api().Fog(nullptr) && fog.kind == 0);
    assert(GetFog(fog) && fog.drawnAsVolumetric == 0);
    CL_SetCseFogCheck([]() { return true; });
    for (const std::uint32_t size : {FogStateMinimumSize, static_cast<std::uint32_t>(sizeof(fog)) - 1}) {
        fog = {};
        fog.size = size;
        fog.drawnAsVolumetric = untouched;
        assert(Api().Fog(&fog) && fog.size == size && fog.kind == 2 && fog.drawnAsVolumetric == untouched);
    }
    assert(GetFog(fog) && fog.drawnAsVolumetric == 1);
    CL_SetCseFogCheck([]() { return false; });
    assert(GetFog(fog) && fog.drawnAsVolumetric == 0);
    CL_SetCseFogCheck(nullptr);
    assert(GetFog(fog) && fog.locked == 1 && fog.kind == 2);
    assert(fog.color[0] == 200 && fog.color[1] == 190 && fog.color[2] == 170 && fog.density == 0.0004f);
    assert(fog.base == -64 && fog.falloff == 500 && fog.sun == 300);
    assert(fog.hasSunAngle == 1 && fog.sunYaw == 45 && fog.sunPitch == -30);
    Join("1,2", kMapFog);
    assert(GetFog(fog) && fog.locked == 0 && fog.kind == 1 && fog.color[0] == 10 && fog.density == 0.0008f);
    assert(fog.light == 15 && fog.skyColor == 90 && fog.skyBrightness == 15 && fog.tint == 100);
    assert(fog.hasSunAngle == 0);
}

void TestFirstPolicyDecides() {
    Join("1,911", kLockedFog);
    RequireVersions(2, 1, 1);
    CL_SetCsePolicy("1", "");
    CL_AllowAllCseFeatures();
    RequireVersions(2, 1, 1);
    RequireFog(true);
    // The next server has nothing of the kind.
    CL_ResetCseFeatures();
    RequireVersions(0, 0, 0);
    RequireNoFog();
    CL_SetCseServerinfo(kServerinfo);
    RequireVersions(0, 0, 0);
    RequireNoFog();

    // Too late: the server has allowed nothing.
    CL_SetCsePolicy("1,!2!1", kLockedFog);
    RequireVersions(0, 0, 0);
    RequireNoFog();
    assert(CL_CseLeaveReason() == nullptr);

    Join("1");
    CL_SetCsePolicy("1,2", kLockedFog);
    RequireVersions(0, 0, 0);
    RequireNoFog();
}

void TestPlayerSettings() {
    StartMap();
    Set(kSmoke, 0.0f);
    Receive("1,21", kLockedFog);
    RequireState(kSmoke, Status::TurnedOff, 0, false);
    RequireState(kFog, Status::On, 1, false);
    RequireState(kRadar, Status::Prohibited, 0, true);

    // The value at the start of the map counts.
    Set(kSmoke, 1.0f);
    Set(kFog, 0.0f);
    RequireState(kSmoke, Status::Changed, 0, false);
    RequireState(kFog, Status::Changed, 1, false);
    CL_ResetCseFeatures();
    RequireState(kSmoke, Status::NoServer, 0, false);
    Receive("1,21", kLockedFog);
    RequireState(kSmoke, Status::On, 2, false);
    RequireState(kFog, Status::TurnedOffFlatFog, 0, false);
    // Turned off during a map without fog: there was nothing to draw before either.
    CL_ResetCseFeatures();
    Set(kFog, 1.0f);
    Receive("1,21");
    Set(kFog, 0.0f);
    RequireState(kFog, Status::Changed, 0, false);
    // The player can turn off the map's own fog completely.
    CL_ResetCseFeatures();
    Receive("1,21", kMapFog);
    RequireState(kFog, Status::TurnedOff, 0, false);
}

void TestRequired() {
    StartMap();
    Set(kSmoke, 0.0f);
    Set(kFog, 0.0f);
    Receive("1,!2!1", kLockedFog);
    RequireState(kSmoke, Status::Required, 2, true);
    RequireState(kFog, Status::Required, 1, true);
    Set(kSmoke, 1.0f);
    RequireState(kSmoke, Status::Required, 2, true);
    assert(CL_CseLeaveReason() == nullptr);
    // On a map without fog.
    Join("1,!2!1");
    RequireState(kFog, Status::NoFog, 0, true);
    assert(CL_CseLeaveReason() == nullptr);
    // An older version than this client's newest.
    Join("1,!1");
    RequireState(kSmoke, Status::Required, 1, true);
}

void TestRenderer() {
    StartMap();
    smokeDrawing = Drawing::None;
    matchedFogDrawing = Drawing::Flat;
    Set(kSmoke, 0.0f);
    Receive("1,21", kMapFog);
    RequireState(kSmoke, Status::Renderer, 0, false);
    RequireState(kFog, Status::RendererFlatFog, 0, false);
    RequireFog(false);
    assert(CL_CseLeaveReason() == nullptr);
    CL_ResetCseFeatures();
    Receive("1,01");
    RequireState(kSmoke, Status::Prohibited, 0, true);
    RequireState(kFog, Status::NoFog, 0, false);
    // The options page has one text for both.
    StartMap();
    smokeDrawing = Drawing::OnlyWithoutAntialiasing;
    Receive("1,2");
    RequireState(kSmoke, Status::Renderer, 0, false);
    assert(CL_CseLeaveReason() == nullptr);
}

// The renderer may need a moment before it can draw a feature, so it is asked while the map still loads, but not for
// what this player does not see.
void TestRendererIsAskedEarly() {
    const auto checks = [](const char* policy, float setting) {
        StartMap();
        Set(kSmoke, setting);
        smokeChecks = 0;
        Receive(policy);
        return smokeChecks;
    };
    assert(checks("1,2", 1.0f) > 0 && checks("1,!2", 0.0f) > 0);
    assert(checks("1,2", 0.0f) == 0 && checks("1,01", 1.0f) == 0 && checks("", 1.0f) == 0);
    // Each view asks for the version.
    checks("1,2", 0.0f);
    RequireVersions(0, 0, 0);
    // So do the options page and cse_status, also when the player has turned it on for the next map.
    RequireState(kSmoke, Status::TurnedOff, 0, false);
    assert(CseStatus().find("  example_smoke: turned off by cl_cse_example_smoke\n") != std::string::npos);
    Set(kSmoke, 1.0f);
    RequireState(kSmoke, Status::Changed, 0, false);
    assert(CseStatus().find("  example_smoke: off, cl_cse_example_smoke has changed and applies from the next map\n") !=
        std::string::npos);
    assert(smokeChecks == 0);

    StartMap();
    smokeChecks = 0;
    CL_AllowAllCseFeatures();
    assert(smokeChecks > 0);
}

// The options page shows the effect quality outside a game too, and whatever the server allows.
void TestEffectQuality() {
    const auto uses = [](const char* feature) {
        FeatureState state{};
        state.size = sizeof(state);
        assert(Api().State(feature, &state) && state.usesEffectQuality <= 1);
        return state.usesEffectQuality == 1;
    };
    for (const bool wanted : {true, false}) {
        smokeUsesQuality = wanted;
        StartMap();
        smokeChecks = 0;
        assert(uses(kSmoke) == wanted && smokeChecks == 0);
        assert(!uses(kFog) && !uses(kRadar));
        for (const char* policy : {"1", "1,2", "1,!2"}) {
            Join(policy);
            assert(uses(kSmoke) == wanted);
        }
    }
}

void RequireLeave(const std::string& reason) {
    assert(CL_CseLeaveReason() != nullptr && CL_CseLeaveReason() == reason);
    // The reason ends with the connection.
    CL_ResetCseFeatures();
    assert(CL_CseLeaveReason() == nullptr);
}

void TestLeaving() {
    // Unknown, or too new.
    Join("1,000!1");
    RequireLeave(kUpdateGame);
    Join("1,!3");
    RequireLeave(kUpdateGame);
    // Only allowed.
    Join("1,90090001");
    assert(CL_CseLeaveReason() == nullptr);
    RequireVersions(2, 0, 0);
    RequireState(kSky, Status::Prohibited, 0, true);
    // Only in a version that this client has dropped.
    Join("1,0000000!1");
    RequireLeave("This server requires an old version of example_sky that your game no longer supports. "
        "The server needs to be updated.");

    constexpr char kRendererReason[] = "This server requires example_smoke, which your renderer cannot draw. "
        "Please choose another renderer in Options > Video.";
    StartMap();
    smokeDrawing = Drawing::None;
    Receive("1,!2");
    RequireLeave(kRendererReason);
    StartMap();
    smokeDrawing = Drawing::OnlyWithoutAntialiasing;
    Receive("1,!2");
    RequireLeave("This server requires example_smoke, which your renderer cannot draw with this antialiasing. "
        "Please start the game with -nomsaa, or choose another renderer in Options > Video.");
    StartMap();
    smokeDrawing = Drawing::Flat;
    Receive("1,!2");
    assert(CL_CseLeaveReason() == nullptr);

    // Matched fog can always be drawn flat, and free fog matters only on a map with fog.
    StartMap();
    matchedFogDrawing = Drawing::Flat;
    freeFogDrawing = Drawing::None;
    Receive("1,0!1", kLockedFog);
    assert(CL_CseLeaveReason() == nullptr);
    RequireState(kFog, Status::RendererFlatFog, 0, true);
    CL_ResetCseFeatures();
    Receive("1,0!1");
    assert(CL_CseLeaveReason() == nullptr);
    CL_ResetCseFeatures();
    Receive("1,0!1", kFreeFog);
    RequireLeave("This server requires example_fog, which your renderer cannot draw. "
        "Please choose another renderer in Options > Video.");
}

void TestHostStays() {
    StartMap();
    serverActive = true;
    smokeDrawing = Drawing::None;
    Set(kFog, 0.0f);
    console.clear();
    Receive("1,!2!1", kLockedFog);
    assert(CL_CseLeaveReason() == nullptr);
    assert(console == "Warning: This server requires example_smoke, which your renderer cannot draw. "
                      "Please choose another renderer in Options > Video.\n");
    RequireState(kSmoke, Status::Renderer, 0, true);
    // The rest of the policy still counts for the host.
    RequireState(kFog, Status::Required, 1, true);
    RequireFog(true);

    // An older version is not what the server requires.
    CL_ResetCseFeatures();
    console.clear();
    Receive("1,!3");
    assert(CL_CseLeaveReason() == nullptr && console == std::string("Warning: ") + kUpdateGame + "\n");
    RequireState(kSmoke, Status::Prohibited, 0, true);
    assert(CseStatus().find("  example_smoke: the server requires version 3, which is too new, "
                            "required by the server\n") != std::string::npos);
}

void TestDemos() {
    StartMap();
    cls.demoplayback = true;
    smokeDrawing = Drawing::None;
    Set(kFog, 0.0f);
    Receive("1,!2!100!1", kLockedFog);
    assert(CL_CseLeaveReason() == nullptr);
    RequireState(kSmoke, Status::Renderer, 0, false);
    RequireState(kFog, Status::TurnedOffFlatFog, 0, false);
    RequireFog(false);
    PlayDemo("1,!2!1", kLockedFog);
    RequireState(kSmoke, Status::On, 2, false);
    RequireState(kFog, Status::On, 1, false);
    // Then a server again.
    Join("1,!2!1", kLockedFog);
    RequireFog(true);
}

void TestHltv() {
    JoinHltv(std::string("\\cse\\1,!2!1!1!1\\csefog\\") + kLockedFog);
    assert(CL_CseLeaveReason() == nullptr);
    RequireState(kSmoke, Status::On, 2, false);
    RequireState(kFog, Status::On, 1, false);
    RequireState(kRadar, Status::Hltv, 0, true);
    RequireFog(false);
    // Without room for the fog line, the game's own fog message counts.
    JoinHltv("\\cse\\1,21");
    RequireState(kFog, Status::NoFog, 0, false);
    RequireState(kRadar, Status::Prohibited, 0, true);
    RequireNoFog();
    // A fog line alone means nothing.
    JoinHltv(std::string("\\csefog\\") + kLockedFog);
    RequireNoFog();
    // The next map without HLTV.
    Join("1,211", kMapFog);
    RequireVersions(2, 1, 1);
}

void TestNoPolicy() {
    for (const char* policy : {"", "1,", "1,20", "example_smoke:2", "1,2,", "1,!0", "1,!"}) {
        Join(policy, kLockedFog);
        RequireVersions(0, 0, 0);
        RequireNoFog();
        JoinHltv(std::string("\\cse\\") + policy + "\\csefog\\" + kLockedFog);
        RequireVersions(0, 0, 0);
        RequireNoFog();
        assert(CL_CseLeaveReason() == nullptr);
    }
    // Only HLTV brings the policy in serverinfo.
    for (const char* info : {"", kServerinfo, "\\cse\\1,!2!1\\csefog\\1 1 200 190 170 500 15 90 15 100"}) {
        StartMap();
        CL_SetCseServerinfo(info);
        RequireVersions(0, 0, 0);
        RequireNoFog();
        assert(CL_CseLeaveReason() == nullptr);
    }
}

void TestFogLines() {
    // A server can set fog and allow nothing.
    Join("1", kLockedFog);
    RequireFog(true);
    RequireState(kFog, Status::Prohibited, 0, true);
    for (const char* line : {"1", "1 1 200 190 170 500 15 90 15", "1 1 200 190 170 500 15 90 15 100 1",
             "1 1 256 190 170 500 15 90 15 100", "1 3 200 190 170 500 15 90 15 100", "2 1 200 190 170 500 15 90 15 100",
             "1 1 200 190 170 500 15 90 15 100 "}) {
        console.clear();
        Join("1,2", line);
        RequireNoFog();
        assert(console == "The server's fog settings are not valid and are ignored.\n");
        // The policy is a value of its own.
        RequireVersions(2, 0, 0);
    }
}

void TestSinglePlayer() {
    StartMap();
    Set(kRadar, 0.0f);
    CL_AllowAllCseFeatures();
    RequireState(kSmoke, Status::On, 2, false);
    // A map's own fog stays flat.
    RequireState(kFog, Status::NoFog, 0, false);
    RequireState(kRadar, Status::TurnedOff, 0, false);
    RequireNoFog();
    assert(CL_CseFeatureVersion("unknown") == 0 && CL_CseFeatureVersion("") == 0);
    CL_SetCsePolicy("1", kLockedFog);
    CL_SetCseServerinfo(kServerinfo);
    RequireVersions(2, 0, 0);
    RequireNoFog();
}

void TestStatus() {
    StartMap();
    assert(CseStatus() == "No server has told this client its features yet.\n");

    constexpr char kNothingAllowed[] = "  example_smoke: not allowed by the server\n"
                                       "  example_fog: not allowed by the server\n"
                                       "  example_radar: not allowed by the server\n"
                                       "  example_sky: not allowed by the server\n";
    CL_SetCseServerinfo("\\pmove\\1");
    assert(CseStatus() ==
        std::string("The server has no feature policy, so no features are in use.\n") + kNothingAllowed);
    Join("1,");
    assert(CseStatus() ==
        std::string("The server's feature policy is not valid, so no features are in use.\n") + kNothingAllowed);
    Join("3", kMapFog);
    assert(CseStatus() == std::string("Server feature level: 3\nThe server allows no features.\n") + kNothingAllowed +
        "Fog: matched, color 10 20 30, density 0.0008, gl_fog 0 turns it off\n");

    StartMap();
    Set(kSmoke, 0.0f);
    Set(kRadar, 0.0f);
    Receive("1,2!1101001", kFreeFog);
    Set(kRadar, 1.0f);
    assert(CseStatus() == "Server feature level: 1\n"
                          "  example_smoke: turned off by cl_cse_example_smoke\n"
                          "  example_fog: version 1, required by the server\n"
                          "  example_radar: off, cl_cse_example_radar has changed and applies from the next map\n"
                          "  example_sky: the server offers only version 1, which is too old\n"
                          "  feature 5: not known to this client\n"
                          "Fog: free, color 200 190 170, density 0.0004, cannot be turned off\n");

    JoinHltv("\\cse\\1,!211");
    assert(CseStatus() == "Watching through HLTV.\n"
                          "Server feature level: 1\n"
                          "  example_smoke: version 2, required only for players on the server\n"
                          "  example_fog: allowed, but the server sent no fog for this map\n"
                          "  example_radar: not available through HLTV\n"
                          "  example_sky: not allowed by the server\n");

    StartMap();
    smokeDrawing = Drawing::None;
    matchedFogDrawing = Drawing::Flat;
    Receive("1,21", kMapFog);
    assert(CseStatus().find("  example_smoke: this renderer cannot draw it\n"
                            "  example_fog: this renderer cannot draw it, flat fog instead\n") != std::string::npos);
    smokeDrawing = Drawing::OnlyWithoutAntialiasing;
    assert(CseStatus().find("  example_smoke: this renderer cannot draw it with this antialiasing, "
                            "-nomsaa turns antialiasing off\n") != std::string::npos);

    StartMap();
    Set(kFog, 0.0f);
    CL_AllowAllCseFeatures();
    assert(CseStatus() == "Single-player: every feature of this client is allowed.\n"
                          "  example_smoke: version 2\n"
                          "  example_fog: turned off by cl_cse_example_fog\n"
                          "  example_radar: version 1\n"
                          "  example_sky: version 3\n");
}
}

qboolean Host_IsServerActive() {
    return serverActive;
}

// The engine keeps this pointer and copies the string.
void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
    const bool added = variables.emplace(variable->name, variable).second;
    assert(added);
}

void Cmd_AddCommand(char* name, xcommand_t function) {
    commands[name] = function;
}

void Con_Printf(const char* format, ...) {
    char line[kConsoleLineBytes];
    va_list values;
    va_start(values, format);
    std::vsnprintf(line, sizeof(line), format, values);
    va_end(values);
    console += line;
}

int main() {
    TestBeforeInit();
    TestRegistration();
    TestService();
    TestFirstPolicyDecides();
    TestPlayerSettings();
    TestRequired();
    TestRenderer();
    TestRendererIsAskedEarly();
    TestEffectQuality();
    TestLeaving();
    TestHostStays();
    TestDemos();
    TestHltv();
    TestNoPolicy();
    TestFogLines();
    TestSinglePlayer();
    TestStatus();
    return 0;
}
