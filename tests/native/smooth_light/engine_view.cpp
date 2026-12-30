#include "gl_model.h"
#include "glquake.h"
#include "ambient_occlusion.h"
#include "client.h"
#include "cse_feature_drawing.h"
#include "cvar.h"
#include "mathlib.h"
#include "night_vision.h"
#include "render.h"
#include "smooth_light.h"
#include "smooth_light_border.h"
#include "vid.h"
#include "volumetric_fog.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"

#include "engine_view.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace {

using cse::render::SmoothColor;
using view_test::Draw;
using view_test::Place;
using view_test::Texture;
using view_test::Uploads;

constexpr int LightUnit = 1;
constexpr int TextureUnits = 2;
constexpr int NormalStyle = 264;

std::map<int, Texture> textures;
int boundTextures[TextureUnits];
int unit = 0;
int lastTexture = 0;
Uploads uploads;
std::map<int, int> partsOfPages;

std::vector<Draw> draws;
SmoothColor mark = SmoothColor::Off;
int markCalls = 0;
bool gpu = false;
bool tenBitTextures = false;
const std::string failure = "test shader";
bool shadersFail = false;
bool preparationFails = false;
int preparations = 0;
bool highQuality = true;
bool wallsHidden = false;
bool wallsMissed = false;
bool lookingAway = false;
int searches = 0;
int worldDraws = 0;
int borderSearches = 0;
bool overview = false;
std::vector<cl_entity_t> boxes;
cse::render::GpuSession* session = nullptr;
cse::render::RenderThread* renderThread = nullptr;

cvar_t* smoothLight = nullptr;
cvar_t* smoothLightSupported = nullptr;

void Require(bool condition, const char* what) {
    if (!condition) {
        throw std::runtime_error(what);
    }
}

template <class Result = void, class... Arguments> Result APIENTRY Ignore(Arguments...) {
    return Result();
}

Texture& Bound() {
    Require(boundTextures[unit] != 0, "a texture is bound");
    return textures[boundTextures[unit]];
}

void APIENTRY CreateTexture(GLenum, GLint level, GLint internalFormat, GLsizei width, GLsizei height, GLint border,
    GLenum format, GLenum type, const void* pixels) {
    Require(level == 0 && border == 0 && pixels, "a light page is uploaded with texels");
    const std::uint32_t* first = static_cast<const std::uint32_t*>(pixels);
    const std::size_t count = static_cast<std::size_t>(width) * height;
    Bound() = {internalFormat, width, height, format, type, std::vector<std::uint32_t>(first, first + count)};
    ++uploads.whole;
}

void APIENTRY UpdateTexture(GLenum, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
    GLenum type, const void* pixels) {
    Texture& texture = Bound();
    Require(level == 0 && x == 0 && width == texture.width && y >= 0 && height > 0 && y + height <= texture.height,
        "a part of a light page lies inside it");
    Require(format == texture.format && type == texture.type, "a part has the format of its page");
    const std::uint32_t* first = static_cast<const std::uint32_t*>(pixels);
    std::copy_n(first, static_cast<std::size_t>(width) * height,
        texture.texels.begin() + static_cast<std::ptrdiff_t>(y) * width);
    ++uploads.parts;
    uploads.mostPartsOfAPage = std::max(uploads.mostPartsOfAPage, ++partsOfPages[boundTextures[unit]]);
}

void Record(const char* what) {
    draws.push_back({what, mark});
}

} // namespace

// The graphics API. ------------------------------------------------------------

decltype(qglAlphaFunc) qglAlphaFunc = Ignore;
decltype(qglBegin) qglBegin = Ignore;
decltype(qglBlendFunc) qglBlendFunc = Ignore;
decltype(qglClear) qglClear = Ignore;
decltype(qglColor3f) qglColor3f = Ignore;
decltype(qglColor4f) qglColor4f = Ignore;
decltype(qglDepthFunc) qglDepthFunc = Ignore;
decltype(qglDepthMask) qglDepthMask = Ignore;
decltype(qglDisable) qglDisable = Ignore;
decltype(qglEnable) qglEnable = Ignore;
decltype(qglEnd) qglEnd = Ignore;
decltype(qglFinish) qglFinish = Ignore;
decltype(qglMTexCoord2fSGIS) qglMTexCoord2fSGIS = Ignore;
decltype(qglPixelStorei) qglPixelStorei = Ignore;
decltype(qglPopMatrix) qglPopMatrix = Ignore;
decltype(qglPushMatrix) qglPushMatrix = Ignore;
decltype(qglTexCoord2f) qglTexCoord2f = Ignore;
decltype(qglTexEnvf) qglTexEnvf = Ignore;
decltype(qglTexImage2D) qglTexImage2D = CreateTexture;
decltype(qglTexParameterf) qglTexParameterf = Ignore;
decltype(qglTexSubImage2D) qglTexSubImage2D = UpdateTexture;
decltype(qglVertex3fv) qglVertex3fv = Ignore;

// What the engine functions use. -----------------------------------------------

#define GL_INTENSITY 0x8049
// In engine functions on Windows.
#define ASSERT_AT(expression, line) Require(expression, "engine assertion at " #line)

client_state_t cl;
client_static_t cls;
viddef_t vid;
refdef_t r_refdef;
cl_entity_t r_worldentity;
cl_entity_t* currententity;
dlight_t cl_dlights[MAX_DLIGHTS];
colorVec gWaterColor;
decltype(g_engdstAddrs) g_engdstAddrs;
int d_lightstylevalue[256];
int lightgammatable[1024];
int lineargammatable[1024];
int screengammatable[1024];
byte texgammatable[256];
vec3_t modelorg;
float gldepthmin;
float r_blend = 1.0f;
float filterBrightness;
float filterColorBlue;
float filterColorGreen;
float filterColorRed;
qboolean envmap;
qboolean filterMode;
qboolean g_bIsCStrike = TRUE;
qboolean gl_texsort;
qboolean mirror;
int c_alias_polys;
int c_brush_polys;
int currenttexture;
int gl_FilterTexture;
int gl_lightmap_format;
int gl_mtexable = 3;
int glheight;
int glwidth;
int glx;
int gly;
int mirrortexturenum = -1;
int r_dlightactive;
int r_dlightframecount;
int r_framecount;
int r_visframecount = 1;
int TEXTURE0_SGIS;
int TEXTURE1_SGIS = LightUnit;
cvar_t chase_active;
cvar_t gl_alphamin;
cvar_t gl_clear;
cvar_t gl_display_lists;
cvar_t gl_flashblend;
cvar_t gl_keeptjunctions;
cvar_t gl_lightholes;
cvar_t gl_max_size;
cvar_t gl_monolights;
cvar_t gl_overbright;
cvar_t gl_polyoffset;
cvar_t gl_reduce_shader_changes;
cvar_t gl_watersides;
cvar_t gl_wireframe;
cvar_t gl_ztrick;
cvar_t r_drawentities;
cvar_t r_dynamic;
cvar_t r_fullbright;
cvar_t r_lightmap;
cvar_t r_norefresh;
cvar_t r_novis;
cvar_t r_shadows;
cvar_t r_speeds;
cvar_t snd_show;
cvar_t sv_cheats;
cvar_t v_brightness;
cvar_t v_gamma;
cvar_t v_lambert;
cvar_t v_lightgamma;
cvar_t v_texgamma;

int allocated[MAX_LIGHTMAPS][BLOCK_WIDTH];
int lowest_free[MAX_LIGHTMAPS][BLOCK_WIDTH];
int lightmap_bytes;
int lightmap_textures[MAX_LIGHTMAPS];
int lightmap_used;
int nColinElim;
byte lightmaps[4 * MAX_LIGHTMAPS * BLOCK_WIDTH * BLOCK_HEIGHT];
qboolean lightmap_modified[MAX_LIGHTMAPS];
glpoly_t* lightmap_polys[MAX_LIGHTMAPS];
struct glRect_t {
    int l, t, w, h;
};
glRect_t lightmap_rectchange[MAX_LIGHTMAPS];
model_t* currentmodel;
msurface_t* skychain;
msurface_t* waterchain;
mvertex_t* r_pcurrentvertbase;
static int gDecalSurfCount;
static GLuint g_fsWorldProgram[8];
static qboolean wasUsingShaders;

void CL_SetDevOverView(refdef_t*) {}
void Con_Printf(const char*, ...) {}
void DrawGLPoly(glpoly_t*) {}
void DrawGLPolyScroll(msurface_t*, cl_entity_t*) {}
void DrawGLSolidPoly(glpoly_t*) {}
void DrawTextureChains() {}
void DT_ClearRenderState() {}
void DT_SetTextureCoordinates(float, float) {}
void EmitWaterPolys(msurface_t*, int) {}
void FilterLightParams() {}
void R_AddDecalSurface(msurface_t*) {}
void R_BlendLightmaps() {}
void R_ClearSkyBox() {}
void R_DrawDecals(qboolean) {}
void R_DrawSurfaceWireframe(glpoly_t*) {}
void R_LoadShaders() {}
void R_RenderBrushPoly(msurface_t*) {}
void R_ReUploadLightmaps() {}
void R_RotateForEntity(vec_t*, cl_entity_t*) {}
void R_UseProgram(GLuint) {}
void S_ExtraUpdate() {}

// Display lists are for OpenGL.
void CseRenderCallList(GLuint) {}
void CseRenderDeleteLists(GLuint, GLsizei) {}
void CseRenderEndList() {}
void CseRenderNewList(GLuint, GLenum) {}

GLuint CseRenderGenLists(GLsizei) {
    return 1;
}

bool AmbientOcclusion_InView() {
    return false;
}

void Q_memset(void* memory, int value, int bytes) {
    std::memset(memory, value, static_cast<std::size_t>(bytes));
}

int DT_SetRenderState(int) {
    return 0;
}

float ScrollOffset(msurface_t*, cl_entity_t*) {
    return 0.0f;
}

qboolean R_CullBox(vec_t* mins, vec_t* maxs);
void R_RenderScene();
void D_FlushCaches();

double Sys_FloatTime() {
    return 0.0;
}

void Sys_Error(const char* format, ...) {
    throw std::runtime_error(std::string("the engine stopped: ") + format);
}

qboolean R_UsingShaders() {
    return FALSE;
}

qboolean CL_IsDevOverviewMode() {
    return overview ? TRUE : FALSE;
}

bool CL_HighEffectQuality() {
    return highQuality;
}

model_t* CL_GetModelByIndex(int index) {
    return cl.model_precache[index];
}

texture_t* R_TextureAnimation(msurface_t* surface) {
    return surface->texinfo->texture;
}

GLuint GL_GenTexture() {
    return ++lastTexture;
}

void GL_Bind(int texture) {
    boundTextures[unit] = texture;
}

void GL_SelectTexture(GLenum target) {
    unit = static_cast<int>(target);
}

void GL_EnableMultitexture() {
    unit = LightUnit;
}

void GL_DisableMultitexture() {
    unit = 0;
}

void* Hunk_Alloc(int bytes) {
    static std::vector<std::unique_ptr<byte[]>> blocks;
    blocks.emplace_back(new byte[static_cast<std::size_t>(bytes)]());
    return blocks.back().get();
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
    (std::string(variable->name) == "gl_smooth_light" ? smoothLight : smoothLightSupported) = variable;
}

void Cvar_DirectSet(cvar_t* variable, const char* value) {
    variable->value = static_cast<float>(std::atof(value));
}

// The renderer. ----------------------------------------------------------------

namespace cse {
namespace render {

struct GpuSession::Impl {};
GpuSession::GpuSession() = default;
GpuSession::~GpuSession() = default;

const std::string* GpuSession::SmoothColorFailure() const {
    return shadersFail ? &failure : nullptr;
}

bool GpuSession::PrepareSmoothColor(std::string& error) {
    std::thread::id drawingThread;
    renderThread->Run([&drawingThread] {
        drawingThread = std::this_thread::get_id();
    });
    Require(std::this_thread::get_id() == drawingThread, "the shaders are created on the thread that draws");
    ++preparations;
    shadersFail = shadersFail || preparationFails;
    error = shadersFail ? failure : "";
    return !shadersFail;
}

bool GpuSession::SamplesRgb10A2() const {
    return tenBitTextures;
}

bool UsingGpu() {
    return gpu;
}

GpuSession* BackendGpuSession() {
    return session;
}

RenderThread* BackendRenderThread() {
    return renderThread;
}

void ClearBackendSurfaceMeshes() {}

void SetBackendSmoothColor(SmoothColor mode) {
    ++markCalls;
    mark = shadersFail ? SmoothColor::Off : mode;
}

} // namespace render
} // namespace cse

// The draws of a view. ----------------------------------------------------------

void R_StoreEfrags(efrag_t**) {
    Record("entity");
}

void VolumetricFog_BeginView() {}
void VolumetricFog_EndView() {}

void R_Clear() {
    Record("clear");
}

void R_PreDrawViewModel() {}

void R_DrawViewModel() {
    Record("weapon");
}

void R_PolyBlend() {
    Record("blend");
}

void cse::nightvision::ApplyToView(int, int, int, int) {
    Record("night vision");
}

#include "view_gamma.inc"
#include "view_lights.inc"
#include "view_surfaces.inc"
#include "view_picture.inc"

void D_FlushCaches() {
    GL_BuildLightmaps();
}

// Only what matters for the light of the map.
void R_RenderScene() {
    ++r_framecount;
    if (!r_refdef.onlyClientDraws) {
        ++worldDraws;
        R_DrawWorld();
        for (cl_entity_t& box : boxes) {
            R_DrawBrushModel(&box);
        }
    }
    Record("sprites");
}

// The map. ---------------------------------------------------------------------

namespace {

constexpr int LuxelUnits = 16;

// The engine's structures for a map.
struct Map {
    model_t world = {};
    model_t box = {}; // The first brush model.
    texture_t texture = {};
    mnode_t nodes[2] = {}; // Of the world and of the box.
    mleaf_t open = {};
    mleaf_t solid = {};
    efrag_t entity = {};
    std::vector<mplane_t> planes;
    std::vector<msurface_t> surfaces;
    std::vector<msurface_t*> marked;
    std::vector<mtexinfo_t> projections;
    std::vector<mvertex_t> corners;
    std::vector<medge_t> edges;
    std::vector<int> surfedges;
    std::vector<dmodel_t> models;
    std::vector<byte> light;
    cse::smoothlight::Borders borders; // For the tests, found when they need them.
};
std::unique_ptr<Map> map;

int Luxels(const msurface_t& surface, int axis) {
    return surface.extents[axis] / LuxelUnits + 1;
}

// Whether the engine gives the surface a place in a light page.
bool HasPlace(const msurface_t& surface) {
    return !(surface.flags & (SURF_DRAWSKY | SURF_DRAWTURB))
        && !((surface.flags & SURF_DRAWTILED) && (surface.texinfo->flags & TEX_SPECIAL));
}

void AddSurface(const light_test::StoredMap& stored, int number) {
    const light_test::StoredSurface& source = stored.surfaces[number];
    msurface_t& surface = map->surfaces[number];
    mtexinfo_t& projection = map->projections[number];
    std::memcpy(projection.vecs, source.projection, sizeof(projection.vecs));
    projection.texture = &map->texture;
    projection.flags = source.textureFlags;
    surface.plane = &map->planes[source.plane];
    surface.flags = source.flags | (source.back ? SURF_PLANEBACK : 0);
    surface.texinfo = &projection;
    const light_test::LuxelGrid grid = GridOf(stored, source);
    for (int axis = 0; axis < light_test::Axes; ++axis) {
        surface.texturemins[axis] = static_cast<short>(grid.first[axis] * LuxelUnits);
        surface.extents[axis] = static_cast<short>((grid.size[axis] - 1) * LuxelUnits);
    }
    std::copy(source.styles.begin(), source.styles.end(), surface.styles);
    if (source.firstLight >= 0) {
        surface.samples = reinterpret_cast<color24*>(map->light.data() + source.firstLight);
    }
    surface.firstedge = static_cast<int>(map->surfedges.size());
    surface.numedges = static_cast<int>(source.corners.size());
    for (const int corner : source.corners) {
        // Two surfaces share an edge in opposite directions, so an edge is used both ways.
        const int index = static_cast<int>(map->edges.size());
        const bool turned = index % 2 != 0;
        map->edges.push_back({});
        map->edges.back().v[turned ? 1 : 0] = static_cast<unsigned short>(corner);
        map->surfedges.push_back(turned ? -index : index);
    }
}

void AddNode(mnode_t& node, const light_test::StoredModel& model) {
    node.visframe = r_visframecount;
    node.plane = map->planes.data();
    node.children[0] = reinterpret_cast<mnode_t*>(&map->solid);
    node.children[1] = reinterpret_cast<mnode_t*>(&map->open);
    node.firstsurface = static_cast<unsigned short>(model.firstSurface);
    node.numsurfaces = static_cast<unsigned short>(model.surfaceCount);
}

void LoadMap(const light_test::StoredMap& stored) {
    map = std::make_unique<Map>();
    for (const light_test::StoredPlane& source : stored.planes) {
        mplane_t plane = {};
        std::copy(source.normal.begin(), source.normal.end(), plane.normal);
        plane.dist = source.distance;
        plane.type = plane.normal[0] == 1.0f ? PLANE_X : PLANE_ANYZ;
        map->planes.push_back(plane);
    }
    for (const light_test::Point& corner : stored.corners) {
        map->corners.push_back({{corner[0], corner[1], corner[2]}});
    }
    map->texture.width = 64;
    map->texture.height = 64;
    map->texture.gl_texturenum = GL_GenTexture();
    map->light = stored.light;
    const int surfaceCount = static_cast<int>(stored.surfaces.size());
    map->surfaces.resize(stored.surfaces.size());
    map->projections.resize(stored.surfaces.size());
    for (int number = 0; number < surfaceCount; ++number) {
        AddSurface(stored, number);
    }
    for (const light_test::StoredModel& source : stored.models) {
        dmodel_t model = {};
        model.firstface = source.firstSurface;
        model.numfaces = source.surfaceCount;
        map->models.push_back(model);
    }
    const light_test::StoredModel& worldModel = stored.models.front();
    for (int wall = 0; wall < worldModel.surfaceCount; ++wall) {
        map->marked.push_back(&map->surfaces[worldModel.firstSurface + wall]);
    }
    map->solid.contents = CONTENTS_SOLID;
    map->open.contents = CONTENTS_EMPTY;
    map->open.visframe = r_visframecount;
    map->open.efrags = &map->entity;
    map->open.firstmarksurface = map->marked.data();
    map->open.nummarksurfaces = worldModel.surfaceCount;
    AddNode(map->nodes[0], worldModel);

    model_t& world = map->world;
    std::strcpy(world.name, "maps/test.bsp");
    world.numsurfaces = surfaceCount;
    world.surfaces = map->surfaces.data();
    world.nodes = map->nodes;
    world.numvertexes = static_cast<int>(map->corners.size());
    world.vertexes = map->corners.data();
    world.numedges = static_cast<int>(map->edges.size());
    world.edges = map->edges.data();
    world.numsurfedges = static_cast<int>(map->surfedges.size());
    world.surfedges = map->surfedges.data();
    world.numplanes = static_cast<int>(map->planes.size());
    world.planes = map->planes.data();
    world.numsubmodels = static_cast<int>(map->models.size());
    world.submodels = map->models.data();
    world.lightdata = reinterpret_cast<color24*>(map->light.data());
    cl.worldmodel = &world;
    cl.model_precache[1] = &world;
    cl.model_precache[2] = nullptr;
    r_worldentity.model = &world;
    if (stored.models.size() > 1) {
        const light_test::StoredModel& boxModel = stored.models[1];
        AddNode(map->nodes[1], boxModel);
        model_t& box = map->box;
        box = world;
        std::strcpy(box.name, "*1");
        box.firstmodelsurface = boxModel.firstSurface;
        box.nummodelsurfaces = boxModel.surfaceCount;
        box.hulls[0].firstclipnode = 1;
        cl.model_precache[2] = &box;
    }
}

// Walls in rows in the plane x = 200, with the box behind them. No two of them share a corner, so none finds light in
// another one. Each has a size of its own, and even light with a slope, so that a wrong place or a wrong wall shows.
light_test::StoredMap WallsAndBox(int seed) {
    constexpr int WallsInRow = 8;
    constexpr int WallSpacing = 256;
    constexpr float WallPlane = 200.0f;
    light_test::StoredMap stored;
    stored.planes = {{{1.0f, 0.0f, 0.0f}, WallPlane}};
    stored.models = {{0, view_test::WallCount}, {view_test::WallCount, view_test::BoxFaces}};
    for (int number = 0; number < view_test::SurfaceCount; ++number) {
        const int width = 17 - number % 3; // Luxels.
        const int height = 17 - number % 5;
        const float left = static_cast<float>(number % WallsInRow * WallSpacing);
        const float top = static_cast<float>(number / WallsInRow * WallSpacing);
        const float right = left + static_cast<float>((width - 1) * LuxelUnits);
        const float bottom = top + static_cast<float>((height - 1) * LuxelUnits);
        light_test::StoredSurface surface;
        surface.back = true; // The player stands below the plane.
        surface.projection[0][1] = 1.0f;
        surface.projection[1][2] = 1.0f;
        for (const light_test::Point& corner : {light_test::Point{WallPlane, left, top}, {WallPlane, right, top},
                 {WallPlane, right, bottom}, {WallPlane, left, bottom}}) {
            surface.corners.push_back(static_cast<int>(stored.corners.size()));
            stored.corners.push_back(corner);
        }
        surface.styles[0] = 0;
        surface.firstLight = static_cast<int>(stored.light.size());
        for (int luxel = 0; luxel < width * height; ++luxel) {
            const int slope = luxel % width + luxel / width;
            for (const int even : {20 + (number * 7 + seed) % 60, 30 + (number * 3 + seed) % 50,
                     25 + (number * 11 + seed) % 40}) {
                stored.light.push_back(static_cast<std::uint8_t>(even + slope));
            }
        }
        stored.surfaces.push_back(surface);
    }
    return stored;
}

// The texels of a surface in its page.
std::vector<std::uint32_t> BlockOf(const msurface_t& surface, const Texture& page) {
    const int texelsPerLuxel = page.width / BLOCK_WIDTH;
    std::vector<std::uint32_t> texels;
    for (int y = 0; y < Luxels(surface, 1) * texelsPerLuxel; ++y) {
        const auto row = page.texels.begin()
            + static_cast<std::ptrdiff_t>(surface.light_t * texelsPerLuxel + y) * page.width
            + surface.light_s * texelsPerLuxel;
        texels.insert(texels.end(), row, row + Luxels(surface, 0) * texelsPerLuxel);
    }
    return texels;
}

} // namespace

namespace cse {
namespace smoothlight {

// smooth_light.cpp calls this in the place of FindBorders.
Borders CountedFindBorders(const model_t& model) {
    ++borderSearches;
    return FindBorders(model);
}

} // namespace smoothlight
} // namespace cse

qboolean R_CullBox(vec_t* mins, vec_t*) {
    searches += mins == map->nodes[0].minmaxs;
    return lookingAway ? TRUE : FALSE;
}

namespace cse {
namespace render {

bool SubmitBackendSurface(const void* identity, const float*, std::size_t, std::size_t, float, bool) {
    int number = 0;
    while (map->surfaces[number].polys != identity) {
        ++number;
    }
    const msurface_t& surface = map->surfaces[number];
    draws.push_back({"surface", mark, number, BlockOf(surface, textures[boundTextures[LightUnit]])});
    return true;
}

} // namespace render
} // namespace cse

// The controls. ----------------------------------------------------------------

namespace view_test {

void Start(bool withRenderer, bool tenBits, const Settings& settings, int seed) {
    Start(withRenderer, tenBits, settings, WallsAndBox(seed));
}

void Start(bool withRenderer, bool tenBits, const Settings& settings, const light_test::StoredMap& stored) {
    static cse::render::GpuSession onlySession;
    static cse::render::RenderThread onlyThread;
    session = &onlySession;
    renderThread = &onlyThread;
    Require(onlyThread.Start(), "the render thread starts");
    gpu = withRenderer;
    tenBitTextures = tenBits;
    shadersFail = false;
    preparationFails = false;
    SetColorFilter(false);
    SmoothLight_Init();
    v_lightgamma.value = 2.5f;
    v_texgamma.value = 2.0f;
    SetLightStyle(NormalStyle);
    SetMovingLight(false);
    HideWalls(false);
    MissWalls(false);
    LookAway(false);
    LoadMap(stored);
    Change(settings);
    GL_BuildLightmaps();
    boxes.clear();
    TakeDraws();
    TakeUploads();
    TakeMarkCalls();
    TakePreparations();
    TakeBorderSearches();
}

void ChangeMap(int seed) {
    boxes.clear();
    SetLightStyle(NormalStyle);
    LoadMap(WallsAndBox(seed));
    GL_BuildLightmaps();
}

void Change(const Settings& settings) {
    smoothLight->value = settings.smoothLight;
    highQuality = settings.effectQuality != 0.0f;
    gl_monolights.value = settings.lightInAlpha;
    v_gamma.value = settings.gamma;
    r_dynamic.value = settings.dynamicLight;
    // As before each picture. Builds the light again if the gamma has changed.
    V_CheckGamma();
}

void FailShaders() {
    shadersFail = true;
}

void FailPreparation() {
    preparationFails = true;
}

int TakePreparations() {
    return std::exchange(preparations, 0);
}

void BuildWithoutMap() {
    model_t* const world = std::exchange(cl.worldmodel, nullptr);
    GL_BuildLightmaps();
    cl.worldmodel = world;
}

Place WallCenter(int wall) {
    const msurface_t& surface = map->surfaces[wall];
    Place center = {};
    for (int side = 0; side < surface.numedges; ++side) {
        const int edge = map->surfedges[surface.firstedge + side];
        const float* corner = map->corners[edge >= 0 ? map->edges[edge].v[0] : map->edges[-edge].v[1]].position;
        center.x += corner[0] / static_cast<float>(surface.numedges);
        center.y += corner[1] / static_cast<float>(surface.numedges);
        center.z += corner[2] / static_cast<float>(surface.numedges);
    }
    return center;
}

void SetMovingLight(bool on, Place place, float radius) {
    dlight_t& light = cl_dlights[0];
    light = {};
    r_dlightactive = on ? 1 : 0;
    if (on) {
        light.origin[0] = place.x;
        light.origin[1] = place.y;
        light.origin[2] = place.z;
        light.radius = radius;
        light.color = {250, 180, 90};
        light.die = 1.0f;
    }
}

void SetLightStyle(int brightness) {
    std::fill(std::begin(d_lightstylevalue), std::end(d_lightstylevalue), brightness);
}

void SetOneLightStyle(int style, int brightness) {
    d_lightstylevalue[style] = brightness;
}

void HideWalls(bool hidden) {
    wallsHidden = hidden;
}

void LookAway(bool away) {
    lookingAway = away;
}

void MissWalls(bool missed) {
    wallsMissed = missed;
}

void SetBoxes(const std::vector<Place>& places, BoxKind kind) {
    const int renderMode = kind == BoxKind::Solid ? kRenderNormal
        : kind == BoxKind::Grating ? kRenderTransAlpha : kRenderTransTexture;
    boxes.assign(places.size(), {});
    for (std::size_t index = 0; index < places.size(); ++index) {
        boxes[index].model = &map->box;
        boxes[index].curstate.rendermode = renderMode;
        boxes[index].origin[0] = places[index].x;
        boxes[index].origin[1] = places[index].y;
        boxes[index].origin[2] = places[index].z;
    }
}

void SetColorFilter(bool on) {
    filterMode = on ? TRUE : FALSE;
}

void DrawView(ViewKind kind) {
    envmap = kind == ViewKind::EnvironmentMap ? TRUE : FALSE;
    overview = kind == ViewKind::DeveloperOverview;
    r_refdef.onlyClientDraws = kind == ViewKind::OnlyClientDraws ? TRUE : FALSE;
    map->open.visframe = wallsHidden || wallsMissed ? 0 : r_visframecount;
    if (wallsMissed) {
        for (msurface_t& surface : map->surfaces) {
            surface.visframe = r_framecount + 1;
        }
    }
    R_PushDlights();
    R_RenderView();
    Require(mark == SmoothColor::Off, "no draw is marked after the view");
}

std::vector<Draw> TakeDraws() {
    return std::exchange(draws, {});
}

bool UpdateWorldOnlyReads() {
    const auto marks = [] {
        std::vector<int> frames = {map->nodes[0].visframe, map->open.visframe, map->solid.visframe};
        for (const msurface_t& surface : map->surfaces) {
            frames.push_back(surface.visframe);
        }
        return frames;
    };
    currententity = &r_worldentity;
    R_PushDlights();
    ++r_framecount;
    const std::vector<int> before = marks();
    const std::size_t drawn = draws.size();
    SmoothLight_UpdateWorld();
    return marks() == before && draws.size() == drawn;
}

std::vector<Texture> Pages() {
    std::vector<Texture> pages;
    for (int page = 0; page < MAX_LIGHTMAPS && allocated[page][0]; ++page) {
        pages.push_back(textures[lightmap_textures[page]]);
    }
    return pages;
}

std::vector<PagePlace> PagePlaces() {
    std::vector<PagePlace> places;
    for (const msurface_t& surface : map->surfaces) {
        if (HasPlace(surface)) {
            places.push_back({surface.lightmaptexturenum, surface.light_s, surface.light_t, Luxels(surface, 0),
                Luxels(surface, 1)});
        }
    }
    return places;
}

PagePlace PlaceBlock(int width, int height) {
    PagePlace place = {0, 0, 0, width, height};
    place.page = AllocBlock(width, height, &place.left, &place.top);
    return place;
}

std::vector<std::uint32_t> LightOf(int surface) {
    const msurface_t& wanted = map->surfaces[surface];
    if (!HasPlace(wanted)) {
        return {};
    }
    return BlockOf(wanted, textures[lightmap_textures[wanted.lightmaptexturenum]]);
}

std::vector<cse::smoothlight::Luxel> LightAround(int surface) {
    using cse::smoothlight::Luxel;
    static constexpr int Scale = 338; // As in R_BuildLightMap without the shaders of OpenGL.
    if (map->borders.firstRun.empty()) {
        map->borders = cse::smoothlight::FindBorders(map->world);
    }
    const cse::smoothlight::Borders& borders = map->borders;
    const auto tableValues = [](const msurface_t& owner, int luxel) {
        unsigned sums[3] = {};
        const int size = Luxels(owner, 0) * Luxels(owner, 1);
        for (int style = 0; style < MAXLIGHTMAPS && owner.styles[style] != 255 && owner.samples; ++style) {
            const color24& stored = owner.samples[style * size + luxel];
            const int brightness = d_lightstylevalue[owner.styles[style]];
            sums[0] += brightness * stored.r;
            sums[1] += brightness * stored.g;
            sums[2] += brightness * stored.b;
        }
        Luxel values;
        for (int channel = 0; channel < 3; ++channel) {
            values.color[channel] = static_cast<std::uint16_t>(LightTableValue(sums[channel], Scale));
        }
        return values;
    };
    const msurface_t& own = map->surfaces[surface];
    const int width = Luxels(own, 0);
    const int height = Luxels(own, 1);
    std::vector<Luxel> light;
    for (int y = -1; y <= height; ++y) {
        for (int x = -1; x <= width; ++x) {
            const bool isInside = x >= 0 && x < width && y >= 0 && y < height;
            light.push_back(isInside ? tableValues(own, y * width + x) : cse::smoothlight::UnknownLuxel);
        }
    }
    for (int index = borders.firstRun[surface]; index < borders.firstRun[surface + 1]; ++index) {
        const cse::smoothlight::BorderRun& run = borders.runs[index];
        for (int luxel = 0; luxel < run.count; ++luxel) {
            light[run.firstPlace + luxel * run.placeStep] =
                tableValues(map->surfaces[run.surface], run.firstLuxel + luxel * run.luxelStep);
        }
    }
    return light;
}

BorderCost MeasureBorders() {
    constexpr int Times = 10;
    BorderCost cost = {1e9, 0, 0};
    for (int time = 0; time < Times; ++time) {
        const auto start = std::chrono::steady_clock::now();
        const cse::smoothlight::Borders borders = cse::smoothlight::FindBorders(map->world);
        const std::chrono::duration<double, std::milli> passed = std::chrono::steady_clock::now() - start;
        cost.milliseconds = std::min(cost.milliseconds, passed.count());
        cost.bytes = borders.firstRun.capacity() * sizeof(borders.firstRun[0])
            + borders.runs.capacity() * sizeof(borders.runs[0])
            + borders.styles.capacity() * sizeof(borders.styles[0]);
        cost.runs = static_cast<int>(borders.runs.size());
    }
    return cost;
}

int TakeBorderSearches() {
    return std::exchange(borderSearches, 0);
}

Uploads TakeUploads() {
    partsOfPages.clear();
    return std::exchange(uploads, {});
}

int TakeSearches() {
    // Drawing goes through the map as well.
    return std::exchange(searches, 0) - std::exchange(worldDraws, 0);
}

int TakeMarkCalls() {
    return std::exchange(markCalls, 0);
}

std::vector<float> LightCoordinates() {
    std::vector<float> coordinates;
    for (const msurface_t& surface : map->surfaces) {
        for (int corner = 0; corner < surface.polys->numverts; ++corner) {
            const float* values = surface.polys->verts[corner];
            coordinates.insert(coordinates.end(), values + 5, values + VERTEXSIZE);
        }
    }
    return coordinates;
}

int WidthOf(int surface) {
    return Luxels(map->surfaces[surface], 0);
}

bool OptionSupported() {
    return smoothLightSupported->value != 0.0f;
}

} // namespace view_test
