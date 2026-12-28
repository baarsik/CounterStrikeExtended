// Checks which features our client uses with a server. Links the production info string functions.
#include "cse_client_features.h"

#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cse_features.h"
#include "cvar.h"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

namespace {
constexpr std::size_t kConsoleLineBytes = 1024;

constexpr cse::features::Feature kFeatures[] = {
    {"pbr", 1, 2, false, "Test feature without HLTV support."},
    {"fog", 1, 1, true, "Test feature with HLTV support."},
    {"sky", 2, 3, true, "Test feature whose first version is gone."},
};

std::string console;
std::map<std::string, cvar_t*> variables;
std::map<std::string, xcommand_t> commands;

void Set(const char* name, float value) {
    variables.at(name)->value = value;
}

void StartMap() {
    CL_ResetCseFeatures();
    Set("cl_cse_pbr", 1.0f);
    Set("cl_cse_fog", 1.0f);
}

constexpr char kServerinfo[] = "\\*gamedir\\cstrike\\pmove\\1";

// Joins a server with this policy.
void StartMap(const char* policy) {
    StartMap();
    CL_SetCsePolicy(policy);
    CL_SetCseServerinfo(kServerinfo);
}

// Joins through HLTV.
void StartHltv(const char* info) {
    StartMap();
    CL_SetCseServerinfo(info);
}

void RequireVersions(int pbr, int fog) {
    assert(CL_CseFeatureVersion("pbr") == pbr);
    assert(CL_CseFeatureVersion("fog") == fog);
}

std::string Status() {
    console.clear();
    commands.at("cse_status")();
    return console;
}

// The dedicated server clears the client state too, but has no client.
void TestBeforeInit() {
    CL_ResetCseFeatures();
    RequireVersions(0, 0);
}

void TestRegistration() {
    CL_InitCseFeatures();
    assert(variables.size() == 3 && commands.size() == 1);
    for (const char* name : {"cl_cse_pbr", "cl_cse_fog", "cl_cse_sky"}) {
        const cvar_t* variable = variables.at(name);
        assert(std::string(variable->string) == "1");
        // A server must not turn off what the player has turned on, or the other way round.
        assert(variable->flags == (FCVAR_ARCHIVE | FCVAR_PRIVILEGED));
    }
    RequireVersions(0, 0);
}

void TestFirstPolicyDecides() {
    StartMap("1,pbr:9,fog:1");
    RequireVersions(2, 1);
    CL_SetCsePolicy("1");
    CL_AllowAllCseFeatures();
    RequireVersions(2, 1);
    CL_ResetCseFeatures();
    RequireVersions(0, 0);

    StartMap("1");
    CL_SetCsePolicy("1,pbr:2,fog:1");
    RequireVersions(0, 0);

    // Too late: the server has none.
    StartHltv(kServerinfo);
    CL_SetCsePolicy("1,pbr:2,fog:1");
    RequireVersions(0, 0);
}

void TestPlayerTurnsFeatureOff() {
    StartMap();
    Set("cl_cse_pbr", 0.0f);
    CL_SetCsePolicy("1,pbr:2,fog:1");
    RequireVersions(0, 1);
    Set("cl_cse_pbr", 1.0f);
    Set("cl_cse_fog", 0.0f);
    RequireVersions(0, 1);
    CL_ResetCseFeatures();
    CL_SetCsePolicy("1,pbr:2,fog:1");
    RequireVersions(2, 0);
}

void TestHltv() {
    StartHltv("\\proxy\\10.0.0.1:27015\\cse\\1,pbr:2,fog:1");
    RequireVersions(0, 1);
    // The next map without HLTV.
    StartMap("1,pbr:2,fog:1");
    RequireVersions(2, 1);
}

void TestNoPolicy() {
    for (const char* policy : {"", "pbr:2", "1,pbr:2,", "1,pbr:2,PBR:1"}) {
        StartMap(policy);
        RequireVersions(0, 0);
        StartHltv((std::string("\\proxy\\10.0.0.1:27015\\cse\\") + policy).c_str());
        RequireVersions(0, 0);
    }
    // Only HLTV brings the policy in serverinfo.
    for (const char* info : {"", kServerinfo, "\\cse\\1,pbr:2,fog:1"}) {
        StartHltv(info);
        RequireVersions(0, 0);
    }
}

void TestSinglePlayer() {
    StartMap();
    CL_AllowAllCseFeatures();
    RequireVersions(2, 1);
    assert(CL_CseFeatureVersion("unknown") == 0 && CL_CseFeatureVersion("") == 0);
    CL_SetCsePolicy("1");
    CL_SetCseServerinfo(kServerinfo);
    RequireVersions(2, 1);

    StartMap();
    Set("cl_cse_pbr", 0.0f);
    CL_AllowAllCseFeatures();
    RequireVersions(0, 1);
}

void TestStatus() {
    StartMap();
    assert(Status() == "No server has told this client its features yet.\n");

    CL_SetCseServerinfo("\\pmove\\1");
    assert(Status() == "The server has no feature policy, so no features are in use.\n");

    StartMap("1,PBR:1");
    assert(Status() == "The server's feature policy is not valid, so no features are in use.\n");

    StartMap("3");
    assert(Status() == "Server feature level: 3\nThe server allows no features.\n");

    StartMap();
    Set("cl_cse_fog", 0.0f);
    CL_SetCsePolicy("1,pbr:9,fog:1,sky:1,hdr:1");
    // The decision counts, not the current value.
    Set("cl_cse_fog", 1.0f);
    assert(Status() == "Server feature level: 1\n"
                       "  pbr: version 2\n"
                       "  fog: turned off by cl_cse_fog\n"
                       "  sky: not supported by this client\n"
                       "  hdr: not supported by this client\n");

    StartHltv("\\cse\\1,pbr:2,fog:1,hdr:1\\proxy\\10.0.0.1:27015");
    assert(Status() == "Watching through HLTV.\n"
                       "Server feature level: 1\n"
                       "  pbr: not available through HLTV\n"
                       "  fog: version 1\n"
                       "  hdr: not supported by this client\n");

    StartHltv("\\proxy\\10.0.0.1:27015");
    assert(Status() == "Watching through HLTV.\nThe server has no feature policy, so no features are in use.\n");

    StartMap();
    Set("cl_cse_pbr", 0.0f);
    CL_AllowAllCseFeatures();
    assert(Status() == "Single-player: every feature of this client is allowed.\n"
                       "  pbr: turned off by cl_cse_pbr\n"
                       "  fog: version 1\n"
                       "  sky: version 3\n");
}
}

namespace cse::features {
FeatureTable Features() {
    return {kFeatures, sizeof(kFeatures) / sizeof(kFeatures[0])};
}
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
    TestFirstPolicyDecides();
    TestPlayerTurnsFeatureOff();
    TestHltv();
    TestNoPolicy();
    TestSinglePlayer();
    TestStatus();
    return 0;
}
