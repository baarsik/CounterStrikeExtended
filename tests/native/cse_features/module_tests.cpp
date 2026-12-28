// Checks who decides the policy in the csextended module, and its three plugin functions. Runs the production
// features.cpp and info string functions.
#include "feature_hooks.h"

#include "conprint.h"
#include "info.h"

#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
constexpr int kMaxPlayers = 3;
constexpr int kInfoBytes = 256; // As on the stock server.

edict_t entities[kMaxPlayers + 1];
char infos[kMaxPlayers + 1][kInfoBytes];
Globals globals{kMaxPlayers};
const AMX_NATIVE_INFO* natives;
std::string setting; // cse_features
std::string text;    // The text argument of the current call.
std::string logged;
int pluginErrors;
bool worldLoaded = true;
bool engineAcceptsKeys = true;

char* const serverInfo = infos[0];

// As the engine does for the last player, whose entity has no game data before the player has entered.
edict_t* EntityOfIndex(int index) {
    return worldLoaded && index < kMaxPlayers ? &entities[index] : nullptr;
}

char* InfoBuffer(edict_t* entity) {
    assert(entity != nullptr); // This would be localinfo.
    return infos[entity - entities];
}

char* KeyValue(char* info, const char* key) {
    return const_cast<char*>(Info_ValueForKey(info, key));
}

void SetKeyValue(char* info, const char* key, const char* value) {
    if (engineAcceptsKeys) {
        Info_SetValueForKey(info, key, value, kInfoBytes);
    }
}

void RegisterVariable(cvar_t* variable) {
    assert(std::string(variable->name) == "cse_features" && *variable->string == '\0');
}

const char* VariableString(const char* name) {
    assert(std::string(name) == "cse_features");
    return setting.c_str();
}

cell Call(const char* name, cell argument) {
    for (const AMX_NATIVE_INFO* native = natives; native->name != nullptr; ++native) {
        if (std::strcmp(native->name, name) == 0) {
            cell params[] = {sizeof(cell), argument};
            return native->func(nullptr, params);
        }
    }
    assert(false);
    return 0;
}

bool SetFeatures(const char* list) {
    text = list;
    return Call("cse_set_features", 0) != 0;
}

bool Allowed(const char* name) {
    text = name;
    return Call("cse_feature_allowed", 0) != 0;
}

int Level(int player) {
    return Call("cse_client_level", player);
}

std::string Published() {
    return Info_ValueForKey(serverInfo, "cse");
}

// Ends the last map. Plugins can then set their list for the next one, as in plugin_precache.
void EndMap(const char* nextSetting) {
    FeaturesServerDeactivate();
    setting = nextSetting;
    logged.clear();
    pluginErrors = 0;
}

void StartMap() {
    FeaturesServerActivate();
    assert(Published().empty());
    FeaturesStartFrame();
}

void TestFirstMap() {
    // A key from before the module was loaded.
    std::strcpy(serverInfo, "\\cse_x\\5\\cse\\1,old:1\\hostname\\cse");
    setting = "";
    FeaturesAttach();
    StartMap();
    assert(std::string(serverInfo) == "\\cse_x\\5\\hostname\\cse" && logged.empty());
}

void TestPluginBeforeSetting() {
    EndMap("sky:3");
    assert(SetFeatures("fog:1, sky:2"));
    StartMap();
    assert(Published() == "1,fog:1,sky:2" && Allowed("fog") && Allowed("sky") && !Allowed("fo"));
    assert(std::string(Info_ValueForKey(serverInfo, "cse_x")) == "5");

    // The next map without a list from a plugin.
    EndMap("sky:3");
    assert(Published().empty());
    StartMap();
    assert(Published() == "1,sky:3" && !Allowed("fog"));

    EndMap("sky:3");
    assert(SetFeatures("none"));
    StartMap();
    assert(Published() == "1" && logged.empty());
}

void TestFixedUntilNextMap() {
    EndMap("sky:3");
    StartMap();
    assert(!SetFeatures("fog:1") && pluginErrors == 0);
    setting = "fog:1";
    FeaturesStartFrame();
    assert(Published() == "1,sky:3");

    // The refused list is not kept for the next map.
    EndMap("");
    StartMap();
    assert(Published().empty());
}

void TestListTakenBack() {
    EndMap("sky:3");
    assert(SetFeatures("fog:1") && SetFeatures(""));
    StartMap();
    assert(Published() == "1,sky:3");
}

void TestWrongList() {
    EndMap("sky:3");
    assert(SetFeatures("fog:1"));
    assert(!SetFeatures("fog") && pluginErrors == 1);
    std::string tooLong = "f0:1";
    for (int index = 1; index < 30; ++index) {
        tooLong += ",f" + std::to_string(index) + ":1";
    }
    assert(!SetFeatures(tooLong.c_str()) && pluginErrors == 2);
    assert(!SetFeatures("tickrate:1") && pluginErrors == 3); // Clients block this name.
    StartMap();
    assert(Published() == "1,fog:1" && logged.empty());
}

void TestLongestList() {
    // "\cse\1," and this list are 92 characters, the most that the module writes.
    const std::string longest = "a23456789012341:1,a23456789012342:1,a23456789012343:1,a23456789012344:1,a2345678901:1";
    const std::string before = serverInfo;
    EndMap("");
    serverInfo[0] = '\0';
    assert(!SetFeatures((longest + "0").c_str()) && pluginErrors == 1);
    assert(SetFeatures(longest.c_str()));
    StartMap();
    assert(serverInfo == "\\cse\\1," + longest && std::strlen(serverInfo) == 92 && logged.empty());
    std::strcpy(serverInfo, before.c_str());
}

void TestNoChoice() {
    EndMap("");
    StartMap();
    assert(Published().empty() && !Allowed("fog") && logged.empty());
    // Our server decides later.
    SetKeyValue(serverInfo, "cse", "1,fog:1");
    FeaturesStartFrame();
    assert(Allowed("fog"));
}

void TestWrongSetting() {
    EndMap("fog"); // What the console keeps of fog:1 without quotes.
    StartMap();
    assert(Published() == "1" && logged.find("quotes") != std::string::npos);
}

void TestCrowdedServerinfo() {
    const std::string before = serverInfo;
    // The module fills serverinfo up to 92 characters. "\cse\1,fog:1" is 12 of them, "\cse\1" is 6.
    const struct {
        std::size_t otherBytes;
        const char* added;
        bool complete;
    } cases[] = {{80, "\\cse\\1,fog:1", true}, {81, "\\cse\\1", false}, {86, "\\cse\\1", false}, {87, "", false},
                 {200, "", false}};
    for (const auto& crowded : cases) {
        const std::string firstKey = "\\a\\" + std::string(50, 'x') + "\\b\\";
        const std::string others = firstKey + std::string(crowded.otherBytes - firstKey.size(), 'x');
        EndMap("fog:1");
        std::strcpy(serverInfo, others.c_str());
        StartMap();
        assert(serverInfo == others + crowded.added);
        assert(crowded.complete ? logged.empty() : logged.find("does not fit") != std::string::npos);
    }
    std::strcpy(serverInfo, before.c_str());
}

void TestRefusedByEngine() {
    EndMap("fog:1");
    engineAcceptsKeys = false;
    StartMap();
    assert(Published().empty() && !Allowed("fog") && logged.find("did not accept") != std::string::npos);
    engineAcceptsKeys = true;
}

void TestUnload() {
    EndMap("fog:1");
    StartMap();
    assert(Published() == "1,fog:1");
    FeaturesDetach();
    assert(Published().empty() && std::string(Info_ValueForKey(serverInfo, "cse_x")) == "5");
    // A server that is shutting down has no entities, and so no serverinfo for the module.
    worldLoaded = false;
    FeaturesDetach();
    worldLoaded = true;
}

void TestClientLevel() {
    pluginErrors = 0;
    std::strcpy(infos[1], "\\name\\stock");
    std::strcpy(infos[kMaxPlayers], "\\name\\ours\\*cse\\1");
    assert(Level(1) == 0 && Level(kMaxPlayers) == 1);
    for (const int flag : {FL_FAKECLIENT, FL_PROXY}) {
        entities[kMaxPlayers].v.flags = flag;
        assert(Level(kMaxPlayers) == 0);
    }
    entities[kMaxPlayers].v.flags = 0;
    assert(pluginErrors == 0);
    assert(Level(0) == 0 && Level(kMaxPlayers + 1) == 0 && Level(-1) == 0 && pluginErrors == 3);
}
}

EngineFunctions g_engfuncs = {EntityOfIndex, InfoBuffer, KeyValue, SetKeyValue, RegisterVariable, VariableString};
Globals* gpGlobals = &globals;

int MF_AddNatives(const AMX_NATIVE_INFO* list) {
    natives = list;
    return 1;
}

char* MF_GetAmxString(AMX*, cell, int, int* length) {
    *length = static_cast<int>(text.size());
    return text.data();
}

void MF_Log(const char* format, ...) {
    logged += format;
}

void MF_LogError(AMX*, int, const char*, ...) {
    ++pluginErrors;
}

void Con_Printf(const char*, ...) {
    assert(false); // The info strings report a pair that they refuse.
}

int main() {
    TestFirstMap();
    TestPluginBeforeSetting();
    TestFixedUntilNextMap();
    TestListTakenBack();
    TestWrongList();
    TestNoChoice();
    TestWrongSetting();
    TestLongestList();
    TestCrowdedServerinfo();
    TestRefusedByEngine();
    TestUnload();
    TestClientLevel();
    return 0;
}
