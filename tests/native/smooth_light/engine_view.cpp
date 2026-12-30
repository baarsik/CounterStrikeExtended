#include "gl_model.h"
#include "glquake.h"
#include "client.h"
#include "cse_feature_drawing.h"
#include "cvar.h"
#include "mathlib.h"
#include "night_vision.h"
#include "render.h"
#include "smooth_light.h"
#include "vid.h"
#include "volumetric_fog.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"

#include "engine_view.h"

#include <algorithm>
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

constexpr int Corners = 4;
constexpr int LuxelUnits = 16;
constexpr int WallsInRow = 8;
constexpr int WallSpacing = 256;
constexpr float WallPlane = 200.0f;
constexpr int MostWallLuxels = 17 * 17;

struct Map {
    model_t world = {};
    model_t box = {};
    mplane_t wallPlane = {};
    texture_t texture = {};
    mnode_t nodes[2] = {}; // Of the world and of the box.
    mleaf_t open = {};
    efrag_t entity = {};
    mleaf_t solid = {};
    msurface_t surfaces[view_test::SurfaceCount] = {};
    msurface_t* marked[view_test::WallCount] = {};
    mtexinfo_t projections[view_test::SurfaceCount] = {};
    mvertex_t corners[view_test::SurfaceCount * Corners] = {};
    medge_t edges[view_test::SurfaceCount * Corners] = {};
    int surfedges[view_test::SurfaceCount * Corners] = {};
    color24 light[view_test::SurfaceCount * MostWallLuxels] = {};
};
std::unique_ptr<Map> map;

// Sizes in luxels that differ from wall to wall.
int LuxelsAlongY(int surface) {
    return 17 - surface % 3;
}

int LuxelsAlongZ(int surface) {
    return 17 - surface % 5;
}

int FirstY(int surface) {
    return surface % WallsInRow * WallSpacing;
}

int FirstZ(int surface) {
    return surface / WallsInRow * WallSpacing;
}

// Even light from wall to wall and a slope inside each, so that a wrong place or a wrong wall shows.
void AddLight(int surface, int seed) {
    color24* light = map->light + surface * MostWallLuxels;
    const int width = LuxelsAlongY(surface);
    for (int luxel = 0; luxel < width * LuxelsAlongZ(surface); ++luxel) {
        const int slope = luxel % width + luxel / width;
        light[luxel] = {byte(20 + (surface * 7 + seed) % 60 + slope), byte(30 + (surface * 3 + seed) % 50 + slope),
            byte(25 + (surface * 11 + seed) % 40 + slope)};
    }
}

void AddSurface(int number, int seed) {
    msurface_t& surface = map->surfaces[number];
    mtexinfo_t& projection = map->projections[number];
    projection.vecs[0][1] = 1.0f;
    projection.vecs[1][2] = 1.0f;
    projection.texture = &map->texture;
    surface.plane = &map->wallPlane;
    surface.flags = SURF_PLANEBACK; // The player stands below the plane.
    surface.texinfo = &projection;
    surface.texturemins[0] = static_cast<short>(FirstY(number));
    surface.texturemins[1] = static_cast<short>(FirstZ(number));
    surface.extents[0] = static_cast<short>((LuxelsAlongY(number) - 1) * LuxelUnits);
    surface.extents[1] = static_cast<short>((LuxelsAlongZ(number) - 1) * LuxelUnits);
    std::fill(std::begin(surface.styles), std::end(surface.styles), byte(255));
    surface.styles[0] = 0;
    surface.samples = map->light + number * MostWallLuxels;
    surface.firstedge = number * Corners;
    surface.numedges = Corners;
    for (int corner = 0; corner < Corners; ++corner) {
        const int index = number * Corners + corner;
        float* place = map->corners[index].position;
        place[0] = WallPlane;
        place[1] = static_cast<float>(FirstY(number) + (corner == 1 || corner == 2 ? surface.extents[0] : 0));
        place[2] = static_cast<float>(FirstZ(number) + (corner >= 2 ? surface.extents[1] : 0));
        map->edges[index].v[1] = static_cast<unsigned short>(index);
        map->surfedges[index] = -index;
    }
    AddLight(number, seed);
}

void AddNode(mnode_t& node, int firstSurface, int surfaceCount) {
    node.visframe = r_visframecount;
    node.plane = &map->wallPlane;
    node.children[0] = reinterpret_cast<mnode_t*>(&map->solid);
    node.children[1] = reinterpret_cast<mnode_t*>(&map->open);
    node.firstsurface = static_cast<unsigned short>(firstSurface);
    node.numsurfaces = static_cast<unsigned short>(surfaceCount);
}

void LoadMap(int seed) {
    map = std::make_unique<Map>();
    map->wallPlane.normal[0] = 1.0f;
    map->wallPlane.dist = WallPlane;
    map->wallPlane.type = PLANE_X;
    map->texture.width = 64;
    map->texture.height = 64;
    map->texture.gl_texturenum = GL_GenTexture();
    for (int number = 0; number < view_test::SurfaceCount; ++number) {
        AddSurface(number, seed);
    }
    for (int wall = 0; wall < view_test::WallCount; ++wall) {
        map->marked[wall] = &map->surfaces[wall];
    }
    map->solid.contents = CONTENTS_SOLID;
    map->open.contents = CONTENTS_EMPTY;
    map->open.visframe = r_visframecount;
    map->open.efrags = &map->entity;
    map->open.firstmarksurface = map->marked;
    map->open.nummarksurfaces = view_test::WallCount;
    AddNode(map->nodes[0], 0, view_test::WallCount);
    AddNode(map->nodes[1], view_test::WallCount, view_test::BoxFaces);

    model_t& world = map->world;
    std::strcpy(world.name, "maps/test.bsp");
    world.numsurfaces = view_test::SurfaceCount;
    world.surfaces = map->surfaces;
    world.nodes = map->nodes;
    world.vertexes = map->corners;
    world.edges = map->edges;
    world.surfedges = map->surfedges;
    world.lightdata = map->light;
    model_t& box = map->box;
    box = world;
    std::strcpy(box.name, "*1");
    box.firstmodelsurface = view_test::WallCount;
    box.nummodelsurfaces = view_test::BoxFaces;
    box.hulls[0].firstclipnode = 1;

    cl.worldmodel = &world;
    cl.model_precache[1] = &world;
    cl.model_precache[2] = &box;
    r_worldentity.model = &world;
}

} // namespace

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
    const Texture& page = textures[boundTextures[LightUnit]];
    Draw draw = {"surface", mark, number, {}};
    const int texelsPerLuxel = page.width / BLOCK_WIDTH;
    for (int y = 0; y < LuxelsAlongZ(number) * texelsPerLuxel; ++y) {
        const auto row = page.texels.begin()
            + static_cast<std::ptrdiff_t>(surface.light_t * texelsPerLuxel + y) * page.width
            + surface.light_s * texelsPerLuxel;
        draw.light.insert(draw.light.end(), row, row + LuxelsAlongY(number) * texelsPerLuxel);
    }
    draws.push_back(std::move(draw));
    return true;
}

} // namespace render
} // namespace cse

// The controls. ----------------------------------------------------------------

namespace view_test {

void Start(bool withRenderer, bool tenBits, const Settings& settings, int seed) {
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
    LoadMap(seed);
    Change(settings);
    GL_BuildLightmaps();
    boxes.clear();
    TakeDraws();
    TakeUploads();
    TakeMarkCalls();
    TakePreparations();
}

void ChangeMap(int seed) {
    boxes.clear();
    SetLightStyle(NormalStyle);
    LoadMap(seed);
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
    return {WallPlane, FirstY(wall) + map->surfaces[wall].extents[0] / 2.0f,
        FirstZ(wall) + map->surfaces[wall].extents[1] / 2.0f};
}

void SetMovingLight(bool on, Place place) {
    dlight_t& light = cl_dlights[0];
    light = {};
    r_dlightactive = on ? 1 : 0;
    if (on) {
        light.origin[0] = place.x;
        light.origin[1] = place.y;
        light.origin[2] = place.z;
        light.radius = 150.0f;
        light.color = {250, 180, 90};
        light.die = 1.0f;
    }
}

void SetLightStyle(int brightness) {
    std::fill(std::begin(d_lightstylevalue), std::end(d_lightstylevalue), brightness);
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
    return LuxelsAlongY(surface);
}

bool OptionSupported() {
    return smoothLightSupported->value != 0.0f;
}

} // namespace view_test
