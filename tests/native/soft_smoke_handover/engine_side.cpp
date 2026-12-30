// The engine's side: stand-ins for what the service and the view code call, around the production recorder and render
// thread.
#include "quakedef.h"
#include "client.h"
#include "conprint.h"
#include "gl_model.h"
#include "glquake.h"
#include "mem.h"
#include "pm_defs.h"
#include "render.h"
#include "sys.h"
#include "bloom.h"
#include "cse_client_features.h"
#include "cse_feature_drawing.h"
#include "engine_side.h"
#include "interface.h"
#include "soft_smoke.h"
#include "volumetric_fog.h"
#include "render/backend.h"
#include "render/native/frame_stream.h"
#include "render/native/gpu_device.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"
#include "../common/r_studioint.h"

#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace {

// The names of glGetFloatv.
constexpr int kProjectionMatrixName = 0x0BA7;

SDL_GPUDevice* const kDevice = reinterpret_cast<SDL_GPUDevice*>(std::uintptr_t{0x10});
SDL_GPUTexture* const kDepth = reinterpret_cast<SDL_GPUTexture*>(std::uintptr_t{0x20});

// Written by both threads.
std::mutex recordsMutex;
std::vector<std::string> events;
std::vector<handover::engine::Drawn> draws;

void AddEvent(const std::string& event) {
    const std::lock_guard<std::mutex> lock(recordsMutex);
    events.push_back(event);
}

std::string console;
bool allowed = true;
bool highQuality = true;
cse::fog::Fog fogLine;
bool hasFogLine = false;
bool viewInGrid = false;
SDL_GPUSampleCount sceneSamples = SDL_GPU_SAMPLECOUNT_4;
bool depthProvided = true;
bool singleSampleDepthProvided = true;
bool prepareFails = false;
bool drawFails = false;
int liveRenderers = 0;
cse::render::SceneExtent scene;
std::thread::id gameThread;

std::unique_ptr<cse::render::FrameRecorder> recorder;
std::unique_ptr<cse::render::GpuSession> session;
std::unique_ptr<cse::render::RenderThread> renderThread;
std::unique_ptr<std::promise<void>> gate;

bool developerOverview = false;
// What Bloom_MarkSmoke said last.
bool marksSmoke = false;
double farPlane = handover::kFarPlane;

struct SpriteSlot {
    model_t model{};
    // The structure ends with a list of one frame, so more frames need more memory.
    std::vector<std::uint64_t> data;
    std::vector<mspriteframe_t> frames;
    std::vector<std::uint32_t> textures;
};
SpriteSlot sprites[handover::engine::kSpriteSlots];

} // namespace

// What the view code uses besides soft smoke. ----------------------------------

client_state_t cl;
int CL_UPDATE_MASK = 0;
cl_entity_t* currententity = nullptr;
qboolean g_bUserFogOn = FALSE;
r_studio_interface_t* pStudioAPI = nullptr;
playermove_t* pmove = nullptr;
cvar_t r_drawentities;
cvar_t r_traceglow;
vec3_t r_entorigin;
vec3_t r_origin;
vec3_t vup;
vec3_t vpn;
vec3_t vright;
refdef_t r_refdef;
void R_DrawTEntitiesOnList(qboolean clientOnly);
void R_AllocObjects(int most);
void R_DestroyObjects();
void AddTEntity(cl_entity_t* entity);
qboolean envmap = FALSE;

void APIENTRY IgnoreEnable(GLenum) {
}

void APIENTRY IgnoreEnvironment(GLenum, GLenum, GLfloat) {
}

void (APIENTRY* qglEnable)(GLenum capability) = IgnoreEnable;
void (APIENTRY* qglTexEnvf)(GLenum target, GLenum name, GLfloat value) = IgnoreEnvironment;

[[noreturn]] void Unexpected(const char* what) {
    handover::Require(false, std::string("the view code does not call ") + what);
    std::abort();
}

int CL_FxBlend(cl_entity_t*) {
    constexpr int kFull = 255;
    return kFull;
}

pmtrace_t PM_PlayerTrace(float*, float*, int, int) {
    Unexpected("PM_PlayerTrace");
}

void R_DrawAliasModel(cl_entity_t*) {
    Unexpected("R_DrawAliasModel");
}

void R_DrawBrushModel(cl_entity_t*) {
    Unexpected("R_DrawBrushModel");
}

void R_DrawSpriteModel(cl_entity_t*) {
    AddEvent(marksSmoke ? "smoke sprite" : "sprite");
}

void Bloom_MarkSmoke(bool isSmoke) {
    marksSmoke = isSmoke;
}

float* R_GetAttachmentPoint(int, int) {
    Unexpected("R_GetAttachmentPoint");
}

void* Mem_Malloc(size_t bytes) {
    return std::malloc(bytes);
}

void Mem_Free(void* memory) {
    std::free(memory);
}

void Q_memset(void* memory, int value, int bytes) {
    std::memset(memory, value, static_cast<std::size_t>(bytes));
}

void Sys_Error(const char* format, ...) {
    Unexpected(format);
}

void GL_DisableMultitexture() {
}

void R_SetFogEnabled(qboolean) {
}

void Con_DPrintf(const char*, ...) {
}

void Con_Printf(const char* format, ...) {
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    console += text;
}

// VectorScale comes from the particle library, where it does the same.
float Length(const vec_t* vector) {
    return std::sqrt(vector[0] * vector[0] + vector[1] * vector[1] + vector[2] * vector[2]);
}

void ClientDLL_DrawTransparentTriangles() {
    handover::client::DrawTransparentTriangles();
}

qboolean CL_IsDevOverviewMode() {
    return developerOverview ? TRUE : FALSE;
}

double R_ServerFarPlane() {
    return farPlane;
}

bool SoftSmoke_Allowed() {
    return allowed;
}

bool CL_HighEffectQuality() {
    return highQuality;
}

const cse::fog::Fog* CL_CseFog() {
    return hasFogLine ? &fogLine : nullptr;
}

bool VolumetricFog_InView() {
    return viewInGrid;
}

// The engine's own function, with a stand-in for the call into the graphics API. ------

namespace color {

int gRenderMode = kRenderTransAlpha;
float gGlR;
float gGlG;
float gGlB;
float gGlW;
handover::Color bytes{};

void qglColor4ub(GLubyte red, GLubyte green, GLubyte blue, GLubyte alpha) {
    bytes = {red, green, blue, alpha};
}

void qglColor4f(GLfloat, GLfloat, GLfloat, GLfloat) {
    Unexpected("qglColor4f");
}

#include "engine_color.inc"

} // namespace color

// The renderer. ----------------------------------------------------------------

namespace cse {
namespace render {

struct GpuSession::Impl {};

GpuSession::GpuSession() = default;
GpuSession::~GpuSession() = default;

SceneExtent GpuSession::Extent() const {
    return scene;
}

GpuEffectAccess GpuSession::EffectAccess() const {
    GpuEffectAccess access;
    access.device = kDevice;
    access.width = scene.width;
    access.height = scene.height;
    access.samples = sceneSamples;
    access.depth = depthProvided ? kDepth : nullptr;
    return access;
}

const GpuBackendTraits& GpuSession::Traits() const {
    static const GpuBackendTraits traits{};
    return traits;
}

bool SupportsDepthReads(SDL_GPUDevice* device, const GpuBackendTraits&, SDL_GPUSampleCount samples) {
    handover::Require(device == kDevice && samples == SDL_GPU_SAMPLECOUNT_1, "only one sample is left to try");
    return singleSampleDepthProvided;
}

FrameRecorder* BackendRecorder() {
    return recorder.get();
}

void FlushBackend(bool) {
    AddEvent("flush");
    handover::client::NoteSoftSmoke();
}

} // namespace render

namespace softsmoke {

struct SoftSmokeRenderer::Resources {
    bool ready = false;
};

SoftSmokeRenderer::SoftSmokeRenderer() : resources_(new Resources) {
    ++liveRenderers;
}

SoftSmokeRenderer::~SoftSmokeRenderer() {
    --liveRenderers;
}

bool SoftSmokeRenderer::Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples,
    std::uint32_t width, std::uint32_t height, std::string& error) {
    AddEvent("prepare " + std::to_string(width) + "x" + std::to_string(height));
    handover::Require(device == kDevice && samples == sceneSamples &&
        format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, "the renderer gets the properties of the scene");
    if (prepareFails) {
        error = "test pipeline";
        return false;
    }
    resources_->ready = true;
    return true;
}

bool SoftSmokeRenderer::Ready() const {
    return resources_->ready;
}

bool SoftSmokeRenderer::Draw(render::GpuSession& target, const render::GpuEffectAccess& access,
    const SoftSmokeFrame& frame, std::string& error) {
    AddEvent("draw");
    handover::Require(&target == session.get() && access.depth == kDepth && Ready(),
        "the renderer draws into the prepared scene");
    if (drawFails) {
        error = "test draw";
        return false;
    }
    const std::lock_guard<std::mutex> lock(recordsMutex);
    draws.push_back({frame, access.width, access.height, std::this_thread::get_id() != gameThread});
    return true;
}

void SoftSmokeRenderer::Release() {
    AddEvent("release");
    resources_->ready = false;
}

} // namespace softsmoke
} // namespace cse

// The controls. ----------------------------------------------------------------

namespace handover {

std::uint8_t SpriteAlpha(const SpritePixels& pixels, int frame, int pixel) {
    constexpr int kPixelStep = 3;
    constexpr int kFrameStep = 29;
    constexpr int kAlphaCount = 256;
    return static_cast<std::uint8_t>((pixels.seed + pixel * kPixelStep + frame * kFrameStep) % kAlphaCount);
}

namespace engine {
namespace {

using cse::render::Command;
using cse::render::MatrixMode;
using cse::render::Op;
using cse::render::Status;

void Submit(const Command& command) {
    Require(recorder->Submit(command) == Status::Ok, "the recorder takes a command of the test");
}

void SubmitValues(Op operation, std::array<double, 6> values, std::uint32_t argument = 0) {
    Command command;
    command.op = operation;
    command.argument = argument;
    command.values = values;
    Submit(command);
}

void LoadMatrix(MatrixMode mode, const std::array<float, 16>& values) {
    SubmitValues(Op::MatrixMode, {}, static_cast<std::uint32_t>(mode));
    Command command;
    command.op = Op::LoadMatrix;
    command.matrix.values = values;
    Submit(command);
}

std::uint32_t UploadFrame(const SpritePixels& pixels, int frame, int width) {
    std::vector<std::uint32_t> names;
    Require(recorder->GenerateTextures(1, names) == Status::Ok && names.size() == 1, "name a texture");
    Command bind;
    bind.op = Op::BindTexture;
    bind.argument = static_cast<std::uint32_t>(cse::render::TextureTarget::Texture2D);
    bind.second = names[0];
    Submit(bind);
    Command image;
    image.op = Op::TextureImage;
    image.argument = static_cast<std::uint32_t>(cse::render::TextureTarget::Texture2D);
    image.upload.width = width;
    image.upload.height = pixels.height;
    constexpr std::uint8_t kWhite = 255;
    constexpr std::uint8_t kOpaque = 255;
    const bool last = frame == pixels.frames - 1;
    for (int pixel = 0; pixel < width * pixels.height; ++pixel) {
        const std::uint8_t alpha = last && pixels.opaque ? kOpaque : SpriteAlpha(pixels, frame, pixel);
        const bool colored = last && (!pixels.hiddenColor || alpha == 0);
        for (const std::uint8_t channel : pixels.color) {
            image.upload.bytes.push_back(colored ? channel : kWhite);
        }
        image.upload.bytes.push_back(alpha);
    }
    Submit(image);
    return names[0];
}

} // namespace

void Start(Threading threading) {
    gameThread = std::this_thread::get_id();
    allowed = true;
    highQuality = true;
    sceneSamples = SDL_GPU_SAMPLECOUNT_4;
    depthProvided = true;
    singleSampleDepthProvided = true;
    prepareFails = false;
    drawFails = false;
    developerOverview = false;
    scene = {kSceneWidth, kSceneHeight};
    g_bUserFogOn = FALSE;
    hasFogLine = false;
    viewInGrid = false;
    cl.waterlevel = 0;
    r_drawentities.value = 1.0f;
    recorder = std::make_unique<cse::render::FrameRecorder>();
    cse::render::FrameInfo info;
    info.serial = 1;
    info.displayEpoch = 1;
    info.width = kSceneWidth;
    info.height = kSceneHeight;
    Require(recorder->BeginFrame(info) == Status::Ok, "begin the frame of the test");
    session = std::make_unique<cse::render::GpuSession>();
    renderThread = std::make_unique<cse::render::RenderThread>();
    if (threading == Threading::Threaded) {
        Require(renderThread->Start(), "start the render thread");
    }
    StartSmokeService();
}

void StartSmokeService() {
    SoftSmoke_StartRenderer(*session, *renderThread);
}

void StopSmokeService() {
    SoftSmoke_StopRenderer();
}

void Stop() {
    Release();
    StopSmokeService();
    renderThread.reset();
    for (int slot = 0; slot < kSpriteSlots; ++slot) {
        RemoveSprite(slot);
    }
    session.reset();
    recorder.reset();
    events.clear();
    draws.clear();
    console.clear();
}

void RemoveSprite(int slot) {
    SpriteSlot& sprite = sprites[slot];
    if (!sprite.textures.empty()) {
        Command command;
        command.op = Op::DeleteTextures;
        command.names = sprite.textures;
        Submit(command);
    }
    // The address of the model stays, as in the engine's table of models.
    sprite.model = {};
    sprite.data.clear();
    sprite.frames.clear();
    sprite.textures.clear();
}

const model_s* LoadSprite(int slot, const SpritePixels& pixels) {
    RemoveSprite(slot);
    SpriteSlot& sprite = sprites[slot];
    const std::size_t bytes = sizeof(msprite_t) +
        static_cast<std::size_t>(pixels.frames) * sizeof(mspriteframedesc_t);
    sprite.data.assign(bytes / sizeof(std::uint64_t) + 1, 0);
    sprite.frames.resize(static_cast<std::size_t>(pixels.frames));
    auto* data = reinterpret_cast<msprite_t*>(sprite.data.data());
    data->numframes = pixels.frames;
    data->maxwidth = pixels.width;
    data->maxheight = pixels.height;
    for (int frame = 0; frame < pixels.frames; ++frame) {
        const bool wider = pixels.uneven && frame == pixels.frames - 1;
        const std::uint32_t texture = UploadFrame(pixels, frame, wider ? pixels.width * 2 : pixels.width);
        mspriteframe_t& target = sprite.frames[static_cast<std::size_t>(frame)];
        target.width = pixels.width;
        target.height = pixels.height;
        target.gl_texturenum = static_cast<int>(texture);
        sprite.textures.push_back(texture);
        data->frames[frame].type = SPR_SINGLE;
        data->frames[frame].frameptr = &target;
    }
    sprite.model.type = mod_sprite;
    sprite.model.numframes = pixels.frames;
    sprite.model.cache.data = data;
    return &sprite.model;
}

void WhitenUnnoticed(int slot) {
    constexpr std::size_t kChannels = 4;
    constexpr std::size_t kAlpha = 3;
    constexpr std::uint8_t kWhite = 255;
    for (const std::uint32_t name : sprites[slot].textures) {
        auto& image = const_cast<cse::render::TextureImage&>(*recorder->Textures().Find(name)->levels.at(0));
        for (std::size_t byte = 0; byte < image.pixels.size(); ++byte) {
            if (byte % kChannels != kAlpha) {
                image.pixels[byte] = kWhite;
            }
        }
    }
}

void SetTime(double time) {
    cl.time = time;
}

void SetCamera(const Camera& camera) {
    float forward[3];
    float right[3];
    float up[3];
    AngleVectors(camera.angles.data(), forward, right, up);
    std::array<float, 16> view{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        r_origin[axis] = camera.eye[axis];
        vpn[axis] = forward[axis];
        vright[axis] = right[axis];
        vup[axis] = up[axis];
        // Columns of a matrix that looks along the negative z axis.
        view[axis * 4] = right[axis];
        view[axis * 4 + 1] = up[axis];
        view[axis * 4 + 2] = -forward[axis];
        view[12] -= right[axis] * camera.eye[axis];
        view[13] -= up[axis] * camera.eye[axis];
        view[14] += forward[axis] * camera.eye[axis];
    }
    view[15] = 1.0f;
    farPlane = camera.farPlane;
    LoadMatrix(MatrixMode::Projection, cse::render::Matrix4::Identity().values);
    const double nearPlane = cse::softsmoke::NearPlane;
    const double halfWidth = nearPlane * camera.tanHalfWidth;
    const double halfHeight = nearPlane * camera.tanHalfHeight;
    SubmitValues(Op::Frustum, {-halfWidth, halfWidth, -halfHeight, halfHeight, nearPlane, farPlane});
    LoadMatrix(MatrixMode::ModelView, view);
    SubmitValues(Op::Viewport, {static_cast<double>(camera.x), static_cast<double>(camera.bottom),
        static_cast<double>(camera.width), static_cast<double>(camera.height)});
    SubmitValues(Op::DepthRange, {camera.depthNear, camera.depthFar});
}

void DrawView(ViewKind kind) {
    r_refdef.onlyClientDraws = kind == ViewKind::ClientOverview ? TRUE : FALSE;
    developerOverview = kind == ViewKind::DeveloperOverview;
    envmap = kind == ViewKind::EnvironmentMap ? TRUE : FALSE;
    R_DrawTEntitiesOnList(r_refdef.onlyClientDraws);
}

void GetMatrix(int name, float* matrix) {
    const MatrixMode mode = name == kProjectionMatrixName ? MatrixMode::Projection : MatrixMode::ModelView;
    const std::array<float, 16> values = recorder->State().Matrix(mode).values;
    std::copy(values.begin(), values.end(), matrix);
}

void GetView(float* origin, float* up, float* right, float* forward) {
    VectorCopy(r_origin, origin);
    VectorCopy(vup, up);
    VectorCopy(vright, right);
    VectorCopy(vpn, forward);
}

Color TriangleColor(float red, float green, float blue, float alpha) {
    color::tri_GL_Color4f(red, green, blue, alpha);
    return color::bytes;
}

void* CreateInterface(const char* name, int* result) {
    return InterfaceReg::Create(name, result);
}

void DrawSpriteEntities() {
    constexpr int kModes[] = {kRenderTransAlpha, kRenderTransAdd, kRenderTransTexture, kRenderTransAlpha};
    static model_t model;
    model = {};
    model.type = mod_sprite;
    static cl_entity_t entities[std::size(kModes)];
    R_AllocObjects(static_cast<int>(std::size(kModes)));
    for (std::size_t index = 0; index < std::size(kModes); ++index) {
        entities[index] = {};
        entities[index].model = &model;
        entities[index].curstate.rendermode = kModes[index];
        // From far to near.
        entities[index].origin[0] = 1000.0f - 100.0f * static_cast<float>(index);
        AddTEntity(&entities[index]);
    }
    marksSmoke = true;
    DrawView();
    Require(!marksSmoke, "nothing after the view counts as smoke");
    R_DestroyObjects();
}

void Allow(bool isAllowed) {
    allowed = isAllowed;
}

void ChooseHighQuality(bool high) {
    highQuality = high;
}

void SetFog(const ViewFog& fog) {
    g_bUserFogOn = fog.on ? TRUE : FALSE;
    cl.waterlevel = fog.waterLevel;
    hasFogLine = fog.line != ViewFog::Line::None;
    fogLine = {};
    fogLine.kind = fog.line == ViewFog::Line::Free ? cse::fog::Kind::Free : cse::fog::Kind::Matched;
    viewInGrid = fog.inGrid;
    if (fog.on) {
        SubmitValues(Op::FogMode, {}, static_cast<std::uint32_t>(cse::render::FogMode::ExponentialSquared));
        SubmitValues(Op::FogDensity, {fog.density});
        SubmitValues(Op::FogColor, {fog.color[0], fog.color[1], fog.color[2]});
    }
}

void SetSamples(SDL_GPUSampleCount samples) {
    sceneSamples = samples;
}

void ProvideDepth(bool provided) {
    depthProvided = provided;
}

void ProvideSingleSampleDepth(bool provided) {
    singleSampleDepthProvided = provided;
}

void LetPrepareFail(bool fails) {
    renderThread->Drain();
    prepareFails = fails;
}

void LetDrawFail(bool fails) {
    renderThread->Drain();
    drawFails = fails;
}

void ResizeScene(std::uint32_t width, std::uint32_t height) {
    renderThread->Drain();
    scene = {width, height};
}

void Hold() {
    gate = std::make_unique<std::promise<void>>();
    renderThread->Post([opened = gate->get_future().share()]() {
        opened.wait();
    });
}

void Release() {
    if (gate) {
        gate->set_value();
        gate.reset();
    }
}

std::uint64_t PostWork() {
    return renderThread->Post([]() {});
}

bool ThreadFailed(std::string& reason) {
    renderThread->Drain();
    return renderThread->Failed(reason);
}

std::vector<Drawn> TakeDraws() {
    renderThread->Drain();
    std::vector<Drawn> taken;
    taken.swap(draws);
    return taken;
}

std::vector<std::string> TakeEvents() {
    renderThread->Drain();
    std::vector<std::string> taken;
    taken.swap(events);
    return taken;
}

std::string TakeConsoleText() {
    std::string taken;
    taken.swap(console);
    return taken;
}

int LiveRenderers() {
    return liveRenderers;
}

} // namespace engine
} // namespace handover
