// The functions under test are copied from the engine sources by run_tests.py.
#include "gl_model.h"
#include "glquake.h"
#include "common.h"
#include "conprint.h"
#include "draw.h"
#include "wad.h"
#include "bspfile.h"
#include "client.h"
#include "decals.h"
#include "sys.h"
#include "zone.h"
#if !defined(SURFACE_LIMITS_BASELINE)
#include "decal_lumps.h"
#endif

#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

#define SUBDIVIDE_SIZE 64
#define MAX_CLIP_VERTS 64
#define ON_EPSILON 0.1
#define SIDE_FRONT 0
#define SIDE_BACK 1
#define SIDE_ON 2
#define LEFT_EDGE 0
#define RIGHT_EDGE 1
#define TOP_EDGE 2
#define BOTTOM_EDGE 3

struct EngineError {};

client_state_t cl;
msurface_t* warpface;
vec3_t vec3_origin;
vec3_t skyclip[6] = {{1, 1, 0}, {1, -1, 0}, {0, -1, 1}, {0, 1, 1}, {1, 0, 1}, {-1, 0, 1}};
cvar_t r_decals;
int r_dlightframecount = 1;
particle_t* free_particles;
particle_t* gpActiveTracers;

static std::vector<std::unique_ptr<byte[]>> memory;
static std::vector<std::vector<float>> skyPolygons;
static int hunkBytes;
static int boundTexture;

void Sys_Error(const char*, ...) {
    throw EngineError();
}

void Con_Printf(const char*, ...) {}
void Con_DPrintf(const char*, ...) {}

void* Hunk_Alloc(int bytes) {
    constexpr int kHunkBytes = 64 * 1024 * 1024;
    hunkBytes += bytes;
    if (hunkBytes > kHunkBytes) {
        throw EngineError();
    }
    memory.emplace_back(new byte[bytes]());
    return memory.back().get();
}

void DrawSkyPolygon(int count, float* vertices) {
    skyPolygons.emplace_back(vertices, vertices + count * 3);
}

void Q_memcpy(void* target, const void* source, int bytes) {
    std::memcpy(target, source, static_cast<std::size_t>(bytes));
}

void Q_memset(void* target, int value, int bytes) {
    std::memset(target, value, static_cast<std::size_t>(bytes));
}

int Q_strcmp(const char* first, const char* second) {
    return std::strcmp(first, second);
}

void Q_strncpy(char* target, const char* source, int count) {
    std::strncpy(target, source, static_cast<std::size_t>(count));
}

#include "polygons.inc"

#if defined(SURFACE_LIMITS_COMPARE)
namespace previous {
#include "previous_polygons.inc"
}
#endif

namespace {

// A polygon in the texture plane of a decal, with the layout of the renderer.
struct Face {
    std::vector<byte> storage;
    msurface_t surface{};
    mtexinfo_t info{};
    texture_t texture{};
    texture_t decalTexture{};
    decal_t decal{};

    explicit Face(const std::vector<std::pair<float, float>>& points) {
        constexpr std::size_t kIncludedVertices = 4;
        const std::size_t extra = points.size() > kIncludedVertices ? points.size() - kIncludedVertices : 0;
        storage.resize(sizeof(glpoly_t) + extra * VERTEXSIZE * sizeof(float));
        auto* polygon = reinterpret_cast<glpoly_t*>(storage.data());
        polygon->numverts = static_cast<int>(points.size());
        for (std::size_t i = 0; i < points.size(); ++i) {
            float* vertex = &polygon->verts[0][0];
            vertex += i * VERTEXSIZE;
            vertex[0] = points[i].first * 64.0f;
            vertex[1] = points[i].second * 64.0f;
            vertex[3] = points[i].first;
            vertex[4] = points[i].second;
        }
        texture.width = 64;
        texture.height = 64;
        decalTexture.width = 64;
        decalTexture.height = 64;
        info.texture = &texture;
        surface.texinfo = &info;
        surface.polys = polygon;
        decal.scale = 1.0f;
    }
};

std::vector<std::pair<float, float>> Circle(int count, float centerX, float centerY, float radius) {
    std::vector<std::pair<float, float>> points;
    for (int i = 0; i < count; ++i) {
        const double angle = 2.0 * 3.14159265358979 * i / count;
        points.emplace_back(centerX + radius * static_cast<float>(std::cos(angle)),
            centerY + radius * static_cast<float>(std::sin(angle)));
    }
    return points;
}

// Enters and leaves the decal with every vertex.
std::vector<std::pair<float, float>> Zigzag(int count) {
    std::vector<std::pair<float, float>> points;
    for (int i = 0; i < count; ++i) {
        points.emplace_back(i % 2 == 0 ? -1.0f : 0.5f, 0.25f + 0.5f * i / count);
    }
    return points;
}

int ClipDecal(Face& face, float* target = nullptr) {
    int count = -1;
    R_DecalVertsClip(target, &face.decal, &face.surface, &face.decalTexture, &count);
    return count;
}

void DecalOnRoundFace() {
    for (int sides : {3, 4, 28, 32, 64}) {
        Face face(Circle(sides, 0.5f, 0.5f, 0.55f));
        const int count = ClipDecal(face);
        assert(count >= 3 && count <= sides + 4);
    }
}

void DecalOnHugeFace() {
    Face face(Circle(200, 0.5f, 0.5f, 0.55f));
    assert(ClipDecal(face) == 0);
}

void DecalOnFoldedFace() {
    Face face(Zigzag(64));
    assert(ClipDecal(face) > 0);
}

void DecalInCache() {
    Face face(Circle(12, 0.5f, 0.5f, 0.55f));
    std::vector<float> cache(4 * VERTEXSIZE);
    assert(ClipDecal(face, cache.data()) <= 4);
}

struct Warp {
    msurface_t surface{};
    mtexinfo_t info{};

    Warp() {
        memory.clear();
        hunkBytes = 0;
        info.vecs[0][0] = 1.0f;
        info.vecs[1][1] = 1.0f;
        surface.texinfo = &info;
        warpface = &surface;
    }

    int Subdivide(std::vector<float> vertices) {
        const int count = static_cast<int>(vertices.size() / 3);
        vertices.resize(64 * 3 + 3);
        SubdividePolygon(count, vertices.data());
        int polygons = 0;
        for (const glpoly_t* polygon = surface.polys; polygon; polygon = polygon->next) {
            ++polygons;
        }
        return polygons;
    }
};

std::vector<float> Square(float x, float y, float size) {
    return {x, y, 0, x + size, y, 0, x + size, y + size, 0, x, y + size, 0};
}

void WaterFace() {
    Warp warp;
    assert(warp.Subdivide(Square(0, 0, 256)) == 16);
}

void WaterFaceFarAway() {
    for (float distance : {20000.0f, -20000.0f, 1.0e9f, -1.0e12f}) {
        Warp warp;
        assert(warp.Subdivide(Square(distance, distance, 32)) == 1);
    }
}

void WaterFaceWithoutEnd() {
    for (float size : {1.0e7f, 1.0e20f, 3.0e38f}) {
        Warp warp;
        assert(warp.Subdivide(Square(0, 0, size)) == 1);
    }
}

void WaterFaceFolded() {
    Warp warp;
    std::vector<float> vertices;
    for (int i = 0; i < 60; ++i) {
        vertices.insert(vertices.end(), {i % 2 == 0 ? -100.0f : 100.0f, static_cast<float>(i), 0.0f});
    }
    assert(warp.Subdivide(vertices) > 0);
}

void WaterFaceWithManyVertices() {
    Warp warp;
    std::vector<float> vertices;
    for (const auto& point : Circle(64, 0, 0, 100)) {
        vertices.insert(vertices.end(), {point.first, point.second, 0.0f});
    }
    assert(warp.Subdivide(vertices) == 1);
}

int ClipSky(std::vector<float> vertices) {
    const int count = static_cast<int>(vertices.size() / 3);
    vertices.resize(std::max<std::size_t>(vertices.size(), 63 * 3) + 3);
    skyPolygons.clear();
    ClipSkyPolygon(count, vertices.data(), 0);
    return static_cast<int>(skyPolygons.size());
}

void SkyFace() {
    assert(ClipSky({-100, -100, 50, 100, -100, 50, 100, 100, 50, -100, 100, 50}) > 0);
}

void SkyFaceFolded() {
    std::vector<float> vertices;
    for (int i = 0; i < 62; ++i) {
        const float side = i % 2 == 0 ? -100.0f : 100.0f;
        vertices.insert(vertices.end(), {side, side, 1.0f});
    }
    ClipSky(vertices);
}

void SkyFaceWithManyVertices() {
    std::vector<float> vertices(64 * 3, 1.0f);
    assert(ClipSky(vertices) == 0);
}

constexpr int kPoolDecals = 8;
decal_t gDecalPool[MAX_DECALS];
int gDecalCount;
int gDecalFlags;
int gDecalEntity;
#define MAX_DECALSURFS 500
int gDecalSurfCount;
msurface_t* gDecalSurfs[MAX_DECALSURFS];

decal_t* R_DecalIntersect(msurface_t*, int* count, float, float) {
    *count = 0;
    return nullptr;
}

void R_DecalUnlink(decal_t* decal) {
    decal->psurface = nullptr;
}

void R_InsertCustomDecal(decal_t* decal, msurface_t* surface) {
    surface->pdecals = decal;
}

#include "decal_pool.inc"

void DecalsTurnedOff() {
    for (float value : {0.0f, 0.5f, -1.0f, -1.0e30f, std::numeric_limits<float>::quiet_NaN()}) {
        r_decals.value = value;
        msurface_t surface{};
        R_DecalCreate(&surface, 1, 1.0f, 0.0f, 0.0f);
        assert(surface.pdecals == nullptr);
    }
    r_decals.value = kPoolDecals;
    msurface_t surface{};
    R_DecalCreate(&surface, 1, 1.0f, 0.0f, 0.0f);
    assert(surface.pdecals && surface.pdecals->texture == 1);
}

void DecalSurfaces() {
#if !defined(SURFACE_LIMITS_BASELINE)
    msurface_t surface{};
    gDecalSurfCount = 0;
    for (int i = 0; i < MAX_DECALSURFS + 10; ++i) {
        R_AddDecalSurface(&surface);
    }
    assert(gDecalSurfCount == MAX_DECALSURFS);
#endif
}

#include "lights.inc"

void LightOnOtherModel() {
    // A box from its own file: its node refers to its own surfaces, not to those of the world.
    model_t world{};
    std::vector<msurface_t> worldSurfaces(1);
    world.surfaces = worldSurfaces.data();
    cl.worldmodel = &world;
    std::vector<msurface_t> surfaces(8);
    mtexinfo_t info{};
    for (msurface_t& surface : surfaces) {
        surface.texinfo = &info;
        surface.extents[0] = 16;
        surface.extents[1] = 16;
    }
    mplane_t plane{};
    plane.normal[2] = 1.0f;
    mnode_t leaf{};
    leaf.contents = -1;
    mnode_t node{};
    node.plane = &plane;
    node.children[0] = &leaf;
    node.children[1] = &leaf;
    node.numsurfaces = 8;
    dlight_t light{};
    light.radius = 100.0f;
#if defined(SURFACE_LIMITS_BASELINE)
    R_MarkLights(&light, 2, &node);
#else
    R_MarkLights(&light, 2, &node, surfaces.data());
#endif
    assert(surfaces[7].dlightbits == 2 && worldSurfaces[0].dlightbits == 0);
    cl.worldmodel = nullptr;
}

} // namespace

void VGUI2_ResetCurrentTexture() {}

void GL_Bind(int texture) {
    boundTexture = texture;
}

mspriteframe_t* R_GetSpriteFrame(msprite_t* sprite, int) {
    return sprite->frames[0].frameptr;
}

// Smoke only matters for bloom.
bool Bloom_IsSmoke(const model_s&) {
    return false;
}

void Bloom_MarkSmoke(bool) {
}

#include "sprite_texture.inc"
#include "tracer.inc"

namespace {

void SpriteModel() {
    mspriteframe_t frame{};
    frame.gl_texturenum = 5;
    msprite_t sprite{};
    sprite.numframes = 1;
    sprite.frames[0].frameptr = &frame;
    model_t model{};
    model.type = mod_sprite;
    model.cache.data = &sprite;
    assert(R_TriangleSpriteTexture(&model, 0) && boundTexture == 5);

    // A beam or temporary entity can name any precached model.
    std::vector<byte> studio(8);
    model.type = mod_studio;
    model.cache.data = studio.data();
    assert(!R_TriangleSpriteTexture(&model, 0));
    model.type = mod_brush;
    model.cache.data = nullptr;
    assert(!R_TriangleSpriteTexture(&model, 0));
    assert(!R_TriangleSpriteTexture(nullptr, 0));
}

void TracerColor() {
    vec3_t zero{};
    const int colors = static_cast<int>(std::size(gTracerColors));
    for (int color : {-1, 0, colors - 1, colors, colors + 1}) {
        particle_t particle{};
        free_particles = &particle;
        gpActiveTracers = nullptr;
        R_UserTracerParticle(zero, zero, 1.0f, color, 1.0f, 0, nullptr);
        assert((gpActiveTracers != nullptr) == (color >= 0 && color < colors));
    }
}

std::vector<byte> wadFile;
std::size_t wadPosition;
int texturesBuilt;

} // namespace

int FS_Read(void* target, int size, int count, FileHandle_t) {
    const std::size_t wanted = static_cast<std::size_t>(size) * count;
    const std::size_t bytes = wadPosition < wadFile.size() ? std::min(wanted, wadFile.size() - wadPosition) : 0;
    std::memcpy(target, wadFile.data() + wadPosition, bytes);
    wadPosition += bytes;
    return static_cast<int>(bytes);
}

void FS_Seek(FileHandle_t, int position, FileSystemSeek_t) {
    wadPosition = static_cast<std::size_t>(position);
}

unsigned int FS_Size(FileHandle_t) {
    return static_cast<unsigned int>(wadFile.size());
}

FileHandle_t FS_Open(const char*, const char*) {
    wadPosition = 0;
    return reinterpret_cast<FileHandle_t>(1);
}

FileHandle_t FS_OpenPathID(const char* name, const char* mode, const char*) {
    return FS_Open(name, mode);
}

void FS_Close(FileHandle_t) {}

void* Mem_Malloc(std::size_t bytes) {
    return std::malloc(bytes);
}

void* Mem_ZeroMalloc(std::size_t bytes) {
    return std::calloc(1, bytes);
}

char* Mem_Strdup(const char* text) {
    return strdup(text);
}

void* Cache_Check(cache_user_t* user) {
    return user->data;
}

void* Cache_Alloc(cache_user_t* user, int bytes, const char*) {
    return user->data = std::malloc(static_cast<std::size_t>(bytes));
}

void Cache_Free(cache_user_t* user) {
    std::free(user->data);
    user->data = nullptr;
}

void* Hunk_TempAlloc(int bytes) {
    return std::malloc(static_cast<std::size_t>(bytes));
}

char* COM_FileBase_s(const char* path, char* target, int size) {
    std::snprintf(target, static_cast<std::size_t>(size), "%s", path);
    return target;
}

// Reads what the renderer's version reads: the pixels, every mip level and the whole palette.
void Draw_MiptexTexture(cachewad_t* wad, byte* data) {
    miptex_t texture;
    std::memcpy(&texture, data + wad->cacheExtra, sizeof(texture));
    const int pixels = static_cast<int>(texture.width * texture.height);
    const byte* bitmap = data + wad->cacheExtra + texture.offsets[0];
    const byte* palette = bitmap + pixels + (pixels >> 2) + (pixels >> 4) + (pixels >> 6) + 2;
    volatile int sum = 0;
    for (const byte* value = bitmap; value < palette + 768; ++value) {
        sum = sum + *value;
    }
    ++texturesBuilt;
}

#include "wads.inc"

// What the lightmaps are built from and into.
static int builtSurfaces;
static int lightmap_textures[MAX_LIGHTMAPS] = {1};
static qboolean lightmap_modified[MAX_LIGHTMAPS];
static byte lightmaps[4 * MAX_LIGHTMAPS * BLOCK_WIDTH * BLOCK_HEIGHT];
static int allocated[MAX_LIGHTMAPS][BLOCK_WIDTH];
static int lowest_free[MAX_LIGHTMAPS][BLOCK_WIDTH];
static int lightmap_bytes;
static int lightmap_used;
static qboolean wasUsingShaders;
static mvertex_t* r_pcurrentvertbase;
int gl_lightmap_format;
int gl_texsort = 1;
int r_framecount;
model_t* currentmodel;
// No lightmap block is filled here, so nothing is uploaded.
void(APIENTRY* qglPixelStorei)(GLenum, GLint);
void(APIENTRY* qglTexParameterf)(GLenum, GLenum, GLfloat);
void(APIENTRY* qglTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
#if !defined(TEXTURE1_SGIS)
#define TEXTURE0_SGIS 0
#define TEXTURE1_SGIS 1
#endif

namespace lightmap_build {
namespace cse {
namespace render {
void ClearBackendSurfaceMeshes() {}
}
}
void SmoothLight_BeginPages() {}
bool SmoothLight_CreateTexture(int) {
    return false;
}
void R_LoadShaders() {}
qboolean R_UsingShaders() {
    return 0;
}
GLuint GL_GenTexture() {
    return 1;
}
void GL_SelectTexture(GLenum) {}
model_t* CL_GetModelByIndex(int index) {
    return cl.model_precache[index];
}
// As in the engine, whether a surface has light depends on the world.
void GL_CreateSurfaceLightmap(msurface_t*) {
    assert(cl.worldmodel);
    ++builtSurfaces;
}
void BuildSurfaceDisplayList(msurface_t*) {}

#include "lightmaps.inc"
}

namespace {

constexpr int kTextureWidth = 16;
constexpr int kTexturePixels = kTextureWidth * kTextureWidth;
constexpr int kTextureBytes = sizeof(miptex_t) + kTexturePixels + kTexturePixels / 4 + kTexturePixels / 16 +
    kTexturePixels / 64 + 2 + 768;

// A WAD with one texture lump, followed by its directory.
void AuthorWad() {
    // Real files also start the directory at a multiple of four.
    constexpr int kAlignment = 4;
    constexpr int kDirectory = (static_cast<int>(sizeof(wadinfo_t)) + kTextureBytes + kAlignment - 1) /
        kAlignment * kAlignment;
    wadinfo_t header{{'W', 'A', 'D', '3'}, 1, kDirectory};
    wadFile.assign(static_cast<std::size_t>(header.infotableofs), 1);
    std::memcpy(wadFile.data(), &header, sizeof(header));
    miptex_t texture{};
    std::strcpy(texture.name, "{shot1");
    texture.width = kTextureWidth;
    texture.height = kTextureWidth;
    texture.offsets[0] = sizeof(texture);
    std::memcpy(wadFile.data() + sizeof(header), &texture, sizeof(texture));
    const std::uint16_t colors = 256;
    std::memcpy(wadFile.data() + sizeof(header) + kTextureBytes - 768 - 2, &colors, sizeof(colors));
    lumpinfo_t lump{};
    lump.filepos = sizeof(header);
    lump.size = kTextureBytes;
    lump.disksize = kTextureBytes;
    std::strcpy(lump.name, "{SHOT1");
    const auto* bytes = reinterpret_cast<const byte*>(&lump);
    wadFile.insert(wadFile.end(), bytes, bytes + sizeof(lump));
}

template<class T>
T& InWad(std::size_t offset) {
    return *reinterpret_cast<T*>(wadFile.data() + offset);
}

lumpinfo_t& Directory() {
    return InWad<lumpinfo_t>(wadFile.size() - sizeof(lumpinfo_t));
}

void* LoadDecal(int* lumps = nullptr) {
    char wadName[] = "decals.wad";
    char decalName[] = "{shot1";
    static cachewad_t wad;
    wad = {};
    texturesBuilt = 0;
    wadPosition = 0;
    Draw_CacheWadInitFromFile(FileHandle_t(), static_cast<int>(wadFile.size()), wadName, 2, &wad);
    wad.pfnCacheBuild = Draw_MiptexTexture;
    wad.cacheExtra = MIP_EXTRASIZE;
    if (lumps) {
        *lumps = wad.lumpCount;
    }
    return Draw_CacheGet(&wad, Draw_CacheIndex(&wad, decalName));
}

void DecalWad() {
    AuthorWad();
    assert(LoadDecal() && texturesBuilt == 1);
    const int shortPalette = kTextureBytes - 3 * 200;
    AuthorWad();
    Directory().size = shortPalette;
    assert(LoadDecal() && texturesBuilt == 1);
}

void DecalWadSize() {
    for (int width : {-1, 0, 4096, INT_MAX}) {
        AuthorWad();
        InWad<int>(sizeof(wadinfo_t) + offsetof(miptex_t, width)) = width;
        assert(!LoadDecal() && texturesBuilt == 0);
    }
}

void DecalWadPixels() {
    for (int offset : {-100, 0, 1 << 20}) {
        AuthorWad();
        InWad<int>(sizeof(wadinfo_t) + offsetof(miptex_t, offsets)) = offset;
        assert(!LoadDecal() && texturesBuilt == 0);
    }
    AuthorWad();
    Directory().size = 10;
    assert(!LoadDecal() && texturesBuilt == 0);
}

void DecalWadLump() {
    for (int position : {-1, 1 << 20}) {
        AuthorWad();
        Directory().filepos = position;
        int lumps = -1;
        assert(!LoadDecal(&lumps) && lumps == 0);
    }
    for (int size : {-1000, INT_MAX}) {
        AuthorWad();
        Directory().size = size;
        int lumps = -1;
        assert(!LoadDecal(&lumps) && lumps == 0);
    }
}

void DecalWadDirectory() {
    for (int count : {-1, 1000000}) {
        AuthorWad();
        InWad<wadinfo_t>(0).numlumps = count;
        int lumps = -1;
        LoadDecal(&lumps);
        assert(lumps == (count < 0 ? 0 : 1));
    }
    for (int offset : {-1000, 1 << 20}) {
        AuthorWad();
        InWad<wadinfo_t>(0).infotableofs = offset;
        int lumps = -1;
        LoadDecal(&lumps);
        assert(lumps == 0);
    }
}

void TooManyDecalNames() {
    cacheentry_t entries[2]{};
    cachewad_t wad{};
    wad.cache = entries;
    wad.cacheMax = 2;
    char names[][8] = {"a", "b", "c", "b"};
    assert(Draw_CacheIndex(&wad, names[0]) == 0 && Draw_CacheIndex(&wad, names[1]) == 1);
    assert(Draw_CacheIndex(&wad, names[2]) == 0 && Draw_CacheIndex(&wad, names[3]) == 1 && wad.cacheCount == 2);
}

#if defined(SURFACE_LIMITS_COMPARE)
void SamePolygons() {
    std::mt19937 random(1);
    const auto range = [&](float low, float high) {
        return low + (high - low) * static_cast<float>(random() % 100000) / 100000.0f;
    };
    constexpr int kPolygons = 20000;
    constexpr int kLargestStockFace = 28;
    for (int i = 0; i < kPolygons; ++i) {
        const int sides = 3 + static_cast<int>(random() % (kLargestStockFace - 2));
        Face face(Circle(sides, range(-0.5f, 1.5f), range(-0.5f, 1.5f), range(0.1f, 2.0f)));
        face.decal.flags = static_cast<short>(random() % 2 ? FDECAL_HFLIP : FDECAL_CLIPTEST);
        decal_t decal = face.decal;
        int count = 0;
        int previousCount = 0;
        const float* now = R_DecalVertsClip(nullptr, &face.decal, &face.surface, &face.decalTexture, &count);
        const float* before = previous::R_DecalVertsClip(nullptr, &decal, &face.surface, &face.decalTexture,
            &previousCount);
        assert(count == previousCount && face.decal.flags == decal.flags);
        assert(std::memcmp(now, before, count * VERTEXSIZE * sizeof(float)) == 0);

        std::vector<float> points;
        const float x = range(-4000, 4000);
        const float y = range(-4000, 4000);
        for (const auto& point : Circle(sides, x, y, range(8, 600))) {
            points.insert(points.end(), {point.first, point.second, 100.0f});
        }
        std::vector<float> sky = points;
        sky.resize(64 * 3 + 3);
        std::vector<float> previousSky = sky;
        skyPolygons.clear();
        ClipSkyPolygon(sides, sky.data(), 0);
        const auto drawn = skyPolygons;
        skyPolygons.clear();
        previous::ClipSkyPolygon(sides, previousSky.data(), 0);
        assert(drawn == skyPolygons);

        if (i % 10 != 0) {
            continue;
        }
        Warp warp;
        std::vector<float> water = points;
        water.resize(64 * 3 + 3);
        std::vector<float> previousWater = water;
        SubdividePolygon(sides, water.data());
        const glpoly_t* polygon = warp.surface.polys;
        warp.surface.polys = nullptr;
        previous::SubdividePolygon(sides, previousWater.data());
        const glpoly_t* previousPolygon = warp.surface.polys;
        for (; polygon && previousPolygon; polygon = polygon->next, previousPolygon = previousPolygon->next) {
            assert(polygon->numverts == previousPolygon->numverts);
            assert(std::memcmp(polygon->verts, previousPolygon->verts,
                polygon->numverts * VERTEXSIZE * sizeof(float)) == 0);
        }
        assert(!polygon && !previousPolygon);
    }
}
#endif

// A connection that ends while models still load has a map in its precache, but no world yet.
void LightmapsWithoutWorld() {
    mtexinfo_t info{};
    msurface_t surface{};
    surface.texinfo = &info;
    model_t map{};
    std::strcpy(map.name, "maps/test.bsp");
    map.surfaces = &surface;
    map.numsurfaces = 1;
    cl.model_precache[1] = &map;
    builtSurfaces = 0;
    cl.worldmodel = nullptr;
    lightmap_build::GL_BuildLightmaps();
    assert(builtSurfaces == 0);
    cl.worldmodel = &map;
    lightmap_build::GL_BuildLightmaps();
    assert(builtSurfaces == 1);
    cl.worldmodel = nullptr;
    cl.model_precache[1] = nullptr;
}

struct TestCase {
    const char* name;
    void (*run)();
};

const TestCase kCases[] = {
    {"decal on a round face", DecalOnRoundFace},
    {"decal on a face with too many vertices", DecalOnHugeFace},
    {"decal on a folded face", DecalOnFoldedFace},
    {"decal in the cache", DecalInCache},
    {"water face", WaterFace},
    {"water face far away", WaterFaceFarAway},
    {"water face without end", WaterFaceWithoutEnd},
    {"folded water face", WaterFaceFolded},
    {"water face with many vertices", WaterFaceWithManyVertices},
    {"sky face", SkyFace},
    {"folded sky face", SkyFaceFolded},
    {"sky face with many vertices", SkyFaceWithManyVertices},
    {"decals turned off", DecalsTurnedOff},
    {"decal surfaces", DecalSurfaces},
    {"light on another model", LightOnOtherModel},
    {"sprite model", SpriteModel},
    {"tracer color", TracerColor},
    {"decal file", DecalWad},
    {"decal size", DecalWadSize},
    {"decal pixels", DecalWadPixels},
    {"decal lump", DecalWadLump},
    {"decal directory", DecalWadDirectory},
    {"too many decal names", TooManyDecalNames},
    {"lightmaps without a world", LightmapsWithoutWorld},
#if defined(SURFACE_LIMITS_COMPARE)
    {"same polygons", SamePolygons},
#endif
};

} // namespace

int main(int argc, char** argv) {
    for (const TestCase& test : kCases) {
        if (argc > 1 && std::strcmp(argv[1], "list") == 0) {
            std::puts(test.name);
            continue;
        }
        if (argc > 1 && std::strcmp(argv[1], test.name) != 0) {
            continue;
        }
        test.run();
        std::printf("PASS %s\n", test.name);
        std::fflush(stdout);
    }
    return 0;
}
