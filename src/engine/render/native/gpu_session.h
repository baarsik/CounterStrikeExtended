#pragma once

#include "frame_stream.h"
#include "gpu_device.h"
#include <array>
#include <memory>
#include <string>

struct SDL_Window;

namespace cse {
namespace render {

struct GpuEffectAccess;
class RadarRendererGpu;
class RenderThread;

// Opt-in CPU/submission diagnostics; no GPU synchronization is introduced by collection.
struct RenderFrameCounters {
    std::uint64_t drawPackets = 0;
    std::uint64_t gpuDraws = 0;
    std::uint64_t effectDraws = 0;
    std::uint64_t commandBuffers = 0;
    std::uint64_t renderPasses = 0;
    std::uint64_t colorOnlyScenePasses = 0;
    std::uint64_t sceneResolves = 0;
    std::uint64_t copyPasses = 0;
    std::uint64_t uploadBytes = 0;
    std::uint64_t streamedVertexBytes = 0;
    std::uint64_t singleTextureVertexBytes = 0;
    std::uint64_t twoTextureEligibleVertexBytes = 0;
    std::uint64_t otherVertexBytes = 0;
    std::uint64_t streamedIndexBytes = 0;
    std::uint64_t residentMeshBytes = 0;
    std::uint64_t legacyTextureBytes = 0;
    std::uint64_t effectUploadBytes = 0;
    std::uint64_t quadVertexBytes = 0;
    std::uint64_t borrowedGeometryBytes = 0;
    std::uint64_t fenceWaits = 0;
    std::uint64_t preparationAllocations = 0;
    std::uint64_t streamAllocations = 0;
    std::uint64_t streamEvictions = 0;
    std::uint64_t streamCacheBytes = 0;
    std::uint64_t streamWorkingBytes = 0;
    double prepareMs = 0;
    double encodeMs = 0;
    double waitMs = 0;
    double presentMs = 0;
    std::uint64_t textureLookups = 0;
    std::uint64_t sampledTextureAllocations = 0;
    std::uint64_t sampledTextureExpirations = 0;
    std::uint64_t sampledTextureCapacityEvictions = 0;
    std::uint64_t sampledTextureByteLimitEvictions = 0;
    std::uint64_t samplerLookups = 0;
    std::uint64_t pipelineLookups = 0;
    std::uint64_t disconnectedMeshRanges = 0;
    std::uint64_t emptyUploadSegments = 0;
    std::uint64_t meshOwnerChecks = 0;
    std::uint64_t unusedTextureUnits = 0;
    std::uint64_t alphaDiscardDraws = 0;
    std::uint64_t borderSamplingDraws = 0;
    std::uint64_t leadingUnscissoredClears = 0;
    std::uint64_t drawableMisses = 0;
    // Uncapped presentations skipped because no prefetched drawable was ready.
    std::uint64_t drawablesNotReady = 0;
    std::uint64_t sampledTexturePatches = 0;
    double drawableWaitMs = 0;
};

// Why the last Present call did or did not hand a frame to the window.
struct PresentationStatus {
    bool attempted = false;
    // The window had no pixels, so there was nothing to present.
    bool zeroSizedDrawable = false;
    // SDL's cached window flags said the window could not show a frame.
    bool sdlNonpresenting = false;
    // The window system was queried and its live state is below.
    bool nativeKnown = false;
    bool nativeVisible = false;
    bool nativeMinimized = false;
    bool nativeUnoccluded = false;
    // The frame came too soon after the one before to be shown; see PresentationRequest::limitToRefreshRate.
    bool rateLimited = false;
    // Consecutive attempted presentations for which the window supplied no swapchain image.
    std::uint64_t consecutiveDrawableMisses = 0;
    // Time spent waiting for the swapchain image. Measured only while diagnostics are collected.
    double drawableWaitMs = 0;
};

// What Present needs to know about the window. The window system answers only on the window's own thread, so that
// thread describes the window and hands the answer to the thread that presents.
struct PresentationRequest {
    bool vsync = false;
    bool preserveAspect = false;
    // Whether a frame can reach the window now, judged from the values below.
    bool windowCanPresent = false;
    bool sdlNonpresenting = false;
    bool nativeKnown = false;
    bool nativeVisible = false;
    bool nativeMinimized = false;
    bool nativeUnoccluded = false;
    // Without VSync, skip showing a frame that comes sooner than the display can show it. It is still drawn and
    // retained for screenshots.
    bool limitToRefreshRate = false;
    // The refresh rate of the window's display where showing more frames does harm, or zero for no limit.
    float refreshRate = 0.0f;
    int drawableWidth = 0;
    int drawableHeight = 0;
};

// The size of the scene target, or zero without one.
struct SceneExtent {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

enum class SceneOutput { Deferred, Resolved, ResolvedIfAvailable };
enum class ReadbackResult { Success, CaptureFailed, FrameFailed };

// How draws marked with RasterState::fogGrid read the grid of a view. shared/volumetric_fog.h has the same layout.
struct FogSurfaceConstants {
    // Left and top of the view in pixels from the upper left corner of the scene, 1/width and 1/height. These are the
    // numbers of the OpenGL viewport, also where it reaches beyond the scene.
    std::array<float, 4> viewport{};
    // 1 for free fog and 0 for matched fog, 1 - exp(-(3000*density)^2), sky_color and sky_brightness as fractions.
    std::array<float, 4> sky{};
    // z of the view direction, of right * tan(half the width) and of up * tan(half the height).
    std::array<float, 4> rise{};
    // tan(half the width) and tan(half the height) of the view.
    std::array<float, 4> spread{};
};
static_assert(sizeof(FogSurfaceConstants) == 64, "GPU fog uniform layout");

// From what a grid is filled. Whoever reads it at a depth needs the same for the way behind its last whole slice.
// shared/volumetric_fog.h has the same layout and explains the members.
struct FogFillConstants {
    std::array<float, 4> eye{};
    std::array<float, 4> forward{};
    std::array<float, 4> right{};
    std::array<float, 4> up{};
    std::array<float, 4> toSun{};
    std::array<float, 4> color{};
    std::array<float, 4> warm{};
    std::array<float, 4> cool{};
    std::array<float, 4> height{};
    std::array<float, 4> sunOrigin{};
    std::array<float, 4> sunScale{};
    std::array<float, 4> skyOrigin{};
    std::array<float, 4> skyScale{};
    std::array<float, 4> tiles{};
};
static_assert(sizeof(FogFillConstants) == 224, "GPU fog fill uniform layout");

// The fog of a view. The grid is a 3D texture with the sums of whole slices along the view, and in its last layer the
// fog in front of the sky. The light of the map lies in two more 3D textures. The sampler of all three filters linearly
// and clamps to the edge. Without a grid marked draws look like unmarked ones.
struct SceneFog {
    SDL_GPUTexture* grid = nullptr;
    SDL_GPUTexture* sunGrid = nullptr;
    SDL_GPUTexture* skyGrid = nullptr;
    SDL_GPUSampler* sampler = nullptr;
    FogSurfaceConstants constants;
    FogFillConstants fill;

    // In the order in which every fog shader has them.
    std::array<SDL_GPUTextureSamplerBinding, 3> Textures() const {
        return {{{grid, sampler}, {sunGrid, sampler}, {skyGrid, sampler}}};
    }
};

constexpr int kBaselineSystemRamMiB = 8 * 1024;
// The most geometry and texture data that one submission uploads, and so the largest single upload.
constexpr std::size_t kMaximumStreamingBytes = 128 * 1024 * 1024;

// One thread at a time uses a session. The engine sets it up and shuts it down on the window's thread and may run
// everything else on a render thread; a call marked "window's thread" stays on the window's thread even then.
class GpuSession {
public:
    GpuSession();
    ~GpuSession();
    GpuSession(const GpuSession&) = delete;
    GpuSession& operator=(const GpuSession&) = delete;
    // A null window makes a session that renders and reads back without presenting.
    bool Initialize(Backend backend, SDL_Window* window, const GpuDeviceOptions& options, std::string& error);
#ifdef __APPLE__
    bool Initialize(SDL_Window* window, bool debug, std::string& error) {
        GpuDeviceOptions options;
        options.debug = debug;
        return Initialize(Backend::Metal, window, options, error);
    }
#endif
    // Describe the initialized device. The name is empty, and the traits are OpenGL's, before initialization.
    const GpuBackendTraits& Traits() const;
    const char* DeviceName() const;
    // Whether draws can sample textures with InternalFormat::RGB10A2. Do not draw with one otherwise.
    bool SamplesRgb10A2() const;
    // Accepts 1, 2, 4 or 8 samples and uses the largest count up to it that the device supports.
    bool Resize(std::uint32_t width, std::uint32_t height, std::uint32_t samples, std::string& error);
    // The count the last successful Resize used.
    std::uint32_t SampleCount() const;
    bool Render(const FrameSnapshot& frame, std::string& error,
        SceneOutput output = SceneOutput::Deferred);
    // Presents from the window's thread in one call.
    bool Present(bool vsync, bool preserveAspect, std::string& error);
    // The same in steps, for a render thread. Window's thread; safe while the render thread works.
    bool DescribePresentation(bool vsync, bool preserveAspect, PresentationRequest& request, std::string& error) const;
    // Window's thread; safe while the render thread works. True when SelectPresentMode has something to change.
    bool NeedsPresentMode(const PresentationRequest& request) const;
    // Window's thread, while the render thread is idle: changing the mode can recreate the swapchain.
    bool SelectPresentMode(const PresentationRequest& request, std::string& error);
    // Window's thread; safe while the render thread works. Whether the display paces the presentation, which a window
    // that cannot present at once forces even without VSync.
    bool PacedByDisplay(const PresentationRequest& request) const;
    bool Present(const PresentationRequest& request, std::string& error);
    bool ReadPixels(int x, int y, int width, int height, unsigned components, unsigned alignment,
        void* pixels, std::string& error);
    // Last drawable-sized final color, including aspect bars; independent of swapchain image lifetime.
    bool PresentedSize(int& width, int& height) const;
    bool ReadPresentedPixels(int x, int y, int width, int height, unsigned components, unsigned alignment,
        void* pixels, std::string& error);
    ReadbackResult CapturePixels(ReadbackStage stage, int x, int y, int width, int height, unsigned components,
        unsigned alignment, void* pixels, std::string& error);
    bool Finish(std::string& error);
    // Engine-private ordered encoding context. SDL retains resources as they are encoded;
    // uploads use distinct frame-owned storage until the single submission fence retires.
    SDL_GPUCommandBuffer* Commands(std::string& error);
    SDL_GPUCommandBuffer* UploadCommands(std::size_t bytes, std::string& error);
    bool UploadEffectVertices(const void* vertices, std::size_t bytes, SDL_GPUBufferBinding& binding,
        std::string& error);
    SDL_GPUBuffer* CreateEffectMesh(const void* vertices, std::size_t bytes, std::string& error);
    bool ResolveScene(std::string& error);
    // Creates the shaders of draws in volumetric fog. A session without such fog never needs them.
    bool PrepareSceneFog(std::string& error);
    // Applies to the marked draws of every following Render until the next call. The caller owns the textures and
    // the sampler and keeps them until then. If the shaders cannot be created, marked draws look like unmarked ones.
    void SetSceneFog(const SceneFog& fog);
    // What the last SetSceneFog left, without a grid if marked draws look like unmarked ones.
    const SceneFog& CurrentSceneFog() const;
    // Creates the shaders of draws marked with RasterState::smoothColor, which otherwise the first of them does.
    bool PrepareSmoothColor(std::string& error);
    // Why such a shader or its pipeline could not be created, or null. Marked draws look like unmarked ones after that.
    // Other threads may ask while the render thread works.
    const std::string* SmoothColorFailure() const;
    // Encodes a scaled color copy outside any pass and counts its render pass. GpuBlit::Blit explains the arguments.
    bool Blit(const SDL_GPUBlitInfo& info, unsigned sourceWidth, unsigned sourceHeight,
        SDL_GPUTextureFormat destinationFormat, std::string& error);
    // Consecutive scene effects with resident resources can share a color pass.
    // Other command encoding or submission ends the pass before touching its attachments.
    SDL_GPURenderPass* SceneEffectPass(SDL_GPUCommandBuffer*& command, std::string& error);
    std::uint64_t EffectClock() const;
    void CountEffectDraw(std::uint64_t start, bool scene = true);
    void CountRenderPass();
    void CountCopyPass(std::size_t bytes = 0);
    void EnableDiagnostics(bool enabled);
    const RenderFrameCounters& Diagnostics() const;
    const PresentationStatus& LastPresentation() const;
    GpuEffectAccess EffectAccess() const;
    // Changes only in Resize and Shutdown, so the thread that waits for those can read it while other work runs.
    SceneExtent Extent() const;
    // The effects run their GPU work on this thread, or at once without one. Set while no work is queued.
    void SetEffectThread(RenderThread* thread);
    // Window's thread. The effects separate the part that runs there from their GPU work.
    RadarRendererGpu& RadarEffects(std::uint64_t epoch);
    void Shutdown();

private:
    bool RenderBatch(const FrameSnapshot& frame, std::size_t firstEvent, std::size_t endEvent, bool useDepth,
        SceneOutput output, bool& exceedsBudget, std::string& error);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
}
