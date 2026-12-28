// Checks who decides the policy in the csextended module, what players and HLTV are sent, and the plugin functions.
// Runs the production features.cpp and info string functions, with a stand-in for ReHLDS.
#include "feature_hooks.h"

#include "conprint.h"
#include "info.h"
#include "rehlds/rehlds.h"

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
JoinCommand joinCommand;
std::string sent[kMaxPlayers + 1]; // Commands that the module has queued for each player.

char* const serverInfo = infos[0];
constexpr char kServerinfo[] = "\\*gamedir\\cstrike";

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

void ClientCommand(edict_t* entity, char* format, const char* command) {
    assert(std::string(format) == "%s");
    sent[entity - entities] += command;
}

int IndexOfEntity(const edict_t* entity) {
    return static_cast<int>(entity - entities);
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

// What a client of ours is sent when it joins.
std::string Policy() {
    std::strcpy(infos[1], "\\name\\ours\\*cse\\1");
    return joinCommand(1);
}

std::string PolicyCommandFor(const std::string& policy) {
    return "cse_features \"" + policy + "\"\n";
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
    FeaturesStartFrame();
}

void TestFirstMap() {
    std::strcpy(serverInfo, kServerinfo);
    FeaturesAttach();
    assert(joinCommand != nullptr);
    StartMap();
    assert(Policy().empty() && !Allowed("fog") && logged.empty());
}

void TestPluginBeforeSetting() {
    EndMap("sky:3");
    assert(SetFeatures("fog:1, sky:2"));
    StartMap();
    assert(Policy() == PolicyCommandFor("1,fog:1,sky:2") && Allowed("fog") && Allowed("sky") && !Allowed("fo"));

    // The next map without a list from a plugin.
    EndMap("sky:3");
    assert(!Allowed("fog"));
    StartMap();
    assert(Policy() == PolicyCommandFor("1,sky:3") && !Allowed("fog"));

    EndMap("sky:3");
    assert(SetFeatures("none"));
    StartMap();
    assert(Policy() == PolicyCommandFor("1") && logged.empty());
}

void TestOnlyOurClients() {
    EndMap("fog:1");
    StartMap();
    for (const char* other : {"", "\\name\\stock", "\\*cse\\0", "\\*cseforms\\2"}) {
        std::strcpy(infos[2], other);
        assert(joinCommand(2).empty());
    }
    // The last player, and a slot whose last player was a bot.
    std::strcpy(infos[kMaxPlayers], "\\*cse\\1");
    entities[kMaxPlayers].v.flags = FL_FAKECLIENT;
    assert(joinCommand(kMaxPlayers) == PolicyCommandFor("1,fog:1"));
    entities[kMaxPlayers].v.flags = 0;
    assert(std::string(serverInfo) == kServerinfo);
}

void TestFixedUntilNextMap() {
    EndMap("sky:3");
    StartMap();
    assert(!SetFeatures("fog:1") && pluginErrors == 0);
    setting = "fog:1";
    FeaturesStartFrame();
    assert(Policy() == PolicyCommandFor("1,sky:3"));

    // The refused list is not kept for the next map.
    EndMap("");
    StartMap();
    assert(Policy().empty());
}

void TestPlayerBeforeFirstFrame() {
    EndMap("sky:3");
    FeaturesServerActivate();
    assert(Policy() == PolicyCommandFor("1,sky:3") && !SetFeatures("fog:1"));
}

void TestListTakenBack() {
    EndMap("sky:3");
    assert(SetFeatures("fog:1") && SetFeatures(""));
    StartMap();
    assert(Policy() == PolicyCommandFor("1,sky:3"));
}

void TestWrongList() {
    EndMap("sky:3");
    assert(SetFeatures("fog:1"));
    assert(!SetFeatures("fog") && pluginErrors == 1);
    std::string tooLong = "f0:1";
    for (int index = 1; index < 100; ++index) {
        tooLong += ",f" + std::to_string(index) + ":1";
    }
    assert(!SetFeatures(tooLong.c_str()) && pluginErrors == 2);
    assert(!SetFeatures("tickrate:1") && pluginErrors == 3); // Clients block this name.
    StartMap();
    assert(Policy() == PolicyCommandFor("1,fog:1") && logged.empty());

    EndMap(tooLong.c_str());
    StartMap();
    assert(Policy() == PolicyCommandFor("1") && logged.find("too long") != std::string::npos);
}

void TestWrongSetting() {
    EndMap("fog"); // What the console keeps of fog:1 without quotes.
    StartMap();
    assert(Policy() == PolicyCommandFor("1") && logged.find("quotes") != std::string::npos);
}

std::string HltvServerinfo(const char* policy) {
    return std::string("fullserverinfo \"") + serverInfo + "\\cse\\" + policy + "\"\n";
}

// Returns what the module has queued for a player since the last call.
std::string TakeSent(int player) {
    std::string commands;
    commands.swap(sent[player]);
    return commands;
}

void TestHltv() {
    EndMap("fog:1");
    StartMap();
    edict_t* proxy = &entities[2];
    proxy->v.flags = FL_PROXY;
    entities[1].v.flags = 0;
    FeaturesClientEnter(&entities[1]);
    FeaturesClientEnter(proxy);
    assert(TakeSent(2).empty()); // The engine would drop it.
    FeaturesStartFrame();
    assert(TakeSent(2) == HltvServerinfo("1,fog:1"));
    FeaturesStartFrame();
    assert(TakeSent(2).empty());

    // The engine has sent its own serverinfo again.
    std::strcpy(serverInfo, "\\*gamedir\\cstrike\\a\\2");
    FeaturesStartFrame();
    assert(TakeSent(2) == HltvServerinfo("1,fog:1"));

    // No room, reported once a map.
    std::strcpy(serverInfo, ("\\a\\" + std::string(210, 'x')).c_str());
    FeaturesStartFrame();
    std::strcat(serverInfo, "x");
    FeaturesStartFrame();
    assert(TakeSent(2).empty() && logged.find("HLTV") == logged.rfind("HLTV") &&
           logged.find("HLTV") != std::string::npos);

    // After it has left, a player can take the slot.
    FeaturesClientLeave(proxy);
    std::strcpy(serverInfo, kServerinfo);
    FeaturesStartFrame();
    proxy->v.flags = 0;
    FeaturesClientEnter(proxy);
    FeaturesStartFrame();
    assert(TakeSent(1).empty() && TakeSent(2).empty());

    // The next map, on which the proxy has not entered yet, and one without a policy.
    proxy->v.flags = FL_PROXY;
    FeaturesClientEnter(proxy);
    EndMap("");
    StartMap();
    FeaturesStartFrame();
    FeaturesClientEnter(proxy);
    FeaturesStartFrame();
    assert(TakeSent(2).empty());
    proxy->v.flags = 0;
}

void TestUnload() {
    // A server that is shutting down has no entities.
    worldLoaded = false;
    assert(joinCommand(1).empty() && Level(1) == 0);
    worldLoaded = true;
    FeaturesDetach();
    assert(joinCommand == nullptr);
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

EngineFunctions g_engfuncs = {EntityOfIndex, IndexOfEntity,    InfoBuffer,    KeyValue,
                              ClientCommand, RegisterVariable, VariableString};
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

void RehldsSendOnJoin(JoinCommand command) {
    joinCommand = command;
}

void RehldsStopSending() {
    joinCommand = nullptr;
}

void Con_Printf(const char*, ...) {
    assert(false); // The info strings report a pair that they refuse.
}

int main() {
    TestFirstMap();
    TestPluginBeforeSetting();
    TestOnlyOurClients();
    TestFixedUntilNextMap();
    TestPlayerBeforeFirstFrame();
    TestListTakenBack();
    TestWrongList();
    TestWrongSetting();
    TestHltv();
    TestClientLevel();
    TestUnload();
    return 0;
}
