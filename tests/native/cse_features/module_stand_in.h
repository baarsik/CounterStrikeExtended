// A stand-in for the engine, Metamod, AMXX and ReHLDS around the production module.cpp, features, messages and forms.
#pragma once

#include "cse_messages.h"
#include "feature_hooks.h"
#include "rehlds/rehlds.h"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace stand_in {

constexpr int kMaxPlayers = 32;
constexpr int kMaxEntities = 48;
constexpr int kInfoBytes = 256; // As on the stock server.
constexpr int kInitHudId = 100;
constexpr int kFogId = 101;
constexpr int kMessagesId = 102;
// What the stand-ins of the extended stats and the server HUD register, and then the game and a plugin.
constexpr char kStatsMessage[] = "Stats";
constexpr char kHudMessage[] = "Hud";
constexpr char kGameMessage[] = "HealthInfo";
constexpr char kPluginMessage[] = "PluginMessage";
constexpr char kRemoteAddress[] = "192.0.2.1:27005";
constexpr char kServerinfo[] = "\\*gamedir\\cstrike";
constexpr char kOurClient[] = "\\name\\ours\\*cse\\1\\rate\\30000";
constexpr char kOldClient[] = "\\name\\old\\*cseforms\\2";
constexpr char kStockClient[] = "\\name\\stock";
constexpr char kProxy[] = "\\name\\tv\\*hltv\\1";

extern const std::filesystem::path root;
extern const std::filesystem::path featureFile;

extern edict_t entities[kMaxEntities];
extern int entityCount;
extern char infos[kMaxPlayers + 1][kInfoBytes];
extern char* const serverInfo;
extern bool fake[kMaxPlayers + 1];
extern Globals globals;
extern std::map<std::string, void (*)()> serverCommands;
extern std::map<std::string, std::string> variables;
// The server's limits for the rate of a player. 0 is no limit.
extern cvar_t highestRate;
extern cvar_t lowestRate;
extern std::vector<std::string> pluginTexts; // The text arguments of the current call.
extern std::vector<cell> pluginArray;
extern std::string logged;
extern std::string console;
extern int pluginErrors;
extern bool hasFogMessage;
extern bool worldLoaded;
extern JoinCommand joinCommand;
extern ServerinfoSent serverinfoSent;
extern PlayerDropped playerDropped;
extern std::function<void()> onConfig;
// Runs while a player enters, as the plugins' client_putinserver does.
extern std::function<void(int player)> onPutInServer;

// How the engine answers when CseExt is looked up and registered.
struct Registration {
    // The size with which somebody else has registered it.
    std::optional<int> existingSize;
    bool numberFree = true;
    int calls = 0;
    // Every message that the module has tried to register, in order.
    std::vector<std::string> names;
};
extern Registration registration;

struct UserMessage {
    int type;
    edict_t* player;
    std::vector<int> bytes;
    bool throughMetamod;
};
extern std::vector<UserMessage> userMessages;

// The bytes in each player's reliable buffer. Every user message adds to it.
extern int reliableBytes[kMaxPlayers + 1];

struct MapEntity {
    const char* name;
    std::vector<std::pair<const char*, const char*>> keys;
};

void LoadEntity(edict_t* entity, const MapEntity& source);
edict_t* AddEntity(const MapEntity& source);
void RemoveEntity(edict_t* entity);

// Ends the last map. Plugins can then choose for the next one, as in plugin_precache.
void LoadMap(const char* name, const std::vector<MapEntity>& map = {});
void ActivateMap();
void StartMap();
void WriteFeatureFile(const std::string& text);
// Plays one map with this file.
void PlayMap(const std::string& text, const std::vector<MapEntity>& map = {}, const char* name = "de_test");

struct Answer {
    bool accepted;
    std::string reason;
};
Answer Connect(int player, const char* info, const char* address = kRemoteAddress);
bool Accepts(int player, const char* info, const char* address = kRemoteAddress);
// Returns whether the module keeps the command from the game.
bool Command(int player, std::vector<std::string> arguments);
void PutInServer(int player);
void Disconnect(int player);

// Returns the commands that the module has queued for a player since the last call.
std::string TakeSent(int player);

// The first argument is the one after the number of arguments.
cell Call(const char* name, std::vector<cell> arguments);
bool Logged(const char* text);

void Open();
void Close();

} // namespace stand_in
