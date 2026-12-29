// Checks the csextended module from outside, through the functions that Metamod, AMXX and ReHLDS call: who decides on
// a map, what players and HLTV are sent, who may join, the map's fog, and the plugin functions. Runs the production
// module.cpp, features and forms with files on disk, and a stand-in for the engine.
#include "cse_feature_file.h"
#include "cse_server_forms.h"
#include "feature_hooks.h"

#include "conprint.h"
#include "info.h"
#include "rehlds/rehlds.h"

#include <array>
#include <cassert>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace files = std::filesystem;

namespace {
constexpr int kMaxPlayers = 3;
constexpr int kMaxEntities = 16;
constexpr int kInfoBytes = 256; // As on the stock server.
constexpr int kInitHudId = 100;
constexpr int kFogId = 101;
constexpr char kRemoteAddress[] = "192.0.2.1:27005";

const files::path root = "module_test_files";
const files::path featureFile = root / "configs" / "cse_features.json";

edict_t entities[kMaxEntities];
int entityCount = kMaxPlayers + 1;
char infos[kMaxPlayers + 1][kInfoBytes];
bool fake[kMaxPlayers + 1];
std::deque<std::string> texts; // Keeps the strings of the map.
Globals globals{kMaxPlayers, 0.0f, "de_test"};
std::map<std::string, AMX_NATIVE> natives;
std::map<std::string, void (*)()> serverCommands;
std::map<std::string, std::string> variables;
std::vector<std::string> pluginTexts; // The text arguments of the current call.
std::vector<cell> pluginArray;
std::string logged;
std::string console;
int pluginErrors;
bool hasFogMessage = true;
bool worldLoaded = true;
JoinCommand joinCommand;
ServerinfoSent serverinfoSent;
std::string sent[kMaxPlayers + 1]; // Commands that the module has queued for each player.
std::function<void()> onConfig;

struct UserMessage {
    int type;
    edict_t* player;
    std::vector<int> bytes;
};
std::vector<UserMessage> userMessages;

char* const serverInfo = infos[0];
constexpr char kServerinfo[] = "\\*gamedir\\cstrike";
constexpr char kOurClient[] = "\\name\\ours\\*cse\\1";
constexpr char kOldClient[] = "\\name\\old\\*cseforms\\2";
constexpr char kStockClient[] = "\\name\\stock";
constexpr char kProxy[] = "\\name\\tv\\*hltv\\1";
constexpr char kStockRefusal[] =
    "This server requires CounterStrikeExtended. Get it at github.com/baarsik/CounterStrikeExtended";
constexpr char kOldRefusal[] = "This server requires a newer CounterStrikeExtended. Please update your game.";

// The engine.

// As the engine does for the last player, whose entity has no game data before the player has entered.
edict_t* EntityOfIndex(int index) {
    return worldLoaded && index != kMaxPlayers ? &entities[index] : nullptr;
}

int IndexOfEntity(const edict_t* entity) {
    return static_cast<int>(entity - entities);
}

edict_t* FindEntity(edict_t* previous, const char* field, const char* value) {
    assert(std::string(field) == "classname");
    for (int index = previous ? IndexOfEntity(previous) + 1 : 1; index < entityCount; ++index) {
        const edict_t& entity = entities[index];
        if (!entity.free && entity.v.classname && std::strcmp(entity.v.classname, value) == 0) {
            return &entities[index];
        }
    }
    return &entities[0];
}

void RemoveEntity(edict_t* entity) {
    assert(!entity->free);
    *entity = {};
    entity->free = 1;
}

char* InfoBuffer(edict_t* entity) {
    assert(entity != nullptr); // This would be localinfo.
    return infos[entity - entities];
}

char* KeyValue(char* info, const char* key) {
    return const_cast<char*>(Info_ValueForKey(info, key));
}

const char* AuthId(edict_t* entity) {
    return fake[entity - entities] ? "BOT" : "STEAM_0:0:1";
}

void ClientCommand(edict_t* entity, char* format, const char* command) {
    assert(std::string(format) == "%s");
    sent[entity - entities] += command;
}

void ServerCommand(char* command) {
    assert(std::string(command) == "exec \"configs/csextended.cfg\"\n");
}

void ServerExecute() {
    if (onConfig) {
        onConfig();
    }
}

void AddServerCommand(const char* name, void (*function)()) {
    serverCommands[name] = function;
}

void RegisterVariable(cvar_t* variable) {
    variables[variable->name] = variable->string;
}

float VariableValue(const char* name) {
    return std::stof(variables.at(name));
}

const char* CommandArgument(int) {
    return "";
}

int CommandArguments() {
    return 0;
}

int RegisterUserMessage(const char*, int) {
    return 0;
}

void BeginMessage(int destination, int type, const float*, edict_t* player) {
    assert(destination == MSG_ONE && type != 0);
    userMessages.push_back({type, player, {}});
}

void EndMessage() {
}

void WriteByte(int value) {
    userMessages.back().bytes.push_back(value);
}

struct MapEntity {
    const char* name;
    std::vector<std::pair<const char*, const char*>> keys;
};

const char* Keep(const char* value) {
    return texts.emplace_back(value).c_str();
}

void ReadVector(const char* value, float (&target)[3]) {
    assert(std::sscanf(value, "%f %f %f", &target[0], &target[1], &target[2]) == 3);
}

// As the engine and the game do while they read the map's text.
void LoadEntity(edict_t* entity, const MapEntity& source) {
    *entity = {};
    KeyValueData name = {nullptr, "classname", source.name, 0};
    CseKeyValue(entity, &name);
    entity->v.classname = Keep(source.name);
    for (const auto& [key, value] : source.keys) {
        KeyValueData data = {source.name, key, value, 0};
        CseKeyValue(entity, &data);
        if (std::strcmp(key, "origin") == 0) {
            ReadVector(value, entity->v.origin);
        } else if (std::strcmp(key, "rendercolor") == 0) {
            ReadVector(value, entity->v.rendercolor);
        }
    }
}

edict_t* AddEntity(const MapEntity& source) {
    assert(entityCount < kMaxEntities);
    edict_t* const entity = &entities[entityCount++];
    LoadEntity(entity, source);
    return entity;
}

// Ends the last map. Plugins can then choose for the next one, as in plugin_precache.
void LoadMap(const char* name, const std::vector<MapEntity>& map = {}) {
    CseServerDeactivate();
    texts.clear();
    entityCount = kMaxPlayers + 1;
    globals.mapname = name;
    for (const MapEntity& entity : map) {
        AddEntity(entity);
    }
    logged.clear();
    console.clear();
    pluginErrors = 0;
    userMessages.clear();
}

void ActivateMap() {
    CseServerActivate(entities, entityCount, kMaxPlayers);
    CseServerActivated(entities, entityCount, kMaxPlayers);
}

void StartMap() {
    ActivateMap();
    CseStartFrame();
}

void WriteFeatureFile(const std::string& text) {
    std::ofstream(featureFile, std::ios::binary) << text;
}

std::string ReadBack() {
    std::ifstream stream(featureFile, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

// Plays one map with this file.
void PlayMap(const std::string& text, const std::vector<MapEntity>& map = {}, const char* name = "de_test") {
    LoadMap(name, map);
    WriteFeatureFile(text);
    StartMap();
}

// Players.

struct Answer {
    bool accepted;
    std::string reason;
};

Answer Connect(int player, const char* info, const char* address = kRemoteAddress) {
    std::strcpy(infos[player], info);
    std::array<char, 128> reason{};
    const bool accepted = CseClientConnect(&entities[player], "name", address, reason.data()) != FALSE;
    assert(accepted == (metaResult != MRES_SUPERCEDE));
    return {accepted, reason.data()};
}

bool Accepts(int player, const char* info, const char* address = kRemoteAddress) {
    const Answer answer = Connect(player, info, address);
    assert(answer.accepted == answer.reason.empty());
    return answer.accepted;
}

// What a client of ours is sent when it joins.
std::string Policy() {
    std::strcpy(infos[1], kOurClient);
    return joinCommand(1);
}

std::string PolicyCommandFor(const std::string& policy, const std::string& fog = "") {
    return "cse_features \"" + policy + (fog.empty() ? "" : "\" \"" + fog) + "\"\n";
}

// Returns what the module has queued for a player since the last call.
std::string TakeSent(int player) {
    std::string commands;
    commands.swap(sent[player]);
    return commands;
}

// The game starts a player's HUD.
void StartHud(int player) {
    CseMessageBegin(MSG_ONE, kInitHudId, nullptr, &entities[player]);
    CseMessageEnd();
}

std::vector<int> FogBytes(int red, int green, int blue, float density) {
    std::array<unsigned char, sizeof(float)> bytes;
    std::memcpy(bytes.data(), &density, bytes.size());
    std::vector<int> message = {red, green, blue};
    message.insert(message.end(), bytes.begin(), bytes.end());
    return message;
}

// Plugins.

cell Call(const char* name, std::vector<cell> arguments) {
    arguments.insert(arguments.begin(), static_cast<cell>(arguments.size() * sizeof(cell)));
    return natives.at(name)(nullptr, arguments.data());
}

bool SetFeature(const char* name, cell mode, cell version = 0) {
    pluginTexts = {name};
    return Call("cse_set_feature", {0, mode, version}) != 0;
}

bool SetFog(cell show, cell kind = 1, std::vector<cell> color = {200, 190, 170}, float density = 0.0f) {
    pluginArray = std::move(color);
    cell bits;
    std::memcpy(&bits, &density, sizeof(bits));
    return Call("cse_set_fog", {show, kind, 0, bits}) != 0;
}

bool Allowed(const char* name) {
    pluginTexts = {name};
    return Call("cse_feature_allowed", {0}) != 0;
}

bool Required(const char* name) {
    pluginTexts = {name};
    return Call("cse_feature_required", {0}) != 0;
}

int Level(int player) {
    return Call("cse_client_level", {player});
}

bool Logged(const char* text) {
    return logged.find(text) != std::string::npos;
}

const std::vector<MapEntity> kFoggyMap = {
    {"info_player_start", {{"origin", "0 0 100"}}},
    {"env_fog", {{"density", "0.002"}, {"rendercolor", "10 20 30"}}},
    {"env_fog", {{"density", "0.004"}, {"rendercolor", "40 50 60"}}},
};

int FogEntities() {
    int count = 0;
    for (int index = kMaxPlayers + 1; index < entityCount; ++index) {
        const edict_t& entity = entities[index];
        count += !entity.free && std::strcmp(entity.v.classname, "env_fog") == 0 ? 1 : 0;
    }
    return count;
}

// Tests.

// Without a file nothing changes for anybody.
void ExpectNothing() {
    assert(Policy().empty() && !Allowed("example_smoke") && !Required("example_smoke"));
    assert(FogEntities() == 2);
    assert(Accepts(1, kStockClient));
    StartHud(1);
    assert(userMessages.empty() && TakeSent(1).empty() && TakeSent(2).empty());
}

void TestMissingFile() {
    LoadMap("de_test", kFoggyMap);
    StartMap();
    const std::string created = ReadBack();
    assert(created == cse::features::DefaultFeatureFile(cse::features::Features()));
    assert(std::distance(files::directory_iterator(featureFile.parent_path()), files::directory_iterator()) == 1);
    assert(Logged("Created"));
    ExpectNothing();

    // The file that it has created means the same, and stays as its owner leaves it.
    PlayMap("// Mine.\n" + created, kFoggyMap);
    assert(ReadBack() == "// Mine.\n" + created && logged.empty());
    ExpectNothing();
}

void TestUnwritableFolder() {
    files::remove_all(featureFile.parent_path());
    LoadMap("de_test", kFoggyMap);
    StartMap();
    assert(Logged("cannot be created") && !files::exists(featureFile.parent_path()));
    ExpectNothing();
    files::create_directories(featureFile.parent_path());
}

void TestFile() {
    const std::string text = R"({
        "features": {"example_smoke": "allow", "example_fog": "require", "example_radar": "default"},
        "maps": {"aim_*": {"features": {"example_fog": "off"}}}
    })";
    PlayMap(text);
    assert(logged.empty() && Policy() == PolicyCommandFor("1,2!1"));
    assert(Allowed("example_smoke") && !Required("example_smoke"));
    assert(Allowed("example_fog") && Required("example_fog"));
    assert(!Allowed("example_radar") && !Allowed("example") && !Required("example"));

    PlayMap(text, {}, "AIM_Map");
    assert(Policy() == PolicyCommandFor("1,2") && !Required("example_fog"));

    // Nothing of the last map is left while the next one loads.
    LoadMap("de_test");
    assert(!Allowed("example_smoke"));
}

void TestOnlyOurClients() {
    PlayMap(R"({"features": {"example_smoke": "allow"}})");
    for (const char* other : {"", kStockClient, kOldClient, "\\*cse\\0", "\\*hltv\\1\\*cse\\1"}) {
        std::strcpy(infos[2], other);
        assert(joinCommand(2).empty());
    }
    // The last player, and a slot whose last player was a bot.
    std::strcpy(infos[kMaxPlayers], kOurClient);
    entities[kMaxPlayers].v.flags = FL_FAKECLIENT;
    assert(joinCommand(kMaxPlayers) == PolicyCommandFor("1,2"));
    entities[kMaxPlayers].v.flags = 0;
    assert(std::string(serverInfo) == kServerinfo);
}

void TestPluginFeatures() {
    LoadMap("de_test");
    WriteFeatureFile(R"({"features": {"example_smoke": "require", "example_fog": "allow"}})");
    assert(SetFeature("example_smoke", 2, 1) && SetFeature("example_fog", 1) && SetFeature("example_radar", 3));
    StartMap();
    assert(Policy() == PolicyCommandFor("1,10!1") && Required("example_radar") && !Allowed("example_fog"));

    // Too late, also for the next map, on which the file decides again.
    assert(!SetFeature("example_smoke", 1) && !SetFog(1) && pluginErrors == 0);
    LoadMap("de_test");
    StartMap();
    assert(Policy() == PolicyCommandFor("1,!21"));

    // Taken back.
    LoadMap("de_test");
    assert(SetFeature("example_smoke", 1) && SetFeature("example_smoke", 0));
    StartMap();
    assert(Policy() == PolicyCommandFor("1,!21"));

    // Mistakes change nothing. Unknown names are none.
    LoadMap("de_test");
    assert(SetFeature("example_smoke", 2, 1));
    assert(!SetFeature("example_smoke", 4) && !SetFeature("example_smoke", -1) && pluginErrors == 2);
    assert(!SetFeature("example_smoke", 3, 3) && !SetFeature("example_smoke", 3, -1) && pluginErrors == 4);
    assert(!SetFeature("unknown", 3, 10) && pluginErrors == 5);
    assert(!SetFeature("unknown", 3, 9) && !SetFeature("", 3) && pluginErrors == 5);
    pluginTexts = {"example_smoke"};
    assert(Call("cse_set_feature", {0, 1}) == 0 && pluginErrors == 6);
    StartMap();
    assert(Policy() == PolicyCommandFor("1,11"));
}

void TestPluginFog() {
    const std::string text = R"({"fog": {"show": "on", "light": 7, "density": 0.001}})";
    LoadMap("de_test");
    WriteFeatureFile(text);
    assert(SetFog(2, 1, {1, 2, 3}, 0.01f));
    StartMap();
    assert(Policy() == PolicyCommandFor("1", "1 1 1 2 3 10000 7 90 15 100"));

    LoadMap("de_test");
    assert(SetFog(2, 2, {0, 255, 0}));
    StartMap();
    assert(Policy() == PolicyCommandFor("1", "1 2 0 255 0 400 0 500 300"));

    // The arguments after these do not count.
    LoadMap("de_test", kFoggyMap);
    assert(SetFog(1, 9, {-1, 0, 0}, -1.0f) && pluginErrors == 0);
    StartMap();
    assert(Policy().empty() && FogEntities() == 0);

    LoadMap("de_test");
    assert(SetFog(1));
    const float notANumber = std::strtof("nan", nullptr);
    assert(!SetFog(3) && !SetFog(-1) && !SetFog(2, 0) && !SetFog(2, 3) && pluginErrors == 4);
    assert(!SetFog(2, 1, {256, 0, 0}) && !SetFog(2, 1, {0, 0, -1}) && pluginErrors == 6);
    assert(!SetFog(2, 1, {0, 0, 0}, 0.0101f) && !SetFog(2, 2, {0, 0, 0}, 0.0011f) && pluginErrors == 8);
    assert(!SetFog(2, 1, {0, 0, 0}, -0.001f) && !SetFog(2, 1, {0, 0, 0}, 1e-7f) && pluginErrors == 10);
    assert(!SetFog(2, 1, {0, 0, 0}, notANumber) && !SetFog(2, 1, {0, 0, 0}, 1e30f) && pluginErrors == 12);
    assert(Call("cse_set_fog", {2}) == 0 && pluginErrors == 13);
    StartMap();
    assert(Policy().empty());
}

// The map's own fog stays in the game. Our clients get its values where the feature is allowed.
void TestMapFog() {
    const std::string text = R"({"features": {"example_fog": "allow"}})";
    PlayMap(text, kFoggyMap);
    assert(Policy() == PolicyCommandFor("1,01", "0 1 10 20 30 2000 15 90 15 100") && FogEntities() == 2);
    StartHud(1);
    assert(userMessages.empty()); // The game sends it.

    PlayMap(R"({"features": {"example_smoke": "allow"}})", kFoggyMap);
    assert(Policy() == PolicyCommandFor("1,2") && FogEntities() == 2);

    // The game takes these as no fog.
    for (const char* density : {"0", "0.02", "-1", "text"}) {
        PlayMap(text, {{"env_fog", {{"density", density}}}});
        assert(Policy() == PolicyCommandFor("1,01"));
    }

    // Nothing is known about the density of a plugin's entity, and nothing is left from the last map.
    PlayMap(text, {{"env_fog", {{"density", "0.002"}}}});
    LoadMap("de_test");
    edict_t* const entity = &entities[entityCount++];
    *entity = {};
    entity->v.classname = "env_fog";
    StartMap();
    assert(Policy() == PolicyCommandFor("1,01"));
}

// The engine removes some entities while it loads a map, and uses their place again.
void TestRemovedMapFog() {
    LoadMap("de_test");
    WriteFeatureFile(R"({"features": {"example_fog": "allow"}})");
    edict_t* const entity = AddEntity({"env_fog", {{"density", "0.009"}}});
    LoadEntity(entity, {"env_fog", {{"rendercolor", "300 -5 7.9"}}});
    StartMap();
    assert(Policy() == PolicyCommandFor("1,01")); // Without a density there is no fog.

    LoadMap("de_test");
    RemoveEntity(AddEntity({"env_fog", {{"density", "0.009"}}}));
    AddEntity({"env_fog", {{"density", "0.003"}, {"rendercolor", "300 -5 7.9"}}});
    StartMap();
    assert(Policy() == PolicyCommandFor("1,01", "0 1 255 0 7 3000 15 90 15 100"));
}

void TestServerFog() {
    const std::string matched = R"({"fog": {"show": "on", "color": [1, 2, 3], "density": 0.002}})";
    PlayMap(matched, kFoggyMap);
    assert(Policy() == PolicyCommandFor("1", "1 1 1 2 3 2000 15 90 15 100") && FogEntities() == 0);
    StartHud(2);
    assert(userMessages.size() == 1 && userMessages[0].type == kFogId && userMessages[0].player == &entities[2]);
    assert(userMessages[0].bytes == FogBytes(1, 2, 3, 0.002f));

    // Every start of a HUD clears the fog. Other messages do not.
    StartHud(2);
    assert(userMessages.size() == 2);
    CseMessageBegin(MSG_ONE, kInitHudId + 2, nullptr, &entities[2]);
    CseMessageEnd();
    CseMessageEnd();
    assert(userMessages.size() == 2);

    // A plugin that handles the end of InitHUD can send messages of its own before the module sees that end.
    CseMessageBegin(MSG_ONE, kInitHudId, nullptr, &entities[1]);
    CseMessageBegin(MSG_ONE, kInitHudId + 2, nullptr, &entities[2]);
    CseMessageEnd();
    assert(userMessages.size() == 2);
    CseMessageEnd();
    assert(userMessages.size() == 3 && userMessages[2].player == &entities[1]);

    // Free fog, without an env_fog on the map. Its base is the middle height of the feet.
    PlayMap(R"({"fog": {"show": "on", "kind": "free", "color": [100, 50, 10]}})",
            {{"info_player_start", {{"origin", "0 0 136"}}},
             {"info_player_deathmatch", {{"origin", "0 0 -964"}}},
             {"info_player_deathmatch", {{"origin", "0 0 236"}}},
             {"info_target", {{"origin", "0 0 4000"}}}});
    assert(Policy() == PolicyCommandFor("1", "1 2 100 50 10 400 100 500 300"));
    StartHud(1);
    assert(userMessages.size() == 1 && userMessages[0].bytes == FogBytes(60, 30, 6, 0.0006f));

    PlayMap(R"({"features": {"example_fog": "allow"}, "fog": {"show": "off"}})", kFoggyMap);
    assert(Policy() == PolicyCommandFor("1,01") && FogEntities() == 0);
    StartHud(1);
    assert(userMessages.empty());
}

// Our clients still get the fog line from a game that cannot tell the others about fog.
void TestGameWithoutFogMessage() {
    hasFogMessage = false;
    PlayMap(R"({"fog": {"show": "on"}})");
    assert(Logged("no fog message") && Policy() == PolicyCommandFor("1", "1 1 200 190 170 500 15 90 15 100"));
    StartHud(1);
    assert(userMessages.empty());
    hasFogMessage = true;
}

void TestUnevenFog() {
    PlayMap(R"({"features": {"example_fog": "allow"}, "fog": {"show": "on", "kind": "free"}})");
    CseStartFrame();
    assert(Logged("free fog") && logged.find("free fog") == logged.rfind("free fog"));
    PlayMap(R"({"features": {"example_fog": "require"}, "fog": {"show": "on", "kind": "free"}})");
    assert(logged.empty());
}

// A mistake while the server runs neither removes players nor fog.
void TestMistakeWithEarlierFile() {
    PlayMap(R"({"features": {"example_smoke": "require"}, "fog": {"show": "on"}})");
    const std::string policy = Policy();
    PlayMap("{\n  \"features\": {\"example_smoke\": \"of\"}\n}", kFoggyMap);
    assert(Logged("cse_features.json, line 2, column 16: ") && Logged("stays in use"));
    assert(Policy() == policy && Required("example_smoke") && FogEntities() == 0);
    StartHud(1);
    assert(userMessages.size() == 1 && Accepts(1, kOurClient) && !Connect(1, kStockClient).accepted);

    PlayMap(std::string(cse::features::kMaxFeatureFileBytes + 1, ' '));
    assert(Logged("stays in use") && Policy() == policy);

    // It exists and cannot be read.
    LoadMap("de_test");
    files::remove(featureFile);
    files::create_directory(featureFile);
    StartMap();
    assert(Logged("cannot be read") && Policy() == policy && files::is_directory(featureFile));
    files::remove(featureFile);

#ifndef _WIN32
    LoadMap("de_test");
    files::create_symlink("nowhere", featureFile);
    StartMap();
    assert(Logged("cannot be read") && Policy() == policy && files::is_symlink(featureFile));
    files::remove(featureFile);
#endif
}

// Runs first, because an earlier file stays until the process ends.
void TestMistakeWithoutEarlierFile() {
    LoadMap("de_test", kFoggyMap);
    WriteFeatureFile(R"({"features": {"example_smoke": "require"}, "fog": {"show": "off"},})" "]");
    assert(SetFeature("example_smoke", 3) && SetFog(1));
    StartMap();
    assert(Logged("line 1") && Logged("allows no extended features"));
    ExpectNothing();
    serverCommands.at("cse_feature_list")();
    assert(console.find("has a mistake") != std::string::npos);
    files::remove(featureFile);
}

void TestNotes() {
    // The line to add for a missing feature appears once per server start.
    PlayMap(R"({"features": {"example_smoke": "allow"}})");
    assert(!Logged("example_smoke") && Logged("example_fog") && Logged("example_radar"));
    PlayMap(R"({"features": {"example_smoke": "allow"}})");
    assert(logged.empty());

    // A name that this module does not know is reported at every map.
    PlayMap(R"({"features": {"unknown": "allow"}})");
    assert(Logged("line 1, column 15: ") && Logged("example_smoke") && !Logged("example_fog"));
    PlayMap(R"({"features": {"unknown": "allow"}})");
    assert(Logged("line 1, column 15: ") && !Logged("example_smoke"));
}

void TestRefusal() {
    const std::string required = R"({"features": {"example_smoke": "require"}})";
    PlayMap(R"({"features": {"example_smoke": "allow"}})");
    assert(Accepts(1, kStockClient) && Accepts(1, kOldClient) && Accepts(1, kOurClient));

    // The same players come back on a map that requires something.
    PlayMap(required);
    assert(Connect(1, kStockClient).reason == kStockRefusal && Connect(1, kOldClient).reason == kOldRefusal);
    assert(Connect(1, "\\*cse\\x").reason == kStockRefusal);
    assert(Accepts(1, kOurClient) && Accepts(1, kProxy));
    assert(Accepts(1, kStockClient, "loopback") && !Connect(1, kStockClient, "127.0.0.1:27005").accepted);

    fake[1] = true;
    assert(Accepts(1, ""));
    fake[1] = false;
    // The slot's last player was a bot.
    entities[1].v.flags = FL_FAKECLIENT;
    assert(!Connect(1, kStockClient).accepted);
    entities[1].v.flags = 0;
}

// Bots and proxies can come before the plugins have chosen. A player cannot wait.
void TestFirstClientDecides() {
    LoadMap("de_test");
    WriteFeatureFile(R"({"features": {"example_smoke": "require"}})");
    ActivateMap();
    fake[2] = true;
    assert(Accepts(2, "") && Accepts(1, kProxy) && joinCommand(1).empty());
    fake[2] = false;
    assert(SetFeature("example_smoke", 2));
    assert(Accepts(1, kStockClient) && Allowed("example_smoke") && !SetFeature("example_smoke", 3));

    LoadMap("de_test");
    ActivateMap();
    assert(Policy() == PolicyCommandFor("1,!2") && !SetFeature("example_smoke", 1));
}

void TestConfigComesFirst() {
    LoadMap("de_test");
    WriteFeatureFile(R"({"features": {"example_smoke": "require"}})");
    onConfig = [] { assert(SetFeature("example_smoke", 1)); };
    StartMap();
    onConfig = nullptr;
    assert(Policy().empty());
}

void TestSinglePlayer() {
    globals.maxClients = 1;
    files::remove(featureFile);
    LoadMap("de_test", kFoggyMap);
    StartMap();
    assert(!files::exists(featureFile) && logged.empty());
    ExpectNothing();
    globals.maxClients = kMaxPlayers;
}

void TestFeatureList() {
    LoadMap("de_test");
    WriteFeatureFile(R"({"features": {"example_smoke": "require"}, "fog": {"show": "on"}})");
    serverCommands.at("cse_feature_list")();
    assert(console.find("first frame") != std::string::npos);
    assert(SetFeature("example_radar", 2));
    StartMap();
    console.clear();
    serverCommands.at("cse_feature_list")();
    assert(console.find("example_smoke: required, version 2 (from cse_features.json)\n") != std::string::npos);
    assert(console.find("example_radar: allowed, version 1 (from a plugin)\n") != std::string::npos);
    assert(console.find("Fog: on") != std::string::npos);
}

std::string HltvServerinfo(const std::string& added) {
    return std::string("fullserverinfo \"") + serverInfo + added + "\"\n";
}

void TestHltv() {
    const std::string text = R"({"features": {"example_smoke": "allow"}, "fog": {"show": "on"}})";
    PlayMap(text);
    const std::string added = "\\cse\\1,2\\csefog\\1 1 200 190 170 500 15 90 15 100";
    edict_t* proxy = &entities[2];
    proxy->v.flags = FL_PROXY;
    entities[1].v.flags = 0;
    CseClientEnter(&entities[1]);
    CseClientEnter(proxy);
    assert(TakeSent(2).empty()); // The engine would drop it.
    CseStartFrame();
    assert(TakeSent(2) == HltvServerinfo(added));
    CseStartFrame();
    assert(TakeSent(2).empty());

    // The engine has sent its own serverinfo again.
    std::strcpy(serverInfo, "\\*gamedir\\cstrike\\a\\2");
    CseStartFrame();
    assert(TakeSent(2) == HltvServerinfo(added));

    // It does that even when a key is set to the value it already has.
    serverinfoSent();
    CseStartFrame();
    assert(TakeSent(2) == HltvServerinfo(added));
    CseStartFrame();
    assert(TakeSent(2).empty());

    // Room for the policy only, and then for nothing. Each is reported once a map.
    std::strcpy(serverInfo, ("\\a\\" + std::string(180, 'x')).c_str());
    CseStartFrame();
    assert(TakeSent(2) == HltvServerinfo("\\cse\\1,2") && Logged("fog for HLTV"));
    std::strcpy(serverInfo, ("\\a\\" + std::string(210, 'x')).c_str());
    CseStartFrame();
    assert(TakeSent(2).empty() && Logged("features for HLTV"));
    logged.clear();
    std::strcpy(serverInfo, ("\\a\\" + std::string(180, 'y')).c_str());
    CseStartFrame();
    assert(TakeSent(2) == HltvServerinfo("\\cse\\1,2") && logged.empty());

    // After it has left, a player can take the slot.
    CseClientLeave(proxy);
    std::strcpy(serverInfo, kServerinfo);
    CseStartFrame();
    proxy->v.flags = 0;
    CseClientEnter(proxy);
    CseStartFrame();
    assert(TakeSent(1).empty() && TakeSent(2).empty());

    // The next map, on which the proxy has not entered yet. The engine would drop what it is sent before that.
    proxy->v.flags = FL_PROXY;
    CseClientEnter(proxy);
    PlayMap(text);
    std::strcpy(serverInfo, ("\\a\\" + std::string(180, 'x')).c_str());
    CseStartFrame();
    assert(TakeSent(2).empty() && logged.empty());
    CseClientEnter(proxy);
    CseStartFrame();
    assert(TakeSent(2) == HltvServerinfo("\\cse\\1,2") && Logged("fog for HLTV"));
    std::strcpy(serverInfo, kServerinfo);

    // A map without a policy.
    PlayMap("{}");
    CseStartFrame();
    CseClientEnter(proxy);
    CseStartFrame();
    assert(TakeSent(2).empty());
    proxy->v.flags = 0;
}

void TestFormsRequireClient() {
    PlayMap("{}");
    assert(Accepts(1, kStockClient));
    variables["cse_forms_require_client"] = "1";
    assert(Connect(1, kStockClient).reason.find("server forms") != std::string::npos);
    assert(Accepts(1, kOurClient) && Accepts(1, kOldClient) && Accepts(1, kProxy));

    // The features' text comes first, because an old client has forms.
    PlayMap(R"({"features": {"example_smoke": "require"}})");
    assert(Connect(1, kStockClient).reason == kStockRefusal && Connect(1, kOldClient).reason == kOldRefusal);
    variables["cse_forms_require_client"] = "0";
}

void TestClientLevel() {
    pluginErrors = 0;
    std::strcpy(infos[1], kStockClient);
    std::strcpy(infos[kMaxPlayers], kOurClient);
    assert(Level(1) == 0 && Level(kMaxPlayers) == 1);
    for (const int flag : {FL_FAKECLIENT, FL_PROXY}) {
        entities[kMaxPlayers].v.flags = flag;
        assert(Level(kMaxPlayers) == 0);
    }
    entities[kMaxPlayers].v.flags = 0;
    assert(pluginErrors == 0);
    assert(Level(0) == 0 && Level(kMaxPlayers + 1) == 0 && Level(-1) == 0 && pluginErrors == 3);
}

void TestUnload() {
    // A server that is shutting down has no entities.
    worldLoaded = false;
    assert(joinCommand(1).empty() && Level(1) == 0);
    worldLoaded = true;
    CseDetach();
    assert(joinCommand == nullptr);
}

std::string Format(const char* format, va_list arguments) {
    std::array<char, 1024> text;
    const int length = std::vsnprintf(text.data(), text.size(), format, arguments);
    assert(length >= 0 && static_cast<std::size_t>(length) < text.size());
    return text.data();
}
}

enginefuncs_t g_engfuncs = {EntityOfIndex, IndexOfEntity, FindEntity, RemoveEntity, InfoBuffer, KeyValue, AuthId,
                            ClientCommand, ServerCommand, ServerExecute, AddServerCommand, RegisterVariable,
                            VariableValue, CommandArgument, CommandArguments, RegisterUserMessage, BeginMessage,
                            EndMessage, WriteByte};
Globals* gpGlobals = &globals;
META_RES metaResult = MRES_UNSET;

int GET_USER_MSG_ID(int, const char* name, int* size) {
    if (size) {
        *size = -1;
    }
    const std::string message = name;
    return message == "InitHUD" ? kInitHudId : message == "Fog" && hasFogMessage ? kFogId : 0;
}

void GET_HOOK_TABLES(int, enginefuncs_t** engine, void*, void*) {
    *engine = &g_engfuncs;
}

int MF_AddNatives(const AMX_NATIVE_INFO* list) {
    for (; list->name; ++list) {
        natives[list->name] = list->func;
    }
    return 1;
}

char* MF_BuildPathname(const char* format, ...) {
    static std::string path;
    va_list arguments;
    va_start(arguments, format);
    path = (root / Format(format, arguments)).string();
    va_end(arguments);
    return path.data();
}

cell* MF_GetAmxAddr(AMX*, cell) {
    return pluginArray.data();
}

char* MF_GetAmxString(AMX*, cell address, int, int* length) {
    std::string& text = pluginTexts.at(static_cast<std::size_t>(address));
    *length = static_cast<int>(text.size());
    return text.data();
}

const char* MF_GetLocalInfo(const char* name, const char* fallback) {
    return std::string(name) == "amxx_configsdir" ? "configs" : fallback;
}

void MF_Log(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    // The forms and the HUD have no user message here.
    const std::string line = Format(format, arguments);
    va_end(arguments);
    if (line.find("Server forms") == std::string::npos) {
        logged += line + "\n";
    }
}

void MF_LogError(AMX*, int, const char*, ...) {
    ++pluginErrors;
}

void MF_PrintSrvConsole(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    console += Format(format, arguments);
    va_end(arguments);
}

int MF_IsPlayerIngame(int) {
    return 0;
}

int MF_IsPlayerBot(int) {
    return 0;
}

int MF_IsPlayerHLTV(int) {
    return 0;
}

edict_t* MF_GetPlayerEdict(int player) {
    return &entities[player];
}

int MF_RegisterForward(const char*, ...) {
    return 0;
}

int MF_ExecuteForward(int, ...) {
    return 0;
}

float amx_ctof(cell value) {
    float number;
    std::memcpy(&number, &value, sizeof(number));
    return number;
}

void RehldsHook(JoinCommand command, ServerinfoSent callback) {
    joinCommand = command;
    serverinfoSent = callback;
}

void RehldsUnhook() {
    joinCommand = nullptr;
    serverinfoSent = nullptr;
}

void Con_Printf(const char*, ...) {
    assert(false); // The info strings report a pair that they refuse.
}

// The rest of the module. These tests use no images.
bool cse::forms::ParseImage(AssetKind, std::string_view, Image&) {
    return false;
}

void StatsAttach() {}
void StatsServerActivate() {}
void StatsServerActivated() {}
void StatsServerDeactivate() {}
void StatsStartFrame() {}
void StatsClientEnter(edict_t*) {}
void StatsClientLeave(edict_t*) {}
void StatsCvarReply(const edict_t*, int, const char*, const char*) {}
void StatsMessageBegin(int, int, const float*, edict_t*) {}
void StatsMessageEnd() {}
void StatsWriteByte(int) {}
void StatsWriteShort(int) {}
void HudAttach() {}
void HudPluginsLoaded() {}
void HudPluginsUnloading() {}
void HudServerActivate() {}
void HudServerActivated() {}
void HudServerDeactivate() {}
void HudStartFrame() {}
void HudClientEnter(edict_t*) {}
void HudClientLeave(edict_t*) {}
bool HudClientCommand(edict_t*) { return false; }
void HudCvarReply(const edict_t*, int, const char*, const char*) {}
void HudMessageBegin(int, int, edict_t*) {}
void HudMessageEnd() {}
void HudWriteByte(int) {}
void HudWriteShort(int) {}
void HudWriteCoord(float) {}
void HudWriteString(const char*) {}

int main() {
    files::remove_all(root);
    files::create_directories(featureFile.parent_path());

    std::strcpy(serverInfo, kServerinfo);
    assert(CseCheckGame("cstrike") == AMXX_GAME_OK && CseCheckGame("valve") == AMXX_GAME_BAD);
    CseAttach();
    assert(joinCommand != nullptr);

    TestMistakeWithoutEarlierFile();
    TestMissingFile();
    TestUnwritableFolder();
    TestNotes();
    TestFile();
    TestOnlyOurClients();
    TestPluginFeatures();
    TestPluginFog();
    TestMapFog();
    TestRemovedMapFog();
    TestServerFog();
    TestGameWithoutFogMessage();
    TestUnevenFog();
    TestMistakeWithEarlierFile();
    TestRefusal();
    TestFirstClientDecides();
    TestConfigComesFirst();
    TestSinglePlayer();
    TestFeatureList();
    TestHltv();
    TestFormsRequireClient();
    TestClientLevel();
    TestUnload();

    files::remove_all(root);
    return 0;
}
