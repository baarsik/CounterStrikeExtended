#include "server_stand_in.h"

#include "cmd.h"
#include "conprint.h"
#include "cse_server_policy.h"
#include "cvar.h"
#include "engine_edict.h"
#include "enginecallbacks.h"
#include "gl_model.h"
#include "hashpak.h"
#include "host.h"
#include "info.h"
#include "net.h"
#include "progs.h"
#include "protocol.h"
#include "server_static.h"
#include "sys.h"
#include "unicode_strtools.h"
#include "usermsg.h"
// src/public has a FileSystem.h.
#include "../../../src/engine/filesystem.h"

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>

#if !defined(_WIN32)
#define _snprintf snprintf
#endif

// The parts of the engine that the production functions share.
server_t sv;
server_static_t svs;
client_t* host_client;
DLL_FUNCTIONS gEntityInterface;
globalvars_t gGlobalVariables;
char* pr_strings;
char com_token[COM_TOKEN_SIZE];
qboolean com_ignorecolons;
static qboolean s_com_token_unget;
char com_gamedir[GAME_DIRECTORY_BYTES];
int g_bIsCStrike;
int g_bIsCZero;
int g_bIsTFC;
int g_bIsCZeroRitual;
int g_bIsTerrorStrike;
int g_bIsHL1;
int g_bCS_CZ_Flags_Initialized;
double realtime = 100.0;
double host_frametime;
cmd_source_t cmd_source = src_client;
UserMsg* sv_gpUserMsgs;
UserMsg* sv_gpNewUserMsgs;
cvar_t deathmatch = {const_cast<char*>("deathmatch"), const_cast<char*>("1"), 0, 1.0f, nullptr};
cvar_t sv_allow_shaders = {const_cast<char*>("sv_allow_shaders"), const_cast<char*>("1"), 0, 1.0f, nullptr};
cvar_t sv_allow_autoaim = {const_cast<char*>("sv_allow_autoaim"), const_cast<char*>("0"), 0, 0.0f, nullptr};

void Steam_Activate();
void SV_CreateGenericResources();
void SV_Physics();
void SV_CreateBaseline();
void SV_CreateResourceList();
int SV_TransferConsistencyInfo();
void SV_SendServerinfo(sizebuf_t* message, client_t* client);
void SV_SendUserReg(sizebuf_t* message);
void SV_FullClientUpdate(client_t* client, sizebuf_t* message);
void SV_DropClient(client_t* client, qboolean crash, const char* format, ...);
void ContinueLoadingProgressBar(const char* name, int step, float progress);

#include "server_constants.inc"
#include "server_functions.inc"

namespace stand_in {
namespace {
constexpr int kMaxSlots = 4;
constexpr int kMaxEntities = 64;
constexpr double kMapSeconds = 1.0;

std::array<edict_t, kMaxEntities> edicts;
std::array<client_t, kMaxSlots> clients;
std::array<char, 4> emptyStrings;
// Addresses stay the same.
std::deque<std::string> strings;
std::map<const edict_t*, float> densities;
// The entities that the game library finds by their class. It fills this table in ServerActivate, and entities that the
// engine creates later are not added.
std::set<const edict_t*> findable;
std::map<std::string, xcommand_t> commands;
model_t world;
std::string entityText;
Game current;
int frames = 0;
Join join;

struct DiskFile {
    std::string name;
    std::string data;
    bool forWriting;
};

const char* Classname(const edict_t& entity) {
    return CseStringAddress(pr_strings, entity.v.classname);
}

std::string Text(const char* format, va_list values) {
    std::array<char, 8192> text;
    std::vsnprintf(text.data(), text.size(), format, values);
    return text.data();
}

void KeyValue(edict_t* entity, KeyValueData* data) {
    const std::string key = data->szKeyName;
    data->fHandled = 1;
    if (std::string(Classname(*entity)) == "env_fog" && key == "density") {
        const auto density = static_cast<float>(std::atof(data->szValue));
        densities[entity] = density < 0.0f || density > 0.01f ? 0.0f : density;
    } else if (key == "rendercolor") {
        std::sscanf(data->szValue, "%f %f %f", &entity->v.rendercolor[0], &entity->v.rendercolor[1],
                    &entity->v.rendercolor[2]);
    } else if (key == "origin") {
        std::sscanf(data->szValue, "%f %f %f", &entity->v.origin[0], &entity->v.origin[1], &entity->v.origin[2]);
    } else {
        data->fHandled = 0;
    }
}

qboolean ClientConnect(edict_t*, const char*, const char*, char* reason) {
    ++join.gameChecks;
    if (!current.acceptsPlayers) {
        std::strcpy(reason, "refused by the game");
    }
    return current.acceptsPlayers;
}

void ServerActivate(edict_t* allEntities, int count, int slots) {
    findable.clear();
    for (int index = slots; index < count; ++index) {
        if (!allEntities[index].free) {
            findable.insert(&allEntities[index]);
        }
    }
}

void LoadEntities(const std::vector<MapEntity>& mapEntities) {
    constexpr int kNotInDeathmatch = 0x800;
    for (const MapEntity& description : mapEntities) {
        entityText += "{\n\"classname\" \"" + description.classname + "\"\n";
        edict_t* const entity = CreateNamedEntity(AllocEngineString(description.classname.c_str()));
        assert(entity != nullptr);
        for (const auto& [key, value] : description.keys) {
            entityText += "\"" + key + "\" \"" + value + "\"\n";
            KeyValueData data = {const_cast<char*>(Classname(*entity)), const_cast<char*>(key.c_str()),
                                 const_cast<char*>(value.c_str()), 0};
            KeyValue(entity, &data);
            if (key == "spawnflags" && (std::atoi(value.c_str()) & kNotInDeathmatch) != 0 && deathmatch.value != 0.0f) {
                ED_Free(entity);
            }
        }
        entityText += "}\n";
    }
}
}

Disk disk;
std::string console;
bool decidedBeforeFrames = false;

void StartMap(const char* name, const std::vector<MapEntity>& mapEntities, const Game& game) {
    current = game;
    std::strcpy(com_gamedir, game.folder.c_str());
    g_bCS_CZ_Flags_Initialized = g_bIsCStrike = g_bIsCZero = g_bIsHL1 = 0;
    std::memset(static_cast<void*>(&sv), 0, sizeof(sv));
    SV_ClearCsePolicy();
    console.clear();
    strings.clear();
    densities.clear();
    findable.clear();
    std::memset(static_cast<void*>(edicts.data()), 0, sizeof(edicts));
    pr_strings = emptyStrings.data();

    svs.clients = clients.data();
    svs.maxclients = game.slots;
    std::strcpy(sv.name, name);
    sv.time = kMapSeconds;
    sv.edicts = edicts.data();
    sv.num_edicts = game.slots + 1;
    sv.max_edicts = kMaxEntities;
    entityText = "{\n\"classname\" \"worldspawn\"\n\"message\" \"A \\ map: with, odd {text}\"\n}\n";
    sv.worldmodel = &world;
    gEntityInterface.pfnKeyValue = KeyValue;
    gEntityInterface.pfnSpawn = [](edict_t*) { return 0; };
    gEntityInterface.pfnServerActivate = ServerActivate;
    gEntityInterface.pfnClientConnect = ClientConnect;
    gEntityInterface.pfnClientDisconnect = [](edict_t*) {};
    LoadEntities(mapEntities);
    world.entities = entityText.data();
    sv.max_edicts = sv.num_edicts + game.room;

    // What SV_InactivateClients does.
    for (client_t& client : clients) {
        client.active = client.spawned = client.fully_connected = 0;
        client.hasusrmsgs = client.m_bSentNewResponse = 0;
    }
    frames = 0;
    decidedBeforeFrames = false;
    SV_ActivateServer(1);
}

std::optional<GameFog> FogOfGame() {
    for (int index = 0; index < sv.num_edicts; ++index) {
        const edict_t& entity = edicts[index];
        if (findable.count(&entity) != 0 && std::strcmp(Classname(entity), "env_fog") == 0) {
            const float* color = entity.v.rendercolor;
            return GameFog{{static_cast<int>(color[0]), static_cast<int>(color[1]), static_cast<int>(color[2])},
                           densities[&entity]};
        }
    }
    return std::nullopt;
}

int CountEntities(const std::string& classname) {
    return static_cast<int>(std::count_if(edicts.begin(), edicts.begin() + sv.num_edicts, [&](const edict_t& entity) {
        return !entity.free && Classname(entity) == classname;
    }));
}

Join SendNew(int slot) {
    join = {};
    host_client = &clients[slot];
    SV_New_f();
    return join;
}

Join Connect(int slot, const std::string& userinfo, From from) {
    client_t& client = clients[slot];
    std::memset(static_cast<void*>(&client), 0, sizeof(client));
    client.connected = 1;
    client.edict = &edicts[slot + 1];
    std::strcpy(client.userinfo, userinfo.c_str());
    client.netchan.remote_address.type = from == From::Host ? NA_LOOPBACK : NA_IP;
    client.fakeclient = from == From::Bot;
    // As SV_ExtractFromUserinfo does.
    client.proxy = std::atoi(Info_ValueForKey(client.userinfo, "*hltv")) == 1;
    return SendNew(slot);
}

void RunCommand(const std::string& name) {
    commands.at(name)();
}
}

using stand_in::DiskFile;

// Memory of the engine and the game library.
string_t AllocEngineString(const char* text) {
    stand_in::strings.emplace_back(text);
    return CseStringOffset(pr_strings, stand_in::strings.back().c_str());
}

edict_t* CreateNamedEntity(string_t classname) {
    // The engine ends the process here.
    const bool hasFree = std::any_of(sv.edicts, sv.edicts + sv.num_edicts,
                                     [](const edict_t& entity) { return entity.free != 0; });
    assert(hasFree || sv.num_edicts < sv.max_edicts);
    if (!stand_in::current.hasFogClass && std::strcmp(CseStringAddress(pr_strings, classname), "env_fog") == 0) {
        return nullptr;
    }
    edict_t* entity = std::find_if(sv.edicts + svs.maxclients + 1, sv.edicts + sv.num_edicts,
                                   [](const edict_t& candidate) { return candidate.free != 0; });
    if (entity == sv.edicts + sv.num_edicts) {
        ++sv.num_edicts;
    }
    std::memset(static_cast<void*>(entity), 0, sizeof(*entity));
    entity->v.classname = classname;
    return entity;
}

void ED_Free(edict_t* entity) {
    assert(!entity->free);
    entity->free = 1;
    entity->freetime = static_cast<float>(sv.time);
    stand_in::densities.erase(entity);
    stand_in::findable.erase(entity);
}

// The disk.
FileHandle_t FS_OpenPathID(const char* name, const char* options, const char* pathID) {
    auto& disk = stand_in::disk;
    auto& folder = std::string(pathID) == "GAMECONFIG" ? disk.game : disk.downloads;
    if (options[0] == 'w') {
        if (!disk.writable) {
            return nullptr;
        }
        folder[name].clear();
        return new DiskFile{name, {}, true};
    }
    const auto file = folder.find(name);
    if (file == folder.end() || disk.unreadable.count(name) != 0) {
        return nullptr;
    }
    return new DiskFile{name, file->second, false};
}

unsigned int FS_Size(FileHandle_t file) {
    return static_cast<unsigned int>(static_cast<DiskFile*>(file)->data.size());
}

int FS_Read(void* output, int size, int count, FileHandle_t file) {
    assert(count == 1);
    const std::string& data = static_cast<DiskFile*>(file)->data;
    const std::size_t bytes = std::min(data.size(), static_cast<std::size_t>(size));
    std::memcpy(output, data.data(), bytes);
    return static_cast<int>(bytes);
}

int FS_Write(const void* input, int size, int count, FileHandle_t file) {
    assert(count == 1 && static_cast<DiskFile*>(file)->forWriting);
    const std::size_t bytes = std::min(stand_in::disk.freeBytes, static_cast<std::size_t>(size));
    stand_in::disk.game[static_cast<DiskFile*>(file)->name].append(static_cast<const char*>(input), bytes);
    return size;
}

void FS_Close(FileHandle_t file) {
    delete static_cast<DiskFile*>(file);
}

void FS_Rename(const char* originalName, const char* newName) {
    auto& game = stand_in::disk.game;
    if (stand_in::disk.canRename && game.count(originalName) != 0) {
        game[newName] = game[originalName];
        game.erase(originalName);
    }
}

void FS_RemoveFile(const char* name, const char* pathID) {
    assert(std::string(pathID) == "GAMECONFIG");
    stand_in::disk.game.erase(name);
}

const char* FS_FindFirst(const char* pattern, FileFindHandle_t* handle, const char* pathID) {
    auto& folder = std::string(pathID) == "GAMECONFIG" ? stand_in::disk.game : stand_in::disk.downloads;
    const auto file = folder.find(pattern);
    if (file == folder.end()) {
        return nullptr;
    }
    *handle = 0;
    return file->first.c_str();
}

void FS_FindClose(FileFindHandle_t handle) {
    assert(handle == 0);
}

// The console.
void Cmd_AddCommand(char* name, xcommand_t function) {
    stand_in::commands[name] = function;
}

void Con_Printf(const char* format, ...) {
    va_list values;
    va_start(values, format);
    stand_in::console += stand_in::Text(format, values);
    va_end(values);
}

void Con_DPrintf(const char*, ...) {}
void Log_Printf(const char*, ...) {}
void Cvar_Set(const char*, const char*) {}

char* va(const char* format, ...) {
    static std::string text;
    va_list values;
    va_start(values, format);
    text = stand_in::Text(format, values);
    va_end(values);
    return text.data();
}

// Messages.
void SZ_Clear(sizebuf_t* buffer) {
    buffer->cursize = 0;
}

void MSG_WriteByte(sizebuf_t* buffer, int value) {
    if (buffer->data != nullptr) {
        assert(buffer->cursize < buffer->maxsize);
        buffer->data[buffer->cursize++] = static_cast<byte>(value);
    }
}

void MSG_WriteString(sizebuf_t* buffer, const char* text) {
    for (const char* letter = text; *letter != '\0'; ++letter) {
        MSG_WriteByte(buffer, *letter);
    }
    MSG_WriteByte(buffer, 0);
}

void Netchan_Clear(netchan_t*) {}
void Netchan_Transmit(netchan_t*, int, byte*) {}
void Netchan_FragSend(netchan_t*) {}

void Netchan_CreateFragments(qboolean, netchan_t*, sizebuf_t* message) {
    stand_in::join.data.append(reinterpret_cast<const char*>(message->data),
                               static_cast<std::size_t>(message->cursize));
}

char* NET_AdrToString(netadr_t) {
    static char address[] = "192.0.2.1:27005";
    return address;
}

void SV_SendServerinfo(sizebuf_t* message, client_t* client) {
    MSG_WriteByte(message, svc_serverinfo);
    client->spawned = 0;
    client->connected = 1;
}

void SV_SendUserReg(sizebuf_t*) {}
void SV_FullClientUpdate(client_t*, sizebuf_t*) {}

void SV_DropClient(client_t* client, qboolean, const char* format, ...) {
    va_list values;
    va_start(values, format);
    stand_in::join.refusal = stand_in::Text(format, values);
    va_end(values);
    client->connected = 0;
    client->edict = nullptr;
}

// The other steps of SV_ActivateServer.
void Steam_Activate() {}
void SV_CreateGenericResources() {}
void SV_CreateBaseline() {}
void SV_CreateResourceList() {}
int SV_TransferConsistencyInfo() {
    return 0;
}
void HPAK_FlushHostQueue() {}
void ContinueLoadingProgressBar(const char*, int, float) {}

void SV_Physics() {
    if (stand_in::frames++ == 0) {
        stand_in::decidedBeforeFrames = !SV_CsePolicyCommand("\\*cse\\1").empty();
    }
}

// The entity texts of the tests have only ASCII letters.
qboolean V_UTF8ToUChar32(const char* text, uchar32* character) {
    *character = static_cast<unsigned char>(*text);
    return 0;
}

const char* Q_UnicodeAdvance(const char* text, int count) {
    return text + count;
}
