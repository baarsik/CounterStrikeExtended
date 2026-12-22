#include "backend.h"
#include "native/legacy_dispatch.h"
#include <SDL3/SDL.h>
#include <array>
#include <cstdio>
#include <memory>
#if defined(CSE_ENABLE_GPU_RENDERER)
#include "native/gpu_device.h"
#include "native/gpu_session.h"
#include "native/surface_mesh_cache.h"
#endif

[[noreturn]] void Sys_Error(const char* format, ...);
void Con_Printf(const char* format, ...);
void Con_DPrintf(const char* format, ...);

namespace cse {
namespace render {
namespace {
Backend selected = Backend::OpenGL;
SDL_Window* backendWindow = nullptr;
bool sceneActive = false;
std::string startupNotes;
#if defined(CSE_ENABLE_GPU_RENDERER)
SurfaceMeshCache surfaceMeshes;
std::unique_ptr<FrameRecorder> recorder;
std::unique_ptr<GpuSession> session;
FrameInfo info;
unsigned sampleCount = 1;
bool recording = false;
std::string failure;
std::string deviceName;

bool EnsureRecording(void*) {
    if (!failure.empty() || !recorder) {
        return false;
    }
    if (recording) {
        return recorder->CaptureStatus() == Status::Ok;
    }
    ++info.serial;
    if (recorder->BeginFrame(info) != Status::Ok) {
        failure = "Cannot begin native frame";
        return false;
    }
    recording = true;
    return true;
}

bool Submit(SceneOutput output = SceneOutput::Deferred) {
    if (!failure.empty()) {
        return false;
    }
    if (!recording) {
        return true;
    }
    FrameSnapshot frame;
    if (recorder->Seal(frame) != Status::Ok) {
        failure = LegacyDispatchDiagnostic();
        if (failure.empty()) {
            failure = "Cannot seal native frame";
        }
        return false;
    }
    recording = false;
    const bool rendered = session->Render(frame, failure, output);
    recorder->Recycle(std::move(frame));
    return rendered;
}

bool Finish(void*) {
    return Submit() && session->Finish(failure);
}

bool Flush(void*) {
    return Submit();
}

bool Read(void*, int x, int y, int width, int height, unsigned components, unsigned alignment, void* pixels) {
    return BackendReadPixels(LegacyNativeReadTarget() == ReadbackStage::PresentedColor,
        x, y, width, height, components, alignment, pixels);
}

void Require(bool success) {
    if (!success) {
        Sys_Error("%s renderer: %s (%s)\nIf this keeps happening, start the game with -gl.", BackendLabel(),
            failure.c_str(), LegacyDispatchDiagnostic().c_str());
    }
}

bool presentationPaused = false;
Uint64 staleWindowFlagsSince = 0;
bool reportedStaleWindowFlags = false;
bool reportedDrawableMisses = false;

void ResetPresentationReports() {
    presentationPaused = false;
    staleWindowFlagsSince = 0;
    reportedStaleWindowFlags = false;
    reportedDrawableMisses = false;
}

// Report changes in whether frames reach the window, so a frozen picture names its cause in the console.
void ReportPresentation(const PresentationStatus& status) {
    // A single miss is normal while a window changes size or Space; a run of them is not.
    constexpr std::uint64_t kReportedDrawableMisses = 3;
    // SDL applies the window system's notifications at its next event pump, so the two briefly disagree
    // whenever a window is uncovered. Only a lasting disagreement means SDL missed a notification.
    constexpr Uint64 kStaleWindowFlagsMilliseconds = 1000;
    constexpr int kUnknown = -1;
    const char* label = BackendLabel();
    const int visible = status.nativeKnown ? static_cast<int>(status.nativeVisible) : kUnknown;
    const int minimized = status.nativeKnown ? static_cast<int>(status.nativeMinimized) : kUnknown;
    const int unoccluded = status.nativeKnown ? static_cast<int>(status.nativeUnoccluded) : kUnknown;
    if (!status.attempted && !presentationPaused) {
        if (status.zeroSizedDrawable) {
            Con_DPrintf("%s presentation paused: window has no pixels\n", label);
        } else {
            Con_DPrintf("%s presentation paused: window hidden, minimized or occluded "
                "(window system: visible %d, minimized %d, unoccluded %d)\n", label, visible, minimized, unoccluded);
        }
    } else if (status.attempted && presentationPaused) {
        Con_DPrintf("%s presentation resumed\n", label);
    }
    presentationPaused = !status.attempted;
    if (status.attempted && status.sdlNonpresenting) {
        const Uint64 now = SDL_GetTicks();
        if (!staleWindowFlagsSince) {
            staleWindowFlagsSince = now;
        }
        if (!reportedStaleWindowFlags && now - staleWindowFlagsSince >= kStaleWindowFlagsMilliseconds) {
            Con_Printf("%s: SDL still marks the window hidden, minimized or occluded, but the window system shows it "
                "visible; presenting anyway\n", label);
            reportedStaleWindowFlags = true;
        }
    } else {
        staleWindowFlagsSince = 0;
        reportedStaleWindowFlags = false;
    }
    if (status.consecutiveDrawableMisses >= kReportedDrawableMisses) {
        if (!reportedDrawableMisses) {
            Con_Printf("%s: the window supplied no image for %llu requests in a row "
                "(window system: visible %d, minimized %d, unoccluded %d)\n", label,
                static_cast<unsigned long long>(status.consecutiveDrawableMisses), visible, minimized, unoccluded);
            reportedDrawableMisses = true;
        }
    } else if (status.attempted && status.consecutiveDrawableMisses == 0) {
        if (reportedDrawableMisses) {
            Con_Printf("%s: the window supplies images again\n", label);
        }
        reportedDrawableMisses = false;
    }
}

bool BeginFrame(int width, int height) {
    if (!Submit()) {
        return false;
    }
    if (width <= 0 || height <= 0) {
        return true;
    }
    const auto frameWidth = static_cast<std::uint32_t>(width);
    const auto frameHeight = static_cast<std::uint32_t>(height);
    if (info.width != frameWidth || info.height != frameHeight) {
        ++info.displayEpoch;
        if (!session->Resize(frameWidth, frameHeight, sampleCount, failure)) {
            return false;
        }
        info.width = frameWidth;
        info.height = frameHeight;
    }
    if (!EnsureRecording(nullptr)) {
        return false;
    }
    sceneActive = true;
    return true;
}

bool PresentFrame(bool vsync, bool preserveAspect) {
    if (!Submit(SceneOutput::Resolved) || !session->Present(vsync, preserveAspect, failure)) {
        return false;
    }
    ReportPresentation(session->LastPresentation());
    sceneActive = false;
    return true;
}

// An opaque clear must come back opaque, so a driver that accepts work without doing it does not pass.
bool RenderProbeFrame() {
    constexpr unsigned kComponents = 4;
    constexpr unsigned char kOpaque = 255;
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(backendWindow, &width, &height);
    if (width <= 0 || height <= 0) {
        // A minimized window has nothing to present to, which says nothing about the renderer.
        return true;
    }
    if (!BeginFrame(width, height)) {
        return false;
    }
    CseRenderDisable(GL_SCISSOR_TEST);
    CseRenderClearColor(0, 0, 0, 1);
    CseRenderClear(GL_COLOR_BUFFER_BIT);
    if (!Submit()) {
        return false;
    }
    std::array<unsigned char, kComponents> pixel{};
    if (session->CapturePixels(ReadbackStage::SceneColor, 0, 0, 1, 1, kComponents, 1, pixel.data(), failure) !=
        ReadbackResult::Success) {
        return false;
    }
    if (pixel != std::array<unsigned char, kComponents>{{0, 0, 0, kOpaque}}) {
        failure = "The first frame did not render";
        return false;
    }
    // SDL replaces a lost window surface at the next request, so one missing image does not condemn the renderer.
    // A hidden window skips the request on purpose and passes.
    constexpr unsigned kPresentAttempts = 3;
    for (unsigned attempt = 0; attempt < kPresentAttempts; ++attempt) {
        if (!PresentFrame(false, true)) {
            return false;
        }
        const auto& presentation = session->LastPresentation();
        if (!presentation.attempted || presentation.consecutiveDrawableMisses == 0) {
            return true;
        }
    }
    failure = "The window supplied no image";
    return false;
}

// Leave no trace of a renderer that failed to start.
void AbandonBackend() {
    ShutdownBackend();
    selected = Backend::OpenGL;
    failure.clear();
}
#endif
}

void ClearBackendSurfaceMeshes() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    surfaceMeshes.Clear();
    ++info.surfaceMeshEpoch;
#endif
}

bool SubmitBackendQuad(const std::array<float, 4>& bounds, const std::array<float, 4>& uv) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    // Display-list compilation keeps the compatible command path and its current-attribute semantics.
    if (UsingGpu() && recorder && recorder->AtFrameBoundary()) {
        std::array<Vertex, 4> vertices{};
        vertices[0].position = {{bounds[0], bounds[1], 0, 1}};
        vertices[1].position = {{bounds[2], bounds[1], 0, 1}};
        vertices[2].position = {{bounds[2], bounds[3], 0, 1}};
        vertices[3].position = {{bounds[0], bounds[3], 0, 1}};
        vertices[0].texcoords[0] = {{uv[0], uv[1], 0, 1}};
        vertices[1].texcoords[0] = {{uv[2], uv[1], 0, 1}};
        vertices[2].texcoords[0] = {{uv[2], uv[3], 0, 1}};
        vertices[3].texcoords[0] = {{uv[0], uv[3], 0, 1}};
        const auto status = SubmitNativeQuad(vertices);
        if (status != Status::Ok) {
            Sys_Error("%s quad submission failed (status %u)", BackendLabel(), static_cast<unsigned>(status));
        }
        return true;
    }
#else
    (void)bounds;
    (void)uv;
#endif
    return false;
}

bool SubmitBackendSurface(const void* identity, const float* vertices, std::size_t count, std::size_t stride,
    float scroll, bool detail) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu()) {
        try {
            auto mesh = surfaceMeshes.Get(identity, vertices, count, stride, failure);
            if (!mesh) {
                if (!failure.empty()) {
                    Sys_Error("%s surface: %s", BackendLabel(), failure.c_str());
                }
                return false;
            }
            const auto status = SubmitNativeSurface(mesh, scroll, detail);
            if (status != Status::Ok) {
                Sys_Error("%s surface submission failed (status %u)", BackendLabel(), static_cast<unsigned>(status));
            }
            return true;
        } catch (const std::bad_alloc&) {
            Sys_Error("%s surface storage allocation failed", BackendLabel());
        }
    }
#else
    (void)identity;
    (void)vertices;
    (void)count;
    (void)stride;
    (void)scroll;
    (void)detail;
#endif
    return false;
}

#if defined(CSE_ENABLE_GPU_RENDERER)
static void SetBackendWaterWarp(bool enabled, float phase) {
    const auto status = SetNativeWaterWarp(enabled, phase);
    if (status != Status::Ok) {
        Sys_Error("%s water state failed (status %u)", BackendLabel(), static_cast<unsigned>(status));
    }
}
#endif

bool BeginBackendWater(float phase) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu()) {
        SetBackendWaterWarp(true, phase);
        return true;
    }
#else
    (void)phase;
#endif
    return false;
}

void EndBackendWater() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu()) {
        SetBackendWaterWarp(false, 0.0f);
    }
#endif
}

bool UsingGpu() {
    return selected != Backend::OpenGL;
}

Backend ActiveBackend() {
    return selected;
}

const char* BackendLabel() {
    return BackendLabel(selected);
}

const char* BackendDeviceName() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    return deviceName.c_str();
#else
    return "";
#endif
}

bool BackendSceneActive() {
    return UsingGpu() && sceneActive;
}

bool InitializeBackend(Backend backend, SDL_Window* window, std::string& error, unsigned samples, bool allowSoftware) {
    ShutdownBackend();
    backendWindow = window;
    selected = backend;
    if (backend == Backend::OpenGL) {
        return true;
    }
#if defined(CSE_ENABLE_GPU_RENDERER)
    // Custom server model sets can retain over 650 MiB before the first world frame.
    // These CPU sources live until texture deletion, independently of the evictable GPU cache.
    constexpr std::size_t kBaselineTextureStorageBytes = std::size_t{1024} * 1024 * 1024;
    constexpr std::size_t kLargerTextureStorageBytes = 2 * kBaselineTextureStorageBytes;
    FrameLimits limits;
    // SDL reports installed RAM in MiB; unknown values retain the smaller budget.
    limits.capture.textureStorageBytes = SDL_GetSystemRAM() > kBaselineSystemRamMiB ?
        kLargerTextureStorageBytes : kBaselineTextureStorageBytes;
    // Invalid legacy calls from engine, client or server-driven paths are ignored as OpenGL ignores them.
    recorder = std::make_unique<FrameRecorder>(limits, TextureCapture::SampledBindings, RejectionPolicy::IgnoreCall);
    session = std::make_unique<GpuSession>();
    failure.clear();
    recording = false;
    sampleCount = samples;
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    info = {0, 1, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
    GpuDeviceOptions options;
#if CSE_GPU_DEBUG_DEVICE
    options.debug = true;
#endif
    options.allowSoftware = allowSoftware;
    LegacyNativeBridge bridge;
    bridge.ensureRecording = EnsureRecording;
    bridge.finish = Finish;
    bridge.readPixels = Read;
    bridge.flush = Flush;
    if (!session->Initialize(backend, window, options, error) ||
        !session->Resize(info.width, info.height, sampleCount, error) ||
        !InstallNativeDispatch(recorder.get(), bridge, error)) {
        AbandonBackend();
        return false;
    }
    deviceName = session->DeviceName();
    std::fprintf(stderr, "Renderer: %s (SDL_GPU %s) on %s; no OpenGL context\n", BackendLabel(),
        session->Traits().driver, deviceName.empty() ? "an unnamed device" : deviceName.c_str());
    return true;
#else
    (void)samples;
    (void)allowSoftware;
    error = "This build has no SDL_GPU renderer";
    ShutdownBackend();
    selected = Backend::OpenGL;
    return false;
#endif
}

bool ProbeBackendFrame(std::string& error) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu() && !RenderProbeFrame()) {
        error = failure.empty() ? std::string("The first frame could not be presented") : failure;
        AbandonBackend();
        return false;
    }
#else
    (void)error;
#endif
    return true;
}

void AddStartupNote(const std::string& note) {
    std::fprintf(stderr, "%s\n", note.c_str());
    startupNotes += note + "\n";
}

void PrintStartupNotes() {
    if (!startupNotes.empty()) {
        Con_Printf("%s", startupNotes.c_str());
        startupNotes.clear();
    }
}

void BeginBackendFrame(int width, int height) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu()) {
        Require(BeginFrame(width, height));
    }
#else
    (void)width;
    (void)height;
#endif
}

void FlushBackend(bool resolveIfAvailable) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu()) {
        Require(Submit(resolveIfAvailable ? SceneOutput::ResolvedIfAvailable : SceneOutput::Deferred));
    }
#else
    (void)resolveIfAvailable;
#endif
}

void PresentBackendFrame(bool vsync, bool preserveAspect) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu()) {
        Require(PresentFrame(vsync, preserveAspect));
    }
#else
    (void)vsync;
    (void)preserveAspect;
#endif
}

bool BackendReadPixels(bool presented, int x, int y, int width, int height, unsigned components,
    unsigned alignment, void* pixels) {
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (UsingGpu()) {
        if (!Submit()) {
            return false;
        }
        std::string error;
        const auto stage = presented ? ReadbackStage::PresentedColor : ReadbackStage::SceneColor;
        const auto result = session->CapturePixels(stage, x, y, width, height, components, alignment, pixels, error);
        if (result == ReadbackResult::FrameFailed) {
            failure = error;
        }
        if (result != ReadbackResult::Success) {
            std::fprintf(stderr, "%s readback: %s\n", BackendLabel(), error.c_str());
        }
        return result == ReadbackResult::Success;
    }
#else
    (void)presented;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)components;
    (void)alignment;
    (void)pixels;
#endif
    return false;
}

bool BackendUploadSucceeded() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    return UsingGpu() && failure.empty() && recorder && recorder->CaptureStatus() == Status::Ok &&
        LegacyDispatchStatus() == Status::Ok;
#else
    return false;
#endif
}

void BackendDrawableSize(int& width, int& height) {
    if (backendWindow) {
        SDL_GetWindowSizeInPixels(backendWindow, &width, &height);
    }
}

bool BackendPresentedSize(int& width, int& height) {
    width = 0;
    height = 0;
#if defined(CSE_ENABLE_GPU_RENDERER)
    return UsingGpu() && session && session->PresentedSize(width, height);
#else
    return false;
#endif
}

FrameRecorder* BackendRecorder() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    return recorder.get();
#else
    return nullptr;
#endif
}

GpuSession* BackendGpuSession() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    return session.get();
#else
    return nullptr;
#endif
}

void ShutdownBackend() {
    ClearBackendSurfaceMeshes();
#if defined(CSE_ENABLE_GPU_RENDERER)
    if (session) {
        // VGUI font retirement has already completed while dispatch/device were still alive.
        RemoveLegacyDispatch();
        session->Shutdown();
        session.reset();
        recorder.reset();
        recording = false;
        deviceName.clear();
        ResetPresentationReports();
    }
#endif
    backendWindow = nullptr;
    sceneActive = false;
}
}
}
