#include "quakedef.h"
#include "client.h"
#include "ambient_occlusion.h"
#include "bloom.h"
#include "conprint.h"
#include "cmd.h"
#include "cse_client_features.h"
#include "cse_feature_drawing.h"
#include "cshift.h"
#include "cvar.h"
#include "gl_model.h"
#include "glquake.h"
#include "host.h"
#include "night_vision.h"
#include "render.h"
#include "smooth_light.h"
#include "soft_smoke.h"
#include "sound.h"
#include "sys.h"
#include "volumetric_fog.h"
#include "../pm_shared/pm_movevars.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"

#include "engine_side.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <mutex>
#include <utility>

extern int g_iWaterLevel;

namespace {

using cse::render::FogGrid;
using cse::volfog::FogMap;
using cse::volfog::FogViewFrame;
using fog_views::Draw;
using fog_views::Require;

// Written by both threads.
std::mutex recordsMutex;
std::vector<std::string> events;
std::vector<FogViewFrame> frames;
// The grid that the next draw of the scene would use.
const FogMap* grid = nullptr;
int fills = 0;
bool prepareFails = false;
bool fillFails = false;
int liveRenderers = 0;

std::vector<Draw> draws;
std::string console;
fog_views::FogState fogState;
FogGrid mark = FogGrid::None;
fog_views::Projection projection;
bool developerOverview = false;

std::unique_ptr<cse::render::GpuSession> session;
std::unique_ptr<cse::render::RenderThread> renderThread;
std::unique_ptr<std::promise<void>> gate;
void (*shutdownCallback)() = nullptr;

enum class BakeState {
    Running,
    Ready,
    Failed,
};
std::vector<fog_views::Bake> bakes;
const cse::volfog::FogBake* activeBake = nullptr;
BakeState bakeState = BakeState::Running;
std::shared_ptr<const FogMap> light;

double now = 100.0;
int pauses = 0;
std::function<void()> whenPaused;

void AddEvent(const std::string& event) {
    const std::lock_guard<std::mutex> lock(recordsMutex);
    events.push_back(event);
}

void Record(const std::string& what) {
    const std::lock_guard<std::mutex> lock(recordsMutex);
    draws.push_back({what, fogState, mark, grid, fills});
}

} // namespace

// The graphics API. ------------------------------------------------------------

namespace {

void SetCapability(GLenum capability, bool on) {
    if (capability == GL_FOG) {
        fogState.on = on;
    }
}

template<typename... Values>
void APIENTRY Ignore(Values...) {
}

} // namespace

void (APIENTRY* qglBegin)(GLenum) = [](GLenum) {
    // Only the sky draws like this here.
    Record("sky");
};
void (APIENTRY* qglClear)(GLbitfield) = Ignore;
void (APIENTRY* qglClearColor)(GLclampf, GLclampf, GLclampf, GLclampf) = Ignore;
void (APIENTRY* qglColor3f)(GLfloat, GLfloat, GLfloat) = Ignore;
void (APIENTRY* qglCullFace)(GLenum) = Ignore;
void (APIENTRY* qglDisable)(GLenum) = [](GLenum capability) {
    SetCapability(capability, false);
};
void (APIENTRY* qglEnable)(GLenum) = [](GLenum capability) {
    SetCapability(capability, true);
};
void (APIENTRY* qglEnd)() = Ignore;
void (APIENTRY* qglFinish)() = Ignore;
void (APIENTRY* qglFogf)(GLenum, GLfloat) = [](GLenum name, GLfloat value) {
    if (name == GL_FOG_DENSITY) {
        fogState.density = value;
    }
};
void (APIENTRY* qglFogfv)(GLenum, const GLfloat*) = [](GLenum name, const GLfloat* values) {
    Require(name == GL_FOG_COLOR, "only the color has several values");
    std::copy(values, values + fogState.color.size(), fogState.color.begin());
};
void (APIENTRY* qglFrustum)(GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble) =
    [](GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble nearPlane, GLdouble farPlane) {
        projection.frustum = {left, right, bottom, top, nearPlane, farPlane};
    };
void (APIENTRY* qglGetFloatv)(GLenum, GLfloat*) = [](GLenum name, GLfloat* values) {
    if (name == GL_FOG_COLOR) {
        std::copy(fogState.color.begin(), fogState.color.end(), values);
    }
};
void (APIENTRY* qglHint)(GLenum, GLenum) = Ignore;
GLboolean (APIENTRY* qglIsEnabled)(GLenum) = [](GLenum capability) -> GLboolean {
    return capability == GL_FOG && fogState.on ? GL_TRUE : GL_FALSE;
};
void (APIENTRY* qglLoadIdentity)() = Ignore;
void (APIENTRY* qglMatrixMode)(GLenum) = Ignore;
void (APIENTRY* qglOrtho)(GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble) = Ignore;
void (APIENTRY* qglRotatef)(GLfloat, GLfloat, GLfloat, GLfloat) = Ignore;
void (APIENTRY* qglScalef)(GLfloat, GLfloat, GLfloat) = Ignore;
void (APIENTRY* qglSelectTextureSGIS)(GLenum) = Ignore;
void (APIENTRY* qglTranslatef)(GLfloat, GLfloat, GLfloat) = Ignore;
void (APIENTRY* qglViewport)(GLint, GLint, GLsizei, GLsizei) = [](GLint x, GLint y, GLsizei width, GLsizei height) {
    projection.viewport = {x, y, width, height};
};

void R_SetFogEnabled(qboolean enabled) {
    fogState.on = enabled != FALSE;
}

void R_SetFogMode(int mode) {
    fogState.squared = mode == GL_EXP2;
}

// What the view code uses besides fog. -----------------------------------------

client_state_t cl;
client_static_t cls;
movevars_t movevars;
overviewInfo_t gDevOverview = [] {
    overviewInfo_t overview{};
    overview.zoom = 1.0f;
    return overview;
}();
cshift_t cshift_water{{130, 80, 50}, 128};
refdef_t r_refdef;
cl_entity_t r_worldentity;
mplane_t* mirror_plane;
mleaf_t* r_viewleaf;
mleaf_t* r_oldviewleaf;
qboolean envmap;
qboolean mirror;
qboolean g_bFogSkybox;
qboolean g_bUserFogOn;
qboolean r_cache_thrash;
qboolean filterMode;
float filterBrightness;
float filterColorRed;
float filterColorGreen;
float filterColorBlue;
float flFinalFogColor[4];
float flFogDensity;
float flFogEnd;
float flFogStart;
float gProjectionMatrix[16];
float gScreenToWorld[16];
float gWorldToScreen[16];
float r_world_matrix[16];
float scr_fov_value;
float skymins[2][6];
float skymaxs[2][6];
int c_alias_polys;
int c_brush_polys;
int glheight;
int glwidth;
int glx;
int gly;
int gl_mtexable;
int gD3DMode;
int gSkyTexNumber[6];
int r_framecount;
int skytexorder[6] = {0, 2, 1, 3, 4, 5};
int TEXTURE0_SGIS;
int TEXTURE1_SGIS;
int TEXTURE2_SGIS;
vec3_t r_origin;
vec3_t vpn;
vec3_t vright;
vec3_t vup;
cvar_t gl_cull;
cvar_t gl_envmapsize;
cvar_t gl_flipmatrix;
cvar_t gl_fog;
cvar_t gl_widescreen_yfov;
cvar_t r_drawentities;
cvar_t r_norefresh;
cvar_t r_speeds;
static int isFogEnabled;
constexpr int kNoSkyPalette = -1;
static int skyPaletteIndices[6] = {
    kNoSkyPalette, kNoSkyPalette, kNoSkyPalette, kNoSkyPalette, kNoSkyPalette, kNoSkyPalette};

// Tells tools about each call of AngleVectors.
void IgnoreAngleVectors(const float**, float**, float**, float**) {
}
cl_enginefunc_dst_t g_engdstAddrs = [] {
    cl_enginefunc_dst_t functions{};
    functions.pfnAngleVectors = IgnoreAngleVectors;
    return functions;
}();

void GL_Bind(int) {
}

void GL_DisableMultitexture() {
}

void GL_PaletteSelect(int) {
}

int InvertMatrix(const float*, float*) {
    return 0;
}

void MakeSkyVec(float, float, int) {
}

mleaf_t* Mod_PointInLeaf(vec_t*, model_t*) {
    return nullptr;
}

void R_AnimateLight() {
}

void R_CheckVariables() {
}

void R_ForceCVars(qboolean) {
}

void R_MarkLeaves() {
}

void R_PreDrawViewModel() {
}

void R_SetFrustum() {
}

void SmoothLight_BeginView() {
}

void SmoothLight_EndView() {
}

void S_ExtraUpdate() {
}

void V_CalcBlend() {
}

void CL_SetDevOverView(refdef_t*) {
}

qboolean CL_IsDevOverviewMode() {
    return developerOverview ? TRUE : FALSE;
}

qboolean Host_IsServerActive() {
    return FALSE;
}

double Sys_FloatTime() {
    return now;
}

void Sys_Sleep(int msec) {
    constexpr double kMillisecondsPerSecond = 1000.0;
    now += msec / kMillisecondsPerSecond;
    ++pauses;
    if (whenPaused) {
        whenPaused();
    }
}

[[noreturn]] void Sys_Error(const char* format, ...) {
    throw std::runtime_error(std::string("the view code stops the game: ") + format);
}

void Con_Printf(const char* format, ...) {
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    console += text;
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
    if (std::string(variable->name) == "cl_effect_quality") {
        fog_views::effectQuality = variable;
    } else if (std::string(variable->name) == "cl_cse_volumetric_fog") {
        fog_views::fogSetting = variable;
    }
}

void Cmd_AddCommand(char*, xcommand_t) {
}

// Views with ambient occlusion and bloom have tests of their own.
void AmbientOcclusion_StartRenderer(cse::render::GpuSession&, cse::render::RenderThread&) {
}

void AmbientOcclusion_StopRenderer() {
}

void AmbientOcclusion_BeginView() {
}

cse::EffectSupport AmbientOcclusion_Support() {
    return cse::EffectSupport::No;
}

bool AmbientOcclusion_MayDraw() {
    return false;
}

void Bloom_StartRenderer(cse::render::GpuSession&, cse::render::RenderThread&) {
}

void Bloom_StopRenderer() {
}

void Bloom_BeginView() {
}

void Bloom_DrawView() {
}

cse::EffectSupport Bloom_Support() {
    return cse::EffectSupport::No;
}

bool Bloom_MayDraw() {
    return false;
}

bool R_DrawsSolidWorldFirst() {
    return false;
}

void R_DrawRestAfterSolidWorld() {
}

SoftSmokeSupport SoftSmoke_Support() {
    return SoftSmokeSupport::No;
}

bool SoftSmoke_MayDraw() {
    return false;
}

void SoftSmoke_StartRenderer(cse::render::GpuSession&, cse::render::RenderThread&) {
}

void SoftSmoke_StopRenderer() {
}

// The draws of a view. ----------------------------------------------------------

void R_Clear() {
    Record("clear");
}

void R_DrawSkyBox();

void R_DrawWorld() {
    Record("world");
    std::fill(&skymins[0][0], &skymins[0][0] + 12, -1.0f);
    std::fill(&skymaxs[0][0], &skymaxs[0][0] + 12, 1.0f);
    R_DrawSkyBox();
    // With the world, but after its sky.
    Record("water");
}

void R_DrawEntitiesOnList();
void R_RenderDlights() {
    Record("lights");
}

void R_DrawParticles() {
    Record("particles");
}

void R_DrawTEntitiesOnList(qboolean) {
    Record("glass");
    fog_views::SetClientFog();
}

void ClientDLL_DrawNormalTriangles() {
    Record("triangles");
}

void R_DrawViewModel() {
    Record("weapon");
}

void R_PolyBlend() {
    Record("blend");
}

void cse::nightvision::ApplyToView(int, int, int, int) {
}

#include "engine_view.inc"

void R_DrawEntitiesOnList() {
    Record("entities");
    {
        const StudioAdditiveFog opaque(false);
        Record("model");
    }
    {
        const StudioAdditiveFog additive(true);
        Record("additive");
    }
    Record("next model");
}

// The renderer. ----------------------------------------------------------------

namespace cse {
namespace render {

struct GpuSession::Impl {};

GpuSession::GpuSession() = default;
GpuSession::~GpuSession() = default;

SceneExtent GpuSession::Extent() const {
    return {fog_views::kWidth, fog_views::kHeight};
}

GpuSession* BackendGpuSession() {
    return session.get();
}

RenderThread* BackendRenderThread() {
    return renderThread.get();
}

void SetBackendShutdownCallback(void (*callback)()) {
    shutdownCallback = callback;
}

bool UsingGpu() {
    return session != nullptr;
}

void FlushBackend(bool) {
    AddEvent("flush");
}

void SetBackendFogGrid(FogGrid mode) {
    mark = mode;
}

} // namespace render

namespace volfog {

struct VolumetricFogRenderer::Resources {
    bool ready = false;
    std::shared_ptr<const FogMap> map;
};

VolumetricFogRenderer::VolumetricFogRenderer() : resources_(new Resources) {
    ++liveRenderers;
}

VolumetricFogRenderer::~VolumetricFogRenderer() {
    --liveRenderers;
}

bool VolumetricFogRenderer::Prepare(render::GpuSession& target, std::string& error) {
    AddEvent("prepare");
    Require(&target == session.get(), "the renderer gets the session");
    if (prepareFails) {
        error = "test pipeline";
        return false;
    }
    resources_->ready = true;
    return true;
}

bool VolumetricFogRenderer::Ready() const {
    return resources_->ready;
}

bool VolumetricFogRenderer::SetMap(render::GpuSession& target, std::shared_ptr<const FogMap> map, std::string& error) {
    Require(&target == session.get(), "the renderer gets the session");
    if (resources_->map == map) {
        return true;
    }
    AddEvent(map ? "upload" : "drop");
    {
        const std::lock_guard<std::mutex> lock(recordsMutex);
        grid = nullptr;
    }
    if (map && !resources_->ready) {
        error = "test order";
        return false;
    }
    resources_->map = std::move(map);
    return true;
}

bool VolumetricFogRenderer::Fill(render::GpuSession&, const FogViewFrame& frame, std::string& error) {
    AddEvent("fill");
    const std::lock_guard<std::mutex> lock(recordsMutex);
    grid = nullptr;
    if (fillFails) {
        error = "test fill";
        return false;
    }
    frames.push_back(frame);
    grid = resources_->map.get();
    ++fills;
    return true;
}

void VolumetricFogRenderer::Release(render::GpuSession&) {
    AddEvent("release");
    const std::lock_guard<std::mutex> lock(recordsMutex);
    grid = nullptr;
    resources_->map.reset();
    resources_->ready = false;
}

// The light of a map. ----------------------------------------------------------

FogBake::FogBake(MapCopy copy, const cse::fog::Fog& serverFog, float cell, unsigned threadCount, std::uint64_t steps)
    : map(std::move(copy)), fog(serverFog), sunCell(cell), threads(threadCount), mostSteps(steps) {
    Require(activeBake == nullptr, "one map at a time is worked on");
    Require(threads == 0 && mostSteps == MostBakeSteps, "the bake chooses its limits itself");
    AddEvent("bake");
    activeBake = this;
    bakeState = BakeState::Running;
    light.reset();
    bakes.push_back({map, fog, sunCell});
}

FogBake::~FogBake() {
    AddEvent(bakeState == BakeState::Running ? "cancel" : "end bake");
    activeBake = nullptr;
}

std::shared_ptr<const FogMap> FogBake::Result() const {
    return bakeState == BakeState::Ready ? light : nullptr;
}

bool FogBake::Failed() const {
    return bakeState == BakeState::Failed;
}

} // namespace volfog
} // namespace cse

// The controls. ----------------------------------------------------------------

namespace fog_views {

cvar_t* effectQuality = nullptr;
cvar_t* fogSetting = nullptr;

void StartEngine(bool withRenderer, Threading threading) {
    if (!effectQuality) {
        CL_InitCseFeatureDrawing();
        CL_InitCseFeatures();
        ConnectClientLibrary();
    }
    effectQuality->value = 1.0f;
    fogSetting->value = 1.0f;
    glwidth = kWidth;
    glheight = kHeight;
    r_refdef = {};
    r_refdef.vrect.width = kWidth;
    r_refdef.vrect.height = kHeight;
    scr_fov_value = 90.0f;
    gl_fog.value = 1.0f;
    r_drawentities.value = 1.0f;
    movevars.zmax = 4096.0f;
    SetWaterLevel(0);
    SetGameFog({}, 0.0f);
    SetFog({});
    bakes.clear();
    draws.clear();
    events.clear();
    frames.clear();
    console.clear();
    pauses = 0;
    if (withRenderer) {
        session = std::make_unique<cse::render::GpuSession>();
        renderThread = std::make_unique<cse::render::RenderThread>();
        if (threading == Threading::Threaded) {
            Require(renderThread->Start(), "start the render thread");
        }
        StartRenderer();
    }
}

void StartRenderer() {
    CL_StartCseFeatureDrawing();
}

void StopRenderer() {
    if (shutdownCallback) {
        shutdownCallback();
        shutdownCallback = nullptr;
    }
}

void StopEngine() {
    ReleaseRenderThread();
    ClearMap();
    StopRenderer();
    renderThread.reset();
    session.reset();
    Require(liveRenderers == 0 && activeBake == nullptr, "nothing of volumetric fog is left");
    Require(mark == FogGrid::None && !VolumetricFog_InView(), "no draw is marked after the last view");
}

void ClearMap() {
    VolumetricFog_ClearMap();
    CL_ResetCseFeatures();
    cl.worldmodel = nullptr;
}

void LoadWorld(World& world) {
    cl.worldmodel = &world.model;
    r_worldentity.model = &world.model;
    VolumetricFog_NewMap();
}

void Join(World& world, const char* policy, const char* fogLine) {
    ClearMap();
    if (policy) {
        CL_SetCsePolicy(policy, fogLine);
        CL_SetCseServerinfo("\\pmove\\1");
    } else {
        CL_AllowAllCseFeatures();
    }
    LoadWorld(world);
}

void SetWaterLevel(int level, int levelOfLibrary) {
    cl.waterlevel = level;
    g_iWaterLevel = levelOfLibrary;
}

void SetWaterLevel(int level) {
    SetWaterLevel(level, level);
}

void DrawView() {
    R_RenderView();
    Require(mark == FogGrid::None, "no draw is marked after the view");
}

void SetDeveloperOverview(bool on) {
    developerOverview = on;
}

std::vector<Draw> TakeDraws() {
    return std::exchange(draws, {});
}

std::vector<std::string> TakeEvents() {
    WaitForRenderThread();
    return std::exchange(events, {});
}

std::string TakeConsoleText() {
    return std::exchange(console, {});
}

std::vector<FogViewFrame> TakeFrames() {
    WaitForRenderThread();
    return std::exchange(frames, {});
}

FogState CurrentFog() {
    return fogState;
}

void SetFog(const FogState& fog) {
    fogState = fog;
    // The engine's own switch from the last map.
    g_bUserFogOn = fog.on ? TRUE : FALSE;
    flFogDensity = fog.density;
    std::copy(fog.color.begin(), fog.color.end(), flFinalFogColor);
}

Projection LastProjection() {
    return projection;
}

void FailPreparing(bool fails) {
    prepareFails = fails;
}

void FailFilling(bool fails) {
    fillFails = fails;
}

int LiveRenderers() {
    return liveRenderers;
}

void HoldRenderThread() {
    gate = std::make_unique<std::promise<void>>();
    renderThread->Post([opened = gate->get_future().share()]() {
        opened.wait();
    });
}

void ReleaseRenderThread() {
    if (gate) {
        gate->set_value();
        renderThread->Drain();
        gate.reset();
    }
}

void WaitForRenderThread() {
    if (renderThread) {
        renderThread->Drain();
    }
}

const std::vector<Bake>& Bakes() {
    return bakes;
}

bool IsBaking() {
    return activeBake != nullptr && bakeState == BakeState::Running;
}

const FogMap* FinishBake() {
    Require(IsBaking(), "the light of a map is worked out");
    light = std::make_shared<FogMap>();
    bakeState = BakeState::Ready;
    return light.get();
}

void FailBake() {
    Require(IsBaking(), "the light of a map is worked out");
    bakeState = BakeState::Failed;
}

double Now() {
    return now;
}

void WhenPaused(std::function<void()> work) {
    whenPaused = std::move(work);
}

int Pauses() {
    return pauses;
}

} // namespace fog_views
