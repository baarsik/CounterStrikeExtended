// Loads any bytes as a map with the loader of the client or of the dedicated server, then uses the map as the game
// does: visibility, movement and light traces, light maps, polygons, animated textures, the drawing order and the lamps
// of bloom.
#if defined(CSE_DEDICATED_ENGINE)
#include "model.h"
#else
#include "bloom_map.h"
#include "bloom_world.h"
#include "gl_model.h"
#include "glquake.h"
#include "smooth_light.h"
#include "smooth_light_border.h"
#endif
#include "common.h"
#include "client.h"
#include "brush_model_loading.h"
#include "cmodel.h"
#include "conprint.h"
#include "engine_apiproxy.h"
#include "filesystem.h"
#include "mathlib.h"
#include "mem.h"
#include "model_visibility.h"
#include "pm_defs.h"
#include "server.h"
#include "sys.h"
#include "textures.h"
#include "unicode_strtools.h"
#include "wad.h"
#include "world.h"
#include "world_leaf_index.h"
#include "zone.h"
#include "../common/legacy_float_to_int.h"
#include "render/backend.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>

namespace {
struct EngineError {};

constexpr const char* MapName = "maps/fuzz.bsp";
constexpr const char* GameFolder = "valve";
// Stores the planes and the entities in each other's place.
constexpr const char* BlueShiftFolder = "bshift";
constexpr int LightmapUnits = 16; // Between two values of a light map.
constexpr std::size_t HunkBytes = 16 * 1024 * 1024;

std::vector<std::unique_ptr<byte[]>> hunk;
std::size_t hunkUsed = 0;
volatile unsigned readBytes = 0;

struct OpenedFile {
    std::size_t position;
};

template <class T> void Append(std::vector<byte>& bytes, const T& value) {
    const byte* start = reinterpret_cast<const byte*>(&value);
    bytes.insert(bytes.end(), start, start + sizeof(value));
}

// The only WAD that a map finds: textures of every kind that the loader treats in its own way.
std::vector<byte> MakeWad() {
    constexpr int Width = 16;
    constexpr int PixelBytes = Width * Width / 64 * (64 + 16 + 4 + 1);
    constexpr unsigned short PaletteEntries = 256;
    const char* const names[] = {"WALL", "!WATER", "SKY", "{FENCE", "SCROLLBELT", "+0LAMP", "+1LAMP", "+ALAMP",
        "~LIGHT"};
    std::vector<byte> bytes(sizeof(wadinfo_t));
    std::vector<lumpinfo_t> directory;
    for (const char* name : names) {
        lumpinfo_t entry = {};
        entry.filepos = static_cast<int>(bytes.size());
        std::strncpy(entry.name, name, sizeof(entry.name));
        miptex_t texture = {};
        std::strncpy(texture.name, name, sizeof(texture.name) - 1);
        texture.width = Width;
        texture.height = Width;
        unsigned int offset = sizeof(texture);
        for (int level = 0; level < MIPLEVELS; ++level) {
            texture.offsets[level] = offset;
            offset += (Width * Width) >> (level * 2);
        }
        Append(bytes, texture);
        bytes.resize(bytes.size() + PixelBytes, 1);
        Append(bytes, PaletteEntries);
        constexpr byte Dark = 2;
        constexpr byte Bright = 250;
        bytes.resize(bytes.size() + PaletteEntries * 3, name[0] == '~' ? Bright : Dark);
        entry.disksize = static_cast<int>(bytes.size()) - entry.filepos;
        directory.push_back(entry);
    }
    wadinfo_t header = {{'W', 'A', 'D', '3'}, static_cast<int>(directory.size()), static_cast<int>(bytes.size())};
    std::memcpy(bytes.data(), &header, sizeof(header));
    for (const lumpinfo_t& entry : directory) {
        Append(bytes, entry);
    }
    return bytes;
}

const std::vector<byte>& Wad() {
    static const std::vector<byte> bytes = MakeWad();
    return bytes;
}

int SameLong(int value) {
    return value;
}

short SameShort(short value) {
    return value;
}

float SameFloat(float value) {
    return value;
}

void IgnoreAngleVectors(const float**, float**, float**, float**) {}
}

constexpr int MIPSCALE = 64 + 16 + 4 + 1;
#if defined(CSE_DEDICATED_ENGINE)
constexpr int TEXTUREDATA_SIZE = MIPSCALE * (512 * 512) / 64 + 256 * 3 + 2 + sizeof(texture_t);
void Mod_LoadTextures(lump_t* lump);
#else
constexpr int TEXTUREDATA_SIZE = MIPSCALE * (512 * 512) / 64 + 256 * 3 + 2 + MIP_EXTRASIZE + sizeof(miptex_t);
#endif

struct KnownModel {
    qboolean shouldCRC;
    qboolean firstCRCDone;
    CRC32_t initialCRC;
    ModelVisibilityInfo visibility;
};

model_t mod_known[MAX_KNOWN_MODELS];
static KnownModel mod_known_info[MAX_KNOWN_MODELS];
static int tested = 1;
static int ad_enabled = 0;
int mod_numknown;
model_t* loadmodel;
byte* mod_base;
char loadname[32] = "fuzz";
char* wadpath;
char com_gamedir[GAME_DIRECTORY_BYTES];
byte texgammatable[256];
cvar_t r_wadtextures;
client_state_t cl;
client_static_t cls;
server_t sv;
int fatbytes;
byte fatpvs[MAX_MAP_LEAFS / ModelVisibility::BitsPerByte];
int fatpasbytes;
byte fatpas[MAX_MAP_LEAFS / ModelVisibility::BitsPerByte];
decltype(g_engdstAddrs) g_engdstAddrs;
int (*LittleLong)(int) = SameLong;
short (*LittleShort)(short) = SameShort;
float (*LittleFloat)(float) = SameFloat;
static texture_t missingTexture;
texture_t* r_notexture_mip = &missingTexture;

void Sys_Error(const char*, ...) {
    throw EngineError();
}

void Con_Printf(const char*, ...) {}
void Con_DPrintf(const char*, ...) {}
void Con_SafePrintf(const char*, ...) {}

double Sys_FloatTime() {
    return 0.0;
}

void* Hunk_AllocName(int bytes, const char*) {
    if (bytes < 0 || static_cast<std::size_t>(bytes) > HunkBytes - hunkUsed) {
        throw EngineError();
    }
    hunkUsed += static_cast<std::size_t>(bytes);
    // Each block has its own allocation, so that the address checks see a write past its end.
    hunk.emplace_back(new byte[static_cast<std::size_t>(bytes)]());
    return hunk.back().get();
}

void* Hunk_Alloc(int bytes) {
    return Hunk_AllocName(bytes, "");
}

void* Mem_Calloc(int count, std::size_t bytes) {
    return std::calloc(static_cast<std::size_t>(count), bytes);
}

void* Mem_Realloc(void* memory, std::size_t bytes) {
    return std::realloc(memory, bytes);
}

char* Mem_Strdup(const char* text) {
    const std::size_t bytes = std::strlen(text) + 1;
    return static_cast<char*>(std::memcpy(std::malloc(bytes), text, bytes));
}

void Mem_Free(void* memory) {
    std::free(memory);
}

void* Cache_Check(cache_user_t* user) {
    return user->data;
}

void Cache_Free(cache_user_t* user) {
    user->data = nullptr;
}

FileHandle_t FS_Open(const char* name, const char*) {
    if (std::strcmp(name, "fuzz.wad") != 0) {
        return FileHandle_t();
    }
    return reinterpret_cast<FileHandle_t>(new OpenedFile{0});
}

void FS_Close(FileHandle_t file) {
    delete reinterpret_cast<OpenedFile*>(file);
}

unsigned int FS_Size(FileHandle_t) {
    return static_cast<unsigned int>(Wad().size());
}

void FS_Seek(FileHandle_t file, int position, FileSystemSeek_t) {
    reinterpret_cast<OpenedFile*>(file)->position = static_cast<std::size_t>(position);
}

int FS_Read(void* output, int size, int count, FileHandle_t handle) {
    OpenedFile* file = reinterpret_cast<OpenedFile*>(handle);
    const std::size_t left = Wad().size() - std::min(file->position, Wad().size());
    const std::size_t bytes = std::min(static_cast<std::size_t>(size) * count, left);
    std::memcpy(output, Wad().data() + file->position, bytes);
    file->position += bytes;
    return static_cast<int>(bytes);
}

void COM_ExplainDisconnection(qboolean, const char*, ...) {}
void CL_Disconnect() {}
void Mod_AdInit() {}
void R_InitSky() {}

#include "strings.inc"

#if defined(CSE_DEDICATED_ENGINE)
void SW_Mod_Init() {}
void Mod_AdSwap(texture_t*, int, int) {}

#include "server_loader.inc"
#else
int gl_filter_min;

void DT_LoadDetailTexture(char*, int) {}
void Mod_AdSwap(texture_t*, int, byte**, byte**, int) {}
void GL_SubdivideSurface(msurface_t* surface);

int GL_LoadTexture(char*, GL_TEXTURETYPE, int width, int height, byte* pixels, qboolean, int, byte* palette) {
    constexpr int LastPaletteByte = 256 * 3 - 1;
    readBytes = readBytes + pixels[0] + pixels[static_cast<std::size_t>(width) * height - 1] + palette[LastPaletteByte];
    return 1;
}

// As the game does it with a renderer that can draw bloom.
void Bloom_BeginTextures(bool) {
    cse::bloom::ForgetTextures();
}

void Bloom_AddTexture(const texture_s& texture, const std::uint8_t* texels, const std::uint8_t* palette) {
    cse::bloom::RememberTexture(texture, texels, palette);
}

#include "client_loader.inc"
#endif

#include "server_hulls.inc"
#include "server_visibility.inc"
#include "player_hulls.inc"
#include "surface_at_point.inc"

#if !defined(CSE_DEDICATED_ENGINE)
constexpr int LightStyles = 256;
constexpr int NormalLight = 264;
constexpr int LightMapPixelBytes = 4;

static cl_entity_t worldEntity;
cl_entity_t* currententity = &worldEntity;
model_t* currentmodel;
mvertex_t* r_pcurrentvertbase;
mleaf_t* r_viewleaf;
mleaf_t* r_oldviewleaf;
mplane_t* lightplane;
msurface_t* skychain;
msurface_t* waterchain;
msurface_t* warpface;
vec3_t lightspot;
vec3_t modelorg;
dlight_t cl_dlights[MAX_DLIGHTS];
int d_lightstylevalue[LightStyles];
int lightgammatable[1024];
int r_framecount;
int r_visframecount;
int r_dlightactive;
int r_dlightframecount;
int mirrortexturenum;
int nColinElim;
int TEXTURE0_SGIS;
int TEXTURE1_SGIS;
int gl_lightmap_format;
int lightmap_bytes;
int lightmap_used;
int lightmap_textures[MAX_LIGHTMAPS];
int allocated[MAX_LIGHTMAPS][BLOCK_WIDTH];
int lowest_free[MAX_LIGHTMAPS][BLOCK_WIDTH];
qboolean lightmap_modified[MAX_LIGHTMAPS];
byte lightmaps[LightMapPixelBytes * MAX_LIGHTMAPS * BLOCK_WIDTH * BLOCK_HEIGHT];
qboolean filterMode;
qboolean gl_texsort = TRUE;
qboolean mirror;
static qboolean wasUsingShaders;
float filterBrightness;
float filterColorBlue;
float filterColorGreen;
float filterColorRed;
cvar_t gl_keeptjunctions;
cvar_t gl_monolights;
cvar_t gl_overbright;
cvar_t r_fullbright;
cvar_t r_novis;
cvar_t v_lightgamma = {const_cast<char*>("lightgamma"), const_cast<char*>("2.5"), 0, 2.5f, nullptr};

namespace cse {
namespace render {
void ClearBackendSurfaceMeshes() {}
}
}

template <class Result, class... Arguments> static Result APIENTRY IgnoreCall(Arguments...) {
    return Result();
}

decltype(qglPixelStorei) qglPixelStorei = IgnoreCall;
decltype(qglTexImage2D) qglTexImage2D = IgnoreCall;
decltype(qglTexParameterf) qglTexParameterf = IgnoreCall;

void GL_Bind(int) {}
void GL_SelectTexture(GLenum) {}
void R_LoadShaders() {}
void R_StoreEfrags(efrag_t**) {}
void R_DrawSequentialPoly(msurface_t*, int, qboolean) {}

GLuint GL_GenTexture() {
    return 1;
}

qboolean R_UsingShaders() {
    return FALSE;
}

qboolean R_CullBox(vec_t*, vec_t*) {
    return FALSE;
}

int32 RandomLong(int32 low, int32) {
    return low + 1;
}

model_t* CL_GetModelByIndex(int index) {
    return cl.model_precache[index];
}

#include "lights.inc"
#include "water.inc"
#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH(L"engine\\GL_RSURF.C")
#include "surfaces.inc"
#endif

namespace {
struct Point {
    vec3_t position;
};

void Reset() {
    TEX_CleanupWadInfo();
    CM_FreePAS();
    std::free(wadpath);
    wadpath = nullptr;
    for (int index = 0; index < mod_numknown; ++index) {
        mod_known[index] = {};
        mod_known_info[index] = {};
    }
    mod_numknown = 0;
    hunk.clear();
    hunkUsed = 0;
    com_token[0] = '\0';
    com_ignorecolons = FALSE;
    s_com_token_unget = FALSE;
    std::memset(fatpvs, 0, sizeof(fatpvs));
    std::memset(fatpas, 0, sizeof(fatpas));
    missingTexture = {};
    missingTexture.width = 16;
    missingTexture.height = 16;
}

model_t* Load(const std::uint8_t* data, std::size_t size, const char* game) {
    constexpr int CountOfThePreviousMap = 5;
    Reset();
    std::strcpy(com_gamedir, game);
    std::strcpy(sv.modelname, MapName);
    model_t* map = Mod_FindName(FALSE, MapName);
    // A map can take the place of another one, and the loader must replace all that is left of it.
    map->numtextures = CountOfThePreviousMap;
    map->numsurfaces = CountOfThePreviousMap;
    map->numnodes = CountOfThePreviousMap;
    map->numleafs = CountOfThePreviousMap;
    loadmodel = map;
    std::vector<byte> bytes(data, data + size);
    try {
#if defined(CSE_DEDICATED_ENGINE)
        Mod_LoadBrushModel(map, bytes.data(), static_cast<int>(bytes.size()));
#else
        std::strcpy(cl.levelname, MapName);
        if (!Mod_LoadBrushModel(map, bytes.data(), static_cast<int>(bytes.size()))) {
            return nullptr;
        }
#endif
    } catch (const EngineError&) {
        return nullptr;
    }
    // The client only disconnects when the version is wrong.
    return map->nodes ? map : nullptr;
}

// Places where a player can stand: around the first faces, and fixed ones that a small map leaves outside.
std::vector<Point> Places(const model_t* map) {
    constexpr int Faces = 6;
    constexpr float Distance = 24.0f;
    std::vector<Point> places = {{{0.0f, 0.0f, 0.0f}}, {{8.0f, 4.0f, 40.0f}}, {{700.0f, -300.0f, 900.0f}},
        {{-4000.0f, 4000.0f, 4000.0f}}};
    for (int index = 0; index < std::min(map->numsurfaces, Faces); ++index) {
        const msurface_t& face = map->surfaces[index];
        Point center = {};
        for (int side = 0; side < face.numedges; ++side) {
            const int edge = map->surfedges[face.firstedge + side];
            const float* vertex = map->vertexes[map->edges[std::abs(edge)].v[edge < 0 ? 1 : 0]].position;
            for (int axis = 0; axis < 3; ++axis) {
                center.position[axis] += vertex[axis] / face.numedges;
            }
        }
        for (const float direction : {Distance, -Distance}) {
            Point place = center;
            for (int axis = 0; axis < 3; ++axis) {
                place.position[axis] += face.plane->normal[axis] * direction;
            }
            places.push_back(place);
        }
    }
    return places;
}

void Trace(hull_t* hull, Point start, Point end) {
    trace_t serverTrace = {};
    serverTrace.fraction = 1.0f;
    serverTrace.allsolid = TRUE;
    SV_HullPointContents(hull, hull->firstclipnode, start.position);
    SV_RecursiveHullCheck(hull, hull->firstclipnode, 0.0f, 1.0f, start.position, end.position, &serverTrace);
    pmtrace_t playerTrace = {};
    playerTrace.fraction = 1.0f;
    playerTrace.allsolid = TRUE;
    PM_HullPointContents(hull, hull->firstclipnode, start.position);
    PM_RecursiveHullCheck(hull, hull->firstclipnode, 0.0f, 1.0f, start.position, end.position, &playerTrace);
}

void Move(const std::vector<Point>& places) {
    constexpr int MaximumModels = 4;
    for (int index = 0; index < std::min(mod_numknown, MaximumModels); ++index) {
        model_t& model = mod_known[index];
        for (hull_t& hull : model.hulls) {
            for (std::size_t place = 0; place < places.size(); ++place) {
                try {
                    Trace(&hull, places[place], places[(place + 1) % places.size()]);
                } catch (const EngineError&) {
                    // The game closes with a message when a tree of the map leaves its model.
                }
            }
        }
        for (std::size_t place = 0; place < places.size(); ++place) {
            Point start = places[place];
            Point end = places[(place + 1) % places.size()];
            const msurface_t* face =
                SurfaceAtPoint(&model, model.nodes + model.hulls[0].firstclipnode, start.position, end.position);
            if (face) {
                readBytes = readBytes + face->texinfo->texture->name[0];
            }
        }
    }
}

void See(model_t* map, const std::vector<Point>& places) {
    // The cost grows with the third power of the number of leaves.
    constexpr int MaximumLeaves = 512;
    if (map->numleafs > MaximumLeaves) {
        return;
    }
    static edict_t entity;
    try {
        CM_CalcPAS(map);
        for (Point place : places) {
            constexpr float BoxSize = 128.0f;
            SV_PointLeafnum(place.position);
            SV_FatPAS(place.position);
            entity = {};
            for (int axis = 0; axis < 3; ++axis) {
                entity.v.absmin[axis] = place.position[axis] - BoxSize;
                entity.v.absmax[axis] = place.position[axis] + BoxSize;
            }
            int topNode = -1;
            entity.headnode = -1;
            SV_FindTouchedLeafs(&entity, map->nodes, &topNode);
            if (entity.num_leafs > MAX_ENT_LEAFS) {
                entity.headnode = topNode;
                entity.num_leafs = 0;
                std::memset(entity.leafnums, -1, sizeof(entity.leafnums));
            }
            SV_CheckVisibility(&entity, SV_FatPVS(place.position));
            // An entity in too many leaves is seen when any leaf below its node is.
            entity.headnode = 0;
            entity.num_leafs = 0;
            std::memset(entity.leafnums, -1, sizeof(entity.leafnums));
            SV_CheckVisibility(&entity, SV_FatPVS(place.position));
        }
    } catch (const EngineError&) {
        // The game closes with a message when the visibility data is damaged.
    }
}

#if !defined(CSE_DEDICATED_ENGINE)
// Reads all light that smooth light takes from other faces, and checks where it goes.
void ReadBorders(const model_t& map) {
    const auto luxelsAlong = [](const msurface_t& face, int axis) { return face.extents[axis] / LightmapUnits + 1; };
    const cse::smoothlight::Borders borders = cse::smoothlight::FindBorders(map);
    for (std::size_t lit = 0; lit + 1 < borders.firstRun.size(); ++lit) {
        const int width = luxelsAlong(map.surfaces[lit], 0) + 2;
        const int height = luxelsAlong(map.surfaces[lit], 1) + 2;
        for (int index = borders.firstRun[lit]; index < borders.firstRun[lit + 1]; ++index) {
            const cse::smoothlight::BorderRun& run = borders.runs[index];
            const msurface_t& face = map.surfaces[run.surface];
            const int size = luxelsAlong(face, 0) * luxelsAlong(face, 1);
            for (int number = 0; number < run.count; ++number) {
                const int luxel = run.firstLuxel + number * run.luxelStep;
                const int place = run.firstPlace + number * run.placeStep;
                const int x = place % width;
                const int y = place / width;
                const bool isInBorder = place >= 0 && y < height
                    && (x == 0 || x == width - 1 || y == 0 || y == height - 1);
                if (luxel < 0 || luxel >= size || !isInBorder) {
                    std::abort();
                }
                for (int style = 0; style < MAXLIGHTMAPS && face.styles[style] != UINT8_MAX; ++style) {
                    readBytes = readBytes + face.samples[style * size + luxel].r;
                }
            }
        }
    }
}

// Finds the lamps and reads what a view takes from them.
void FindLamps(const model_t& map) {
    const cse::bloom::WorldLamps lamps = cse::bloom::FindWorldLamps(map);
    if (lamps.surfaces.size() > cse::bloom::kMostSurfaceLamps || lamps.sprites.size() > cse::bloom::kMostSpriteLamps ||
        !std::is_sorted(lamps.surfaces.begin(), lamps.surfaces.end(),
            [](const cse::bloom::WorldLamp& a, const cse::bloom::WorldLamp& b) {
                return a.surface < b.surface;
            })) {
        std::abort();
    }
    std::size_t corners = lamps.sprites.size() * cse::bloom::kDiscCorners;
    for (const auto& [lamp, drawn] : lamps.surfaces) {
        corners += drawn.size();
        const bool isInMap = lamp >= map.surfaces && lamp < map.surfaces + map.numsurfaces;
        if (!isInMap || !lamp->polys || drawn.empty() || drawn.size() > cse::bloom::kMostLampCorners ||
            !std::is_sorted(drawn.begin(), drawn.end()) ||
            drawn.back() >= static_cast<std::size_t>((std::max)(lamp->polys->numverts, 0)) ||
            !cse::bloom::IsBright(cse::bloom::LookOf(*lamp->texinfo->texture))) {
            std::abort();
        }
    }
    if (corners > cse::bloom::kMostDrawnCorners) {
        std::abort();
    }
    for (const cse::bloom::SpriteLamp& sprite : lamps.sprites) {
        if (!std::isfinite(sprite.place[0] + sprite.place[1] + sprite.place[2]) || !std::isfinite(sprite.behind)) {
            std::abort();
        }
    }
}

void Draw(model_t* map, const std::vector<Point>& places) {
    constexpr int FirstModel = 1;
    std::fill(std::begin(d_lightstylevalue), std::end(d_lightstylevalue), NormalLight);
    std::memset(static_cast<void*>(cl_dlights), 0, sizeof(cl_dlights));
    std::memset(allocated, 0, sizeof(allocated));
    cl.model_precache[FirstModel] = map;
    cl.time = 1.0;
    r_visframecount = 0;
    r_dlightactive = 1;
    r_dlightframecount = 1;
    r_viewleaf = nullptr;
    r_oldviewleaf = nullptr;
    skychain = nullptr;
    waterchain = nullptr;
    GL_BuildLightmaps();
    ReadBorders(*map);
    FindLamps(*map);
    for (int index = 0; index < map->numtextures; ++index) {
        if (map->textures[index]) {
            map->textures[index]->texturechain = nullptr;
        }
    }
    for (Point place : places) {
        Point below = place;
        constexpr float LightDistance = 2048.0f;
        below.position[2] -= LightDistance;
        if (map->lightdata) {
            RecursiveLightPoint(map->nodes, place.position, below.position);
        }
        ++r_framecount;
        dlight_t& light = cl_dlights[0];
        VectorCopy(place.position, light.origin);
        VectorCopy(place.position, modelorg);
        light.radius = 300.0f;
        light.color = {255, 200, 100};
        R_MarkLights(&light, 1, map->nodes, map->surfaces);
        r_viewleaf = Mod_PointInLeaf(place.position, map);
        R_MarkLeaves();
        R_RecursiveWorldNode(map->nodes, FALSE);
    }
    for (int index = 0; index < map->numsurfaces; ++index) {
        msurface_t* face = map->surfaces + index;
        for (const int alternate : {0, 1}) {
            worldEntity.curstate.frame = static_cast<float>(alternate);
            readBytes = readBytes + R_TextureAnimation(face)->width;
        }
        for (const glpoly_t* polygon = face->polys; polygon; polygon = polygon->next) {
            if (polygon->numverts > 0) {
                const float* vertices = &polygon->verts[0][0];
                readBytes = readBytes + (vertices[(polygon->numverts - 1) * VERTEXSIZE] > 0.0f);
            }
        }
        if (!(face->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWTILED))) {
            // A moving light changes the light map of the face.
            const int row = face->light_t + face->lightmaptexturenum * BLOCK_HEIGHT;
            face->dlightframe = r_framecount;
            R_BuildLightMap(face, lightmaps + LightMapPixelBytes * (face->light_s + row * BLOCK_WIDTH),
                BLOCK_WIDTH * LightMapPixelBytes);
        }
    }
}
#endif

void Use(model_t* map) {
    sv.worldmodel = map;
    const std::vector<Point> places = Places(map);
    Move(places);
    See(map, places);
#if !defined(CSE_DEDICATED_ENGINE)
    cl.worldmodel = map;
    try {
        Draw(map, places);
    } catch (const EngineError&) {
        // Too many light maps or damaged visibility data.
    }
    cl.worldmodel = nullptr;
#endif
    sv.worldmodel = nullptr;
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    g_engdstAddrs.pfnAngleVectors = IgnoreAngleVectors;
    for (const char* game : {GameFolder, BlueShiftFolder}) {
        if (model_t* map = Load(data, size, game)) {
            Use(map);
            break;
        }
    }
    Reset();
    return 0;
}
