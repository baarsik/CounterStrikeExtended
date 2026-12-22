#pragma once

#include "frame_stream.h"
#include "gpu_device.h"
#include <memory>
#include <string>

struct SDL_Window;

namespace cse {
namespace render {

struct GpuEffectAccess;
class RadarRendererGpu;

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
    // Consecutive attempted presentations for which the window supplied no swapchain image.
    std::uint64_t consecutiveDrawableMisses = 0;
};

enum class SceneOutput { Deferred, Resolved, ResolvedIfAvailable };
enum class ReadbackResult { Success, CaptureFailed, FrameFailed };
constexpr int kBaselineSystemRamMiB = 8 * 1024;
// The most geometry and texture data that one submission uploads, and so the largest single upload.
constexpr std::size_t kMaximumStreamingBytes = 128 * 1024 * 1024;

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
    // Accepts 1, 2, 4 or 8 samples and uses the largest count up to it that the device supports.
    bool Resize(std::uint32_t width, std::uint32_t height, std::uint32_t samples, std::string& error);
    // The count the last successful Resize used.
    std::uint32_t SampleCount() const;
    bool Render(const FrameSnapshot& frame, std::string& error,
        SceneOutput output = SceneOutput::Deferred);
    bool Present(bool vsync, bool preserveAspect, std::string& error);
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
