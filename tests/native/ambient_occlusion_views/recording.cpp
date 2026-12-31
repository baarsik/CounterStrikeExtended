#include "recording.h"
#include "engine_view.h"
#include "ambient_occlusion.h"
#include "bloom.h"
#include "render/backend.h"
#include "render/native/gpu_device.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/gpu_session.h"
#include "render/native/legacy_dispatch.h"
#include "render/native/render_thread.h"
#include "render/native/volumetric_fog_renderer.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <future>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>

#define DECLARE_SLOT(name) extern decltype(&gl##name) qgl##name;
#define LOGGED_SLOTS(X) \
    X(AlphaFunc) X(Begin) X(BlendFunc) X(Clear) X(ClearColor) X(Color3f) X(Color4f) X(Color4ub) X(CullFace) \
    X(DepthFunc) X(DepthMask) X(DepthRange) X(Disable) X(Enable) X(End) X(Fogf) X(Fogfv) X(Fogi) X(Frustum) \
    X(Hint) X(LoadIdentity) X(MatrixMode) X(Ortho) X(PopMatrix) X(PushMatrix) X(Rotatef) X(Scalef) X(TexCoord2f) \
    X(TexEnvf) X(Translatef) X(Vertex3fv) X(Viewport) X(BindTexture)
LOGGED_SLOTS(DECLARE_SLOT)
#undef DECLARE_SLOT
extern void (APIENTRY* qglSelectTextureSGIS)(GLenum);

namespace {

using namespace occlusion_views;
using cse::occlusion::OcclusionFrame;

std::vector<std::string> calls;
std::string console;

// Written by the render thread too.
std::mutex framesMutex;
std::vector<OcclusionFrame> frames;
std::vector<GlowWork> glows;
std::vector<DrawMarks> submitted;
int readyRenderers = 0;
bool preparingFails = false;
bool drawingFails = false;

std::unique_ptr<cse::render::FrameRecorder> recorder;
std::unique_ptr<cse::render::GpuSession> session;
std::unique_ptr<cse::render::RenderThread> renderThread;
std::unique_ptr<std::promise<void>> gate;
std::atomic<bool> held{false};
cse::render::SceneExtent extent;
DepthReads depthReads = DepthReads::Yes;
bool recording = false;
bool logging = false;

bool Record(void*) {
    if (recording) {
        return true;
    }
    static std::uint64_t serial = 0;
    cse::render::FrameInfo info;
    info.serial = ++serial;
    info.displayEpoch = 1;
    // The backend keeps the last size while there is no scene.
    info.width = kWidth;
    info.height = kHeight;
    recording = recorder->BeginFrame(info) == cse::render::Status::Ok;
    return recording;
}

bool Submit(void*) {
    cse::render::FrameSnapshot frame;
    if (recording && (recorder->RejectedCalls() > 0 || recorder->Seal(frame) != cse::render::Status::Ok)) {
        return false;
    }
    if (recording) {
        DrawMarks marks;
        marks.draws = frame.draws.size();
        for (const cse::render::DrawPacket& draw : frame.draws) {
            marks.withFogGrid += draw.raster.fogGrid == cse::render::FogGrid::Surface ? 1 : 0;
            marks.withSmoothColor += draw.raster.smoothColor == cse::render::SmoothColor::Noise ? 1 : 0;
            marks.keepAlpha += draw.raster.sceneAlpha == cse::render::SceneAlpha::Kept ? 1 : 0;
            marks.withSmoke += draw.raster.sceneAlpha == cse::render::SceneAlpha::Smoke ? 1 : 0;
        }
        for (const cse::render::FrameEvent& event : frame.events) {
            const std::array<bool, 4> kOnlyAlpha{{false, false, false, true}};
            if (event.kind == cse::render::FrameEventKind::Clear && event.clear.mask == cse::render::kClearColor &&
                event.clear.colorWrite == kOnlyAlpha && event.clear.color[3] == 1.0f && event.clear.scissorEnabled) {
                marks.alphaClears.push_back(event.clear.scissor);
            }
        }
        submitted.push_back(marks);
    }
    recording = false;
    return true;
}

template<typename Value>
void Write(std::ostringstream& text, Value value) {
    if constexpr (std::is_pointer_v<Value>) {
        // Only colors and places are given like this.
        constexpr int kValues = 3;
        for (int index = 0; index < kValues; ++index) {
            text << ' ' << value[index];
        }
    } else {
        text << ' ' << +value;
    }
}

// Takes the place of a function of the graphics API, writes the call down and passes it on.
template<typename Function, Function* Slot>
struct Logged;

template<typename... Values, void (APIENTRY** Slot)(Values...)>
struct Logged<void (APIENTRY*)(Values...), Slot> {
    static inline void (APIENTRY* original)(Values...) = nullptr;
    static inline std::string name;

    static void APIENTRY Call(Values... values) {
        if (logging) {
            if (name == "Begin") {
                const std::string shown = NameOfTexture();
                if (!shown.empty()) {
                    AddEvent(shown);
                }
            }
            std::ostringstream text;
            text << name;
            (Write(text, values), ...);
            calls.push_back(text.str());
        }
        original(values...);
    }

    static void Install(const char* called) {
        name = called;
        original = *Slot;
        *Slot = Call;
    }
};

void LogCalls() {
#define LOG_SLOT(name) Logged<decltype(qgl##name), &qgl##name>::Install(#name);
    LOGGED_SLOTS(LOG_SLOT)
#undef LOG_SLOT
    Logged<decltype(qglSelectTextureSGIS), &qglSelectTextureSGIS>::Install("SelectTexture");
}

void Require(bool condition, const char* what) {
    if (!condition) {
        throw std::runtime_error(what);
    }
}

void OpenGate() {
    held = false;
    gate->set_value();
}

void StartRenderer() {
    AmbientOcclusion_StartRenderer(*session, *renderThread);
    Bloom_StartRenderer(*session, *renderThread);
}

} // namespace

[[noreturn]] void Sys_Error(const char* format, ...) {
    throw std::runtime_error(std::string("the engine stopped: ") + format);
}

void Con_Printf(const char* format, ...) {
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    console += text;
}

void Con_DPrintf(const char*, ...) {
}

// The backend. -----------------------------------------------------------------

namespace cse {
namespace render {

struct GpuSession::Impl {};

GpuSession::GpuSession() = default;
GpuSession::~GpuSession() = default;

SceneExtent GpuSession::Extent() const {
    return extent;
}

GpuEffectAccess GpuSession::EffectAccess() const {
    static int anything = 0;
    GpuEffectAccess access;
    access.width = extent.width;
    access.height = extent.height;
    access.samples = SDL_GPU_SAMPLECOUNT_4;
    access.depth = depthReads == DepthReads::Yes ? reinterpret_cast<SDL_GPUTexture*>(&anything) : nullptr;
    return access;
}

const GpuBackendTraits& GpuSession::Traits() const {
    static const GpuBackendTraits traits{};
    return traits;
}

bool SupportsDepthReads(SDL_GPUDevice*, const GpuBackendTraits&, SDL_GPUSampleCount samples) {
    return samples == SDL_GPU_SAMPLECOUNT_1 && depthReads == DepthReads::OnlyWithoutAntialiasing;
}

bool UsingGpu() {
    return true;
}

FrameRecorder* BackendRecorder() {
    return recorder.get();
}

void FlushBackend(bool resolve) {
    AddEvent(resolve ? "flush and resolve" : "flush");
    Require(Submit(nullptr), "the draws so far can be submitted");
}

void ClearBackendSurfaceMeshes() {
}

bool SubmitBackendSurface(const void* polygon, const float*, std::size_t, std::size_t, float, bool) {
    const std::string name = NameOfSurface(polygon);
    AddEvent(name);
    calls.push_back("surface " + name);
    return true;
}

bool BeginBackendWater(float) {
    return true;
}

void EndBackendWater() {
}

void SetBackendSmoothColor(SmoothColor mode) {
    calls.push_back("smooth color " + std::to_string(static_cast<int>(mode)));
    Require(SetNativeSmoothColor(mode) == Status::Ok, "the recorder takes the mark of smooth colors");
}

void SetBackendSceneAlpha(SceneAlpha mode) {
    calls.push_back("scene alpha " + std::to_string(static_cast<int>(mode)));
    Require(SetNativeSceneAlpha(mode) == Status::Ok, "the recorder takes the mark of the scene's alpha");
}

void ClearBackendSceneAlpha(const std::array<int, 4>& part) {
    calls.push_back("clear scene alpha");
    Require(ClearNativeSceneAlpha(part) == Status::Ok, "the recorder clears the alpha of the scene");
}

void SetBackendFogGrid(FogGrid mode) {
    calls.push_back("fog grid " + std::to_string(static_cast<int>(mode)));
    Require(SetNativeFogGrid(mode) == Status::Ok, "the recorder takes the mark of volumetric fog");
}

} // namespace render

namespace occlusion {

struct AmbientOcclusionRenderer::Resources {
    bool ready = false;
};

AmbientOcclusionRenderer::AmbientOcclusionRenderer() : resources_(new Resources) {
}

AmbientOcclusionRenderer::~AmbientOcclusionRenderer() {
    // Its textures would outlive their device.
    if (resources_->ready) {
        std::fprintf(stderr, "a renderer goes before its resources are released\n");
        std::abort();
    }
}

bool AmbientOcclusionRenderer::Prepare(SDL_GPUDevice*, SDL_GPUTextureFormat, SDL_GPUSampleCount, std::uint32_t,
    std::uint32_t, OcclusionQuality, std::string& error) {
    if (preparingFails) {
        error = "test pipeline";
        return false;
    }
    readyRenderers += resources_->ready ? 0 : 1;
    resources_->ready = true;
    return true;
}

bool AmbientOcclusionRenderer::Ready() const {
    return resources_->ready;
}

bool AmbientOcclusionRenderer::Draw(render::GpuSession& target, const render::GpuEffectAccess& access,
    const OcclusionFrame& frame, std::string& error) {
    if (&target != session.get() || !access.depth || !resources_->ready) {
        error = "test order";
        return false;
    }
    if (drawingFails) {
        error = "test pass";
        return false;
    }
    const std::lock_guard<std::mutex> lock(framesMutex);
    frames.push_back(frame);
    return true;
}

void AmbientOcclusionRenderer::Release() {
    if (held) {
        std::fprintf(stderr, "a renderer is released before the work that needs it\n");
        std::abort();
    }
    readyRenderers -= resources_->ready ? 1 : 0;
    resources_->ready = false;
}

} // namespace occlusion

namespace bloom {

struct BloomRenderer::Resources {
    bool ready = false;
};

BloomRenderer::BloomRenderer() : resources_(new Resources) {
}

BloomRenderer::~BloomRenderer() {
    if (resources_->ready) {
        std::fprintf(stderr, "a renderer goes before its resources are released\n");
        std::abort();
    }
}

bool BloomRenderer::Prepare(SDL_GPUDevice*, SDL_GPUTextureFormat, SDL_GPUSampleCount, std::string& error) {
    if (preparingFails) {
        error = "test pipeline";
        return false;
    }
    readyRenderers += resources_->ready ? 0 : 1;
    resources_->ready = true;
    return true;
}

bool BloomRenderer::Ready() const {
    return resources_->ready;
}

bool BloomRenderer::FindLamps(render::GpuSession& target, const render::GpuEffectAccess& access,
    const BloomFrame& frame, const BloomLamps& lamps, std::string& error) {
    if (&target != session.get() || !access.depth || !resources_->ready) {
        error = "test order";
        return false;
    }
    if (drawingFails) {
        error = "test pass";
        return false;
    }
    const std::lock_guard<std::mutex> lock(framesMutex);
    glows.push_back({frame, lamps, false});
    return true;
}

bool BloomRenderer::Draw(render::GpuSession& target, const render::GpuEffectAccess& access, const BloomFrame& frame,
    const render::SceneFog&, std::string& error) {
    const std::lock_guard<std::mutex> lock(framesMutex);
    const bool isSameView = !glows.empty() && glows.back().frame.view.eye[0] == frame.view.eye[0];
    if (&target != session.get() || !access.depth || !isSameView || glows.back().isDrawn) {
        error = "test order";
        return false;
    }
    glows.back().isDrawn = true;
    return true;
}

void BloomRenderer::Release() {
    if (held) {
        std::fprintf(stderr, "a renderer is released before the work that needs it\n");
        std::abort();
    }
    readyRenderers -= resources_->ready ? 1 : 0;
    resources_->ready = false;
}

} // namespace bloom

namespace volfog {

render::SceneFog VolumetricFogRenderer::Current() const {
    return {};
}

} // namespace volfog
} // namespace cse

// The controls. ----------------------------------------------------------------

namespace occlusion_views {

void Start(Threading threading, DepthReads depth, bool hasLamps) {
    settings = {};
    depthReads = depth;
    SetSceneSize(kWidth, kHeight);
    recording = false;
    recorder = std::make_unique<cse::render::FrameRecorder>(cse::render::FrameLimits{},
        cse::render::TextureCapture::SampledBindings, cse::render::RejectionPolicy::IgnoreCall);
    cse::render::LegacyNativeBridge bridge;
    bridge.ensureRecording = Record;
    bridge.finish = Submit;
    bridge.readPixels = [](void*, int, int, int, int, unsigned, unsigned, void*) {
        return false;
    };
    std::string error;
    Require(cse::render::InstallNativeDispatch(recorder.get(), bridge, error), "the graphics API is connected");
    LogCalls();
    SetUp(kWidth, kHeight, hasLamps);
    session = std::make_unique<cse::render::GpuSession>();
    renderThread = std::make_unique<cse::render::RenderThread>();
    Require(threading == Threading::Inline || renderThread->Start(), "the render thread starts");
    StartRenderer();
    logging = true;
}

void Stop() {
    logging = false;
    ReleaseRenderThread();
    AmbientOcclusion_StopRenderer();
    Bloom_StopRenderer();
    Require(Submit(nullptr), "the graphics API accepts every call");
    renderThread.reset();
    session.reset();
    Require(readyRenderers == 0, "nothing is left on the graphics card");
}

void Restart(DepthReads depth) {
    AmbientOcclusion_StopRenderer();
    Bloom_StopRenderer();
    depthReads = depth;
    StartRenderer();
}

void SetSceneSize(int width, int height) {
    extent.width = static_cast<std::uint32_t>(width);
    extent.height = static_cast<std::uint32_t>(height);
}

std::vector<std::string> TakeCalls() {
    return std::exchange(calls, {});
}

std::string TakeConsoleText() {
    return std::exchange(console, {});
}

std::vector<DrawMarks> TakeMarks() {
    Require(Submit(nullptr), "the graphics API accepts every call");
    return std::exchange(submitted, {});
}

std::vector<OcclusionFrame> TakeFrames() {
    WaitForRenderThread();
    return std::exchange(frames, {});
}

std::vector<GlowWork> TakeGlows() {
    WaitForRenderThread();
    return std::exchange(glows, {});
}

void FailPreparing(bool fails) {
    preparingFails = fails;
}

void FailDrawing(bool fails) {
    drawingFails = fails;
}

int ReadyRenderers() {
    WaitForRenderThread();
    return readyRenderers;
}

void HoldRenderThread() {
    gate = std::make_unique<std::promise<void>>();
    held = true;
    renderThread->Post([opened = gate->get_future().share()]() {
        opened.wait();
    });
}

void ReleaseRenderThread() {
    if (gate) {
        OpenGate();
        renderThread->Drain();
        gate.reset();
    }
}

void WaitForRenderThread() {
    renderThread->Drain();
}

void StopHeldRenderer() {
    Require(gate != nullptr, "the render thread is held");
    std::thread opener([]() {
        // Far longer than a renderer needs that stops without waiting.
        constexpr std::chrono::milliseconds kDelay{200};
        std::this_thread::sleep_for(kDelay);
        OpenGate();
    });
    AmbientOcclusion_StopRenderer();
    Bloom_StopRenderer();
    opener.join();
    gate.reset();
}

} // namespace occlusion_views
