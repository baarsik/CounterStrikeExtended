#include "module_stand_in.h"

#include "conprint.h"
#include "cse_server_forms.h"
#include "info.h"

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>

namespace files = std::filesystem;

namespace stand_in {

const files::path root = "module_test_files_" CSE_TEST_NAME;
const files::path featureFile = root / "configs" / "cse_features.json";

edict_t entities[kMaxEntities];
int entityCount = kMaxPlayers + 1;
char infos[kMaxPlayers + 1][kInfoBytes];
char* const serverInfo = infos[0];
bool fake[kMaxPlayers + 1];
Globals globals{kMaxPlayers, 0.0f, "de_test"};
std::map<std::string, void (*)()> serverCommands;
std::map<std::string, std::string> variables;
cvar_t highestRate = {};
cvar_t lowestRate = {};
std::vector<std::string> pluginTexts;
std::vector<cell> pluginArray;
std::string logged;
std::string console;
int pluginErrors;
bool hasFogMessage = true;
bool worldLoaded = true;
JoinCommand joinCommand;
ServerinfoSent serverinfoSent;
PlayerDropped playerDropped;
std::function<void()> onConfig;
std::function<void(int player)> onPutInServer;
Registration registration;
std::vector<UserMessage> userMessages;
int reliableBytes[kMaxPlayers + 1];

namespace {

constexpr int kVariableSize = -1;

std::deque<std::string> texts; // Keeps the strings of the map.
std::map<std::string, AMX_NATIVE> natives;
std::string sent[kMaxPlayers + 1]; // Commands that the module has queued for each player.
std::vector<std::string> commandArguments;
bool inGame[kMaxPlayers + 1]; // What AMXX says.
bool inEngine[kMaxPlayers + 1]; // Whether the engine takes user messages for the player.
bool registered = false;
bool messageOpen = false;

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

cvar_t* FindVariable(const char* name) {
    if (std::strcmp(name, "sv_maxrate") == 0) {
        return &highestRate;
    }
    assert(std::strcmp(name, "sv_minrate") == 0);
    return &lowestRate;
}

const char* CommandArgument(int index) {
    const auto position = static_cast<std::size_t>(index);
    return position < commandArguments.size() ? commandArguments[position].c_str() : "";
}

int CommandArguments() {
    return static_cast<int>(commandArguments.size());
}

// The forms get no number, so that only the messages under test appear.
int RegisterUserMessage(const char* name, int size) {
    registration.names.push_back(name);
    if (std::string(name) != cse::messages::kUserMessage) {
        return 0;
    }
    assert(size == kVariableSize);
    ++registration.calls;
    registered = registration.numberFree;
    return registered ? kMessagesId : 0;
}

void StartMessage(int destination, int type, edict_t* player, bool throughMetamod) {
    // The engine ends the server for a message inside another one and for the number 0.
    assert(!messageOpen && type != 0 && destination == MSG_ONE);
    messageOpen = true;
    userMessages.push_back({type, player, {}, throughMetamod});
}

void BeginMessage(int destination, int type, const float*, edict_t* player) {
    StartMessage(destination, type, player, false);
}

void BeginHookedMessage(int destination, int type, const float*, edict_t* player) {
    StartMessage(destination, type, player, true);
}

void EndMessage() {
    assert(messageOpen);
    messageOpen = false;
    const UserMessage& message = userMessages.back();
    const auto size = message.bytes.size();
    assert(size <= cse::messages::kMaxPartBytes); // More ends the server.
    const int player = IndexOfEntity(message.player);
    if (message.type == kMessagesId) {
        assert(inEngine[player]); // The engine would drop it.
    }
    reliableBytes[player] += static_cast<int>(size + cse::messages::kEngineHeaderBytes);
}

void WriteByte(int value) {
    assert(messageOpen && value >= 0 && value <= UINT8_MAX);
    userMessages.back().bytes.push_back(value);
}

const char* Keep(const char* value) {
    return texts.emplace_back(value).c_str();
}

void ReadVector(const char* value, float (&target)[3]) {
    assert(std::sscanf(value, "%f %f %f", &target[0], &target[1], &target[2]) == 3);
}

std::string Format(const char* format, va_list arguments) {
    std::array<char, 1024> text;
    const int length = std::vsnprintf(text.data(), text.size(), format, arguments);
    assert(length >= 0 && static_cast<std::size_t>(length) < text.size());
    return text.data();
}

} // namespace

void RemoveEntity(edict_t* entity) {
    assert(!entity->free);
    *entity = {};
    entity->free = 1;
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

void LoadMap(const char* name, const std::vector<MapEntity>& map) {
    CseServerDeactivate();
    std::fill(std::begin(inGame), std::end(inGame), false);
    std::fill(std::begin(inEngine), std::end(inEngine), false);
    std::fill(std::begin(reliableBytes), std::end(reliableBytes), 0);
    globals.time = 0.0f;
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
    g_engfuncs.pfnRegUserMsg(kGameMessage, kVariableSize);
    g_engfuncs.pfnRegUserMsg(kPluginMessage, kVariableSize); // In plugin_init.
    CseServerActivated(entities, entityCount, kMaxPlayers);
}

void StartMap() {
    ActivateMap();
    CseStartFrame();
}

void WriteFeatureFile(const std::string& text) {
    std::ofstream(featureFile, std::ios::binary) << text;
}

void PlayMap(const std::string& text, const std::vector<MapEntity>& map, const char* name) {
    LoadMap(name, map);
    WriteFeatureFile(text);
    StartMap();
}

// Players.

Answer Connect(int player, const char* info, const char* address) {
    std::strcpy(infos[player], info);
    std::array<char, 128> reason{};
    const bool accepted = CseClientConnect(&entities[player], "name", address, reason.data()) != FALSE;
    assert(accepted == (metaResult != MRES_SUPERCEDE));
    return {accepted, reason.data()};
}

bool Accepts(int player, const char* info, const char* address) {
    const Answer answer = Connect(player, info, address);
    assert(answer.accepted == answer.reason.empty());
    return answer.accepted;
}

bool Command(int player, std::vector<std::string> arguments) {
    commandArguments = std::move(arguments);
    metaResult = MRES_UNSET;
    CseClientCommand(&entities[player]);
    assert(metaResult == MRES_IGNORED || metaResult == MRES_SUPERCEDE);
    return metaResult == MRES_SUPERCEDE;
}

// AMXX hears of it before the module does, and the engine counts the player in only afterwards.
void PutInServer(int player) {
    inGame[player] = true;
    if (onPutInServer) {
        onPutInServer(player);
    }
    CseClientEnter(&entities[player]);
    inEngine[player] = true;
}

void Disconnect(int player) {
    if (inEngine[player]) {
        CseClientLeave(&entities[player]);
    }
    inGame[player] = false;
    inEngine[player] = false;
    reliableBytes[player] = 0;
    playerDropped(player);
}

std::string TakeSent(int player) {
    std::string commands;
    commands.swap(sent[player]);
    return commands;
}

cell Call(const char* name, std::vector<cell> arguments) {
    arguments.insert(arguments.begin(), static_cast<cell>(arguments.size() * sizeof(cell)));
    return natives.at(name)(nullptr, arguments.data());
}

bool Logged(const char* text) {
    return logged.find(text) != std::string::npos;
}

void Open() {
    files::remove_all(root);
    files::create_directories(featureFile.parent_path());
    std::strcpy(serverInfo, kServerinfo);
    CseAttach();
    assert(joinCommand != nullptr);
}

void Close() {
    files::remove_all(root);
}

} // namespace stand_in

using namespace stand_in;

enginefuncs_t g_engfuncs = {EntityOfIndex, IndexOfEntity, FindEntity, RemoveEntity, InfoBuffer, KeyValue, AuthId,
                            ClientCommand, ServerCommand, ServerExecute, AddServerCommand, RegisterVariable,
                            VariableValue, FindVariable, CommandArgument, CommandArguments, RegisterUserMessage,
                            BeginMessage, EndMessage, WriteByte};
Globals* gpGlobals = &globals;
META_RES metaResult = MRES_UNSET;
META_RES metaStatus = MRES_UNSET;
int metaEngineResult = 0;

int GET_USER_MSG_ID(int, const char* name, int* size) {
    if (std::string(name) == cse::messages::kUserMessage) {
        *size = registration.existingSize.value_or(kVariableSize);
        return registration.existingSize || registered ? kMessagesId : 0;
    }
    if (size) {
        *size = -1;
    }
    const std::string message = name;
    return message == "InitHUD" ? kInitHudId : message == "Fog" && hasFogMessage ? kFogId : 0;
}

void GET_HOOK_TABLES(int, enginefuncs_t** engine, void*, void*) {
    static enginefuncs_t hooked = g_engfuncs;
    hooked.pfnMessageBegin = BeginHookedMessage;
    *engine = &hooked;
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
    // The forms have no user message here.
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

int MF_IsPlayerIngame(int player) {
    return inGame[player];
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

void RehldsHook(JoinCommand command, ServerinfoSent callback, PlayerDropped dropped) {
    joinCommand = command;
    serverinfoSent = callback;
    playerDropped = dropped;
}

std::optional<int> RehldsReliableBytes(int player) {
    return inEngine[player] ? std::optional<int>(reliableBytes[player]) : std::nullopt;
}

void RehldsUnhook() {
    joinCommand = nullptr;
    serverinfoSent = nullptr;
    playerDropped = nullptr;
}

void Con_Printf(const char*, ...) {
    assert(false); // The info strings report a pair that they refuse.
}

// The rest of the module. These tests use no images.
bool cse::forms::ParseImage(AssetKind, std::string_view, Image&) {
    return false;
}

void StatsAttach() {}
void StatsServerActivate() {
    g_engfuncs.pfnRegUserMsg(kStatsMessage, kVariableSize);
}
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
void HudServerActivate() {
    g_engfuncs.pfnRegUserMsg(kHudMessage, kVariableSize);
}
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
