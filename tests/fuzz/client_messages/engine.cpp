// Stand-ins for the renderer, sound, voice, network, files, menus and client library around the message handlers.
#include "ambient_occlusion.h"
#include "bloom.h"
#include "cse_client_features.h"
#include "cse_client_messages.h"
#include "engine_state.h"
#include "logo.h"
#include "volumetric_fog.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(_WIN32)
#define strcasecmp _stricmp
#endif

namespace {
constexpr int SpriteFrames = 4;
constexpr int PaletteEntries = 256 * 4;
constexpr int FormattedTextBytes = 1024;
constexpr int VoiceChannels = 4;

unsigned randomState = 1;
mnode_t worldNode;
mleaf_t worldLeaf;
model_t worldModel;
model_t brushModel;
model_t spriteModel;
model_t studioModel;
sfx_t anySound;
unsigned short palette[PaletteEntries];

bool Contains(const char* text, const char* part) {
    return std::strstr(text, part) != nullptr;
}

// A file exists unless its name says otherwise, so one input can have both kinds.
bool Exists(const char* name) {
    return name[0] != '\0' && !Contains(name, "missing");
}

unsigned Random() {
    constexpr unsigned Multiplier = 1103515245u;
    constexpr unsigned Increment = 12345u;
    constexpr unsigned UsefulBitShift = 16;
    randomState = randomState * Multiplier + Increment;
    return randomState >> UsefulBitShift;
}

void SetModel(model_t& model, const char* name, modtype_t type) {
    std::memset(&model, 0, sizeof(model));
    std::strncpy(model.name, name, sizeof(model.name) - 1);
    model.type = type;
    model.needload = NL_PRESENT;
    model.nodes = &worldNode;
    model.maxs[0] = 16.0f;
    model.maxs[1] = 16.0f;
    model.maxs[2] = 16.0f;
}
}

namespace stand_in {
void ResetServices() {
    randomState = 1;
    SetModel(worldModel, "maps/fuzz.bsp", mod_brush);
    SetModel(brushModel, "*1", mod_brush);
    brushModel.hulls[1].firstclipnode = 1;
    SetModel(spriteModel, "sprites/fuzz.spr", mod_sprite);
    SetModel(studioModel, "models/fuzz.mdl", mod_studio);
}

void ReadEntity(int index) {
    // Sound and voice code accept any number and look the entity up like this.
    if (const cl_entity_t* entity = CL_GetEntityIfValid(index)) {
        Read(&entity->origin, sizeof(entity->origin));
    }
}
}

using stand_in::Read;
using stand_in::ReadText;

// State that the engine owns.
client_state_t cl;
client_static_t cls;
server_t sv;
server_static_t svs;
sizebuf_t net_message;
cl_entity_t* cl_entities;
efrag_t cl_efrags[MAX_EFRAGS];
dlight_t cl_dlights[MAX_DLIGHTS];
dlight_t cl_elights[MAX_ELIGHTS];
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
int cl_numvisedicts;
cl_entity_t* cl_visedicts[MAX_VISEDICTS];
cl_entity_t* currententity;
playermove_t g_clmove;
playermove_t* pmove = &g_clmove;
local_state_t spectatorState;
movevars_t movevars;
modinfo_t gmodinfo;
viddef_t vid;
int gHostSpawnCount;
int host_framecount;
int cszrawsentences;
char* rgpszrawsentence[MAX_SENTENCES];
char decal_names[MAX_BASE_DECALS][DECAL_NAME_BYTES];
double realtime = 100.0;
double host_frametime = 0.0;
qboolean gfExtendedError;
char gszDisconnectReason[256];
char gszExtendedDisconnectReason[256];
int g_bRedirectedToProxy;
qboolean g_bIsCStrike = 1;
qboolean g_bIsCZero;
qboolean g_bIsTFC;
void SetCStrikeFlags() {}
qboolean noclip_anglehack;
int cl_playerindex;
int r_dlightchanged;
int r_dlightactive;
mleaf_t* r_oldviewleaf;
int particletexture;
unsigned short* host_basepal = palette;
vec3_t r_origin;
vec3_t vpn = {1.0f, 0.0f, 0.0f};
vec3_t vright = {0.0f, -1.0f, 0.0f};
vec3_t vup = {0.0f, 0.0f, 1.0f};
vec3_t modelorg;
vec3_t r_playerViewportAngles;
vec3_t player_mins[4];
vec3_t player_maxs[4];
float r_avertexnormals[NUMVERTEXNORMALS][3];
float gWorldToScreen[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0};
float gScreenToWorld[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0};
qboolean filterMode;
float filterColorRed = 1.0f;
float filterColorGreen = 1.0f;
float filterColorBlue = 1.0f;
float filterBrightness = 1.0f;
static float cl_correction_time;
char gDemoMessageBuffer[512];
client_textmessage_t tm_demomessage;
const char* szCommonPreloads = "multiplayer_preloads";
const char* szReslistsBaseDir = "reslists";
const char* szReslistsExt = ".lst";

cvar_t chase_active = {"chase_active", "0"};
cvar_t cl_allow_download = {"cl_allowdownload", "1", 0, 1.0f};
cvar_t cl_clockreset = {"cl_clockreset", "0.1", 0, 0.1f};
cvar_t cl_download_ingame = {"cl_download_ingame", "1", 0, 1.0f};
cvar_t cl_filterstuffcmd = {"cl_filterstuffcmd", "1", 0, 1.0f};
cvar_t cl_fixmodelinterpolationartifacts = {"cl_fixmodelinterpolationartifacts", "1", 0, 1.0f};
cvar_t cl_fixtimerate = {"cl_fixtimerate", "7.5", 0, 7.5f};
cvar_t cl_needinstanced = {"cl_needinstanced", "1", 0, 1.0f};
cvar_t cl_showevents = {"cl_showevents", "0"};
cvar_t cl_showerror = {"cl_showerror", "0"};
cvar_t cl_showmessages = {"cl_showmessages", "0"};
cvar_t cl_shownet = {"cl_shownet", "0"};
cvar_t cl_smoothtime = {"cl_smoothtime", "0.1", 0, 0.1f};
cvar_t cl_solid_players = {"cl_solid_players", "1", 0, 1.0f};
cvar_t cl_weaponlistfix = {"cl_weaponlistfix", "0"};
cvar_t developer = {"developer", "0"};
cvar_t fs_lazy_precache = {"fs_lazy_precache", "0"};
cvar_t fs_precache_timings = {"fs_precache_timings", "0"};
cvar_t fs_startup_timings = {"fs_startup_timings", "0"};
cvar_t gl_wateramp = {"gl_wateramp", "0"};
cvar_t gl_zmax = {"gl_zmax", "4096", 0, 4096.0f};
cvar_t mp_decals = {"mp_decals", "300", 0, 300.0f};
cvar_t r_bmodelinterp = {"r_bmodelinterp", "1", 0, 1.0f};
cvar_t r_decals = {"r_decals", "300", 0, 300.0f};
cvar_t sp_decals = {"sp_decals", "4096", 0, 4096.0f};
cvar_t sv_allow_autoaim = {"sv_allow_autoaim", "0"};
cvar_t sv_allow_shaders = {"sv_allow_shaders", "0"};
cvar_t sv_cheats = {"sv_cheats", "0"};
cvar_t sys_timescale = {"sys_timescale", "1", 0, 1.0f};
cvar_t violence_ablood = {"violence_ablood", "1", 0, 1.0f};
cvar_t violence_hblood = {"violence_hblood", "1", 0, 1.0f};

// Host and console. The console formats its text, so a bad argument shows up.
static void Format(const char* format, va_list arguments) {
    char text[FormattedTextBytes];
    std::vsnprintf(text, sizeof(text), format, arguments);
    ReadText(text);
}

#define READ_FORMATTED() \
    va_list arguments; \
    va_start(arguments, format); \
    Format(format, arguments); \
    va_end(arguments)

void Con_Printf(const char* format, ...) {
    READ_FORMATTED();
}

void Con_DPrintf(const char* format, ...) {
    READ_FORMATTED();
}

extern "C" void Con_NPrintf(int, char* format, ...) {
    READ_FORMATTED();
}

extern "C" void Con_NXPrintf(con_nprint_s*, char* format, ...) {
    READ_FORMATTED();
}

void Sys_Printf(char* format, ...) {
    READ_FORMATTED();
}

void Host_Error(const char* format, ...) {
    READ_FORMATTED();
    throw stand_in::Refusal();
}

void Host_EndGame(const char* format, ...) {
    READ_FORMATTED();
    throw stand_in::Refusal();
}

void Sys_Error(const char* format, ...) {
    READ_FORMATTED();
    throw stand_in::Refusal();
}

qboolean Host_IsServerActive() {
    return FALSE;
}

void Host_ShutdownServer(qboolean) {}

qboolean Host_IsSinglePlayerGame() {
    return cl.maxclients == 1;
}

double Sys_FloatTime() {
    return realtime;
}

int GetGameAppID() {
    constexpr int CounterStrikeApp = 10;
    return CounterStrikeApp;
}

const char* GetCurrentSteamAppName() {
    return "cstrike";
}

int32 RandomLong(int32 low, int32 high) {
    return high > low ? low + static_cast<int32>(Random() % static_cast<unsigned>(high - low + 1)) : low;
}

float RandomFloat(float low, float high) {
    constexpr unsigned RandomMask = 0xffffu;
    constexpr float RandomSteps = 65536.0f;
    return low + (high - low) * static_cast<float>(Random() & RandomMask) / RandomSteps;
}

// Commands and variables.
static cvar_t* const queriedVariables[] = {&cl_clockreset, &cl_filterstuffcmd, &developer};
static std::string commandArguments[2];
static int commandArgumentCount;

void Cmd_AddCommand(char*, xcommand_t) {}

// Keeps the first arguments and counts all of them.
void Cmd_TokenizeString(const char* text) {
    commandArguments[0].clear();
    commandArguments[1].clear();
    commandArgumentCount = 0;
    while (true) {
        text += std::strspn(text, " \t");
        if (*text == '\0' || *text == '\n') {
            return;
        }
        const bool quoted = *text == '"';
        text += quoted ? 1 : 0;
        const std::size_t length = std::strcspn(text, quoted ? "\"" : " \t\n");
        if (commandArgumentCount < 2) {
            commandArguments[commandArgumentCount].assign(text, length);
        }
        ++commandArgumentCount;
        text += length;
        text += quoted && *text == '"' ? 1 : 0;
    }
}

int Cmd_Argc() {
    return commandArgumentCount;
}

const char* Cmd_Argv(int index) {
    return index >= 0 && index < 2 ? commandArguments[index].c_str() : "";
}

void Cbuf_AddText(const char* text) {
    ReadText(text);
}

void Cbuf_AddTextToUntrustedBuffer(const char* text) {
    ReadText(text);
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
}
void Cvar_SetValue(char*, float) {}

void Cvar_DirectSet(cvar_t* variable, const char* value) {
    variable->value = static_cast<float>(std::atof(value));
}

cvar_t* Cvar_FindVar(const char* name) {
    for (cvar_t* variable : queriedVariables) {
        if (!strcasecmp(variable->name, name)) {
            return variable;
        }
    }
    return nullptr;
}

void* Hunk_AllocName(int size, const char*) {
    // Only the particles use this. They stay until the program ends.
    return std::calloc(1, static_cast<size_t>(size));
}

void* Hunk_TempAlloc(int size) {
    return Mem_ZeroMalloc(static_cast<size_t>(size));
}

void Hunk_Check() {}
void Cache_Report() {}

void* Cache_Check(cache_user_t* cache) {
    return cache->data;
}

void* Cache_Alloc(cache_user_t* cache, int size, const char*) {
    cache->data = Mem_ZeroMalloc(static_cast<size_t>(size));
    return cache->data;
}

void Cache_Free(cache_user_t* cache) {
    Mem_Free(cache->data);
    cache->data = nullptr;
}

// Every file holds the same few bytes of text. Nothing is written.
static char openFile;
static constexpr char FileText[] = "text of a file";

FileHandle_t FS_Open(const char* name, const char*) {
    return Exists(name) ? &openFile : nullptr;
}

int FS_Read(void* output, int size, int count, FileHandle_t) {
    const int bytes = std::min(size * count, static_cast<int>(sizeof(FileText)));
    std::memcpy(output, FileText, static_cast<std::size_t>(bytes));
    return bytes;
}

int FS_Write(const void* input, int size, int count, FileHandle_t) {
    Read(input, static_cast<std::size_t>(size) * static_cast<std::size_t>(count));
    return size * count;
}

int FS_FPrintf(FileHandle_t, const char* format, ...) {
    READ_FORMATTED();
    return 0;
}

void FS_Close(FileHandle_t) {}
void FS_Seek(FileHandle_t, int, FileSystemSeek_t) {}
void FS_Flush(FileHandle_t) {}

unsigned int FS_Tell(FileHandle_t) {
    return 0;
}

unsigned int FS_Size(FileHandle_t) {
    return sizeof(FileText);
}

int FS_SetVBuf(FileHandle_t, char*, int, size_t) {
    return 0;
}

int FS_FileExists(const char* name) {
    return Exists(name);
}

unsigned int FS_FileSize(const char* name) {
    return Exists(name) ? sizeof(FileText) : 0;
}

int32 FS_GetFileTime(const char*) {
    return 0;
}

const char* FS_GetLocalPath(const char*, char*, int) {
    return nullptr;
}

void FS_AddSearchPath(const char* path, const char*) {
    ReadText(path);
}

void FS_CreateDirHierarchy(const char* path, const char*) {
    ReadText(path);
}

void FS_LogLevelLoadStarted(const char* name) {
    ReadText(name);
}

void FS_LogLevelLoadFinished(const char* name) {
    ReadText(name);
}

char* GetBaseDirectory() {
    static char directory[] = ".";
    return directory;
}

int FileSystem_SetGameDirectory(const char*, const char* gameDirectory) {
    ReadText(gameDirectory);
    return 1;
}

int FileSystem_AddFallbackGameDir(const char* directory) {
    ReadText(directory);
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

void CRC32_Init(CRC32_t* crc) {
    *crc = 0;
}

CRC32_t CRC32_Final(CRC32_t crc) {
    return crc;
}

int CRC_File(CRC32_t*, char* name) {
    return Exists(name);
}

int CRC_MapFile(CRC32_t* crc, char* name) {
    // Any checksum from the server is right, as with a map that both have.
    *crc = cl.serverCRC;
    return Exists(name);
}

int MD5_Hash_File(byte* digest, char* name, int, int, uint32_t*) {
    if (!Exists(name)) {
        return 0;
    }
    std::memset(digest, name[0], MD5_DIGEST_BYTES);
    return 1;
}

// Player logos. The first byte of the checksum says whether this client has the picture.
qboolean HPAK_GetDataPointer(const char*, resource_t* resource, byte** data, int* size) {
    if (!(resource->rgucMD5_hash[0] & 1)) {
        return FALSE;
    }
    if (data) {
        *data = stand_in::MakeLogoFile();
    }
    if (size) {
        *size = stand_in::LogoFileBytes;
    }
    return TRUE;
}

void HPAK_CheckSize(const char*) {}
void HPAK_AddLump(qboolean, const char*, resource_t*, void*, FileHandle_t) {}

void* Draw_CustomCacheGet(cachewad_t* wad, void* raw, int size, int index) {
    if (index < 0 || index >= wad->cacheCount) {
        return nullptr;
    }
    Read(raw, static_cast<std::size_t>(size));
    return &wad->cache[index];
}

// Models and drawing.
model_t* Mod_ForName(const char* name, qboolean, qboolean) {
    if (!Exists(name)) {
        return nullptr;
    }
    if (Contains(name, ".spr")) {
        return &spriteModel;
    }
    if (Contains(name, ".mdl")) {
        return &studioModel;
    }
    return Contains(name, "maps/") ? &worldModel : &brushModel;
}

model_t* Mod_FindName(qboolean, const char* name) {
    return Mod_ForName(name, FALSE, FALSE);
}

model_t* Mod_LoadModel(model_t* model, qboolean, qboolean) {
    return model;
}

void Mod_NeedCRC(const char* name, qboolean) {
    ReadText(name);
}

qboolean Mod_ValidateCRC(const char* name, CRC32_t) {
    ReadText(name);
    return TRUE;
}

void Mod_MarkClient(model_t*) {}

mleaf_t* Mod_PointInLeaf(vec_t*, model_t*) {
    return &worldLeaf;
}

byte* Mod_LeafPVS(mleaf_t*, model_t*) {
    static byte visible[MAX_MAP_LEAFS / 8];
    return visible;
}

int ModelFrameCount(model_t* model) {
    if (!model) {
        return 1;
    }
    return model->type == mod_sprite ? SpriteFrames : 1;
}

mnode_t* PVSNode(mnode_t* node, float*, float*) {
    return node;
}

void PVSMark(model_t*, byte*) {}

int R_GetStudioBounds(const char* name, float* mins, float* maxs) {
    std::fill_n(mins, 3, 0.0f);
    std::fill_n(maxs, 3, 1.0f);
    return Exists(name);
}

void CL_PrecacheBSPModels(const char* name) {
    ReadText(name);
}

void CL_CreateResourceList() {}
void CL_InitSpectator() {}
void Sequence_OnLevelLoad(const char*) {}
void R_AllocObjects(int) {}
void R_DestroyObjects() {}

void R_NewMap() {
    R_ClearParticles();
}

void R_ForceCVars(qboolean) {}
void R_MarkLeaves() {}

qboolean R_CullBox(vec_t*, vec_t*) {
    return FALSE;
}

void R_ResetLatched(cl_entity_t* entity, qboolean) {
    Read(&entity->curstate, sizeof(entity->curstate));
}

void R_UpdateLatchedVars(cl_entity_t* entity) {
    Read(&entity->prevstate, sizeof(entity->prevstate));
}

void R_DecalRemoveAll(int) {}
void R_DecalRemoveNonPermanent(int) {}

void R_DecalShoot(int, int entity, int modelIndex, vec_t*, int) {
    stand_in::ReadEntity(entity);
    CL_GetModelByIndex(modelIndex);
}

void R_FireCustomDecal(int, int entity, int modelIndex, vec_t*, int, float) {
    stand_in::ReadEntity(entity);
    CL_GetModelByIndex(modelIndex);
}

void R_CustomDecalShoot(texture_t* texture, int, int entity, int modelIndex, vec_t*, int) {
    Read(texture, sizeof(cacheentry_t));
    stand_in::ReadEntity(entity);
    CL_GetModelByIndex(modelIndex);
}

int Draw_DecalIndex(int decal) {
    // The game reads the name without a check of the number.
    ReadText(decal_names[decal]);
    return decal;
}

int Draw_DecalIndexFromName(char*) {
    return 0;
}

void Draw_DecalSetName(int decal, char* name) {
    if (decal < 0 || static_cast<std::size_t>(decal) >= ARRAYSIZE(decal_names)) {
        return;
    }
    Q_strncpy(decal_names[decal], name, sizeof(decal_names[0]) - 1);
    decal_names[decal][sizeof(decal_names[0]) - 1] = '\0';
}

int Draw_MessageCharacterAdd(int, int, int, int, int, int, unsigned int) {
    return 0;
}

void AppendTEntity(cl_entity_t* entity) {
    Read(entity, sizeof(*entity));
}

void PM_ParticleLine(vec_t*, vec_t*, int, float, float) {}
void PM_DrawBBox(vec_t*, vec_t*, vec_t*, int, float) {}

pmtrace_t PM_PlayerTrace(vec_t*, vec_t* end, int, int) {
    pmtrace_t trace{};
    VectorCopy(end, trace.endpos);
    trace.ent = pmove->numphysent - 1;
    trace.fraction = trace.ent < 0 ? 1.0f : 0.5f;
    return trace;
}

void GL_Bind(int) {}

namespace cse::engine_image {
void RefreshFileTextures() {}
}

static void APIENTRY SetMode(GLenum) {}
static void APIENTRY SetBlend(GLenum, GLenum) {}
static void APIENTRY SetMask(GLboolean) {}
static void APIENTRY SetTexture(GLfloat, GLfloat) {}
static void APIENTRY SetEnvironment(GLenum, GLenum, GLfloat) {}
static void APIENTRY AddVertex(GLfloat, GLfloat, GLfloat) {}
static void APIENTRY EndShape() {}

static void APIENTRY SetColor(const GLubyte* color) {
    constexpr std::size_t ColorBytes = 4;
    Read(color, ColorBytes);
}

static void APIENTRY AddVertexArray(const GLfloat* vertex) {
    Read(vertex, sizeof(vec3_t));
}

void(APIENTRY* qglBegin)(GLenum) = SetMode;
void(APIENTRY* qglBlendFunc)(GLenum, GLenum) = SetBlend;
void(APIENTRY* qglColor4ubv)(const GLubyte*) = SetColor;
void(APIENTRY* qglDepthMask)(GLboolean) = SetMask;
void(APIENTRY* qglDisable)(GLenum) = SetMode;
void(APIENTRY* qglEnable)(GLenum) = SetMode;
void(APIENTRY* qglEnd)() = EndShape;
void(APIENTRY* qglTexCoord2f)(GLfloat, GLfloat) = SetTexture;
void(APIENTRY* qglTexEnvf)(GLenum, GLenum, GLfloat) = SetEnvironment;
void(APIENTRY* qglVertex3f)(GLfloat, GLfloat, GLfloat) = AddVertex;
void(APIENTRY* qglVertex3fv)(const GLfloat*) = AddVertexArray;

static triangleapi_t MakeTriangleApi() {
    triangleapi_t table{};
    table.RenderMode = [](int) {};
    table.Begin = [](int) {};
    table.End = [] {};
    table.Color4f = [](float, float, float, float) {};
    table.Color4ub = [](unsigned char, unsigned char, unsigned char, unsigned char) {};
    table.TexCoord2f = [](float, float) {};
    table.Vertex3fv = [](float* vertex) { Read(vertex, sizeof(vec3_t)); };
    table.Vertex3f = [](float, float, float) {};
    table.Brightness = [](float) {};
    table.CullFace = [](TRICULLSTYLE) {};
    table.SpriteTexture = [](model_s* model, int) -> int { return model != nullptr; };
    return table;
}

triangleapi_t tri = MakeTriangleApi();

// Sound, voice and music.
static void PlaySound(int entity, const sfx_t* sound, const vec_t* origin) {
    if (sound) {
        ReadText(sound->name);
    }
    Read(origin, sizeof(vec3_t));
    stand_in::ReadEntity(entity);
}

void S_StartStaticSound(int entity, int, sfx_t* sound, vec_t* origin, float, float, int, int) {
    PlaySound(entity, sound, origin);
}

void S_StartDynamicSound(int entity, int, sfx_t* sound, vec_t* origin, float, float, int, int) {
    PlaySound(entity, sound, origin);
}

void S_StopSound(int, int) {}
void S_ClearPrecache() {}
void S_BeginPrecaching() {}
void S_EndPrecaching() {}

sfx_t* S_PrecacheSound(char* name) {
    return Exists(name) ? &anySound : nullptr;
}

qboolean Voice_Init(const char* codec, int) {
    ReadText(codec);
    return TRUE;
}

int Voice_GetChannel(int) {
    return -1;
}

int Voice_AssignChannel(int entity) {
    return entity % VoiceChannels;
}

int Voice_AddIncomingData(int, const char* data, int size, int) {
    Read(data, static_cast<std::size_t>(size));
    return size;
}

void Voice_LocalPlayerTalkingAck() {}

void VoiceSE_MoveViewEntity(int previous, int entity) {
    stand_in::ReadEntity(previous);
    stand_in::ReadEntity(entity);
}

void CDAudio_Play(int, qboolean) {}
void CDAudio_Pause() {}
void CDAudio_Resume() {}

// Menus.
void SCR_CenterPrint(char* text) {
    ReadText(text);
}

void SCR_EndLoadingPlaque() {}

vgui2::HFont VGUI2_GetCreditsFont() {
    return 0;
}

void VGUI2_OnDisconnectFromServer(int) {}

void VGuiWrap2_LoadingStarted(const char* type, const char* name) {
    ReadText(type);
    ReadText(name);
}

void VGuiWrap2_LoadingFinished(const char* type, const char* name) {
    ReadText(type);
    ReadText(name);
}

qboolean VGuiWrap2_IsInCareerMatch() {
    return FALSE;
}

void ValidateCDKey(int, int) {}
void ContinueLoadingProgressBar(const char*, int, float) {}
void SetLoadingProgressBarStatusText(const char*) {}
void SetSecondaryProgressBar(float) {}
void AddStartupTiming(const char*) {}
void TextMessageRetireLanguageTables() {}
void Steam_UpdateRichPresence() {}

// Network, downloads and demos.
static int queuedDownloads;

qboolean NET_JoinGroup(netsrc_t, netadr_t) {
    return TRUE;
}

qboolean NET_LeaveGroup(netsrc_t, netadr_t) {
    return TRUE;
}

qboolean NET_StringToAdr(char* text, netadr_t* address) {
    ReadText(text);
    std::memset(address, 0, sizeof(*address));
    return TRUE;
}

void Netchan_CreateFragments(qboolean, netchan_t* channel, sizebuf_t* message) {
    Read(channel->message.data, static_cast<std::size_t>(channel->message.cursize));
    channel->message.cursize = 0;
    Read(message->data, static_cast<std::size_t>(message->cursize));
}

void Netchan_FragSend(netchan_t*) {}

qboolean CL_CanUseHTTPDownload() {
    return cl.downloadUrl[0] != '\0';
}

void CL_QueueHTTPDownload(const char* name, int) {
    ReadText(name);
    ++queuedDownloads;
}

int CL_HasReservedHTTPDownload(const char* name) {
    ReadText(name);
    return false;
}

int CL_UseReservedHTTPDownload(const char* name) {
    ReadText(name);
    return false;
}

int CL_GetDownloadQueueSize() {
    return queuedDownloads;
}

void CL_BeginHTTPDownloads() {}
void CL_MarkMapAsUsingHTTPDownload() {}

void CL_SetHTTPDownloadLocation(const char* location) {
    ReadText(location);
}

void CL_HTTPStop_f() {
    queuedDownloads = 0;
}

void CL_BeginDemoStartup() {}

void CL_WriteDemoStartup(int, sizebuf_t* message) {
    Read(message->data, static_cast<std::size_t>(message->cursize));
}

void CL_WriteDemoMessage(int, sizebuf_t*) {}

bool CL_ConsumeReGameDLLMovementReply(const char*) {
    return false;
}

bool CL_ConsumeServerStatusPrint(const char*) {
    return false;
}

void CL_ServerStatusPlayerUpdated(int) {}

int PF_IsMapValid_I(char*) {
    return 1;
}

delta_s* SV_LookupDelta(char*) {
    return nullptr;
}

// What the client library does with the data that reaches it.
static cl_enginefunc_dst_t MakeEngineObservers() {
    cl_enginefunc_dst_t table{};
    table.COM_LoadFile = [](char**, int*, int**) {};
    table.COM_FreeFile = [](void**) {};
    table.pfnTextMessageGet = [](const char**) {};
    table.pfnAngleVectors = [](const float**, float**, float**, float**) {};
    table.pfnHookEvent = [](char**, void (**)(event_args_t*)) {};
    return table;
}

cl_enginefunc_dst_t g_engdstAddrs = MakeEngineObservers();

extern "C" {
int ClientDLL_AddEntity(int, cl_entity_t* entity) {
    Read(entity, sizeof(*entity));
    return 1;
}

void ClientDLL_CreateEntities() {}

void ClientDLL_DirectorMessage(int size, void* data) {
    Read(data, static_cast<std::size_t>(size));
}

cl_entity_t* ClientDLL_GetUserEntity(int) {
    return nullptr;
}

void ClientDLL_HudVidInit() {}

int ClientDLL_IsThirdPerson() {
    return 1;
}

void ClientDLL_ProcessPlayerState(entity_state_t* output, const entity_state_t* input) {
    const int messageNumber = output->messagenum;
    *output = *input;
    output->messagenum = messageNumber;
}

void ClientDLL_TempEntUpdate(double, double, double, TEMPENTITY** free, TEMPENTITY** active,
    int (*add)(cl_entity_t*), void (*play)(TEMPENTITY*, float)) {
    TEMPENTITY** link = active;
    while (TEMPENTITY* entity = *link) {
        add(&entity->entity);
        if (entity->hitSound) {
            play(entity, 1.0f);
        }
        if (entity->die < cl.time) {
            *link = entity->next;
            entity->next = *free;
            *free = entity;
        } else {
            link = &entity->next;
        }
    }
}

void ClientDLL_TxferLocalOverrides(entity_state_t* state, const clientdata_t* client) {
    VectorCopy(client->origin, state->origin);
}

void ClientDLL_TxferPredictionData(entity_state_t* output, const entity_state_t* input, clientdata_t* client,
    const clientdata_t* clientInput, weapon_data_t* weapons, const weapon_data_t* weaponsInput) {
    output->oldbuttons = input->oldbuttons;
    client->viewmodel = clientInput->viewmodel;
    weapons[MAX_WEAPON_DATA - 1].iuser1 = weaponsInput[MAX_WEAPON_DATA - 1].iuser1;
}
}

#include "client_functions.inc"

// These end a connection. The parts that belong to other services are left out.
void CL_ClearState(qboolean) {
    CL_ClearClientState();
    SZ_Clear(&cls.netchan.message);
    std::memset(cl_efrags, 0, sizeof(cl_efrags));
    std::memset(cl_dlights, 0, sizeof(cl_dlights));
    std::memset(cl_elights, 0, sizeof(cl_elights));
    std::memset(cl_lightstyle, 0, sizeof(cl_lightstyle));
    CL_TempEntInit();
}

void CL_Disconnect() {
    cls.state = ca_disconnected;
    cls.signon = 0;
    CL_ClearState(TRUE);
    CL_DeallocateDynamicData();
}

void CL_Disconnect_f() {
    CL_HTTPStop_f();
    CL_Disconnect();
}
