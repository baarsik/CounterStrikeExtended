// Checks how our server turns sv_cse_features into the commands for players and HLTV. Links the production info string
// functions.
#include "cse_server_policy.h"

#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "info.h"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
constexpr std::size_t kConsoleLineBytes = 1024;

char serverInfo[SERVERINFO_BUFFER_SIZE];
std::string console;
cvar_t* registered;
cvarhook_t* registeredHook;
std::string setting;

// Sets the variable as the console does: the hook runs after every set, also when the value stays the same.
void Set(const char* value) {
    setting = value;
    registered->string = setting.data();
    registeredHook->hook(registered);
}

std::size_t ConsoleLines() {
    std::size_t lines = 0;
    for (const char letter : console) {
        lines += letter == '\n' ? 1 : 0;
    }
    return lines;
}

constexpr char kOurClient[] = "\\name\\ours\\*cse\\1";

// What a client of ours is sent when it joins.
std::string Policy() {
    return SV_CsePolicyCommand(kOurClient);
}

// A new map with this serverinfo and setting.
void StartMap(const std::string& info, const char* value) {
    std::strcpy(serverInfo, info.c_str());
    SV_ClearCsePolicy();
    Set(value);
    console.clear();
}

void TestRegistration() {
    SV_InitCsePolicy();
    assert(registered != nullptr && std::string(registered->name) == "sv_cse_features");
    assert(std::string(registered->string).empty() && registered->flags == 0);
    assert(registeredHook != nullptr);
}

void TestPolicy() {
    StartMap("\\*gamedir\\cstrike", "pbr:2");
    assert(Policy().empty() && SV_CseHltvServerinfoCommand().empty()); // Not decided yet.
    SV_DecideCsePolicy();
    assert(Policy() == "cse_features \"1,pbr:2\"\n");
    assert(SV_CseHltvServerinfoCommand() == "fullserverinfo \"\\*gamedir\\cstrike\\cse\\1,pbr:2\"\n");
    // Other clients get nothing, and serverinfo is left alone.
    for (const char* other : {"", "\\name\\stock", "\\*cse\\0", "\\*cseforms\\2", "\\name\\*cse"}) {
        assert(SV_CsePolicyCommand(other).empty());
    }
    assert(std::string(serverInfo) == "\\*gamedir\\cstrike" && console.empty());

    StartMap("", "none");
    SV_DecideCsePolicy();
    assert(Policy() == "cse_features \"1\"\n" && console.empty());
}

void TestEmptySetting() {
    StartMap("\\*gamedir\\cstrike", "");
    SV_DecideCsePolicy();
    assert(Policy().empty() && SV_CseHltvServerinfoCommand().empty() && console.empty());
}

void TestFixedUntilNextMap() {
    StartMap("", "");
    SV_DecideCsePolicy();
    Set("pbr:2");
    assert(console == "sv_cse_features applies from the next map.\n");
    // server.cfg sets the same value again.
    Set("pbr:2");
    assert(ConsoleLines() == 1);
    SV_DecideCsePolicy();
    assert(Policy().empty());

    SV_ClearCsePolicy();
    SV_DecideCsePolicy();
    assert(Policy() == "cse_features \"1,pbr:2\"\n");

    SV_ClearCsePolicy();
    assert(Policy().empty());
    console.clear();
    Set("");
    assert(console.empty()); // Not decided yet, so it applies to this map.
    SV_DecideCsePolicy();
    assert(Policy().empty() && console.empty());
}

void TestNoRoomForHltv() {
    const std::string crowded = "\\a\\" + std::string(100, 'x') + "\\b\\" + std::string(100, 'x');
    StartMap(crowded, "pbr:2");
    SV_DecideCsePolicy();
    assert(!Policy().empty() && console.empty());
    assert(SV_CseHltvServerinfoCommand().empty() && ConsoleLines() == 1);
    assert(SV_CseHltvServerinfoCommand().empty() && ConsoleLines() == 1); // Once a map.
    // It works again when the owner removes a key.
    std::strcpy(serverInfo, "\\a\\1");
    assert(!SV_CseHltvServerinfoCommand().empty());

    StartMap(crowded, "pbr:2");
    SV_DecideCsePolicy();
    assert(SV_CseHltvServerinfoCommand().empty() && ConsoleLines() == 1);
}

void TestWrongSetting() {
    // A malformed name, one that clients block, and a list that is too long.
    std::string tooLong = "f0:1";
    for (int index = 1; index < 100; ++index) {
        tooLong += ",f" + std::to_string(index) + ":1";
    }
    for (const std::string& bad : {std::string("PBR:1"), std::string("tickrate:1"), tooLong}) {
        StartMap("", bad.c_str());
        SV_DecideCsePolicy();
        assert(Policy() == "cse_features \"1\"\n");
        assert(ConsoleLines() == 1 && console.find("sv_cse_features") != std::string::npos);
        assert((console.find("\"example_fog:1,example_sky:2\"") == std::string::npos) == (bad == tooLong));
    }
}
}

char* Info_Serverinfo() {
    return serverInfo;
}

void Cvar_RegisterVariable(cvar_t* variable) {
    registered = variable;
}

qboolean Cvar_HookVariable(const char* name, cvarhook_t* hook) {
    assert(registered != nullptr && std::string(name) == registered->name);
    registeredHook = hook;
    return 1;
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
    TestRegistration();
    TestPolicy();
    TestEmptySetting();
    TestFixedUntilNextMap();
    TestNoRoomForHltv();
    TestWrongSetting();
    return 0;
}
