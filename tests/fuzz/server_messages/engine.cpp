// Stand-ins for the network, files, Steam, movement and game library around the message handlers of the server.
#include "cse_assert.h"
#include "cse_features.h"
#include "cse_server_policy.h"
#include "logo.h"
#include "server_state.h"

#include <algorithm>
#include <array>
#include <cfenv>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

using stand_in::Read;
using stand_in::ReadText;

namespace {
constexpr int FormattedTextBytes = 4096;
constexpr int EntityCount = 48;
constexpr int FirstOtherEntity = MAX_CLIENTS + 1;
constexpr int FirstUserMessage = 64;
constexpr int CounterStrikeApp = 10;
constexpr float RoomSize = 1024.0f;

edict_t serverEntities[EntityCount];
entity_state_t baselines[EntityCount];
client_t clients[MAX_CLIENTS];
UserMsg userMessages[2];
std::vector<byte> uploadedLogo;
byte uploadedHash[MD5_DIGEST_BYTES];
model_t worldModel;
model_t brushModel;
model_t studioModel;
char gameStrings[] = "\0func_wall\0player";
byte allVisible[MAX_MAP_LEAFS / CHAR_BIT];
byte signonData[SERVER_SIGNON_SIZE];
byte reliableData[SERVER_DATAGRAM_SIZE];
byte datagramData[SERVER_DATAGRAM_SIZE];
byte spectatorData[SERVER_DATAGRAM_SIZE];

void SetModel(model_t& model, const char* name, modtype_t type) {
    std::memset(&model, 0, sizeof(model));
    std::strncpy(model.name, name, sizeof(model.name) - 1);
    model.type = type;
}

void SetBuffer(sizebuf_t& buffer, const char* name, byte* data, int size) {
    buffer.buffername = name;
    buffer.data = data;
    buffer.maxsize = size;
    buffer.cursize = 0;
    buffer.flags = 0;
}
}

// State that the engine owns.
server_t sv;
server_static_t svs;
client_static_t cls;
client_state_t cl;
client_t* host_client;
UserMsg* sv_gpUserMsgs;
UserMsg* sv_gpNewUserMsgs;
sizebuf_t net_message;
netadr_t net_local_adr;
globalvars_t gGlobalVariables;
DLL_FUNCTIONS gEntityInterface;
NEW_DLL_FUNCTIONS gNewDLLFunctions;
playermove_t* pmove = &g_svmove;
playermove_t g_svmove;
movevars_t movevars;
areanode_t sv_areanodes[1];
char* pr_strings = gameStrings;
keydest_t key_dest;
double realtime;
double host_frametime;
int SV_UPDATE_BACKUP = stand_in::UpdateBackup;
int SV_UPDATE_MASK = stand_in::UpdateBackup - 1;
int net_drop;
int g_groupop;
int sv_lastnum;
qboolean noip;
redirect_t sv_redirected;
netadr_t sv_redirectto;
vec3_t r_origin;
vec3_t player_mins[4] = {{-16, -16, -36}, {-16, -16, -18}};
vec3_t player_maxs[4] = {{16, 16, 36}, {16, 16, 18}};
qboolean g_bIsDedicatedServer = TRUE;
int g_bIsCStrike = 1;
int g_bIsCZero;
int g_bIsTFC;
modinfo_t gmodinfo;
qboolean gfExtendedError;
char gszDisconnectReason[256];
char gszExtendedDisconnectReason[256];
qboolean host_initialized;
cvar_t cl_name = {"name", "unnamed"};

static extra_baselines_s g_sv_instance_baselines;
deltacallback_t g_svdeltacallback;

cvar_t clockwindow = {"clockwindow", "0.5"};
cvar_t coop = {"coop", "0"};
cvar_t deathmatch = {"deathmatch", "1"};
cvar_t developer = {"developer", "0"};
cvar_t host_limitlocal = {"host_limitlocal", "0"};
cvar_t pausable = {"pausable", "1"};
cvar_t r_decals = {"r_decals", "300"};
cvar_t sv_gravity = {"sv_gravity", "800"};
cvar_t sv_friction = {"sv_friction", "4"};
cvar_t sv_stopspeed = {"sv_stopspeed", "75"};
cvar_t sv_stepsize = {"sv_stepsize", "18"};
cvar_t sv_bounce = {"sv_bounce", "1"};
cvar_t sv_airaccelerate = {"sv_airaccelerate", "10"};
cvar_t sv_wateraccelerate = {"sv_wateraccelerate", "10"};
cvar_t sv_waterfriction = {"sv_waterfriction", "1"};
cvar_t sv_zmax = {"sv_zmax", "4096"};
cvar_t sv_wateramp = {"sv_wateramp", "0"};
cvar_t sv_skyname = {"sv_skyname", "desert"};
cvar_t sv_maxvelocity = {"sv_maxvelocity", "2000"};
cvar_t sv_spectatormaxspeed = {"sv_spectatormaxspeed", "500"};
extern cvar_t mp_consistency;
extern cvar_t sv_voiceenable;
extern cvar_t sv_unlag;
extern cvar_t sv_maxunlag;
extern cvar_t sv_unlagsamples;
extern cvar_t sv_maxspeed;
extern cvar_t sv_footsteps;
extern cvar_t sv_accelerate;
extern cvar_t sv_edgefriction;
extern cvar_t sv_rollangle;
extern cvar_t sv_rollspeed;

// Host and console. No player may be able to stop the server, so these end the program.
[[noreturn]] void Sys_Error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stderr, format, arguments);
    va_end(arguments);
    std::abort();
}

[[noreturn]] void Host_Error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stderr, format, arguments);
    va_end(arguments);
    std::abort();
}

static void ReadFormatted(const char* format, va_list arguments) {
    char text[FormattedTextBytes];
    std::vsnprintf(text, sizeof(text), format, arguments);
    ReadText(text);
}

#define CSE_READ_FORMATTED() \
    va_list arguments; \
    va_start(arguments, format); \
    ReadFormatted(format, arguments); \
    va_end(arguments)

void Con_Printf(const char* format, ...) {
    CSE_READ_FORMATTED();
}

void Con_DPrintf(const char* format, ...) {
    CSE_READ_FORMATTED();
}

void Sys_Printf(char* format, ...) {
    CSE_READ_FORMATTED();
}

void Log_Printf(const char* format, ...) {
    CSE_READ_FORMATTED();
}

qboolean Host_IsServerActive() {
    return sv.active;
}

qboolean Host_IsSinglePlayerGame() {
    return svs.maxclients == 1;
}

int build_number() {
    return 1;
}

int GetGameAppID() {
    return CounterStrikeApp;
}

void SetCStrikeFlags() {}

// The functions that a client library may watch. The server has none.
static cl_enginefunc_dst_t MakeEngineObservers() {
    cl_enginefunc_dst_t observers = {};
    observers.Cmd_Argc = [] {};
    observers.Cmd_Argv = [](int*) {};
    observers.COM_LoadFile = [](char**, int*, int**) {};
    observers.COM_FreeFile = [](void**) {};
    return observers;
}

cl_enginefunc_dst_t g_engdstAddrs = MakeEngineObservers();

// Variables.
cvar_t* cvar_vars;

float Cvar_VariableValue(const char*) {
    return 0.0f;
}

const char* Cvar_VariableString(const char*) {
    return "";
}

cvar_t* Cvar_FindVar(const char*) {
    return nullptr;
}

void Cvar_Set(const char* name, const char* value) {
    ReadText(name);
    ReadText(value);
}

void Cvar_SetValue(char*, float) {}
void Cvar_RegisterVariable(cvar_t*) {}

void Cvar_DirectSet(cvar_t* variable, const char* value) {
    variable->value = static_cast<float>(std::atof(value));
}

qboolean Cvar_CommandWithPrivilegeCheck(qboolean) {
    return FALSE;
}

// Memory and files. No file exists here, except for the logo of a player.
void* Hunk_Alloc(int size) {
    return Mem_ZeroMalloc(static_cast<size_t>(size));
}

void* Hunk_AllocName(int size, const char*) {
    return Mem_ZeroMalloc(static_cast<size_t>(size));
}

void* Cache_Check(cache_user_t* cache) {
    return cache->data;
}

void Cache_Free(cache_user_t* cache) {
    Mem_Free(cache->data);
    cache->data = nullptr;
}

void* Hunk_TempAlloc(int size) {
    return Mem_ZeroMalloc(static_cast<size_t>(size));
}

void* Cache_Alloc(cache_user_t* cache, int size, const char*) {
    cache->data = Mem_ZeroMalloc(static_cast<size_t>(size));
    return cache->data;
}

FileHandle_t FS_Open(const char* name, const char*) {
    ReadText(name);
    return nullptr;
}

void FS_Close(FileHandle_t) {}

unsigned int FS_Size(FileHandle_t) {
    return 0;
}

int FS_Read(void*, int, int, FileHandle_t) {
    return 0;
}

int FS_Write(const void*, int, int, FileHandle_t) {
    return 0;
}

FileHandle_t FS_OpenPathID(const char* name, const char*, const char*) {
    ReadText(name);
    return nullptr;
}

int FS_FPrintf(FileHandle_t, const char* format, ...) {
    CSE_READ_FORMATTED();
    return 0;
}

void FS_Seek(FileHandle_t, int, FileSystemSeek_t) {}
void FS_Flush(FileHandle_t) {}

int32 FS_GetFileTime(const char*) {
    return 0;
}

const char* FS_GetLocalPath(const char*, char*, int) {
    return nullptr;
}

void FS_AddSearchPath(const char*, const char*) {}
void FS_CreateDirHierarchy(const char*, const char*) {}

char* GetBaseDirectory() {
    static char directory[] = ".";
    return directory;
}

int FileSystem_SetGameDirectory(const char*, const char*) {
    return 1;
}

int FileSystem_AddFallbackGameDir(const char*) {
    return 1;
}

std::string FileSystem_GetInterfaceLanguage() {
    return "english";
}

const char* Sys_FindFirst(const char*, char*) {
    return nullptr;
}

const char* Sys_FindNext(char*) {
    return nullptr;
}

void Sys_FindClose() {}

// The server has the logos whose checksum starts with an even byte, and the one that came last.
static bool HasLogo(const byte* hash) {
    return !(hash[0] & 1) || (!uploadedLogo.empty() && !std::memcmp(hash, uploadedHash, sizeof(uploadedHash)));
}

qboolean HPAK_ResourceForHash(const char*, byte* hash, resource_t* resource) {
    if (!HasLogo(hash)) {
        return FALSE;
    }
    if (resource) {
        std::memset(resource, 0, sizeof(*resource));
        std::memcpy(resource->rgucMD5_hash, hash, MD5_DIGEST_BYTES);
    }
    return TRUE;
}

qboolean HPAK_GetDataPointer(const char*, resource_t* resource, byte** data, int* size) {
    const byte* hash = resource->rgucMD5_hash;
    if (!HasLogo(hash)) {
        return FALSE;
    }
    const bool existing = !(hash[0] & 1);
    if (data) {
        *data = existing ? stand_in::MakeLogoFile() : static_cast<byte*>(Mem_Malloc(uploadedLogo.size()));
        if (!existing) {
            std::memcpy(*data, uploadedLogo.data(), uploadedLogo.size());
        }
    }
    if (size) {
        *size = existing ? stand_in::LogoFileBytes : static_cast<int>(uploadedLogo.size());
    }
    return TRUE;
}

void HPAK_AddLump(qboolean, const char*, resource_t* resource, void* data, FileHandle_t) {
    const byte* bytes = static_cast<const byte*>(data);
    uploadedLogo.assign(bytes, bytes + resource->nDownloadSize);
    std::memcpy(uploadedHash, resource->rgucMD5_hash, sizeof(uploadedHash));
}

void R_DecalRemoveAll(int) {}

qboolean R_GetStudioBounds(const char*, float*, float*) {
    return FALSE;
}

int MD5_Hash_File(byte*, char*, qboolean, qboolean, unsigned int*) {
    return FALSE;
}

// A changed move would almost never have the right check byte, so every range has the same one here.
byte COM_BlockSequenceCRCByte(byte* data, int size, int) {
    Read(data, static_cast<std::size_t>(size));
    return 0;
}

// Network.
void NET_SendPacket(netsrc_t, int size, void* data, netadr_t) {
    Read(data, static_cast<std::size_t>(size));
}

void NET_CheckCleanupFakeIPConnection(netsrc_t, netadr_t*) {}

char* NET_AdrToString(netadr_t) {
    static char address[] = "192.0.2.1:27005";
    return address;
}

void Netchan_Clear(netchan_t* channel) {
    SZ_Clear(&channel->message);
    channel->cleartime = 0.0;
    channel->reliable_length = 0;
}

void Netchan_Transmit(netchan_t* channel, int size, byte* data) {
    Read(data, static_cast<std::size_t>(size));
    Read(channel->message.data, static_cast<std::size_t>(channel->message.cursize));
    if (channel->message.flags & FSB_OVERFLOWED) {
        return;
    }
    SZ_Clear(&channel->message);
    ++channel->outgoing_sequence;
}

// Now and then the connection is too busy for another packet.
qboolean Netchan_CanPacket(netchan_t*) {
    constexpr int FramesPerSecond = 50;
    constexpr int FramesBetweenWaits = 16;
    return static_cast<int>(realtime * FramesPerSecond) % FramesBetweenWaits != 3;
}

void Netchan_CreateFragments(qboolean, netchan_t*, sizebuf_t* message) {
    Read(message->data, static_cast<std::size_t>(message->cursize));
}

int Netchan_CreateFileFragments(qboolean, netchan_t*, char* name) {
    ReadText(name);
    return std::strstr(name, "missing") == nullptr;
}

int Netchan_CreateFileFragmentsFromBuffer(qboolean, netchan_t*, char* name, byte* data, int size) {
    ReadText(name);
    Read(data, static_cast<std::size_t>(size));
    return TRUE;
}

void Netchan_FragSend(netchan_t*) {}

// Steam and the window of the dedicated server.
void Steam_NotifyClientDisconnect(client_t*) {}
void Steam_UpdateRichPresence() {}
void NotifyDedicatedServerUI(const char*) {}
void RemoveStatusLog() {}
void CL_NoteStatusCommand() {}
void CL_RecordHUDCommand(char*) {}

qboolean Steam_GSBSecure() {
    return FALSE;
}

qboolean Steam_GSBSecurePreference() {
    return FALSE;
}

qboolean Steam_GSBLoggedOn() {
    return FALSE;
}

const char* Steam_GetGSUniverse() {
    return "";
}

bool ISteamGameServer_BUpdateUserData(uint64, const char* name, uint32) {
    ReadText(name);
    return true;
}

const char* SV_GetClientIDString(client_t*) {
    return "STEAM_0:0:1";
}

char* SV_GetIDString(USERID_t*) {
    static char identity[] = "STEAM_0:0:1";
    return identity;
}

// The digest does not matter here.
void MD5Init(MD5Context_t* context) {
    std::memset(context, 0, sizeof(*context));
}

void MD5Update(MD5Context_t*, const byte* data, unsigned int size) {
    Read(data, size);
}

void MD5Final(byte* digest, MD5Context_t*) {
    std::memset(digest, 0, MD5_DIGEST_BYTES);
}

char* MD5_Print(byte* digest) {
    static char text[MD5_DIGEST_BYTES * 2 + 1];
    for (int index = 0; index < MD5_DIGEST_BYTES; ++index) {
        std::snprintf(text + index * 2, 3, "%02x", digest[index]);
    }
    return text;
}

// The world. All entities are in one area.
#include "entity_offsets_impl.h"

model_t* SV_ModelForIndex(int index) {
    return index >= 0 && index < MAX_MODELS ? sv.models[index] : nullptr;
}

void SV_UnlinkEdict(edict_t* entity) {
    if (entity->area.prev) {
        entity->area.next->prev = entity->area.prev;
        entity->area.prev->next = entity->area.next;
        entity->area.prev = nullptr;
        entity->area.next = nullptr;
    }
}

void SV_LinkEdict(edict_t* entity, qboolean) {
    SV_UnlinkEdict(entity);
    if (entity == sv.edicts || entity->free) {
        return;
    }
    VectorAdd(entity->v.origin, entity->v.mins, entity->v.absmin);
    VectorAdd(entity->v.origin, entity->v.maxs, entity->v.absmax);
    link_t* list = &sv_areanodes[0].solid_edicts;
    entity->area.next = list;
    entity->area.prev = list->prev;
    list->prev->next = &entity->area;
    list->prev = &entity->area;
}

void SetMinMaxSize(edict_t* entity, const float* mins, const float* maxs, qboolean) {
    VectorCopy(mins, entity->v.mins);
    VectorCopy(maxs, entity->v.maxs);
    VectorSubtract(maxs, mins, entity->v.size);
}

void SV_Impact(edict_t* first, edict_t* second, trace_t* trace) {
    Read(&first->v, sizeof(first->v));
    Read(&second->v, sizeof(second->v));
    Read(trace, sizeof(*trace));
}

void ED_Free(edict_t* entity) {
    SV_UnlinkEdict(entity);
    entity->free = TRUE;
}

void ReleaseEntityDLLFields(edict_t*) {}

void InitEntityDLLFields(edict_t* entity) {
    entity->v.pContainingEntity = entity;
}

void PM_SV_PlaySound(int, const char*, float, float, int, int) {}

const char* PM_SV_TraceTexture(int, float*, float*) {
    return nullptr;
}

void PM_SV_PlaybackEventFull(
    int, int, unsigned short, float, float*, float*, float, float, int, int, int, int) {}

bool SV_EntTools_HandleClientCommand(const char*) {
    return false;
}

std::string SV_CsePolicyCommand(const char* userinfo) {
    ReadText(userinfo);
    return "cse_features \"1,2!1\" \"1 1 200 190 170 500 15 90 15 100\"\n";
}

std::string SV_CseHltvServerinfoCommand() {
    return "fullserverinfo \"\\*gamedir\\cstrike\\cse\\1,2!1\\csefog\\1 1 200 190 170 500 15 90 15 100\"\n";
}

const char* SV_CseRefusal(const client_t& client) {
    ReadText(client.userinfo);
    return std::strstr(client.userinfo, "stock") ? cse::features::JoinRefusal("", "") : nullptr;
}

void SV_EmitEvents(client_t*, packet_entities_t*, sizebuf_t*) {}

void SV_FilterPlayers(const char*) {}

const char* Host_SaveGameDirectory_Name() {
    return "SAVE/";
}

char* Host_SaveGameDirectory() {
    return const_cast<char*>(Host_SaveGameDirectory_Name());
}

void SV_SendConsistencyList(sizebuf_t* message);
void SV_MoveToOnHandList(resource_t* resource);
void SV_SendEnts_f();
void COM_Log(const char* file, const char* format, ...);
qboolean DELTA_ParseDescription(char* name, delta_t** description, char* text);
#include "server_functions.inc"

// The game library. It reads what the engine passes, as a game does.
static void ReadPlayer(edict_t* entity) {
    if (!entity) {
        Sys_Error("The game library got a player who has left");
    }
    Read(&entity->v, sizeof(entity->v));
    ReadText(CseStringAddress(pr_strings, entity->v.netname));
}

static void ClientCommand(edict_t* entity) {
    ReadPlayer(entity);
    ReadText(Cmd_Args() ? Cmd_Args() : "");
    for (int index = 0; index < Cmd_Argc(); ++index) {
        ReadText(Cmd_Argv(index));
    }
}

static void PutInServer(edict_t* entity) {
    ReadPlayer(entity);
    entity->v.classname = CseStringOffset(pr_strings, gameStrings + sizeof("\0func_wall") - 1);
    entity->v.solid = SOLID_SLIDEBOX;
    entity->v.movetype = MOVETYPE_WALK;
    entity->v.health = 100.0f;
    entity->v.flags |= FL_CLIENT;
    SetMinMaxSize(entity, player_mins[0], player_maxs[0], FALSE);
    SV_LinkEdict(entity, FALSE);
}

static int ClientConnect(edict_t* entity, const char* name, const char* address, char* reason) {
    ReadText(name);
    ReadText(address);
    if (std::strstr(name, "refused")) {
        std::strcpy(reason, "refused");
        return FALSE;
    }
    Read(&entity->v, sizeof(entity->v));
    return TRUE;
}

static void ClientDisconnect(edict_t* entity) {
    ReadPlayer(entity);
    entity->v.solid = SOLID_NOT;
}

static void Move(playermove_t* move, int) {
    for (int index = 0; index < move->numphysent; ++index) {
        Read(&move->physents[index], sizeof(move->physents[index]));
    }
    for (int index = 0; index < move->numvisent; ++index) {
        Read(&move->visents[index], sizeof(move->visents[index]));
    }
    for (int index = 0; index < move->nummoveent; ++index) {
        Read(&move->moveents[index], sizeof(move->moveents[index]));
    }
    for (int axis = 0; axis < 3; ++axis) {
        move->velocity[axis] = move->cmd.forwardmove;
        const float position = move->origin[axis] + move->velocity[axis] * move->frametime;
        move->origin[axis] = std::max(-RoomSize, std::min(position, RoomSize));
    }
    move->angles[0] = move->cmd.viewangles[0];
    move->onground = move->cmd.buttons & IN_JUMP ? -1 : move->numphysent - 1;
    move->oldbuttons = move->cmd.buttons;
    move->usehull = move->cmd.buttons & IN_DUCK ? 1 : 0;
    move->numtouch = move->numphysent > 1 ? 1 : 0;
    move->touchindex[0] = {};
    move->touchindex[0].ent = move->numphysent - 1;
}

static int AddToFullPack(
    entity_state_t* state, int number, edict_t* entity, edict_t* host, int, int player, unsigned char*) {
    Read(&host->v, sizeof(host->v));
    if (entity->free || (!player && !entity->v.modelindex)) {
        return FALSE;
    }
    *state = {};
    state->number = number;
    state->entityType = ENTITY_NORMAL;
    state->health = static_cast<int>(entity->v.health);
    state->modelindex = entity->v.modelindex;
    state->animtime = entity->v.animtime;
    VectorCopy(entity->v.origin, state->origin);
    VectorCopy(entity->v.angles, state->angles);
    return TRUE;
}

static void InstallGame() {
    gEntityInterface = {};
    gEntityInterface.pfnClientConnect = ClientConnect;
    gEntityInterface.pfnClientDisconnect = ClientDisconnect;
    gEntityInterface.pfnClientKill = [](edict_t* entity) {
        ReadPlayer(entity);
        entity->v.fixangle = 1 + (entity->v.button & 1);
        entity->v.health = 0.0f;
    };
    gEntityInterface.pfnClientPutInServer = PutInServer;
    gEntityInterface.pfnClientCommand = ClientCommand;
    gEntityInterface.pfnClientUserInfoChanged = [](edict_t* entity, char* info) {
        ReadPlayer(entity);
        ReadText(info);
        entity->v.netname = CseStringOffset(pr_strings, clients[NUM_FOR_EDICT(entity) - 1].name);
    };
    gEntityInterface.pfnParmsChangeLevel = [] {};
    gEntityInterface.pfnPlayerPreThink = ReadPlayer;
    gEntityInterface.pfnPlayerPostThink = ReadPlayer;
    gEntityInterface.pfnThink = ReadPlayer;
    gEntityInterface.pfnPlayerCustomization = [](edict_t* entity, customization_t* logo) {
        ReadPlayer(entity);
        Read(logo, sizeof(*logo));
    };
    gEntityInterface.pfnPM_Move = Move;
    gEntityInterface.pfnSetupVisibility = [](edict_t*, edict_t* entity, unsigned char** pvs, unsigned char** pas) {
        ReadPlayer(entity);
        *pvs = allVisible;
        *pas = allVisible;
    };
    gEntityInterface.pfnUpdateClientData = [](const edict_t* entity, int, clientdata_t* data) {
        VectorCopy(entity->v.origin, data->origin);
        data->health = entity->v.health;
        data->flags = entity->v.flags;
    };
    gEntityInterface.pfnAddToFullPack = AddToFullPack;
    gEntityInterface.pfnGetWeaponData = [](edict_t* entity, weapon_data_t* data) {
        ReadPlayer(entity);
        data[1].m_iId = 1;
        data[1].m_iClip = entity->v.button & 7;
        return 1;
    };
    gEntityInterface.pfnCmdStart = [](const edict_t* entity, const usercmd_t* command, unsigned int) {
        ReadPlayer(const_cast<edict_t*>(entity));
        Read(command, sizeof(*command));
    };
    gEntityInterface.pfnCmdEnd = [](const edict_t* entity) { ReadPlayer(const_cast<edict_t*>(entity)); };
    gEntityInterface.pfnInconsistentFile = [](const edict_t* entity, const char* name, char* message) {
        ReadPlayer(const_cast<edict_t*>(entity));
        std::snprintf(message, 256, "Bad file %s", name);
        return 1;
    };
    gEntityInterface.pfnAllowLagCompensation = [] { return 1; };
    gNewDLLFunctions = {};
    gNewDLLFunctions.pfnCvarValue = [](const edict_t* entity, const char* value) {
        ReadPlayer(const_cast<edict_t*>(entity));
        ReadText(value);
    };
    gNewDLLFunctions.pfnCvarValue2 = [](const edict_t* entity, int, const char* name, const char* value) {
        ReadPlayer(const_cast<edict_t*>(entity));
        ReadText(name);
        ReadText(value);
    };
}

namespace stand_in {
void PrepareOnce(const char* deltaTable) {
    const struct {
        const char* name;
        xcommand_t handler;
    } commands[] = {{"status", Host_Status_f}, {"god", Host_God_f}, {"notarget", Host_Notarget_f}, {"fly", Host_Fly_f},
        {"kill", Host_Kill_f}, {"pause", Host_TogglePause_f}, {"spawn", SV_Spawn_f}, {"new", SV_New_f},
        {"sendres", SV_SendRes_f}, {"dropclient", SV_Drop_f}, {"kick", Host_Kick_f}, {"ping", Host_Ping_f},
        {"dlfile", SV_BeginFileDownload_f}, {"setinfo", Host_SetInfo_f}, {"sendents", SV_SendEnts_f},
        {"fullupdate", SV_FullUpdate_f}, {"setpause", Host_Pause_f}, {"unpause", Host_Unpause_f}};
    for (const auto& command : commands) {
        Cmd_AddCommand(const_cast<char*>(command.name), command.handler);
    }
    const struct {
        const char* name;
        delta_t** fields;
    } structures[] = {{"clientdata_t", &g_pclientdelta}, {"weapon_data_t", &g_pweapondelta}, {"usercmd_t", nullptr},
        {"entity_state_t", &g_pentitydelta}, {"entity_state_player_t", &g_pplayerdelta},
        {"custom_entity_state_t", &g_pcustomentitydelta}};
    for (const auto& structure : structures) {
        delta_info_t* info = static_cast<delta_info_t*>(Mem_ZeroMalloc(sizeof(delta_info_t)));
        if (!DELTA_ParseDescription(
                const_cast<char*>(structure.name), &info->delta, const_cast<char*>(deltaTable))) {
            Sys_Error("The table has no %s", structure.name);
        }
        info->name = Mem_Strdup(structure.name);
        info->next = g_sv_delta;
        g_sv_delta = info;
        if (structure.fields) {
            *structure.fields = info->delta;
        }
    }
    cvar_t* const variables[] = {&clockwindow, &deathmatch, &pausable, &mp_consistency, &sv_voiceenable, &sv_unlag,
        &sv_maxunlag, &sv_unlagsamples, &sv_maxspeed, &sv_footsteps, &sv_accelerate, &sv_edgefriction, &sv_rollangle,
        &sv_rollspeed, &sv_gravity, &sv_friction, &sv_stopspeed, &sv_stepsize, &sv_bounce, &sv_airaccelerate,
        &sv_wateraccelerate, &sv_waterfriction, &sv_zmax, &sv_wateramp, &sv_maxvelocity, &sv_spectatormaxspeed,
        &sv_failuretime, &sv_instancedbaseline, &sv_maxupdaterate, &sv_minupdaterate, &sv_allow_download,
        &sv_allow_upload, &sv_max_upload, &sv_max_upload_count, &sv_send_logos, &sv_send_resources, &sv_minrate,
        &sv_maxrate, &sv_allow_dlfile};
    for (cvar_t* variable : variables) {
        variable->value = static_cast<float>(std::atof(variable->string));
    }
    host_initialized = TRUE;
    InstallGame();
}

void ResetTimes() {
    constexpr double EarlyTime = -1000.0;
    realtime = EarlyTime;
    sv.time = EarlyTime;
    svs.maxclients = MAX_CLIENTS;
    svs.clients = clients;
    sv.edicts = serverEntities;
    sv.max_edicts = EntityCount;
    sv.num_edicts = EntityCount;
    SetBuffer(sv.reliable_datagram, "reliable", reliableData, sizeof(reliableData));
    cmd_source = src_client;
    for (int index = 0; index < MAX_CLIENTS; ++index) {
        host_client = &clients[index];
        host_client->active = TRUE;
        host_client->edict = &serverEntities[index + 1];
        SetBuffer(host_client->netchan.message, "netchan->message", host_client->netchan.message_buf,
            sizeof(host_client->netchan.message_buf));
        sv_player = host_client->edict;
        Host_TogglePause_f();
        SV_FullUpdate_Internal();
    }
}

void StartMap(int maximumClients, bool cheats) {
    std::memset(&sv, 0, sizeof(sv));
    std::memset(&svs, 0, sizeof(svs));
    std::memset(serverEntities, 0, sizeof(serverEntities));
    std::memset(baselines, 0, sizeof(baselines));
    std::memset(clients, 0, sizeof(clients));
    std::memset(&g_svmove, 0, sizeof(g_svmove));
    std::memset(allVisible, 0xff, sizeof(allVisible));
    std::memset(&cls, 0, sizeof(cls));
    std::strcpy(cl.levelname, "maps/fuzz.bsp");
    std::strcpy(com_gamedir, "cstrike");
    realtime = 100.0;
    host_frametime = 0.01;
    g_groupop = GROUP_OP_AND;
    sv_redirected = RD_NONE;
    uploadedLogo.clear();
    sv_cheats.value = cheats ? 1.0f : 0.0f;
    gGlobalVariables = {};
    gGlobalVariables.maxClients = maximumClients;
    gGlobalVariables.deathmatch = maximumClients > 1;
    SetModel(worldModel, "maps/fuzz.bsp", mod_brush);
    SetModel(brushModel, "*1", mod_brush);
    SetModel(studioModel, "models/player.mdl", mod_studio);
    sv_areanodes[0] = {};
    sv_areanodes[0].axis = -1;
    sv_areanodes[0].solid_edicts.next = &sv_areanodes[0].solid_edicts;
    sv_areanodes[0].solid_edicts.prev = &sv_areanodes[0].solid_edicts;

    svs.maxclients = maximumClients;
    svs.maxclientslimit = MAX_CLIENTS;
    svs.clients = clients;
    svs.spawncount = 7;
    sv.active = TRUE;
    sv.state = ss_active;
    sv.time = 50.0;
    std::strcpy(sv.name, "fuzz");
    std::strcpy(sv.modelname, "maps/fuzz.bsp");
    sv.worldmodel = &worldModel;
    sv.models[1] = &worldModel;
    sv.models[2] = &brushModel;
    sv.models[3] = &studioModel;
    sv.edicts = serverEntities;
    sv.max_edicts = EntityCount;
    sv.num_edicts = EntityCount;
    sv.baselines = baselines;
    sv.instance_baselines = &g_sv_instance_baselines;
    g_sv_instance_baselines = {};
    g_sv_instance_baselines.number = 1;
    g_sv_instance_baselines.classname[0] = CseStringOffset(pr_strings, gameStrings + 1);
    sv_lastnum = FirstOtherEntity + 3;
    userMessages[0] = {FirstUserMessage, -1, "TextMsg", &userMessages[1]};
    userMessages[1] = {FirstUserMessage + 1, 2, "Health", nullptr};
    sv_gpUserMsgs = userMessages;
    for (char*& style : sv.lightstyles) {
        style = const_cast<char*>("m");
    }
    SetBuffer(sv.signon, "signon", signonData, sizeof(signonData));
    SetBuffer(sv.reliable_datagram, "reliable", reliableData, sizeof(reliableData));
    SetBuffer(sv.datagram, "datagram", datagramData, sizeof(datagramData));
    SetBuffer(sv.spectator, "spectator", spectatorData, sizeof(spectatorData));

    // The first two files must be equal, the others are models with a size limit and with an exact size.
    constexpr const char* ResourceNames[] = {"sound/a.wav", "sprites/b.spr", "models/player.mdl", "models/box.mdl",
        "maps/fuzz.bsp"};
    sv.num_resources = static_cast<int>(sizeof(ResourceNames) / sizeof(ResourceNames[0]));
    sv.num_consistency = 4;
    for (int index = 0; index < sv.num_resources; ++index) {
        resource_t& resource = sv.resourcelist[index];
        std::strcpy(resource.szFileName, ResourceNames[index]);
        resource.type = index == 0 ? t_sound : t_model;
        resource.nIndex = index + 1;
        resource.nDownloadSize = 100;
        resource.ucFlags = index < sv.num_consistency ? RES_CHECKFILE : 0;
    }
    byte* limits = sv.resourcelist[2].rguc_reserved;
    limits[0] = force_model_specifybounds;
    const float bounds[] = {-16.0f, -16.0f, -36.0f, 16.0f, 16.0f, 36.0f};
    std::memcpy(limits + 1, bounds, sizeof(bounds));
    std::memcpy(sv.resourcelist[3].rguc_reserved, limits, sizeof(sv.resourcelist[2].rguc_reserved));
    sv.resourcelist[3].rguc_reserved[0] = force_model_samebounds;
    COM_Munge(limits, sizeof(sv.resourcelist[2].rguc_reserved), svs.spawncount);
    COM_Munge(sv.resourcelist[3].rguc_reserved, sizeof(sv.resourcelist[3].rguc_reserved), svs.spawncount);

    for (int index = 0; index < MAX_CLIENTS; ++index) {
        client_t& client = clients[index];
        client.resourcesonhand.pNext = &client.resourcesonhand;
        client.resourcesonhand.pPrev = &client.resourcesonhand;
        client.resourcesneeded.pNext = &client.resourcesneeded;
        client.resourcesneeded.pPrev = &client.resourcesneeded;
    }
    for (int index = 0; index < EntityCount; ++index) {
        serverEntities[index].v.pContainingEntity = &serverEntities[index];
        serverEntities[index].free = index > 0 && index <= MAX_CLIENTS;
    }
    for (int index = FirstOtherEntity; index < EntityCount; ++index) {
        edict_t* entity = &serverEntities[index];
        entity->v.classname = CseStringOffset(pr_strings, gameStrings + 1);
        entity->v.modelindex = index % 2 ? 2 : 3;
        entity->v.solid = index % 5;
        entity->v.skin = index % 7 ? 0 : CONTENTS_LADDER;
        entity->v.flags = index % 4 ? 0 : FL_CONVEYOR;
        entity->v.speed = 10.0f;
        entity->v.health = 1.0f;
        entity->v.origin[0] = static_cast<float>(index * 8);
        const vec3_t mins = {-32.0f, -32.0f, -32.0f};
        const vec3_t maxs = {32.0f, 32.0f, 32.0f};
        SetMinMaxSize(entity, mins, maxs, FALSE);
        SV_LinkEdict(entity, FALSE);
    }
}

void ConnectPlayer(int index) {
    client_t* client = &clients[index];
    client->connected = TRUE;
    client->edict = &serverEntities[index + 1];
    client->edict->free = FALSE;
    client->pViewEntity = client->edict;
    client->userid = index + 1;
    client->connection_started = realtime - 10.0;
    client->next_messageinterval = 0.05;
    client->delta_sequence = -1;
    client->frames =
        static_cast<client_frame_t*>(Mem_ZeroMalloc(sizeof(client_frame_t) * static_cast<std::size_t>(UpdateBackup)));
    std::snprintf(client->name, sizeof(client->name), "Player %d", index);
    std::snprintf(client->userinfo, sizeof(client->userinfo), "\\name\\%s\\cl_lw\\1\\cl_lc\\1\\rate\\20000",
        client->name);
    std::strcpy(client->physinfo, "\\slj\\0");
    SetBuffer(client->netchan.message, "netchan->message", client->netchan.message_buf,
        sizeof(client->netchan.message_buf));
    client->netchan.message.flags = FSB_ALLOWOVERFLOW;
    SetBuffer(client->datagram, "client->datagram", client->datagram_buf, sizeof(client->datagram_buf));
    client->datagram.flags = FSB_ALLOWOVERFLOW;
    client->netchan.remote_address.type = NA_IP;
    client->netchan.connect_time = realtime - 100.0;
    client->netchan.outgoing_sequence = 10;
    client->netchan.incoming_sequence = 10;
    client->netchan.last_received = static_cast<float>(realtime);
}

void SpawnPlayer(int index) {
    char reason[128] = {};
    ConnectPlayer(index);
    client_t* client = &clients[index];
    ClientConnect(client->edict, client->name, "", reason);
    client->hasusrmsgs = TRUE;
    client->m_bSentNewResponse = TRUE;
    client->active = TRUE;
    client->spawned = TRUE;
    client->fully_connected = TRUE;
    client->lw = 1;
    client->lc = 1;
    client->connecttime = realtime - 5.0;
    client->cmdtime = 4.9;
    client->m_VoiceStreams[0] = ~0u;
    client->edict->v.netname = CseStringOffset(pr_strings, client->name);
    client->edict->v.origin[0] = static_cast<float>(index * 64);
    PutInServer(client->edict);
}
}
