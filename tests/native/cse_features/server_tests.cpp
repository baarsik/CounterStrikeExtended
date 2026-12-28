// Checks how our server publishes sv_cse_features in serverinfo. Links the production info string functions.
#include "cse_server_policy.h"

#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "info.h"
#include "unicode_strtools.h"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

const char com_empty_string[] = "";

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

std::string PublishedPolicy() {
    return Info_ValueForKey(serverInfo, "cse");
}

void SetInfo(const char* key, const std::string& value) {
    Info_SetValueForKey(serverInfo, key, value.c_str(), SERVERINFO_BUFFER_SIZE);
    assert(value == Info_ValueForKey(serverInfo, key));
}

// A new map with these other keys and this setting.
void StartMap(const char* otherKeys, const char* value) {
    std::strcpy(serverInfo, otherKeys);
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

void TestPublish() {
    StartMap("\\*gamedir\\cstrike", "pbr:2");
    SV_PublishCsePolicy();
    assert(std::string(serverInfo) == "\\*gamedir\\cstrike\\cse\\1,pbr:2" && console.empty());

    StartMap("\\*gamedir\\cstrike", "none");
    SV_PublishCsePolicy();
    assert(PublishedPolicy() == "1" && console.empty());
}

void TestEmptySetting() {
    StartMap("\\*gamedir\\cstrike\\pmove\\1", "");
    SV_PublishCsePolicy();
    assert(std::string(serverInfo) == "\\*gamedir\\cstrike\\pmove\\1" && console.empty());
}

void TestModuleDecides() {
    StartMap("", "pbr:2");
    SetInfo("cse", "1,hdr:1");
    SV_PublishCsePolicy();
    assert(std::string(serverInfo) == "\\cse\\1,hdr:1" && console.empty());
}

void TestFixedUntilNextMap() {
    StartMap("", "");
    SV_PublishCsePolicy();
    Set("pbr:2");
    assert(console == "sv_cse_features applies from the next map.\n");
    // server.cfg sets the same value again.
    Set("pbr:2");
    assert(ConsoleLines() == 1);
    SV_PublishCsePolicy();
    assert(PublishedPolicy().empty());

    SV_ClearCsePolicy();
    SV_PublishCsePolicy();
    assert(PublishedPolicy() == "1,pbr:2");

    SV_ClearCsePolicy();
    assert(PublishedPolicy().empty());
    console.clear();
    Set("");
    assert(console.empty()); // Not decided yet, so it applies to this map.
    SV_PublishCsePolicy();
    assert(serverInfo[0] == '\0' && console.empty());
}

void TestClearRemovesOnlyThePolicy() {
    // Info_RemoveKey also matches longer keys, and "cse" can be a value.
    const std::string before = "\\cse_other\\5\\name\\cse";
    const std::string after = "\\csextended\\6";
    std::strcpy(serverInfo, (before + "\\cse\\1,pbr:2" + after).c_str());
    SV_ClearCsePolicy();
    assert(serverInfo == before + after);
    SV_ClearCsePolicy();
    assert(serverInfo == before + after);
}

void TestCrowdedServerinfo() {
    // Four keys of 115 characters, "\kN\" and the value.
    constexpr std::size_t kUsedBytes = 460;
    constexpr std::size_t kValueBytes = 111;
    serverInfo[0] = '\0';
    for (const char* key : {"k0", "k1", "k2", "k3"}) {
        SetInfo(key, std::string(kValueBytes, 'x'));
    }
    const std::string others = serverInfo;
    assert(others.size() == kUsedBytes);
    StartMap(others.c_str(), "pbr:2");
    SV_PublishCsePolicy();
    assert(serverInfo == others + "\\cse\\1");
    assert(ConsoleLines() == 1 && console.find("sv_cse_features") != std::string::npos);

    // Not even "1" fits into the 471 characters.
    const std::string more = others + "\\a\\234";
    StartMap(more.c_str(), "pbr:2");
    SV_PublishCsePolicy();
    assert(serverInfo == more && ConsoleLines() == 1);
}

void TestInvalidSetting() {
    StartMap("", "PBR");
    SV_PublishCsePolicy();
    assert(PublishedPolicy() == "1");
    assert(ConsoleLines() == 1 && console.find("sv_cse_features") != std::string::npos);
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

// The string functions of common.cpp that info.cpp uses.
void Q_memset(void* destination, int value, int count) {
    std::memset(destination, value, count);
}

int Q_strlen(const char* text) {
    return static_cast<int>(std::strlen(text));
}

void Q_strncpy(char* destination, const char* source, int count) {
    std::strncpy(destination, source, count);
}

int Q_strcmp(const char* first, const char* second) {
    return std::strcmp(first, second);
}

int Q_strncmp(const char* first, const char* second, int count) {
    return std::strncmp(first, second, count);
}

int Q_strcasecmp(const char* first, const char* second) {
    return _stricmp(first, second);
}

char* Q_strstr(const char* text, const char* substring) {
    return const_cast<char*>(std::strstr(text, substring));
}

qboolean Q_UnicodeValidate(const char*) {
    return 1;
}

int main() {
    TestRegistration();
    TestPublish();
    TestEmptySetting();
    TestModuleDecides();
    TestFixedUntilNextMap();
    TestClearRemovesOnlyThePolicy();
    TestCrowdedServerinfo();
    TestInvalidSetting();
    return 0;
}
