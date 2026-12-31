#include "gpu_session.h"
#include "../../headless.h"
#include "surface_mesh.h"
#include "gpu_effect_access.h"
#include "radar_renderer_gpu.h"
#include "scene_draw.h"
#include "gpu_blit.h"
#include "gpu_shader_catalog.h"
#include "memory_pressure.h"
#include "present_rate_limit.h"
#include "presentation_surface.h"
#include "render_thread.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <list>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <chrono>
#include <cstdio>

namespace cse {
namespace render {
namespace {
// Each stream chunk owns up to three buffers. Metal rejects a command buffer that references tens of
// thousands of allocations as out of memory, and every later submission then fails as well, so a frame
// that streams thousands of small uploads splits them across submissions.
constexpr std::size_t kMaximumStreamsPerSubmission = 1024;
constexpr char kPresentationNeedsScene[] = "GPU presentation needs a window and rendered scene";

struct CacheBudget {
    std::size_t textureBytes;
    std::size_t textureEntries;
    std::size_t streamBytes;
};
constexpr std::size_t kMiB = 1024 * 1024;
constexpr CacheBudget kBaseCacheBudget{256 * kMiB, 1024, 128 * kMiB};
// The larger tier accommodates custom assets and leaves headroom above the measured 144 MiB stream peak.
constexpr CacheBudget kLargerCacheBudget{512 * kMiB, 2048, 160 * kMiB};
constexpr std::size_t kMaximumCachedPipelines = 512;
// Trimming a full pipeline or sampler cache keeps its most recently used three quarters.
constexpr std::size_t kRetainedCachedPipelines = kMaximumCachedPipelines * 3 / 4;
constexpr std::size_t kMaximumCachedSamplers = 2 * kMaximumCachedPipelines;
// Three vertex layouts combine with four border/alpha fragment variants.
constexpr std::size_t kMaximumCachedVariantPipelines = 12 * kMaximumCachedPipelines;
constexpr std::size_t kMaximumCachedMeshBytes = 128 * 1024 * 1024;
constexpr std::size_t kMeshVertexPageBytes = 4 * 1024 * 1024;
constexpr std::size_t kMeshIndexPageBytes = 1024 * 1024;
constexpr std::size_t kFramesInFlight = 3;
// Retain short scene and HUD bursts, then release buffers that nothing uses any more.
constexpr Uint64 kColdStreamRetentionMilliseconds = 10000;
constexpr Uint64 kColdStreamSweepMilliseconds = 1000;
constexpr std::size_t kTransferAlignment = 512;
constexpr std::size_t kReadbackRowAlignment = 256;
constexpr std::size_t kRgbaComponents = 4;
constexpr std::size_t kAlphaComponent = 3;
constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
// Recording segments a replaced texture version stays cached so its successor can patch the GPU image.
constexpr std::uint64_t kRetiredTextureBatches = 256;

struct WorldMeshVertex {
    std::array<float, 3> position;
    std::array<float, 2> uv0;
    std::array<float, 2> uv1;
};
static_assert(sizeof(WorldMeshVertex) == 28, "World mesh vertex layout");

// The single-texture stream keeps position, color, and unit zero's entire homogeneous UV.
constexpr std::size_t kSingleTextureVertexBytes = 3 * sizeof(std::array<float, 4>);
static_assert(offsetof(Vertex, texcoords) == 2 * sizeof(std::array<float, 4>), "Legacy vertex attribute layout");

struct CompactSingleTextureVertex {
    std::array<float, 3> position;
    std::array<float, 4> color;
    std::array<float, 2> uv;
};
static_assert(sizeof(CompactSingleTextureVertex) == 36, "Compact single-texture vertex layout");

std::size_t Align(std::size_t value, std::size_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

bool Fail(std::string& error, const char* message) {
    error = message;
    return false;
}

bool DeviceFailure(std::string& error, const char* stage) {
    const char* reason = SDL_GetError();
    error = std::string(stage) + ": " + (*reason ? reason : "SDL gave no reason");
    return false;
}

// Call SDL_ClearError before the operation. SDL's Direct3D 12 driver does not always say why a submission or
// presentation failed, and a lost device is the usual cause.
bool SubmissionFailure(std::string& error, const char* stage) {
    if (!*SDL_GetError()) {
        SDL_SetError("the graphics driver reset or stopped responding");
    }
    return DeviceFailure(error, stage);
}

SDL_GPUTexture* CreateTexture(SDL_GPUDevice* device, unsigned width, unsigned height,
    SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage, SDL_GPUSampleCount samples, unsigned levels = 1,
    SDL_PropertiesID properties = 0) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = 1;
    info.num_levels = levels;
    info.sample_count = samples;
    info.props = properties;
    return SDL_CreateGPUTexture(device, &info);
}

SDL_GPUTexture* CreateDepthTarget(SDL_GPUDevice* device, unsigned width, unsigned height,
    SDL_GPUSampleCount samples, bool readable) {
    // Direct3D 12 clears fast only to the value named at creation, and SDL's default is zero.
    // Without the properties the target still works.
    constexpr float kUsualClearDepth = 1;
    const SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetFloatProperty(properties, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_DEPTH_FLOAT, kUsualClearDepth);
    }
    SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    if (readable) {
        usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
    }
    auto* depth = CreateTexture(device, width, height, kDepthFormat, usage, samples, 1, properties);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    return depth;
}

struct SampleOption {
    std::uint32_t count;
    SDL_GPUSampleCount value;
};
constexpr std::array<SampleOption, 4> kSampleOptions{{{8, SDL_GPU_SAMPLECOUNT_8}, {4, SDL_GPU_SAMPLECOUNT_4},
    {2, SDL_GPU_SAMPLECOUNT_2}, {1, SDL_GPU_SAMPLECOUNT_1}}};

bool SupportsSamples(SDL_GPUDevice* device, SDL_GPUSampleCount samples) {
    // Every device renders single-sampled.
    return samples == SDL_GPU_SAMPLECOUNT_1 || (SDL_GPUTextureSupportsSampleCount(device, kSceneFormat, samples) &&
        SDL_GPUTextureSupportsSampleCount(device, kDepthFormat, samples));
}

SDL_GPUBlendFactor Blend(BlendFactor factor, bool alpha) {
    constexpr std::array<SDL_GPUBlendFactor, 10> kColor{{SDL_GPU_BLENDFACTOR_ZERO, SDL_GPU_BLENDFACTOR_ONE,
        SDL_GPU_BLENDFACTOR_SRC_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR, SDL_GPU_BLENDFACTOR_SRC_ALPHA,
        SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_GPU_BLENDFACTOR_DST_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA,
        SDL_GPU_BLENDFACTOR_DST_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR}};
    constexpr std::array<SDL_GPUBlendFactor, 10> kAlpha{{SDL_GPU_BLENDFACTOR_ZERO, SDL_GPU_BLENDFACTOR_ONE,
        SDL_GPU_BLENDFACTOR_SRC_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_GPU_BLENDFACTOR_SRC_ALPHA,
        SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_GPU_BLENDFACTOR_DST_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA,
        SDL_GPU_BLENDFACTOR_DST_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA}};
    return (alpha ? kAlpha : kColor)[static_cast<std::size_t>(factor)];
}

std::uint32_t Bits(float value) {
    std::uint32_t result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

template<typename T>
bool SameBits(const T& left, const T& right) {
    return std::memcmp(&left, &right, sizeof(T)) == 0;
}

SDL_Rect Scissor(const RasterState& state, unsigned width, unsigned height) {
    if (!state.enabled[static_cast<std::size_t>(Capability::ScissorTest)]) {
        return {0, 0, static_cast<int>(width), static_cast<int>(height)};
    }
    const auto& rectangle = state.scissor;
    const auto left = std::max<std::int64_t>(0, std::min<std::int64_t>(width, rectangle[0]));
    const auto bottom = std::max<std::int64_t>(0, std::min<std::int64_t>(height, rectangle[1]));
    const auto right = std::max<std::int64_t>(left, std::min<std::int64_t>(width,
        static_cast<std::int64_t>(rectangle[0]) + rectangle[2]));
    const auto top = std::max<std::int64_t>(bottom, std::min<std::int64_t>(height,
        static_cast<std::int64_t>(rectangle[1]) + rectangle[3]));
    return {static_cast<int>(left), static_cast<int>(height - top), static_cast<int>(right - left),
        static_cast<int>(top - bottom)};
}

DrawPacket ClearDraw(const ClearEvent& clear, unsigned width, unsigned height) {
    DrawPacket draw;
    draw.primitive = Primitive::Quads;
    draw.raster.viewport = {{0, 0, static_cast<int>(width), static_cast<int>(height)}};
    draw.raster.scissor = clear.scissor;
    draw.raster.enabled[static_cast<std::size_t>(Capability::ScissorTest)] = clear.scissorEnabled;
    draw.raster.enabled[static_cast<std::size_t>(Capability::DepthTest)] = true;
    draw.raster.depthFunction = Compare::Always;
    draw.raster.depthWrite = (clear.mask & kClearDepth) && clear.depthWrite;
    for (std::size_t component = 0; component < kRgbaComponents; ++component) {
        draw.raster.colorWrite[component] = (clear.mask & kClearColor) && clear.colorWrite[component];
    }
    const auto depth = static_cast<float>(std::max(0.0, std::min(1.0, clear.depth)) * 2 - 1);
    draw.vertices.resize(4);
    draw.vertices[0].position = {{-1, -1, depth, 1}};
    draw.vertices[1].position = {{1, -1, depth, 1}};
    draw.vertices[2].position = {{1, 1, depth, 1}};
    draw.vertices[3].position = {{-1, 1, depth, 1}};
    for (auto& vertex : draw.vertices) {
        vertex.color = clear.color;
    }
    for (auto& matrix : draw.textureMatrices) {
        matrix = Matrix4::Identity();
    }
    return draw;
}
}

struct GpuSession::Impl {
    bool reportedNonfinite = false;
    bool reportedUnsupportedDraw = false;
    bool reportedMeshPageFailure = false;
    bool reportedSampleCount = false;
    bool diagnosticsEnabled = false;
    RenderFrameCounters counters;
    FILE* diagnosticsFile = nullptr;
    using Clock = std::chrono::steady_clock;
    struct Timer {
        double* elapsed;
        Clock::time_point start;
        explicit Timer(double* target) : elapsed(target), start(target ? Clock::now() : Clock::time_point{}) {}
        ~Timer() {
            if (elapsed) {
                *elapsed += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            }
        }
    };
    struct Stream {
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* indices = nullptr;
        SDL_GPUTransferBuffer* upload = nullptr;
        std::size_t vertexCapacity = 0;
        std::size_t indexCapacity = 0;
        std::size_t uploadCapacity = 0;
        Uint64 lastUsedTicks = 0;
    };
    struct FrameStream {
        std::vector<Stream> chunks;
        std::size_t cursor = 0;
        SDL_GPUFence* fence = nullptr;
    };
    SDL_GPUCommandBuffer* command = nullptr;
    SDL_GPURenderPass* sceneEffectPass = nullptr;
    std::size_t pendingUploadBytes = 0;

    struct TextureRegion {
        unsigned level = 0;
        Uint32 x = 0;
        Uint32 y = 0;
        Uint32 width = 0;
        Uint32 height = 0;
    };
    using TextureKey = std::pair<const TextureObject*, const SharedPalette*>;
    struct Texture {
        std::weak_ptr<const TextureObject> object;
        std::weak_ptr<const SharedPalette> palette;
        SceneTextureData data;
        SDL_GPUTexture* texture = nullptr;
        SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
        unsigned levels = 0;
        unsigned width = 0;
        unsigned height = 0;
        std::size_t bytes = 0;
        std::uint64_t lastUse = 0;
        // Source object lineage and image revision held by the GPU texture.
        std::uint64_t generation = 0;
        std::uint64_t revision = 0;
        // Recording segment that found the source version replaced; zero while it is live.
        std::uint64_t retiredSerial = 0;
        std::list<TextureKey>::iterator recency;
        // Pending partial upload onto a patched predecessor; empty uploads every level.
        std::vector<TextureRegion> regions;
        bool uploaded = false;
    };
    struct MeshPage {
        SDL_GPUDevice* device = nullptr;
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* indices = nullptr;
        std::size_t vertexCapacity = 0;
        std::size_t indexCapacity = 0;
        std::size_t vertexStride = sizeof(Vertex);
        std::size_t vertexUsed = 0;
        std::size_t indexUsed = 0;
        ~MeshPage() {
            if (vertices) {
                SDL_ReleaseGPUBuffer(device, vertices);
            }
            if (indices) {
                SDL_ReleaseGPUBuffer(device, indices);
            }
        }
    };
    struct Mesh {
        std::weak_ptr<const SurfaceMesh> object;
        std::shared_ptr<MeshPage> page;
        Uint32 vertexOffset = 0;
        Uint32 indexOffset = 0;
        std::uint64_t lastUse = 0;
        bool uploaded = false;
    };
    enum class VertexLayout { Full, World, SingleTexture, CompactSingleTexture };
    struct Draw {
        SceneDrawData data;
        VertexLayout layout = VertexLayout::Full;
        Mesh* mesh = nullptr;
        std::array<Texture*, kTextureUnits> textures{};
        std::array<SDL_GPUSampler*, kTextureUnits> samplers{};
        SDL_GPUGraphicsPipeline* pipeline = nullptr;
        // Whether the pipeline reads the grid of volumetric fog.
        bool fogGrid = false;
        // Whether the pipeline takes a shader from smoothFragments. Those with fog from the grid need no other one.
        bool smoothFragment = false;
        Uint32 vertexOffset = 0;
        Uint32 indexOffset = 0;
        std::uint32_t streamedBaseVertex = 0;
        std::size_t batchDraws = 0;
        std::size_t batchIndices = 0;
        bool meshIndicesInStream = false;
        bool softwareBorder = false;

        std::size_t StreamedVertexStride() const {
            if (layout == VertexLayout::CompactSingleTexture) {
                return sizeof(CompactSingleTextureVertex);
            }
            return layout == VertexLayout::SingleTexture ? kSingleTextureVertexBytes : sizeof(Vertex);
        }

        std::size_t FragmentSamplerCount() const {
            return (layout == VertexLayout::SingleTexture || layout == VertexLayout::CompactSingleTexture) &&
                !softwareBorder ? 1 : kTextureUnits;
        }
    };
    using PipelineKey = std::array<std::uint32_t, 25>;
    using SamplerKey = std::array<std::uint32_t, 7>;
    struct ResolvedMaterial {
        const TextureObject* object = nullptr;
        const SharedPalette* palette = nullptr;
        bool sharedPalette = false;
        Texture* texture = nullptr;
        SDL_GPUSampler* sampler = nullptr;
        SamplerKey samplerKey{};
    };
    struct Preparation {
        std::vector<Texture*> textures;
        std::vector<Mesh*> meshes;
        std::array<ResolvedMaterial, kTextureUnits> materials{};
        ResolvedMaterial fallback;
        PipelineKey pipelineKey{};
        SDL_GPUGraphicsPipeline* pipeline = nullptr;
        bool depthAttachment = true;
        bool exceedsTextureBudget = false;
        // Set when the failing draw's own content cannot be represented; the device is unaffected.
        bool unsupportedDraw = false;
    };

    static bool SameDrawState(const Draw& first, const Draw& second) {
        const auto& left = first.data;
        const auto& right = second.data;
        const bool compatibleGeometry = first.mesh && second.mesh ? first.mesh->page == second.mesh->page :
            !first.mesh && !second.mesh && first.layout == second.layout &&
                (left.IndexCount() == 0) == (right.IndexCount() == 0);
        constexpr auto scissor = static_cast<std::size_t>(Capability::ScissorTest);
        const bool sameScissor = left.raster.enabled[scissor] == right.raster.enabled[scissor] &&
            (!left.raster.enabled[scissor] || left.raster.scissor == right.raster.scissor);
        return compatibleGeometry && first.pipeline == second.pipeline && first.textures == second.textures &&
            first.samplers == second.samplers && left.raster.viewport == right.raster.viewport &&
            SameBits(left.raster.depthRange, right.raster.depthRange) && sameScissor &&
            std::memcmp(&left.vertex, &right.vertex, sizeof(left.vertex)) == 0 &&
            std::memcmp(&left.fragment, &right.fragment, sizeof(left.fragment)) == 0;
    }

    std::vector<Draw> preparedDraws;
    std::unique_ptr<RadarRendererGpu> effects;
    RenderThread* effectThread = nullptr;
    std::uint64_t effectsEpoch = 0;
    const GpuBackendTraits* traits = &GpuTraits(Backend::OpenGL);
    SDL_GPUDevice* device = nullptr;
    std::string deviceName;
    bool samplesRgb10A2 = false;
    GpuBlit blit;
    SDL_Window* window = nullptr;
    SDL_GPUShader* vertex = nullptr;
    SDL_GPUShader* worldVertex = nullptr;
    SDL_GPUShader* singleTextureVertex = nullptr;
    SDL_GPUShader* compactSingleTextureVertex = nullptr;
    // Pipeline() derives the first indices from the alpha test, software border and sampler count.
    static constexpr std::uint32_t kCoverageFragment = 6;
    static constexpr std::uint32_t kSingleTextureCoverageFragment = 7;
    static constexpr std::uint32_t kWaterFragment = 8;
    static constexpr std::size_t kFragmentCount = 9;
    std::array<SDL_GPUShader*, kFragmentCount> fragments{};
    // The same with the grid of volumetric fog, and behind them the one of the sky. Null until fog needs them.
    static constexpr std::uint32_t kSkyFogFragment = kFragmentCount;
    std::array<SDL_GPUShader*, kFragmentCount + 1> fogFragments{};
    SceneFog fog;
    // The ones for noise and smooth light in the same order, without those for software borders. Null until needed.
    std::array<SDL_GPUShader*, kFragmentCount> smoothFragments{};
    bool smoothFragmentsReady = false;
    std::string smoothColorFailure;
    // Set after the text, which stays as it is from then on.
    std::atomic<bool> smoothColorFailed{false};
    SDL_GPUTexture* color = nullptr;
    SDL_GPUTexture* spareResolve = nullptr;
    SDL_GPUTexture* multisample = nullptr;
    SDL_GPUTexture* depth = nullptr;
    // Whether shaders can read the depth; EffectAccess hands it out only then.
    bool depthReadable = false;
    SDL_GPUTexture* presented = nullptr;
    unsigned presentedWidth = 0;
    unsigned presentedHeight = 0;
    bool presentedValid = false;
    unsigned width = 0;
    unsigned height = 0;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    std::uint32_t sampleCount = 1;
    bool initializedTarget = false;
    bool sceneDirty = false;
    // SDL claims windows with VSync. The mode in effect differs from the request where the window system lacks it.
    bool requestedVsync = true;
    SDL_GPUPresentMode presentMode = SDL_GPU_PRESENTMODE_VSYNC;
    std::unique_ptr<PresentationSurface> surface;
    PresentRateLimit presentRateLimit;
    // Helper-thread drawable misses already added to the cumulative drawable miss counter.
    std::uint64_t countedHelperMisses = 0;
    PresentationStatus presentation;
    std::uint64_t serial = 0;
    std::size_t streamIndex = 0;
    Uint64 lastStreamSweepTicks = 0;
    CacheBudget budget = kBaseCacheBudget;
    std::size_t textureBytes = 0;
    std::array<FrameStream, kFramesInFlight> streams{};
    struct TextureKeyHash {
        std::size_t operator()(const TextureKey& key) const noexcept {
            const auto object = std::hash<const TextureObject*>{}(key.first);
            const auto palette = std::hash<const SharedPalette*>{}(key.second);
            return object ^ (palette << 1);
        }
    };
    using TextureMap = std::unordered_map<TextureKey, Texture, TextureKeyHash>;
    TextureMap textures;
    // Least recently used first. Entries used by the current segment are always at the back.
    std::list<TextureKey> textureRecency;
    using LineageKey = std::pair<std::uint64_t, const SharedPalette*>;
    struct LineageKeyHash {
        std::size_t operator()(const LineageKey& key) const noexcept {
            const auto generation = std::hash<std::uint64_t>{}(key.first);
            const auto palette = std::hash<const SharedPalette*>{}(key.second);
            return generation ^ (palette << 1);
        }
    };
    // The newest cached version of each named object and palette.
    std::unordered_map<LineageKey, TextureKey, LineageKeyHash> lineages;
    std::unique_ptr<MemoryPressureMonitor> memoryPressure;
    template<typename Object>
    struct Cached {
        Object* object = nullptr;
        std::uint64_t lastUse = 0;
    };
    std::map<SamplerKey, Cached<SDL_GPUSampler>> samplers;
    std::map<PipelineKey, Cached<SDL_GPUGraphicsPipeline>> pipelines;
    // Find world surfaces by immutable identity. Rehashing preserves the mesh
    // pointers held by prepared draws and the current upload list.
    std::unordered_map<const SurfaceMesh*, Mesh> meshes;
    std::uint64_t surfaceMeshEpoch = 0;
    std::vector<std::weak_ptr<MeshPage>> meshPages;
    std::array<std::shared_ptr<MeshPage>, 2> activeMeshPages;
    std::shared_ptr<const TextureObject> white;
    std::shared_ptr<const TextureObject> black;

    bool PresentedUsesResolve() const {
        return presented && (presented == color || presented == spareResolve);
    }

    bool CanPresentResolve(unsigned drawableWidth, unsigned drawableHeight) const {
        return multisample && drawableWidth == width && drawableHeight == height;
    }

    SDL_GPUTexture* CreateResolvedColor(unsigned targetWidth, unsigned targetHeight) {
        return CreateTexture(device, targetWidth, targetHeight, kSceneFormat,
            SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1);
    }

    SDL_GPUTexture* WritableResolve(std::string& error) {
        if (color != presented) {
            return color;
        }
        // A screenshot may still read the previous presentation.
        if (!spareResolve) {
            spareResolve = CreateResolvedColor(width, height);
            if (!spareResolve) {
                DeviceFailure(error, "Create GPU resolve target for next scene");
                return nullptr;
            }
        }
        return spareResolve;
    }

    void CommitResolve(SDL_GPUTexture* target) {
        // Change the readable scene only after successful resolve encoding.
        if (target != color) {
            std::swap(color, spareResolve);
        }
        sceneDirty = false;
        if (diagnosticsEnabled) {
            ++counters.sceneResolves;
        }
    }

    bool Wait(FrameStream& stream, std::string& error) {
        Timer timer(diagnosticsEnabled ? &counters.waitMs : nullptr);
        if (stream.fence) {
            if (diagnosticsEnabled && !SDL_QueryGPUFence(device, stream.fence)) {
                ++counters.fenceWaits;
            }
            // Wait even on a signalled fence. While no frame is presented, SDL's Vulkan driver recycles
            // finished command buffers only here.
            SDL_ClearError();
            if (!SDL_WaitForGPUFences(device, true, &stream.fence, 1)) {
                return SubmissionFailure(error, "Retire GPU streaming frame");
            }
            SDL_ReleaseGPUFence(device, stream.fence);
            stream.fence = nullptr;
        }
        return true;
    }

    void EndSceneEffectPass() {
        if (sceneEffectPass) {
            SDL_EndGPURenderPass(sceneEffectPass);
            SDL_PopGPUDebugGroup(command);
            sceneEffectPass = nullptr;
        }
    }

    SDL_GPUCommandBuffer* Commands(std::string& error) {
        EndSceneEffectPass();
        if (!command) {
            if (!Wait(streams[streamIndex], error)) {
                return nullptr;
            }
            streams[streamIndex].cursor = 0;
            command = SDL_AcquireGPUCommandBuffer(device);
            if (!command) {
                DeviceFailure(error, "Acquire GPU frame commands");
            }
        }
        return command;
    }

    SDL_GPUCommandBuffer* UploadCommands(std::size_t bytes, std::string& error) {
        // An exceptional oversized frame can retire a prefix without dropping geometry or growing
        // unbounded storage. Ordinary frames use one submission and one fence for all effects.
        if (bytes > kMaximumStreamingBytes) {
            Fail(error, "GPU upload exceeds pending-command budget");
            return nullptr;
        }
        if (bytes > kMaximumStreamingBytes - pendingUploadBytes && !Submit(error)) {
            return nullptr;
        }
        if (!Commands(error)) {
            return nullptr;
        }
        pendingUploadBytes += bytes;
        return command;
    }

    Stream* NextStream(std::string& error, std::size_t bytes) {
        if (command && streams[streamIndex].cursor >= kMaximumStreamsPerSubmission && !Submit(error)) {
            return nullptr;
        }
        if (!UploadCommands(bytes, error)) {
            return nullptr;
        }
        auto& frame = streams[streamIndex];
        if (frame.cursor == frame.chunks.size()) {
            frame.chunks.emplace_back();
        }
        return &frame.chunks[frame.cursor++];
    }

    bool Submit(std::string& error) {
        EndSceneEffectPass();
        if (!command) {
            return true;
        }
        auto* pending = command;
        command = nullptr;
        auto& frame = streams[streamIndex];
        SDL_ClearError();
        frame.fence = SDL_SubmitGPUCommandBufferAndAcquireFence(pending);
        if (!frame.fence) {
            return SubmissionFailure(error, "Submit GPU frame");
        }
        if (diagnosticsEnabled) {
            ++counters.commandBuffers;
        }
        const Uint64 now = SDL_GetTicks();
        for (std::size_t index = 0; index < frame.cursor; ++index) {
            frame.chunks[index].lastUsedTicks = now;
        }
        // Bound retained stream capacity independently of the number of encode boundaries.
        // SDL owns the references already encoded in this submission, including released buffers.
        std::size_t cachedBytes = 0;
        for (const auto& slot : streams) {
            for (const auto& chunk : slot.chunks) {
                cachedBytes += chunk.vertexCapacity + chunk.indexCapacity + chunk.uploadCapacity;
            }
        }
        if (diagnosticsEnabled) {
            counters.streamWorkingBytes = 0;
            for (std::size_t index = 0; index < frame.cursor; ++index) {
                const auto& chunk = frame.chunks[index];
                counters.streamWorkingBytes += chunk.vertexCapacity + chunk.indexCapacity + chunk.uploadCapacity;
            }
        }
        const auto release = [this, &cachedBytes](Stream& chunk) {
            const auto bytes = chunk.vertexCapacity + chunk.indexCapacity + chunk.uploadCapacity;
            if (!bytes) {
                return;
            }
            cachedBytes -= bytes;
            if (chunk.vertices) {
                SDL_ReleaseGPUBuffer(device, chunk.vertices);
            }
            if (chunk.indices) {
                SDL_ReleaseGPUBuffer(device, chunk.indices);
            }
            if (chunk.upload) {
                SDL_ReleaseGPUTransferBuffer(device, chunk.upload);
            }
            chunk = {};
            if (diagnosticsEnabled) {
                ++counters.streamEvictions;
            }
        };
        if (now >= lastStreamSweepTicks && now - lastStreamSweepTicks >= kColdStreamSweepMilliseconds) {
            lastStreamSweepTicks = now;
            for (auto& slot : streams) {
                for (auto& chunk : slot.chunks) {
                    if (chunk.lastUsedTicks != 0 && now >= chunk.lastUsedTicks &&
                        now - chunk.lastUsedTicks >= kColdStreamRetentionMilliseconds) {
                        release(chunk);
                    }
                }
            }
        }
        // A one-off burst of small uploads can leave thousands of cold chunks behind the normal scene/HUD
        // prefix. Retire unused tails before evicting buffers that an ordinary frame just used.
        for (auto& slot : streams) {
            for (std::size_t index = slot.chunks.size(); index > slot.cursor &&
                cachedBytes > budget.streamBytes; --index) {
                release(slot.chunks[index - 1]);
            }
            while (slot.chunks.size() > slot.cursor && !slot.chunks.back().uploadCapacity &&
                !slot.chunks.back().vertexCapacity && !slot.chunks.back().indexCapacity) {
                slot.chunks.pop_back();
            }
        }
        // Under actual working-set pressure, evict the least recently submitted slot first.
        for (std::size_t age = 1; age <= streams.size() && cachedBytes > budget.streamBytes;
            ++age) {
            auto& slot = streams[(streamIndex + age) % streams.size()];
            for (auto iterator = slot.chunks.rbegin(); iterator != slot.chunks.rend() &&
                cachedBytes > budget.streamBytes; ++iterator) {
                release(*iterator);
            }
        }
        if (diagnosticsEnabled) {
            counters.streamCacheBytes = cachedBytes;
        }
        pendingUploadBytes = 0;
        streamIndex = (streamIndex + 1) % streams.size();
        return true;
    }

    SDL_GPUShader* Shader(GpuShaderId id) {
        return CreateGpuShader(device, traits->shaderFormat, id);
    }

    // Mode changes wait for the GPU and recreate the swapchain, so a refused mode is not requested every frame.
    bool SelectPresentMode(bool vsync, std::string& error) {
        if (requestedVsync == vsync) {
            return true;
        }
        // Every window system presents with VSync. Tearing is optional for Vulkan; a mailbox also does not pace
        // the renderer.
        auto mode = SDL_GPU_PRESENTMODE_VSYNC;
        if (!vsync) {
            for (const auto candidate : {SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX}) {
                if (SDL_WindowSupportsGPUPresentMode(device, window, candidate)) {
                    mode = candidate;
                    break;
                }
            }
        }
        if (mode != presentMode &&
            !SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode)) {
            return DeviceFailure(error, "Set GPU presentation mode");
        }
        if (!vsync && mode != SDL_GPU_PRESENTMODE_IMMEDIATE) {
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "The window cannot present immediately; using %s",
                mode == SDL_GPU_PRESENTMODE_MAILBOX ? "mailbox presentation" : "VSync");
        }
        presentMode = mode;
        requestedVsync = vsync;
        return true;
    }

    // Releases least recently used entries not referenced by the current segment until at most keep remain.
    // SDL keeps references that earlier encoded or submitted commands hold.
    template<typename Cache, typename Object>
    void EvictLeastRecentlyUsed(Cache& cache, std::size_t keep, void (*release)(SDL_GPUDevice*, Object*)) {
        if (cache.size() <= keep) {
            return;
        }
        std::vector<typename Cache::iterator> candidates;
        candidates.reserve(cache.size());
        for (auto entry = cache.begin(); entry != cache.end(); ++entry) {
            if (entry->second.lastUse != serial) {
                candidates.push_back(entry);
            }
        }
        const auto count = std::min(candidates.size(), cache.size() - keep);
        const auto older = [](const auto& left, const auto& right) {
            return left->second.lastUse < right->second.lastUse;
        };
        std::nth_element(candidates.begin(), candidates.begin() + count, candidates.end(), older);
        for (std::size_t index = 0; index < count; ++index) {
            release(device, candidates[index]->second.object);
            cache.erase(candidates[index]);
        }
    }

    // Marked surfaces take the grid only where they have the fog that the game gives to a whole view, not the linear
    // fog of water. The sky has no fog of its own.
    bool UsesFogGrid(const Draw& prepared) const {
        const auto& state = prepared.data.raster;
        if (!fog.grid || state.fogGrid == FogGrid::None) {
            return false;
        }
        if (state.fogGrid == FogGrid::Sky) {
            return prepared.FragmentSamplerCount() == 1 && !state.waterWarp &&
                !state.enabled[static_cast<std::size_t>(Capability::AlphaTest)];
        }
        return state.enabled[static_cast<std::size_t>(Capability::Fog)] &&
            state.fogMode == FogMode::ExponentialSquared;
    }

    bool FailSmoothColor(const char* stage) {
        DeviceFailure(smoothColorFailure, stage);
        smoothColorFailed = true;
        return false;
    }

    bool LoadSmoothFragments() {
        if (smoothFragmentsReady || smoothColorFailed) {
            return !smoothColorFailed;
        }
        // In the order of the fragment indices that Pipeline() selects.
        constexpr auto kNone = GpuShaderId::Count;
        constexpr std::array<GpuShaderId, kFragmentCount> kSmoothFragments{{
            GpuShaderId::LegacyFragmentHardwareSamplingSmooth,
            GpuShaderId::LegacyFragmentAlphaTestHardwareSamplingSmooth, kNone, kNone,
            GpuShaderId::LegacySingleTextureFragmentSmooth, GpuShaderId::LegacySingleTextureFragmentAlphaTestSmooth,
            GpuShaderId::LegacyFragmentCoverageSmooth, GpuShaderId::LegacySingleTextureFragmentCoverageSmooth,
            GpuShaderId::LegacyWaterFragmentSmooth}};
        for (std::size_t index = 0; index < kSmoothFragments.size(); ++index) {
            if (kSmoothFragments[index] == kNone) {
                continue;
            }
            smoothFragments[index] = Shader(kSmoothFragments[index]);
            if (!smoothFragments[index]) {
                return FailSmoothColor("Load shaders for smooth colors and light");
            }
        }
        smoothFragmentsReady = true;
        return true;
    }

    // Tells the shaders of a marked draw what to do and returns whether there is anything. The depth test leaves out 2D
    // drawing, whose colors are exact. Blended draws, as decals, get no noise but the same light as the wall below.
    bool UseSmoothColor(Draw& prepared) {
        const auto& state = prepared.data.raster;
        auto& constants = prepared.data.fragment.legacy;
        if (state.smoothColor == SmoothColor::Off || prepared.softwareBorder) {
            return false;
        }
        const bool noise = prepared.data.topology == Primitive::Triangles &&
            state.enabled[static_cast<std::size_t>(Capability::DepthTest)] &&
            !state.enabled[static_cast<std::size_t>(Capability::Blend)] &&
            (state.colorWrite[0] || state.colorWrite[1] || state.colorWrite[2]);
        const bool light = state.smoothColor == SmoothColor::NoiseAndLight && constants.unit[1][0] != 0;
        if ((!noise && !light) || !LoadSmoothFragments()) {
            return false;
        }
        constants.components[0][3] = noise ? 1.0f : 0.0f;
        constants.components[1][2] = light ? 1.0f : 0.0f;
        return true;
    }

    SDL_GPUGraphicsPipeline* Pipeline(const Draw& prepared, Preparation& pending) {
        const auto& draw = prepared.data;
        const bool softwareBorder = prepared.softwareBorder;
        const auto layout = prepared.layout;
        const bool worldLayout = layout == VertexLayout::World;
        const bool compactSingleTexture = layout == VertexLayout::CompactSingleTexture;
        const bool singleTexture = layout == VertexLayout::SingleTexture || compactSingleTexture;
        const auto& state = draw.raster;
        const bool blend = state.enabled[static_cast<std::size_t>(Capability::Blend)];
        const bool depthTest = pending.depthAttachment &&
            state.enabled[static_cast<std::size_t>(Capability::DepthTest)];
        const bool cull = state.enabled[static_cast<std::size_t>(Capability::CullFace)];
        const bool alphaTest = state.enabled[static_cast<std::size_t>(Capability::AlphaTest)] &&
            state.alphaFunction != Compare::Always;
        // The low bit selects discard support; the next bit selects software GL_CLAMP.
        const bool singleSampler = prepared.FragmentSamplerCount() == 1;
        const bool water = singleSampler && state.waterWarp;
        // Masked world and model surfaces. The depth test leaves out 2D drawing, which keeps its exact edges, and a
        // reference of zero is not an edge but only skips empty pixels.
        const bool coverage = alphaTest && !blend && !softwareBorder && !water && depthTest &&
            samples != SDL_GPU_SAMPLECOUNT_1 && draw.topology == Primitive::Triangles &&
            (state.alphaFunction == Compare::Greater || state.alphaFunction == Compare::GreaterEqual) &&
            state.alphaReference > 0.0f && state.alphaReference < 1.0f;
        auto fragmentIndex = static_cast<std::uint32_t>(alphaTest) |
            (static_cast<std::uint32_t>(softwareBorder) << 1) | (static_cast<std::uint32_t>(singleSampler) << 2);
        if (water) {
            fragmentIndex = kWaterFragment;
        } else if (coverage) {
            fragmentIndex = singleSampler ? kSingleTextureCoverageFragment : kCoverageFragment;
        }
        if (prepared.fogGrid && state.fogGrid == FogGrid::Sky) {
            fragmentIndex = kSkyFogFragment;
        }
        const bool bias = state.enabled.back() && draw.topology == Primitive::Triangles &&
            state.polygonMode[0] == PolygonMode::Fill;
        const float biasConstant = AdjustDepthBias(*traits, state.polygonOffset[1]);
        const bool hidesScene = blend && state.sceneAlpha == SceneAlpha::Smoke &&
            state.blendDestination == BlendFactor::InverseSourceAlpha;
        const bool writesAlpha = state.colorWrite[kAlphaComponent] &&
            (state.sceneAlpha == SceneAlpha::Usual || hidesScene);
        // SDL ignores these parameters when the associated operation is disabled.
        const PipelineKey key{{static_cast<unsigned>(samples), static_cast<unsigned>(draw.topology), blend,
            blend ? static_cast<unsigned>(state.blendSource) : 0,
            blend ? static_cast<unsigned>(state.blendDestination) : 0, depthTest,
            depthTest && state.depthWrite, depthTest ? static_cast<unsigned>(state.depthFunction) : 0,
            cull, cull ? static_cast<unsigned>(state.cull) : 0,
            state.frontCounterClockwise, static_cast<unsigned>(state.polygonMode[0]), bias,
            bias ? Bits(state.polygonOffset[0]) : 0, bias ? Bits(biasConstant) : 0,
            state.colorWrite[0], state.colorWrite[1],
            state.colorWrite[2], writesAlpha, hidesScene, fragmentIndex, static_cast<std::uint32_t>(layout),
            pending.depthAttachment, prepared.fogGrid, prepared.smoothFragment}};
        if (pending.pipeline && pending.pipelineKey == key) {
            return pending.pipeline;
        }
        if (diagnosticsEnabled) {
            ++counters.pipelineLookups;
        }
        const auto found = pipelines.find(key);
        if (found != pipelines.end()) {
            found->second.lastUse = serial;
            pending.pipelineKey = key;
            pending.pipeline = found->second.object;
            return found->second.object;
        }
        SDL_GPUColorTargetDescription target{};
        target.format = kSceneFormat;
        target.blend_state.enable_blend = blend;
        target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        target.blend_state.src_color_blendfactor = Blend(state.blendSource, false);
        target.blend_state.dst_color_blendfactor = Blend(state.blendDestination, false);
        target.blend_state.src_alpha_blendfactor = hidesScene ? SDL_GPU_BLENDFACTOR_ZERO :
            Blend(state.blendSource, true);
        target.blend_state.dst_alpha_blendfactor = Blend(state.blendDestination, true);
        target.blend_state.enable_color_write_mask = true;
        for (std::size_t component = 0; component < kRgbaComponents; ++component) {
            if (component == kAlphaComponent ? writesAlpha : state.colorWrite[component]) {
                target.blend_state.color_write_mask |= static_cast<SDL_GPUColorComponentFlags>(1u << component);
            }
        }
        SDL_GPUVertexBufferDescription buffer{};
        buffer.pitch = worldLayout ? sizeof(WorldMeshVertex) : compactSingleTexture ?
            sizeof(CompactSingleTextureVertex) : singleTexture ? kSingleTextureVertexBytes : sizeof(Vertex);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        constexpr std::array<SDL_GPUVertexAttribute, 3> worldAttributes{{
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(WorldMeshVertex, position)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(WorldMeshVertex, uv0)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(WorldMeshVertex, uv1)},
        }};
        std::array<SDL_GPUVertexAttribute, 5> attributes{};
        for (std::size_t index = 0; index < attributes.size(); ++index) {
            attributes[index].location = static_cast<Uint32>(index);
            attributes[index].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
            attributes[index].offset = static_cast<Uint32>(index * sizeof(std::array<float, 4>));
        }
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = worldLayout ? worldVertex : compactSingleTexture ? compactSingleTextureVertex :
            singleTexture ? singleTextureVertex : vertex;
        info.fragment_shader = prepared.fogGrid ? fogFragments[fragmentIndex] :
            prepared.smoothFragment ? smoothFragments[fragmentIndex] : fragments[fragmentIndex];
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        constexpr std::array<SDL_GPUVertexAttribute, 3> compactAttributes{{
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(CompactSingleTextureVertex, position)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(CompactSingleTextureVertex, color)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(CompactSingleTextureVertex, uv)},
        }};
        info.vertex_input_state.vertex_attributes = worldLayout ? worldAttributes.data() :
            compactSingleTexture ? compactAttributes.data() : attributes.data();
        info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(
            worldLayout ? worldAttributes.size() : singleTexture ? 3 : attributes.size());
        info.primitive_type = draw.topology == Primitive::Lines ? SDL_GPU_PRIMITIVETYPE_LINELIST :
            SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = state.polygonMode[0] == PolygonMode::Line ?
            SDL_GPU_FILLMODE_LINE : SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = !cull ? SDL_GPU_CULLMODE_NONE :
            state.cull == Cull::Front ? SDL_GPU_CULLMODE_FRONT : SDL_GPU_CULLMODE_BACK;
        info.rasterizer_state.front_face = state.frontCounterClockwise ? SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE :
            SDL_GPU_FRONTFACE_CLOCKWISE;
        info.rasterizer_state.enable_depth_clip = true;
        info.rasterizer_state.enable_depth_bias = bias;
        info.rasterizer_state.depth_bias_slope_factor = state.polygonOffset[0];
        info.rasterizer_state.depth_bias_constant_factor = biasConstant;
        info.multisample_state.sample_count = samples;
        info.multisample_state.enable_alpha_to_coverage = coverage;
        info.depth_stencil_state.enable_depth_test = depthTest;
        info.depth_stencil_state.enable_depth_write = depthTest && state.depthWrite;
        info.depth_stencil_state.compare_op = static_cast<SDL_GPUCompareOp>(
            static_cast<unsigned>(SDL_GPU_COMPAREOP_NEVER) + static_cast<unsigned>(state.depthFunction));
        info.target_info.num_color_targets = 1;
        info.target_info.color_target_descriptions = &target;
        info.target_info.has_depth_stencil_target = pending.depthAttachment;
        if (pending.depthAttachment) {
            info.target_info.depth_stencil_format = kDepthFormat;
        }
        if (pipelines.size() >= kMaximumCachedVariantPipelines) {
            EvictLeastRecentlyUsed(pipelines, kMaximumCachedVariantPipelines - 1, SDL_ReleaseGPUGraphicsPipeline);
            if (pipelines.size() >= kMaximumCachedVariantPipelines) {
                SDL_SetError("Frame exceeds cached GPU pipeline budget");
                return nullptr;
            }
        }
        auto* pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
        if (pipeline) {
            pipelines.emplace(key, Cached<SDL_GPUGraphicsPipeline>{pipeline, serial});
            pending.pipelineKey = key;
            pending.pipeline = pipeline;
        }
        return pipeline;
    }

    SDL_GPUSampler* Sampler(const SamplerState& state, unsigned levels, bool rectangle,
        ResolvedMaterial& material) {
        const float anisotropy = EffectiveAnisotropy(state.requestedAnisotropy);
        const SamplerKey key{{static_cast<unsigned>(state.minification),
            static_cast<unsigned>(state.magnification), static_cast<unsigned>(state.wrapS),
            static_cast<unsigned>(state.wrapT), Bits(anisotropy), levels, rectangle}};
        if (material.sampler && material.samplerKey == key) {
            return material.sampler;
        }
        if (diagnosticsEnabled) {
            ++counters.samplerLookups;
        }
        const auto found = samplers.find(key);
        if (found != samplers.end()) {
            found->second.lastUse = serial;
            material.samplerKey = key;
            return found->second.object;
        }
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter = state.minification == Filter::Linear || state.minification == Filter::LinearMipmapNearest ||
            state.minification == Filter::LinearMipmapLinear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        info.mag_filter = state.magnification == Filter::Linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        info.mipmap_mode = state.minification == Filter::NearestMipmapLinear ||
            state.minification == Filter::LinearMipmapLinear ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR :
            SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        info.address_mode_u = state.wrapS == Wrap::Repeat ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT :
            SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_v = state.wrapT == Wrap::Repeat ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT :
            SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        // A max LOD of zero forces Metal's magnification filter even when derivatives minify.
        // The physical texture contains only admitted levels, so its last level still bounds sampling.
        constexpr float kMinimumSamplerLodRange = 1.0f;
        info.max_lod = std::max(kMinimumSamplerLodRange,
            state.minification > Filter::Linear && !rectangle ? static_cast<float>(levels - 1) : 0.0f);
        info.enable_anisotropy = anisotropy > 1;
        info.max_anisotropy = anisotropy;
        NormalizeSampler(*traits, levels, info);
        if (samplers.size() >= kMaximumCachedSamplers) {
            EvictLeastRecentlyUsed(samplers, kMaximumCachedSamplers - 1, SDL_ReleaseGPUSampler);
            if (samplers.size() >= kMaximumCachedSamplers) {
                SDL_SetError("Frame exceeds cached GPU sampler budget");
                return nullptr;
            }
        }
        auto* sampler = SDL_CreateGPUSampler(device, &info);
        if (sampler) {
            samplers.emplace(key, Cached<SDL_GPUSampler>{sampler, serial});
            material.samplerKey = key;
        }
        return sampler;
    }

    void TrimSampledTexturesOnPressure() {
        if (memoryPressure && memoryPressure->Consume()) {
            ReleaseUnusedTextures();
        }
    }

    // Releases every sampled image the current segment does not use; reports whether any was released.
    bool ReleaseUnusedTextures() {
        bool released = false;
        for (auto entry = textures.begin(); entry != textures.end();) {
            const auto next = std::next(entry);
            if (entry->second.lastUse != serial) {
                ReleaseTexture(entry);
                released = true;
            }
            entry = next;
        }
        return released;
    }

    // Removes an entry from every cache index. The caller owns its GPU texture.
    Texture TakeTexture(TextureMap::iterator entry) {
        auto texture = std::move(entry->second);
        textureBytes -= texture.bytes;
        textureRecency.erase(texture.recency);
        if (texture.generation) {
            const auto lineage = lineages.find({texture.generation, entry->first.second});
            if (lineage != lineages.end() && lineage->second == entry->first) {
                lineages.erase(lineage);
            }
        }
        textures.erase(entry);
        return texture;
    }

    void ReleaseTexture(TextureMap::iterator entry) {
        auto texture = TakeTexture(entry);
        SDL_ReleaseGPUTexture(device, texture.texture);
    }

    bool NewestInLineage(TextureMap::const_iterator entry) const {
        if (!entry->second.generation) {
            return false;
        }
        const auto lineage = lineages.find({entry->second.generation, entry->first.second});
        return lineage != lineages.end() && lineage->second == entry->first;
    }

    // Collects the texels that changed between a cached predecessor and a new version of the same object.
    static bool PatchRegions(const Texture& previous, const TextureObject& object, const SharedPalette* palette,
        Texture& entry) {
        if (!previous.uploaded || previous.data.incomplete || entry.data.incomplete ||
            previous.generation != object.generation || previous.format != entry.format ||
            previous.levels != entry.levels || previous.width != entry.width || previous.height != entry.height ||
            previous.revision > object.revision || object.revision - previous.revision > kTrackedTextureUpdates) {
            return false;
        }
        // A palette address is a stable identity only while the cached image's palette is alive.
        if (palette && previous.palette.lock().get() != palette) {
            return false;
        }
        std::vector<TextureRegion> regions(entry.levels);
        for (auto revision = previous.revision + 1; revision <= object.revision; ++revision) {
            const auto& update = object.recentUpdates[revision % kTrackedTextureUpdates];
            if (update.revision != revision) {
                return false;
            }
            if (update.level < 0 || static_cast<unsigned>(update.level) >= entry.levels ||
                update.width <= 0 || update.height <= 0) {
                continue;
            }
            const auto level = static_cast<unsigned>(update.level);
            const auto levelWidth = std::max(1u, entry.width >> level);
            const auto levelHeight = std::max(1u, entry.height >> level);
            const auto left = std::min<std::int64_t>(levelWidth, std::max(0, update.x));
            const auto top = std::min<std::int64_t>(levelHeight, std::max(0, update.y));
            const auto right = std::min<std::int64_t>(levelWidth, static_cast<std::int64_t>(update.x) + update.width);
            const auto bottom = std::min<std::int64_t>(levelHeight,
                static_cast<std::int64_t>(update.y) + update.height);
            if (right <= left || bottom <= top) {
                continue;
            }
            auto& region = regions[level];
            if (!region.width) {
                region = {level, static_cast<Uint32>(left), static_cast<Uint32>(top),
                    static_cast<Uint32>(right - left), static_cast<Uint32>(bottom - top)};
                continue;
            }
            const auto unionLeft = std::min<std::int64_t>(region.x, left);
            const auto unionTop = std::min<std::int64_t>(region.y, top);
            const auto unionRight = std::max<std::int64_t>(region.x + region.width, right);
            const auto unionBottom = std::max<std::int64_t>(region.y + region.height, bottom);
            region = {level, static_cast<Uint32>(unionLeft), static_cast<Uint32>(unionTop),
                static_cast<Uint32>(unionRight - unionLeft), static_cast<Uint32>(unionBottom - unionTop)};
        }
        entry.regions.clear();
        for (const auto& region : regions) {
            if (region.width) {
                entry.regions.push_back(region);
            }
        }
        return true;
    }

    Texture* GetTexture(const std::shared_ptr<const TextureObject>& object,
        const std::shared_ptr<const SharedPalette>& palette, Preparation& pending, std::string& error) {
        const TextureKey key{object.get(), palette.get()};
        if (diagnosticsEnabled) {
            ++counters.textureLookups;
        }
        // A cached predecessor whose GPU image can be patched instead of re-created.
        std::optional<Texture> previous;
        const auto discardPrevious = [this, &previous]() {
            if (previous) {
                SDL_ReleaseGPUTexture(device, previous->texture);
                previous.reset();
                if (diagnosticsEnabled) {
                    ++counters.sampledTextureExpirations;
                }
            }
        };
        auto found = textures.find(key);
        if (found != textures.end()) {
            // Matching live identities need only an expiration check. The
            // current frame already owns both sources throughout preparation.
            auto& texture = found->second;
            if (!texture.object.expired() && (!palette || !texture.palette.expired())) {
                if (texture.lastUse != serial) {
                    if (!texture.uploaded) {
                        pending.textures.push_back(&texture);
                    }
                    texture.lastUse = serial;
                    textureRecency.splice(textureRecency.end(), textureRecency, texture.recency);
                }
                return &texture;
            }
            // A new object reuses an expired version's address. It may still be this object's predecessor.
            previous = TakeTexture(found);
            if (previous->generation != object->generation) {
                discardPrevious();
            }
        }
        Texture entry;
        entry.object = object;
        entry.palette = palette;
        if (!PrepareSceneTexture(*object, palette, entry.data, error)) {
            discardPrevious();
            pending.unsupportedDraw = true;
            return nullptr;
        }
        for (const auto& image : entry.data.levels) {
            entry.bytes += image->pixels.size();
        }
        const auto& image = *entry.data.levels.front();
        entry.format = SampledFormat(image.internal);
        entry.levels = static_cast<unsigned>(entry.data.levels.size());
        entry.width = static_cast<unsigned>(image.width);
        entry.height = static_cast<unsigned>(image.height);
        entry.generation = object->generation;
        entry.revision = object->revision;
        if (previous && !PatchRegions(*previous, *object, palette.get(), entry)) {
            discardPrevious();
        } else if (!previous && object->generation) {
            const auto lineage = lineages.find({object->generation, palette.get()});
            if (lineage != lineages.end()) {
                // Draws in this segment still sample the predecessor, so it cannot be overwritten yet.
                // A cached version that cannot become this one stays available to its own draws.
                const auto candidate = textures.find(lineage->second);
                if (candidate->second.lastUse != serial &&
                    PatchRegions(candidate->second, *object, palette.get(), entry)) {
                    previous = TakeTexture(candidate);
                }
            }
        }
        // Keep sources used by this batch until their draws are encoded. SDL then retains GPU references.
        while ((textureBytes + entry.bytes > budget.textureBytes || textures.size() >= budget.textureEntries) &&
            !textures.empty()) {
            const auto oldest = textures.find(textureRecency.front());
            if (oldest->second.lastUse == serial) {
                discardPrevious();
                pending.exceedsTextureBudget = true;
                Fail(error, "Frame sampled image set exceeds GPU cache budget");
                return nullptr;
            }
            if (diagnosticsEnabled) {
                ++counters.sampledTextureCapacityEvictions;
                counters.sampledTextureByteLimitEvictions += textureBytes + entry.bytes > budget.textureBytes;
            }
            ReleaseTexture(oldest);
        }
        if (previous) {
            // Queue order keeps earlier submitted and encoded reads ahead of this segment's copy pass.
            entry.texture = previous->texture;
            previous.reset();
            if (diagnosticsEnabled) {
                ++counters.sampledTexturePatches;
            }
            if (entry.regions.empty()) {
                entry.uploaded = true;
                entry.data.levels.clear();
            }
        } else {
            entry.texture = CreateTexture(device, entry.width, entry.height, entry.format,
                SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1, entry.levels);
            if (!entry.texture && ReleaseUnusedTextures()) {
                // Device memory can run out below the cache budget. Free images this segment does not sample.
                entry.texture = CreateTexture(device, entry.width, entry.height, entry.format,
                    SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1, entry.levels);
            }
            if (!entry.texture) {
                DeviceFailure(error, "Create immutable GPU sampled texture");
                return nullptr;
            }
            if (diagnosticsEnabled) {
                ++counters.sampledTextureAllocations;
            }
        }
        entry.lastUse = serial;
        textureBytes += entry.bytes;
        auto* texture = &textures.emplace(key, std::move(entry)).first->second;
        texture->recency = textureRecency.insert(textureRecency.end(), key);
        if (texture->generation) {
            lineages[{texture->generation, key.second}] = key;
        }
        if (!texture->uploaded) {
            pending.textures.push_back(texture);
        }
        return texture;
    }

    Mesh* GetMesh(const std::shared_ptr<const SurfaceMesh>& object, Preparation& pending, std::string& error) {
        auto found = meshes.find(object.get());
        if (found != meshes.end()) {
            if (!found->second.object.expired()) {
                if (!found->second.uploaded && found->second.lastUse != serial) {
                    pending.meshes.push_back(&found->second);
                }
                found->second.lastUse = serial;
                return &found->second;
            }
            meshes.erase(found);
        }
        const auto worldLayout = object->HasWorldVertexLayout();
        const auto vertexStride = worldLayout ? sizeof(WorldMeshVertex) : sizeof(Vertex);
        const auto vertexBytes = object->Vertices().size() * vertexStride;
        const auto indexBytes = object->Indices().size() * sizeof(std::uint32_t);
        auto& activeMeshPage = activeMeshPages[worldLayout];
        if (!activeMeshPage || vertexBytes > activeMeshPage->vertexCapacity - activeMeshPage->vertexUsed ||
            indexBytes > activeMeshPage->indexCapacity - activeMeshPage->indexUsed) {
            std::size_t retainedBytes = 0;
            for (auto iterator = meshPages.begin(); iterator != meshPages.end();) {
                if (const auto page = iterator->lock()) {
                    retainedBytes += page->vertexCapacity + page->indexCapacity;
                    ++iterator;
                } else {
                    iterator = meshPages.erase(iterator);
                }
            }
            const auto vertexCapacity = std::max(vertexBytes, kMeshVertexPageBytes);
            const auto indexCapacity = std::max(indexBytes, kMeshIndexPageBytes);
            if (vertexCapacity + indexCapacity > kMaximumCachedMeshBytes - retainedBytes) {
                // Cache pressure preserves rendering by streaming this polygon through the same shader.
                error.clear();
                return nullptr;
            }
            auto page = std::make_shared<MeshPage>();
            page->device = device;
            page->vertexCapacity = vertexCapacity;
            page->vertexStride = vertexStride;
            page->indexCapacity = indexCapacity;
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
            info.size = static_cast<Uint32>(vertexCapacity);
            page->vertices = SDL_CreateGPUBuffer(device, &info);
            info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
            info.size = static_cast<Uint32>(indexCapacity);
            page->indices = SDL_CreateGPUBuffer(device, &info);
            if (!page->vertices || !page->indices) {
                // A resident page is an optimization. Stream this surface, as when the page cache is full.
                if (!reportedMeshPageFailure) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "GPU streams world surfaces after a mesh page allocation "
                        "failure: %s (reported once)", SDL_GetError());
                    reportedMeshPageFailure = true;
                }
                error.clear();
                return nullptr;
            }
            meshPages.push_back(page);
            activeMeshPage = std::move(page);
        }
        Mesh mesh;
        mesh.object = object;
        mesh.page = activeMeshPage;
        mesh.vertexOffset = static_cast<Uint32>(activeMeshPage->vertexUsed);
        mesh.indexOffset = static_cast<Uint32>(activeMeshPage->indexUsed);
        mesh.lastUse = serial;
        activeMeshPage->vertexUsed += vertexBytes;
        activeMeshPage->indexUsed += indexBytes;
        auto* inserted = &meshes.emplace(object.get(), std::move(mesh)).first->second;
        pending.meshes.push_back(inserted);
        return inserted;
    }

    bool Prepare(const DrawPacket& packet, Draw& draw, Preparation& pending, std::string& error,
        GeometryOwnership ownership) {
        if (!PrepareSceneDrawInto(packet, draw.data, error, ownership)) {
            pending.unsupportedDraw = true;
            return false;
        }
        if (draw.data.discardedNonfinite && !reportedNonfinite) {
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER,
                "GPU discarded nonfinite geometry; unaffected primitives are preserved (reported once)");
            reportedNonfinite = true;
        }
        if (!draw.data.mesh && draw.data.Vertices().empty()) {
            return true;
        }
        if (draw.data.mesh) {
            draw.mesh = GetMesh(draw.data.mesh, pending, error);
            if (!draw.mesh) {
                if (!error.empty()) {
                    return false;
                }
                draw.data.vertices = draw.data.mesh->Vertices();
                draw.data.indices = draw.data.mesh->Indices();
                draw.data.mesh.reset();
            }
        }
        // The frame owns captured versions, and the cache protects all resources touched
        // by this segment from eviction. Expiration and shader cache eviction run before preparation.
        for (std::size_t unit = 0; unit < kTextureUnits; ++unit) {
            const auto& state = packet.textures[unit];
            const auto& resource = state.enabledRectangle ? packet.resources[unit].rectangle :
                packet.resources[unit].texture2D;
            const bool bound = (state.enabled2D || state.enabledRectangle) && resource;
            const auto& object = bound ? resource : white;
            const auto* palette = bound ? packet.palette.get() : nullptr;
            const bool sharedPalette = bound && packet.sharedTexturePalette;
            auto& material = bound ? pending.materials[unit] : pending.fallback;
            if (material.object != object.get() || material.palette != palette || material.sharedPalette != sharedPalette) {
                const auto base = object->levels.find(0);
                const bool indexed = base != object->levels.end() && base->second &&
                    base->second->internal == InternalFormat::ColorIndex8;
                if (bound && indexed && !sharedPalette) {
                    error = "Indexed texture requires enabled shared texture palette; per-texture palettes are unsupported";
                    pending.unsupportedDraw = true;
                    return false;
                }
                const std::shared_ptr<const SharedPalette> noPalette;
                auto* texture = GetTexture(object, bound && indexed ? packet.palette : noPalette, pending, error);
                if (!texture) {
                    return false;
                }
                auto* sampler = Sampler(object->sampler, texture->levels,
                    object->target == TextureTarget::Rectangle, material);
                if (!sampler) {
                    return DeviceFailure(error, "Create GPU sampler");
                }
                material = {object.get(), palette, sharedPalette, texture, sampler, material.samplerKey};
            }
            // Fixed-function GL disables incomplete units; sampling black would still alter REPLACE/COMBINE.
            if (!bound || material.texture->data.incomplete) {
                draw.data.fragment.legacy.unit[unit][0] = 0;
            }
            draw.textures[unit] = material.texture;
            draw.samplers[unit] = material.sampler;
            draw.data.fragment.legacy.components[unit] = material.texture->data.components;
            if (draw.data.fragment.legacy.unit[unit][0] != 0) {
                const auto& sampling = draw.data.fragment.sampling[unit];
                constexpr auto clamp = static_cast<float>(Wrap::Clamp);
                draw.softwareBorder |= sampling[0] == clamp || sampling[1] == clamp;
            }
        }
        if (draw.mesh && draw.data.mesh->HasWorldVertexLayout()) {
            draw.layout = VertexLayout::World;
        } else if (!draw.mesh && draw.data.fragment.legacy.unit[1][0] == 0 &&
            draw.data.fragment.legacy.unit[2][0] == 0) {
            // Higher texture coordinates cannot influence a single-texture draw.
            draw.layout = draw.data.compactSingleTexture ? VertexLayout::CompactSingleTexture :
                VertexLayout::SingleTexture;
        }
        draw.fogGrid = UsesFogGrid(draw);
        draw.smoothFragment = UseSmoothColor(draw) && !draw.fogGrid;
        draw.pipeline = Pipeline(draw, pending);
        if (!draw.pipeline && draw.smoothFragment) {
            // The draw still has its usual shader.
            FailSmoothColor("Create pipeline for smooth colors and light");
            draw.smoothFragment = false;
            draw.pipeline = Pipeline(draw, pending);
        }
        return draw.pipeline || DeviceFailure(error, "Create cached GPU pipeline");
    }

    std::size_t StreamCapacity(std::size_t size) const {
        std::size_t capacity = traits->minimumStreamBytes;
        while (capacity < size) {
            capacity *= 2;
        }
        return std::min(capacity, kMaximumStreamingBytes);
    }

    bool EnsureGeometryBuffer(SDL_GPUBuffer*& buffer, std::size_t& capacity, std::size_t bytes,
        SDL_GPUBufferUsageFlags usage, std::string& error) {
        if (capacity >= bytes) {
            return true;
        }
        if (buffer) {
            SDL_ReleaseGPUBuffer(device, buffer);
        }
        buffer = nullptr;
        capacity = 0;
        SDL_GPUBufferCreateInfo info{};
        info.size = static_cast<Uint32>(StreamCapacity(bytes));
        info.usage = usage;
        buffer = SDL_CreateGPUBuffer(device, &info);
        if (!buffer) {
            return DeviceFailure(error, "Grow persistent GPU geometry buffer");
        }
        capacity = info.size;
        if (diagnosticsEnabled) {
            ++counters.streamAllocations;
        }
        return true;
    }

    bool EnsureStream(Stream& stream, std::size_t vertexBytes, std::size_t indexBytes, std::size_t uploadBytes,
        std::string& error) {
        if (!EnsureGeometryBuffer(stream.vertices, stream.vertexCapacity, vertexBytes, SDL_GPU_BUFFERUSAGE_VERTEX, error) ||
            !EnsureGeometryBuffer(stream.indices, stream.indexCapacity, indexBytes, SDL_GPU_BUFFERUSAGE_INDEX, error)) {
            return false;
        }
        if (stream.uploadCapacity >= uploadBytes && stream.upload) {
            return true;
        }
        if (stream.upload) {
            SDL_ReleaseGPUTransferBuffer(device, stream.upload);
        }
        stream.upload = nullptr;
        stream.uploadCapacity = 0;
        SDL_GPUTransferBufferCreateInfo transfer{};
        transfer.size = static_cast<Uint32>(StreamCapacity(uploadBytes));
        transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        stream.upload = SDL_CreateGPUTransferBuffer(device, &transfer);
        if (!stream.upload) {
            return DeviceFailure(error, "Grow persistent GPU upload buffer");
        }
        stream.uploadCapacity = transfer.size;
        if (diagnosticsEnabled) {
            ++counters.streamAllocations;
        }
        return true;
    }
};

RadarRendererGpu& GpuSession::RadarEffects(std::uint64_t epoch) {
    auto& state = *impl_;
    if (!state.effects || state.effectsEpoch != epoch) {
        if (state.effectThread) {
            // Queued work may still use the effects that this replaces.
            state.effectThread->Drain();
        }
        state.effects.reset(new RadarRendererGpu(*this, epoch, state.effectThread));
        state.effectsEpoch = epoch;
    }
    return *state.effects;
}

SDL_GPUCommandBuffer* GpuSession::Commands(std::string& error) {
    return impl_->Commands(error);
}

SDL_GPUCommandBuffer* GpuSession::UploadCommands(std::size_t bytes, std::string& error) {
    return impl_->UploadCommands(bytes, error);
}

bool GpuSession::UploadEffectVertices(const void* vertices, std::size_t bytes, SDL_GPUBufferBinding& binding,
    std::string& error) {
    auto& state = *impl_;
    if (!vertices || !bytes || bytes > kMaximumStreamingBytes) {
        return Fail(error, "Invalid GPU effect vertex upload");
    }
    auto* stream = state.NextStream(error, bytes);
    if (!stream || !state.EnsureStream(*stream, bytes, 0, bytes, error)) {
        return false;
    }
    auto* mapped = SDL_MapGPUTransferBuffer(state.device, stream->upload, false);
    if (!mapped) {
        return DeviceFailure(error, "Map GPU effect vertices");
    }
    std::memcpy(mapped, vertices, bytes);
    SDL_UnmapGPUTransferBuffer(state.device, stream->upload);
    auto* copy = SDL_BeginGPUCopyPass(state.command);
    if (!copy) {
        return DeviceFailure(error, "Begin GPU effect upload");
    }
    SDL_GPUTransferBufferLocation source{stream->upload, 0};
    SDL_GPUBufferRegion target{stream->vertices, 0, static_cast<Uint32>(bytes)};
    SDL_UploadToGPUBuffer(copy, &source, &target, false);
    SDL_EndGPUCopyPass(copy);
    binding = {stream->vertices, 0};
    CountCopyPass(bytes);
    return true;
}

SDL_GPUBuffer* GpuSession::CreateEffectMesh(const void* vertices, std::size_t bytes, std::string& error) {
    auto& state = *impl_;
    if (!vertices || !bytes || !state.UploadCommands(bytes, error)) {
        return nullptr;
    }
    SDL_GPUBufferCreateInfo bufferInfo{};
    bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bufferInfo.size = static_cast<Uint32>(bytes);
    auto* buffer = SDL_CreateGPUBuffer(state.device, &bufferInfo);
    SDL_GPUTransferBufferCreateInfo uploadInfo{};
    uploadInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    uploadInfo.size = bufferInfo.size;
    auto* upload = SDL_CreateGPUTransferBuffer(state.device, &uploadInfo);
    auto* mapped = upload ? SDL_MapGPUTransferBuffer(state.device, upload, false) : nullptr;
    if (!buffer || !mapped) {
        if (mapped) {
            SDL_UnmapGPUTransferBuffer(state.device, upload);
        }
        if (upload) {
            SDL_ReleaseGPUTransferBuffer(state.device, upload);
        }
        if (buffer) {
            SDL_ReleaseGPUBuffer(state.device, buffer);
        }
        DeviceFailure(error, "Allocate retained GPU effect geometry");
        return nullptr;
    }
    std::memcpy(mapped, vertices, bytes);
    SDL_UnmapGPUTransferBuffer(state.device, upload);
    auto* copy = SDL_BeginGPUCopyPass(state.command);
    if (!copy) {
        SDL_ReleaseGPUTransferBuffer(state.device, upload);
        SDL_ReleaseGPUBuffer(state.device, buffer);
        DeviceFailure(error, "Upload retained GPU effect geometry");
        return nullptr;
    }
    SDL_GPUTransferBufferLocation source{upload, 0};
    SDL_GPUBufferRegion target{buffer, 0, bufferInfo.size};
    SDL_UploadToGPUBuffer(copy, &source, &target, false);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(state.device, upload);
    CountCopyPass(bytes);
    return buffer;
}

void GpuSession::EnableDiagnostics(bool enabled) {
    impl_->diagnosticsEnabled = enabled;
    impl_->counters = {};
}

const RenderFrameCounters& GpuSession::Diagnostics() const {
    return impl_->counters;
}

const PresentationStatus& GpuSession::LastPresentation() const {
    return impl_->presentation;
}

SDL_GPURenderPass* GpuSession::SceneEffectPass(SDL_GPUCommandBuffer*& command, std::string& error) {
    auto& state = *impl_;
    if (state.sceneEffectPass) {
        command = state.command;
        return state.sceneEffectPass;
    }
    command = state.Commands(error);
    if (!command) {
        return nullptr;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = state.multisample ? state.multisample : state.color;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_PushGPUDebugGroup(command, "Scene backdrop effects");
    state.sceneEffectPass = SDL_BeginGPURenderPass(command, &color, 1, nullptr);
    if (!state.sceneEffectPass) {
        SDL_PopGPUDebugGroup(command);
        DeviceFailure(error, "Begin GPU scene effect pass");
    } else {
        CountRenderPass();
    }
    return state.sceneEffectPass;
}

std::uint64_t GpuSession::EffectClock() const {
    return impl_->diagnosticsEnabled ? SDL_GetTicksNS() : 0;
}

void GpuSession::CountEffectDraw(std::uint64_t start, bool scene) {
    impl_->sceneDirty = impl_->sceneDirty || scene;
    if (impl_->diagnosticsEnabled) {
        if (start) {
            constexpr double kNanosecondsPerMillisecond = 1000000;
            impl_->counters.encodeMs += (SDL_GetTicksNS() - start) / kNanosecondsPerMillisecond;
        }
        ++impl_->counters.effectDraws;
        ++impl_->counters.gpuDraws;
    }
}

bool GpuSession::ResolveScene(std::string& error) {
    auto& state = *impl_;
    if (!state.sceneDirty || !state.multisample) {
        return true;
    }
    auto* command = state.Commands(error);
    if (!command) {
        return false;
    }
    auto* destination = state.WritableResolve(error);
    if (!destination) {
        return false;
    }
    // Preserve multisample storage between draws; resolve only when a consumer samples the scene.
    // A load/resolve pass keeps the exact same MSAA samples and resolve operation as the draw passes.
    SDL_GPUColorTargetInfo target{};
    target.texture = state.multisample;
    target.resolve_texture = destination;
    target.load_op = SDL_GPU_LOADOP_LOAD;
    target.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
    auto* pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
    if (!pass) {
        return DeviceFailure(error, "Resolve GPU scene");
    }
    SDL_EndGPURenderPass(pass);
    state.CommitResolve(destination);
    CountRenderPass();
    return true;
}

bool GpuSession::Blit(const SDL_GPUBlitInfo& info, unsigned sourceWidth, unsigned sourceHeight,
    SDL_GPUTextureFormat destinationFormat, std::string& error) {
    auto& state = *impl_;
    auto* command = state.Commands(error);
    if (!command || !state.blit.Blit(command, info, sourceWidth, sourceHeight, destinationFormat, error)) {
        return false;
    }
    CountRenderPass();
    return true;
}

void GpuSession::CountRenderPass() {
    if (impl_->diagnosticsEnabled) {
        ++impl_->counters.renderPasses;
    }
}

void GpuSession::CountCopyPass(std::size_t bytes) {
    if (impl_->diagnosticsEnabled) {
        ++impl_->counters.copyPasses;
        impl_->counters.uploadBytes += bytes;
        impl_->counters.effectUploadBytes += bytes;
    }
}

GpuEffectAccess GpuSession::EffectAccess() const {
    const auto& state = *impl_;
    return {state.device, state.color, state.multisample, state.width, state.height, state.samples,
        state.depthReadable ? state.depth : nullptr};
}

SceneExtent GpuSession::Extent() const {
    return {impl_->width, impl_->height};
}

void GpuSession::SetEffectThread(RenderThread* thread) {
    auto& state = *impl_;
    state.effects.reset();
    state.effectThread = thread;
}

GpuSession::GpuSession() : impl_(new Impl) {
}

GpuSession::~GpuSession() {
    Shutdown();
}

bool GpuSession::Initialize(Backend backend, SDL_Window* window, const GpuDeviceOptions& options,
    std::string& error) {
    Shutdown();
    auto& state = *impl_;
    // Cleanup can replace SDL's error text, so record the cause first. Shutdown also replaces the state.
    const auto fail = [this, &error](const char* stage) {
        DeviceFailure(error, stage);
        Shutdown();
        return false;
    };
    state.budget = SDL_GetSystemRAM() > kBaselineSystemRamMiB ? kLargerCacheBudget : kBaseCacheBudget;
    state.traits = &GpuTraits(backend);
    state.device = CreateGpuDevice(backend, options, error);
    if (!state.device) {
        Shutdown();
        return false;
    }
    state.deviceName = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(state.device),
        SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown");
    // SDL does not promise this format.
    state.samplesRgb10A2 = SDL_GPUTextureSupportsFormat(state.device, SampledFormat(InternalFormat::RGB10A2),
        SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (window) {
        if (!SDL_ClaimWindowForGPUDevice(state.device, window)) {
            return fail("Claim GPU presentation window");
        }
        state.window = window;
        state.surface = CreatePresentationSurface(backend, window);
    }
    if (!state.blit.Initialize(state.device, *state.traits, error)) {
        Shutdown();
        return false;
    }
    state.vertex = state.Shader(GpuShaderId::LegacyVertex);
    state.worldVertex = state.Shader(GpuShaderId::LegacyWorldVertex);
    state.singleTextureVertex = state.Shader(GpuShaderId::LegacySingleTextureVertex);
    state.compactSingleTextureVertex = state.Shader(GpuShaderId::LegacyCompactSingleTextureVertex);
    // In the order of the fragment indices that Pipeline() selects.
    constexpr std::array<GpuShaderId, Impl::kFragmentCount> kFragments{{GpuShaderId::LegacyFragmentHardwareSampling,
        GpuShaderId::LegacyFragmentAlphaTestHardwareSampling, GpuShaderId::LegacyFragment,
        GpuShaderId::LegacyFragmentAlphaTest, GpuShaderId::LegacySingleTextureFragment,
        GpuShaderId::LegacySingleTextureFragmentAlphaTest, GpuShaderId::LegacyFragmentCoverage,
        GpuShaderId::LegacySingleTextureFragmentCoverage, GpuShaderId::LegacyWaterFragment}};
    for (std::size_t index = 0; index < kFragments.size(); ++index) {
        state.fragments[index] = state.Shader(kFragments[index]);
    }
    if (!state.vertex || !state.worldVertex || !state.singleTextureVertex || !state.compactSingleTextureVertex ||
        std::any_of(state.fragments.begin(), state.fragments.end(), [](const auto* fragment) {
            return fragment == nullptr;
        })) {
        return fail("Load embedded offline GPU shaders");
    }
    const char* statsPath = SDL_getenv("CSE_GPU_FRAME_STATS");
    if (!statsPath) {
        // The name used while Metal was the only GPU backend.
        statsPath = SDL_getenv("CSE_METAL_FRAME_STATS");
    }
    if (statsPath) {
        state.diagnosticsFile = std::fopen(statsPath, "w");
        state.diagnosticsEnabled = state.diagnosticsFile != nullptr;
        if (state.diagnosticsFile) {
            std::fprintf(state.diagnosticsFile,
                "frame,packets,draws,effects,submissions,render_passes,scene_resolves,copy_passes,upload_bytes,"
                "fence_waits,preparation_allocations,stream_allocations,stream_evictions,cache_bytes,working_bytes,"
                "prepare_ms,encode_ms,wait_ms,present_ms,texture_lookups,sampler_lookups,pipeline_lookups,"
                "disconnected_mesh_ranges,empty_upload_segments,mesh_owner_checks,unused_texture_units,"
                "alpha_discard_draws,border_sampling_draws,leading_unscissored_clears,drawable_wait_ms,vsync,"
                "stream_vertex_bytes,stream_index_bytes,resident_mesh_bytes,legacy_texture_bytes,effect_upload_bytes,"
                "quad_vertex_bytes,borrowed_geometry_bytes,sampled_texture_allocations,"
                "sampled_texture_expirations,sampled_texture_capacity_evictions,"
                "sampled_texture_byte_limit_evictions,sampled_texture_resident_count,sampled_texture_resident_bytes,"
                "color_only_scene_passes,single_texture_vertex_bytes,two_texture_eligible_vertex_bytes,"
                "other_vertex_bytes,drawable_misses,sampled_texture_patches,drawables_not_ready\n");
        }
    }
    const auto fallback = [](std::array<std::uint8_t, 4> rgba) {
        auto image = std::make_shared<TextureImage>();
        image->width = 1;
        image->height = 1;
        image->defined = true;
        image->pixels.assign(rgba.begin(), rgba.end());
        auto object = std::make_shared<TextureObject>();
        object->levels[0] = image;
        object->sampler.minification = Filter::Nearest;
        object->sampler.magnification = Filter::Nearest;
        return object;
    };
    state.white = fallback({{255, 255, 255, 255}});
    state.black = fallback({{0, 0, 0, 255}});
    state.memoryPressure = std::make_unique<MemoryPressureMonitor>();
    error.clear();
    return true;
}

bool GpuSession::PrepareSceneFog(std::string& error) {
    auto& state = *impl_;
    if (!state.device) {
        return Fail(error, "Volumetric fog needs a GPU device");
    }
    // In the order of the fragment indices that Pipeline() selects.
    constexpr std::array<GpuShaderId, Impl::kFragmentCount + 1> kFogFragments{{
        GpuShaderId::LegacyFragmentHardwareSamplingFog, GpuShaderId::LegacyFragmentAlphaTestHardwareSamplingFog,
        GpuShaderId::LegacyFragmentFog, GpuShaderId::LegacyFragmentAlphaTestFog,
        GpuShaderId::LegacySingleTextureFragmentFog, GpuShaderId::LegacySingleTextureFragmentAlphaTestFog,
        GpuShaderId::LegacyFragmentCoverageFog, GpuShaderId::LegacySingleTextureFragmentCoverageFog,
        GpuShaderId::LegacyWaterFragmentFog, GpuShaderId::LegacySkyFragmentFog}};
    for (std::size_t index = 0; index < kFogFragments.size(); ++index) {
        if (!state.fogFragments[index]) {
            state.fogFragments[index] = state.Shader(kFogFragments[index]);
        }
        if (!state.fogFragments[index]) {
            return DeviceFailure(error, "Load volumetric fog shaders");
        }
    }
    error.clear();
    return true;
}

void GpuSession::SetSceneFog(const SceneFog& fog) {
    std::string ignored;
    const bool complete = fog.grid && fog.sunGrid && fog.skyGrid && fog.sampler;
    impl_->fog = complete && PrepareSceneFog(ignored) ? fog : SceneFog{};
}

const SceneFog& GpuSession::CurrentSceneFog() const {
    return impl_->fog;
}

bool GpuSession::PrepareSmoothColor(std::string& error) {
    if (!impl_->device) {
        return Fail(error, "Smooth colors and light need a GPU device");
    }
    if (!impl_->LoadSmoothFragments()) {
        return Fail(error, impl_->smoothColorFailure.c_str());
    }
    error.clear();
    return true;
}

const std::string* GpuSession::SmoothColorFailure() const {
    return impl_->smoothColorFailed ? &impl_->smoothColorFailure : nullptr;
}

const GpuBackendTraits& GpuSession::Traits() const {
    return *impl_->traits;
}

bool GpuSession::SamplesRgb10A2() const {
    return impl_->samplesRgb10A2;
}

const char* GpuSession::DeviceName() const {
    return impl_->deviceName.c_str();
}

std::uint32_t GpuSession::SampleCount() const {
    return impl_->sampleCount;
}

bool GpuSession::Resize(std::uint32_t width, std::uint32_t height, std::uint32_t samples, std::string& error) {
    auto& state = *impl_;
    if (!state.device || width == 0 || height == 0 || width > kTextureDimension || height > kTextureDimension ||
        static_cast<std::uint64_t>(width) * height * kRgbaComponents > kMaximumStreamingBytes) {
        return Fail(error, "Invalid GPU target dimensions or uninitialized session");
    }
    auto option = std::find_if(kSampleOptions.begin(), kSampleOptions.end(), [samples](const SampleOption& known) {
        return known.count == samples;
    });
    if (option == kSampleOptions.end()) {
        return Fail(error, "Unsupported GPU sample count");
    }
    // The last option needs no support, so this ends inside the table.
    while (!SupportsSamples(state.device, option->value)) {
        ++option;
    }
    const auto count = option->value;
    if (option->count != samples && !state.reportedSampleCount) {
        SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "GPU renders with %ux multisampling; the device does not support %ux "
            "(reported once)", static_cast<unsigned>(option->count), static_cast<unsigned>(samples));
        state.reportedSampleCount = true;
    }
    if (state.width == width && state.height == height && state.samples == count) {
        error.clear();
        return true;
    }
    auto* color = state.CreateResolvedColor(width, height);
    const bool depthReadable = SupportsDepthReads(state.device, *state.traits, count);
    auto* depth = CreateDepthTarget(state.device, width, height, count, depthReadable);
    auto* multisample = count == SDL_GPU_SAMPLECOUNT_1 ? nullptr :
        CreateTexture(state.device, width, height, kSceneFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, count);
    if (!color || !depth || (count != SDL_GPU_SAMPLECOUNT_1 && !multisample)) {
        DeviceFailure(error, "Create GPU color/depth targets");
        if (color) {
            SDL_ReleaseGPUTexture(state.device, color);
        }
        if (depth) {
            SDL_ReleaseGPUTexture(state.device, depth);
        }
        if (multisample) {
            SDL_ReleaseGPUTexture(state.device, multisample);
        }
        return false;
    }
    // Retire the old target's ordered commands before replacing it; SDL owns in-flight references.
    if (!state.Submit(error)) {
        SDL_ReleaseGPUTexture(state.device, color);
        SDL_ReleaseGPUTexture(state.device, depth);
        if (multisample) {
            SDL_ReleaseGPUTexture(state.device, multisample);
        }
        return false;
    }
    // If the retained presentation uses one of the old resolves, transfer
    // ownership to the presented slot instead of discarding that screenshot.
    if (state.color && state.color != state.presented) {
        SDL_ReleaseGPUTexture(state.device, state.color);
    }
    if (state.spareResolve && state.spareResolve != state.presented) {
        SDL_ReleaseGPUTexture(state.device, state.spareResolve);
    }
    state.spareResolve = nullptr;
    if (state.depth) {
        SDL_ReleaseGPUTexture(state.device, state.depth);
    }
    if (state.multisample) {
        SDL_ReleaseGPUTexture(state.device, state.multisample);
    }
    state.color = color;
    state.depth = depth;
    state.depthReadable = depthReadable;
    state.multisample = multisample;
    state.width = width;
    state.height = height;
    state.samples = count;
    state.sampleCount = option->count;
    state.initializedTarget = false;
    state.sceneDirty = false;
    error.clear();
    return true;
}

bool GpuSession::Render(const FrameSnapshot& frame, std::string& error, SceneOutput output) {
    auto& state = *impl_;
    if (!state.device || !state.color || frame.info.width != state.width || frame.info.height != state.height ||
        frame.events.size() > kMaximumDrawPackets * 2 || frame.draws.size() > kMaximumDrawPackets) {
        return Fail(error, "Invalid GPU frame or missing target");
    }
    // Validate all event references before issuing GPU commands. Readback uses incremental Render/ReadPixels.
    // Pure 2D segments can preserve the previous depth contents without loading or binding the attachment.
    bool useDepth = !state.initializedTarget;
    for (const auto& event : frame.events) {
        if (event.kind == FrameEventKind::Readback) {
            return Fail(error, "ReadbackEvent has no delivery sink; flush Render then call ReadPixels");
        }
        if (event.kind == FrameEventKind::Draw && event.drawIndex >= frame.draws.size()) {
            return Fail(error, "GPU frame references an absent draw");
        }
        if (event.kind == FrameEventKind::Clear && ((event.clear.mask & kClearStencil) ||
            (event.clear.mask & ~(kClearColor | kClearDepth | kClearStencil)) ||
            !std::isfinite(event.clear.depth) || event.clear.scissor[2] < 0 || event.clear.scissor[3] < 0)) {
            return Fail(error, "Invalid clear or unsupported stencil clear on GPU D32 target");
        }
        if (event.kind == FrameEventKind::Draw) {
            constexpr auto depthTest = static_cast<std::size_t>(Capability::DepthTest);
            useDepth |= frame.draws[event.drawIndex].raster.enabled[depthTest];
        } else if (event.kind == FrameEventKind::Clear) {
            useDepth |= (event.clear.mask & kClearDepth) != 0;
        } else {
            return Fail(error, "Invalid GPU frame event");
        }
    }
    if (state.diagnosticsEnabled) {
        state.counters.drawPackets += frame.draws.size();
        if (!frame.events.empty() && frame.events.front().kind == FrameEventKind::Clear &&
            !frame.events.front().clear.scissorEnabled) {
            ++state.counters.leadingUnscissoredClears;
        }
    }

    std::size_t firstEvent = 0;
    const auto eventCount = frame.events.size();
    auto endEvent = eventCount;
    for (;;) {
        bool exceedsBudget = false;
        const auto batchOutput = endEvent == eventCount ? output : SceneOutput::Deferred;
        if (RenderBatch(frame, firstEvent, endEvent, useDepth, batchOutput, exceedsBudget, error)) {
            if (endEvent == eventCount) {
                state.TrimSampledTexturesOnPressure();
                return true;
            }
            // Submitting and retiring the prefix bounds the GPU resources kept by earlier batches.
            if (!Finish(error)) {
                return false;
            }
            firstEvent = endEvent;
            endEvent = eventCount;
        } else if (exceedsBudget && endEvent - firstEvent > 1) {
            // Only preparation reports budget exhaustion. No commands for this range were encoded.
            endEvent = firstEvent + (endEvent - firstEvent) / 2;
        } else {
            return false;
        }
    }
}

bool GpuSession::RenderBatch(const FrameSnapshot& frame, std::size_t firstEvent, std::size_t endEvent, bool useDepth,
    SceneOutput output, bool& exceedsBudget, std::string& error) {
    auto& state = *impl_;
    ++state.serial;
    // Captured packets own source versions until submission; the persistent GPU cache only borrows them.
    // Expired entries can be released without waiting because SDL retains submitted GPU references.
    for (auto iterator = state.textures.begin(); iterator != state.textures.end();) {
        const auto next = std::next(iterator);
        auto& texture = iterator->second;
        if (texture.object.expired()) {
            // Briefly keep a replaced object's newest image so its next version can patch it.
            if (!texture.retiredSerial) {
                texture.retiredSerial = state.serial;
            }
            const bool retained = state.serial - texture.retiredSerial <= kRetiredTextureBatches &&
                texture.uploaded && !texture.data.incomplete && state.NewestInLineage(iterator);
            if (!retained) {
                state.ReleaseTexture(iterator);
                if (state.diagnosticsEnabled) {
                    ++state.counters.sampledTextureExpirations;
                }
            }
        }
        iterator = next;
    }
    if (frame.info.surfaceMeshEpoch != state.surfaceMeshEpoch) {
        // Pending GPU commands retain the pages already bound by earlier map packets.
        state.meshes.clear();
        state.surfaceMeshEpoch = frame.info.surfaceMeshEpoch;
    }
    if (!state.surfaceMeshEpoch) {
        // Standalone callers can retire individual mesh owners between segments.
        if (state.diagnosticsEnabled) {
            state.counters.meshOwnerChecks += state.meshes.size();
        }
        for (auto iterator = state.meshes.begin(); iterator != state.meshes.end();) {
            if (iterator->second.object.expired()) {
                iterator = state.meshes.erase(iterator);
            } else {
                ++iterator;
            }
        }
    }
    if (state.meshes.empty()) {
        state.activeMeshPages = {};
        state.meshPages.clear();
    }
    if (firstEvent == endEvent && state.initializedTarget) {
        if (output != SceneOutput::Deferred && !ResolveScene(error) && output == SceneOutput::Resolved) {
            return false;
        }
        error.clear();
        return true;
    }
    // Never evict a pipeline/sampler after this frame has retained its pointer and before submission.
    // SDL keeps prior submitted command references alive when the owning cache releases its reference.
    if (state.pipelines.size() >= kMaximumCachedPipelines) {
        state.EvictLeastRecentlyUsed(state.pipelines, kRetainedCachedPipelines, SDL_ReleaseGPUGraphicsPipeline);
    }
    if (state.samplers.size() >= kMaximumCachedPipelines) {
        state.EvictLeastRecentlyUsed(state.samplers, kRetainedCachedPipelines, SDL_ReleaseGPUSampler);
    }
    const auto prepareStart = state.diagnosticsEnabled ? Impl::Clock::now() : Impl::Clock::time_point{};
    auto& draws = state.preparedDraws;
    // Keep only allocation capacity between segments. Source mesh ownership and cache pointers
    // must end on every return, including preparation/encoding failure and map retirement.
    struct PreparedScope {
        std::vector<Impl::Draw>& draws;
        ~PreparedScope() {
            draws.clear();
        }
    } preparedScope{draws};
    if (state.diagnosticsEnabled && endEvent - firstEvent > draws.capacity()) {
        ++state.counters.preparationAllocations;
    }
    draws.reserve(endEvent - firstEvent);
    Impl::Preparation pending;
    pending.depthAttachment = useDepth;
    std::size_t firstDraw = firstEvent;
    SDL_FColor initialColor{0, 0, 0, 0};
    float initialDepth = 1;
    bool clearColor = !state.initializedTarget;
    bool clearDepth = !state.initializedTarget;
    // Only whole-attachment clears with exact endpoint values can replace the
    // corresponding load. Masked/scissored and other numeric clears remain draws.
    for (; firstDraw < endEvent; ++firstDraw) {
        const auto& event = frame.events[firstDraw];
        const auto& clear = event.clear;
        if (event.kind != FrameEventKind::Clear || !clear.mask || clear.scissorEnabled) {
            break;
        }
        const bool clearsColor = (clear.mask & kClearColor) != 0;
        const bool clearsDepth = (clear.mask & kClearDepth) != 0;
        if (clearsDepth && (!clear.depthWrite || (clear.depth != 0 && clear.depth != 1))) {
            break;
        }
        const bool validColor = std::all_of(clear.color.begin(), clear.color.end(),
            [clearsColor](float component) {
                return clearsColor ? component == 0 || component == 1 : std::isfinite(component);
            });
        if (!validColor || (clearsColor && !std::all_of(clear.colorWrite.begin(), clear.colorWrite.end(),
            [](bool write) {
                return write;
            }))) {
            break;
        }
        if (clearsColor) {
            initialColor = {clear.color[0], clear.color[1], clear.color[2], clear.color[3]};
            clearColor = true;
        }
        if (clearsDepth) {
            initialDepth = static_cast<float>(clear.depth);
            clearDepth = true;
        }
    }
    std::size_t geometryBytes = 0;
    std::size_t vertexBytes = 0;
    std::size_t indexBytes = 0;
    for (std::size_t index = firstDraw; index < endEvent; ++index) {
        const auto& event = frame.events[index];
        auto& draw = draws.emplace_back();
        if (event.kind == FrameEventKind::Clear) {
            if (!state.Prepare(ClearDraw(event.clear, state.width, state.height), draw, pending, error,
                GeometryOwnership::Own)) {
                exceedsBudget = pending.exceedsTextureBudget;
                return false;
            }
        } else {
            pending.unsupportedDraw = false;
            if (!state.Prepare(frame.draws[event.drawIndex], draw, pending, error, GeometryOwnership::Borrow)) {
                exceedsBudget = pending.exceedsTextureBudget;
                if (exceedsBudget || !pending.unsupportedDraw) {
                    return false;
                }
                // OpenGL would draw this packet; dropping it keeps the rest of the frame.
                if (!state.reportedUnsupportedDraw) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "GPU skipped an unsupported draw: %s (reported once)",
                        error.c_str());
                    state.reportedUnsupportedDraw = true;
                }
                error.clear();
                draws.pop_back();
                continue;
            }
        }
        if ((!draw.mesh && draw.data.Vertices().empty()) ||
            draw.data.raster.viewport[2] == 0 || draw.data.raster.viewport[3] == 0 ||
            (draw.data.topology == Primitive::Triangles &&
                draw.data.raster.enabled[static_cast<std::size_t>(Capability::CullFace)] &&
                draw.data.raster.cull == Cull::FrontAndBack)) {
            draws.pop_back();
            continue;
        }
        const auto drawVertexBytes = draw.data.Vertices().size() * draw.StreamedVertexStride();
        const auto drawIndexBytes = draw.data.IndexCount() * sizeof(std::uint32_t);
        const auto bytes = drawVertexBytes + drawIndexBytes;
        if (bytes > kMaximumStreamingBytes - geometryBytes) {
            exceedsBudget = true;
            return Fail(error, "Frame geometry exceeds GPU streaming budget");
        }
        draw.vertexOffset = static_cast<Uint32>(vertexBytes);
        draw.indexOffset = static_cast<Uint32>(indexBytes);
        vertexBytes += drawVertexBytes;
        indexBytes += drawIndexBytes;
        geometryBytes += bytes;
        if (state.diagnosticsEnabled) {
            if (event.kind == FrameEventKind::Draw && frame.draws[event.drawIndex].primitive == Primitive::Quads) {
                state.counters.quadVertexBytes += drawVertexBytes;
            }
            if (draw.data.borrowedVertices) {
                state.counters.borrowedGeometryBytes += draw.data.Vertices().size() * sizeof(Vertex) +
                    (draw.data.borrowedIndices ? drawIndexBytes : 0);
            }
            if (draw.layout == Impl::VertexLayout::SingleTexture ||
                draw.layout == Impl::VertexLayout::CompactSingleTexture) {
                state.counters.singleTextureVertexBytes += drawVertexBytes;
            } else if (!draw.mesh && draw.data.fragment.legacy.unit[2][0] == 0) {
                state.counters.twoTextureEligibleVertexBytes += drawVertexBytes;
            } else {
                state.counters.otherVertexBytes += drawVertexBytes;
            }
        }
    }
    struct Upload {
        Impl::Texture* texture;
        Impl::TextureRegion region;
        UploadLayout layout;
        Uint32 offset;
    };
    std::vector<Upload> uploads;
    auto uploadBytes = geometryBytes;
    struct MeshUpload {
        Impl::Mesh* mesh;
        std::shared_ptr<const SurfaceMesh> object;
        Uint32 vertexOffset;
        Uint32 indexOffset;
    };
    std::vector<MeshUpload> meshUploads;
    // Record first use while preparing draws. Existing residents need no upload planning,
    // and resources touched by this segment are protected from eviction until it ends.
    for (auto* mesh : pending.meshes) {
        const auto object = mesh->object.lock();
        const auto meshVertexBytes = object->Vertices().size() * mesh->page->vertexStride;
        const auto meshBytes = meshVertexBytes + object->Indices().size() * sizeof(std::uint32_t);
        if (meshBytes > kMaximumStreamingBytes - uploadBytes) {
            exceedsBudget = true;
            return Fail(error, "Frame meshes exceed GPU upload budget");
        }
        meshUploads.push_back({mesh, object, static_cast<Uint32>(uploadBytes),
            static_cast<Uint32>(uploadBytes + meshVertexBytes)});
        uploadBytes += meshBytes;
    }
    const auto meshUploadBytes = uploadBytes - geometryBytes;
    for (auto* texture : pending.textures) {
        // A patched predecessor receives only its changed regions; a new texture receives every level.
        auto regions = texture->regions;
        if (regions.empty()) {
            for (std::size_t level = 0; level < texture->data.levels.size(); ++level) {
                const auto& image = *texture->data.levels[level];
                regions.push_back({static_cast<unsigned>(level), 0, 0, static_cast<Uint32>(image.width),
                    static_cast<Uint32>(image.height)});
            }
        }
        for (const auto& region : regions) {
            uploadBytes = Align(uploadBytes, kTransferAlignment);
            const auto layout = PlanUpload(*state.traits, region.width, region.height);
            if (uploadBytes > kMaximumStreamingBytes || layout.bytes > kMaximumStreamingBytes - uploadBytes) {
                exceedsBudget = true;
                return Fail(error, "Frame textures exceed GPU streaming budget");
            }
            uploads.push_back({texture, region, layout, static_cast<Uint32>(uploadBytes)});
            uploadBytes += layout.bytes;
        }
    }
    const auto textureUploadBytes = uploadBytes - geometryBytes - meshUploadBytes;
    SDL_GPUTexture* resolve = nullptr;
    if (state.multisample && output != SceneOutput::Deferred) {
        resolve = state.WritableResolve(error);
        if (!resolve && output == SceneOutput::Resolved) {
            return false;
        }
        // An optional backdrop may fall back or retry. Always encode its underlying scene.
    }
    // Existing vertex pages can also share a draw when their original index ranges
    // are disjoint. Append only the reordered index ranges to the transfer buffer.
    // Never displace a required vertex, index, or texture upload.
    const auto meshIndexUploadOffset = Align(uploadBytes, alignof(std::uint32_t));
    std::size_t meshIndexBytes = 0;
    for (std::size_t first = 0; first < draws.size();) {
        auto& draw = draws[first];
        if (!draw.mesh) {
            ++first;
            continue;
        }
        auto count = draw.data.mesh->Indices().size();
        auto nextOffset = draw.mesh->indexOffset + count * sizeof(std::uint32_t);
        bool disjoint = false;
        auto end = first + 1;
        while (end < draws.size() && Impl::SameDrawState(draw, draws[end])) {
            const auto& next = draws[end];
            if (next.mesh->indexOffset != nextOffset) {
                disjoint = true;
                if (state.diagnosticsEnabled) {
                    ++state.counters.disconnectedMeshRanges;
                }
            }
            const auto nextCount = next.data.mesh->Indices().size();
            count += nextCount;
            nextOffset = next.mesh->indexOffset + nextCount * sizeof(std::uint32_t);
            ++end;
        }
        if (!disjoint) {
            draw.batchDraws = end - first;
            draw.batchIndices = count;
        } else {
            const auto bytes = count * sizeof(std::uint32_t);
            if (meshIndexUploadOffset <= kMaximumStreamingBytes &&
                bytes <= kMaximumStreamingBytes - meshIndexUploadOffset - meshIndexBytes) {
                draw.batchDraws = end - first;
                draw.batchIndices = count;
                draw.meshIndicesInStream = true;
                draw.indexOffset = static_cast<Uint32>(indexBytes + meshIndexBytes);
                meshIndexBytes += bytes;
            }
        }
        first = end;
    }
    if (meshIndexBytes) {
        uploadBytes = meshIndexUploadOffset + meshIndexBytes;
    }
    // Consecutive streamed indexed draws can address one vertex binding with
    // their existing index slices. Keep every primitive in its original order.
    for (std::size_t first = 0; first < draws.size();) {
        auto& draw = draws[first];
        if (draw.mesh || draw.data.IndexCount() == 0) {
            ++first;
            continue;
        }
        const auto vertexStride = draw.StreamedVertexStride();
        auto count = draw.data.IndexCount();
        auto end = first + 1;
        while (end < draws.size() && Impl::SameDrawState(draw, draws[end])) {
            auto& next = draws[end];
            next.streamedBaseVertex = static_cast<std::uint32_t>((next.vertexOffset - draw.vertexOffset) / vertexStride);
            count += next.data.IndexCount();
            ++end;
        }
        if (end > first + 1) {
            draw.batchDraws = end - first;
            draw.batchIndices = count;
        }
        first = end;
    }
    auto* stream = uploadBytes ? state.NextStream(error, uploadBytes) : nullptr;
    if (uploadBytes && !stream) {
        return false;
    }
    if (stream) {
        if (!state.EnsureStream(*stream, vertexBytes, indexBytes + meshIndexBytes, uploadBytes, error)) {
            return false;
        }
        auto* mapped = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(state.device, stream->upload, false));
        if (!mapped) {
            return DeviceFailure(error, "Map persistent GPU upload");
        }
        for (const auto& draw : draws) {
            const auto& vertices = draw.data.Vertices();
            if (draw.layout == Impl::VertexLayout::CompactSingleTexture) {
                auto* destination = reinterpret_cast<CompactSingleTextureVertex*>(mapped + draw.vertexOffset);
                for (const auto& vertex : vertices) {
                    destination->position = {{vertex.position[0], vertex.position[1], vertex.position[2]}};
                    destination->color = vertex.color;
                    destination->uv = {{vertex.texcoords[0][0], vertex.texcoords[0][1]}};
                    ++destination;
                }
            } else if (draw.layout == Impl::VertexLayout::SingleTexture) {
                auto* destination = mapped + draw.vertexOffset;
                for (const auto& vertex : vertices) {
                    std::memcpy(destination, &vertex, kSingleTextureVertexBytes);
                    destination += kSingleTextureVertexBytes;
                }
            } else if (!vertices.empty()) {
                std::memcpy(mapped + draw.vertexOffset, vertices.data(), vertices.size() * sizeof(Vertex));
            }
            const auto& indices = draw.data.Indices();
            if (draw.data.indexedQuads) {
                auto* destination = reinterpret_cast<std::uint32_t*>(mapped + vertexBytes + draw.indexOffset);
                for (std::size_t corner = 0; corner < vertices.size(); corner += kQuadCorners) {
                    const auto base = draw.streamedBaseVertex + static_cast<std::uint32_t>(corner);
                    for (auto index : kQuadIndices) {
                        *destination++ = base + index;
                    }
                }
            } else if (!indices.empty()) {
                auto* destination = mapped + vertexBytes + draw.indexOffset;
                if (draw.streamedBaseVertex) {
                    const auto base = draw.streamedBaseVertex;
                    auto* rebased = reinterpret_cast<std::uint32_t*>(destination);
                    std::transform(indices.begin(), indices.end(), rebased,
                        [base](std::uint32_t value) {
                            return value + base;
                        });
                } else {
                    std::memcpy(destination, indices.data(), indices.size() * sizeof(std::uint32_t));
                }
            }
        }
        for (const auto& upload : meshUploads) {
            const auto& vertices = upload.object->Vertices();
            auto* destination = mapped + upload.vertexOffset;
            if (upload.object->HasWorldVertexLayout()) {
                for (const auto& vertex : vertices) {
                    const WorldMeshVertex packed{{{vertex.position[0], vertex.position[1], vertex.position[2]}},
                        {{vertex.texcoords[0][0], vertex.texcoords[0][1]}},
                        {{vertex.texcoords[1][0], vertex.texcoords[1][1]}}};
                    std::memcpy(destination, &packed, sizeof(packed));
                    destination += sizeof(packed);
                }
            } else {
                std::memcpy(destination, vertices.data(), vertices.size() * sizeof(Vertex));
            }
            // Page-relative indices let adjacent surfaces share a draw without rewriting their vertices.
            auto* indices = reinterpret_cast<std::uint32_t*>(mapped + upload.indexOffset);
            const auto baseVertex = static_cast<std::uint32_t>(upload.mesh->vertexOffset / upload.mesh->page->vertexStride);
            for (std::size_t index = 0; index < upload.object->Indices().size(); ++index) {
                indices[index] = upload.object->Indices()[index] + baseVertex;
            }
        }
        for (const auto& upload : uploads) {
            const auto& region = upload.region;
            const auto& image = *upload.texture->data.levels[region.level];
            const auto sourceStride = static_cast<std::size_t>(image.width) * kRgbaComponents;
            const auto* source = image.pixels.data() + region.y * sourceStride + region.x * kRgbaComponents;
            CopyUploadRows(upload.layout, source, sourceStride, region.width, region.height, mapped + upload.offset);
        }
        if (meshIndexBytes) {
            auto* indices = reinterpret_cast<std::uint32_t*>(mapped + meshIndexUploadOffset);
            for (std::size_t index = 0; index < draws.size(); ++index) {
                const auto& draw = draws[index];
                if (!draw.meshIndicesInStream) {
                    continue;
                }
                for (auto offset = index; offset < index + draw.batchDraws; ++offset) {
                    const auto& piece = draws[offset];
                    const auto base = static_cast<std::uint32_t>(piece.mesh->vertexOffset / piece.mesh->page->vertexStride);
                    const auto& original = piece.data.mesh->Indices();
                    indices = std::transform(original.begin(), original.end(), indices,
                        [base](std::uint32_t value) {
                            return value + base;
                        });
                }
                index += draw.batchDraws - 1;
            }
        }
        SDL_UnmapGPUTransferBuffer(state.device, stream->upload);
    }
    auto* command = state.Commands(error);
    if (!command) {
        return false;
    }
    if (state.diagnosticsEnabled) {
        state.counters.prepareMs += std::chrono::duration<double, std::milli>(Impl::Clock::now() - prepareStart).count();
        state.counters.uploadBytes += uploadBytes;
        state.counters.streamedVertexBytes += vertexBytes;
        state.counters.streamedIndexBytes += indexBytes + meshIndexBytes;
        state.counters.residentMeshBytes += meshUploadBytes;
        state.counters.legacyTextureBytes += textureUploadBytes;
        if (stream) {
            ++state.counters.copyPasses;
        } else {
            ++state.counters.emptyUploadSegments;
        }
        ++state.counters.renderPasses;
        state.counters.colorOnlyScenePasses += !useDepth;
    }
    Impl::Timer encodeTimer(state.diagnosticsEnabled ? &state.counters.encodeMs : nullptr);
    SDL_PushGPUDebugGroup(command, "Legacy scene / HUD");
    if (stream) {
        auto* copy = SDL_BeginGPUCopyPass(command);
        if (!copy) {
            SDL_PopGPUDebugGroup(command);
            return DeviceFailure(error, "Begin GPU upload pass");
        }
        if (vertexBytes) {
            SDL_GPUTransferBufferLocation source{stream->upload, 0};
            SDL_GPUBufferRegion destination{stream->vertices, 0, static_cast<Uint32>(vertexBytes)};
            SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        }
        if (indexBytes) {
            SDL_GPUTransferBufferLocation source{stream->upload, static_cast<Uint32>(vertexBytes)};
            SDL_GPUBufferRegion destination{stream->indices, 0, static_cast<Uint32>(indexBytes)};
            SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        }
        if (meshIndexBytes) {
            SDL_GPUTransferBufferLocation source{stream->upload, static_cast<Uint32>(meshIndexUploadOffset)};
            SDL_GPUBufferRegion destination{stream->indices, static_cast<Uint32>(indexBytes),
                static_cast<Uint32>(meshIndexBytes)};
            SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        }
        for (const auto& upload : meshUploads) {
            SDL_GPUTransferBufferLocation source{stream->upload, upload.vertexOffset};
            SDL_GPUBufferRegion destination{upload.mesh->page->vertices, upload.mesh->vertexOffset,
                static_cast<Uint32>(upload.object->Vertices().size() * upload.mesh->page->vertexStride)};
            SDL_UploadToGPUBuffer(copy, &source, &destination, false);
            source.offset = upload.indexOffset;
            destination.buffer = upload.mesh->page->indices;
            destination.offset = upload.mesh->indexOffset;
            destination.size = static_cast<Uint32>(upload.object->Indices().size() * sizeof(std::uint32_t));
            SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        }
        for (const auto& upload : uploads) {
            const auto& region = upload.region;
            SDL_GPUTextureTransferInfo source{};
            source.transfer_buffer = stream->upload;
            source.offset = upload.offset;
            // SDL's Metal driver ignores this and assumes the destination width, so its rows are planned tight.
            source.pixels_per_row = upload.layout.pixelsPerRow;
            source.rows_per_layer = region.height;
            SDL_GPUTextureRegion destination{};
            destination.texture = upload.texture->texture;
            destination.mip_level = region.level;
            destination.x = region.x;
            destination.y = region.y;
            destination.w = region.width;
            destination.h = region.height;
            destination.d = 1;
            // No cycling: a patch preserves the texels outside the region, and the queue orders it after
            // earlier encoded and submitted reads of this texture.
            SDL_UploadToGPUTexture(copy, &source, &destination, false);
        }
        SDL_EndGPUCopyPass(copy);
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = state.multisample ? state.multisample : state.color;
    color.resolve_texture = resolve;
    color.clear_color = initialColor;
    color.load_op = clearColor ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    // Keep the samples for later HUD/effect segments while delivering the resolved image.
    color.store_op = resolve ? SDL_GPU_STOREOP_RESOLVE_AND_STORE : SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = state.depth;
    depth.clear_depth = initialDepth;
    depth.load_op = clearDepth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    depth.store_op = SDL_GPU_STOREOP_STORE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    auto* pass = SDL_BeginGPURenderPass(command, &color, 1, useDepth ? &depth : nullptr);
    if (!pass) {
        SDL_PopGPUDebugGroup(command);
        return DeviceFailure(error, "Begin GPU scene pass");
    }
    // Each pass starts with fresh bindings. Within the pass all legacy pipelines use
    // the same shader layout, so unchanged resources and uniforms remain valid.
    const Impl::Draw* previous = nullptr;
    SDL_Rect previousScissor{};
    SDL_GPUBufferBinding previousVertexBinding{};
    SDL_GPUBuffer* previousIndexBuffer = nullptr;
    // The grid of volumetric fog and the light of the map lie behind the textures of a draw, of which there are three
    // or one. The sky reads only the grid, and the others do not disturb it.
    constexpr Uint32 kNoFogSlot = 0;
    constexpr Uint32 kFogConstantsSlot = 1;
    constexpr Uint32 kFogFillSlot = 2;
    Uint32 fogSlot = kNoFogSlot;
    bool fogConstantsPushed = false;
    for (std::size_t drawIndex = 0; drawIndex < draws.size(); ++drawIndex) {
        const auto& draw = draws[drawIndex];
        const auto& data = draw.data;
        auto vertexCount = data.Vertices().size();
        auto indexCount = draw.mesh ? data.mesh->Indices().size() : data.IndexCount();
        // Preserve order while combining adjacent stream ranges or resident ranges on the same page.
        // Material, uniforms, transforms, scissor and all dynamic raster state must match exactly.
        if (draw.batchDraws) {
            drawIndex += draw.batchDraws - 1;
            indexCount = draw.batchIndices;
        }
        while (!draw.batchDraws && (draw.mesh || (data.IndexCount() == 0)) && drawIndex + 1 < draws.size()) {
            const auto& next = draws[drawIndex + 1];
            if (!Impl::SameDrawState(draw, next)) {
                break;
            }
            if (draw.mesh) {
                if (next.mesh->indexOffset != draw.mesh->indexOffset + indexCount * sizeof(std::uint32_t)) {
                    break;
                }
                indexCount += next.data.mesh->Indices().size();
            } else {
                if (next.vertexOffset != draw.vertexOffset + vertexCount * draw.StreamedVertexStride()) {
                    break;
                }
                vertexCount += next.data.Vertices().size();
            }
            ++drawIndex;
        }
        const auto& viewport = data.raster.viewport;
        const auto scissor = Scissor(data.raster, state.width, state.height);
        if (scissor.w == 0 || scissor.h == 0) {
            continue;
        }
        // GL permits viewports extending beyond the drawable (including R_SetupGL's rounding margin).
        // SDL_GPU requires a contained viewport. Crop it and remap clip X/Y so screen coordinates,
        // interpolation and texture derivatives remain those of the original GL viewport.
        const auto left = std::max<std::int64_t>(0, viewport[0]);
        const auto bottom = std::max<std::int64_t>(0, viewport[1]);
        const auto right = std::min<std::int64_t>(state.width,
            static_cast<std::int64_t>(viewport[0]) + viewport[2]);
        const auto top = std::min<std::int64_t>(state.height,
            static_cast<std::int64_t>(viewport[1]) + viewport[3]);
        if (right <= left || top <= bottom) {
            continue;
        }
        if (!previous || previous->pipeline != draw.pipeline) {
            SDL_BindGPUGraphicsPipeline(pass, draw.pipeline);
        }
        const bool newViewport = !previous || previous->data.raster.viewport != viewport ||
            !SameBits(previous->data.raster.depthRange, data.raster.depthRange);
        if (newViewport || !SameBits(previous->data.vertex, data.vertex)) {
            auto nearDepth = static_cast<float>(data.raster.depthRange[0]);
            auto farDepth = static_cast<float>(data.raster.depthRange[1]);
            const bool reverseDepth = nearDepth > farDepth;
            if (reverseDepth) {
                std::swap(nearDepth, farDepth);
            }
            const auto width = static_cast<float>(right - left);
            const auto height = static_cast<float>(top - bottom);
            if (newViewport) {
                const SDL_GPUViewport gpuViewport{static_cast<float>(left), static_cast<float>(state.height - top),
                    width, height, nearDepth, farDepth};
                SDL_SetGPUViewport(pass, &gpuViewport);
            }
            auto constants = data.vertex;
            constexpr float kNdcExtent = 2.0f;
            const float scaleX = viewport[2] / width;
            const float scaleY = viewport[3] / height;
            const float offsetX = (kNdcExtent * (viewport[0] - left) + viewport[2] - width) / width;
            const float offsetY = (kNdcExtent * (viewport[1] - bottom) + viewport[3] - height) / height;
            for (std::size_t column = 0; column < 4; ++column) {
                auto* row = constants.projection.values.data() + column * 4;
                row[0] = scaleX * row[0] + offsetX * row[3];
                row[1] = scaleY * row[1] + offsetY * row[3];
                if (reverseDepth) {
                    row[2] *= -1;
                }
            }
            SDL_PushGPUVertexUniformData(command, 0, &constants, sizeof(constants));
        }
        if (!previous || previousScissor.x != scissor.x || previousScissor.y != scissor.y ||
            previousScissor.w != scissor.w || previousScissor.h != scissor.h) {
            SDL_SetGPUScissor(pass, &scissor);
            previousScissor = scissor;
        }
        SDL_GPUBufferBinding binding{draw.mesh ? draw.mesh->page->vertices : stream->vertices,
            draw.mesh ? 0 : draw.vertexOffset};
        // SDL's Direct3D 12 driver applies a new pipeline's vertex stride only with a new binding. Skipping an
        // equal one is safe because a mesh page has one stride and streamed layouts never share an offset.
        if (previousVertexBinding.buffer != binding.buffer || previousVertexBinding.offset != binding.offset) {
            SDL_BindGPUVertexBuffers(pass, 0, &binding, 1);
            previousVertexBinding = binding;
        }
        const auto samplerCount = draw.FragmentSamplerCount();
        if (!previous || previous->FragmentSamplerCount() != samplerCount ||
            previous->textures != draw.textures || previous->samplers != draw.samplers) {
            std::array<SDL_GPUTextureSamplerBinding, kTextureUnits> textures{};
            for (std::size_t unit = 0; unit < samplerCount; ++unit) {
                textures[unit] = {draw.textures[unit]->texture, draw.samplers[unit]};
            }
            SDL_BindGPUFragmentSamplers(pass, 0, textures.data(), static_cast<Uint32>(samplerCount));
            if (fogSlot < samplerCount) {
                fogSlot = kNoFogSlot;
            }
        }
        if (draw.fogGrid && fogSlot != samplerCount) {
            fogSlot = static_cast<Uint32>(samplerCount);
            const SceneFog& fog = state.fog;
            const std::array<SDL_GPUTextureSamplerBinding, 3> grids{{{fog.grid, fog.sampler},
                {fog.sunGrid, fog.sampler}, {fog.skyGrid, fog.sampler}}};
            SDL_BindGPUFragmentSamplers(pass, fogSlot, grids.data(), static_cast<Uint32>(grids.size()));
        }
        if (draw.fogGrid && !fogConstantsPushed) {
            const SceneFog& fog = state.fog;
            SDL_PushGPUFragmentUniformData(command, kFogConstantsSlot, &fog.constants, sizeof(fog.constants));
            SDL_PushGPUFragmentUniformData(command, kFogFillSlot, &fog.fill, sizeof(fog.fill));
            fogConstantsPushed = true;
        }
        if (!previous || !SameBits(previous->data.fragment, data.fragment)) {
            SDL_PushGPUFragmentUniformData(command, 0, &data.fragment, sizeof(data.fragment));
        }
        previous = &draw;
        if (state.diagnosticsEnabled) {
            ++state.counters.gpuDraws;
            if (data.fragment.legacy.fogAlpha[1] != 0 && data.raster.alphaFunction != Compare::Always) {
                ++state.counters.alphaDiscardDraws;
            }
            for (std::size_t unit = 0; unit < kTextureUnits; ++unit) {
                state.counters.unusedTextureUnits += data.fragment.legacy.unit[unit][0] == 0;
            }
            state.counters.borderSamplingDraws += draw.softwareBorder;
        }
        if (!draw.mesh && (data.IndexCount() == 0)) {
            SDL_DrawGPUPrimitives(pass, static_cast<Uint32>(vertexCount), 1, 0, 0);
        } else {
            const bool residentIndices = draw.mesh && !draw.meshIndicesInStream;
            auto* indexBuffer = residentIndices ? draw.mesh->page->indices : stream->indices;
            if (indexBuffer != previousIndexBuffer) {
                const SDL_GPUBufferBinding indices{indexBuffer, 0};
                SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                previousIndexBuffer = indexBuffer;
            }
            // All offsets are byte positions in uint32 index streams. Use firstIndex
            // for each range so repeated draws do not rebind the same buffer.
            const auto firstIndex = (residentIndices ? draw.mesh->indexOffset : draw.indexOffset) /
                sizeof(std::uint32_t);
            SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(indexCount), 1,
                static_cast<Uint32>(firstIndex), 0, 0);
        }
    }
    SDL_EndGPURenderPass(pass);
    SDL_PopGPUDebugGroup(command);
    for (const auto& upload : meshUploads) {
        upload.mesh->uploaded = true;
    }
    for (auto* texture : pending.textures) {
        texture->uploaded = true;
        // Only the GPU upload and immutable capture own their bytes after encoding.
        texture->data.levels.clear();
        texture->regions.clear();
    }
    state.initializedTarget = true;
    state.sceneDirty = true;
    if (resolve) {
        state.CommitResolve(resolve);
    }
    error.clear();
    return true;
}

bool GpuSession::Present(bool vsync, bool preserveAspect, std::string& error) {
    PresentationRequest request;
    return DescribePresentation(vsync, preserveAspect, request, error) && SelectPresentMode(request, error) &&
        Present(request, error);
}

bool GpuSession::DescribePresentation(bool vsync, bool preserveAspect, PresentationRequest& request,
    std::string& error) const {
    const auto& state = *impl_;
    if (!state.device || !state.window) {
        return Fail(error, kPresentationNeedsScene);
    }
    constexpr SDL_WindowFlags kNonpresentingWindowFlags =
        SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED;
    request = {};
    request.vsync = vsync;
    request.preserveAspect = preserveAspect;
    request.sdlNonpresenting = (SDL_GetWindowFlags(state.window) & kNonpresentingWindowFlags) != 0;
    const auto visibility = state.surface->QueryVisibility();
    request.nativeKnown = visibility.known;
    request.nativeVisible = visibility.visible;
    request.nativeMinimized = visibility.minimized;
    request.nativeUnoccluded = visibility.unoccluded;
    // SDL changes these flags only from window notifications, so one missed notification leaves a
    // visible window marked hidden, minimized or occluded and stops presentation for good. A window
    // the system currently reports as visible and unoccluded presents regardless of the cached flags.
    // Decide before acquiring: SDL's Vulkan driver can lose its swapchain when a minimized window acquires.
    const bool nativeCanPresent = visibility.known && visibility.visible && !visibility.minimized &&
        visibility.unoccluded;
    request.windowCanPresent = !request.sdlNonpresenting || nativeCanPresent;
    request.refreshRate = state.surface->RefreshRateLimit();
    if (!SDL_GetWindowSizeInPixels(state.window, &request.drawableWidth, &request.drawableHeight)) {
        return DeviceFailure(error, "Query GPU drawable size");
    }
    return true;
}

bool GpuSession::NeedsPresentMode(const PresentationRequest& request) const {
    // A new mode replaces the swapchain. Vulkan cannot create one for a minimized window, whose surface is empty.
    return request.windowCanPresent && impl_->requestedVsync != request.vsync;
}

bool GpuSession::SelectPresentMode(const PresentationRequest& request, std::string& error) {
    return !NeedsPresentMode(request) || impl_->SelectPresentMode(request.vsync, error);
}

bool GpuSession::PacedByDisplay(const PresentationRequest& request) const {
    return request.vsync || (request.windowCanPresent && impl_->presentMode == SDL_GPU_PRESENTMODE_VSYNC);
}

bool GpuSession::Present(const PresentationRequest& request, std::string& error) {
    auto& state = *impl_;
    if (!state.device || !state.window || !state.color || !state.initializedTarget) {
        return Fail(error, kPresentationNeedsScene);
    }
    if (!ResolveScene(error)) {
        return false;
    }
    auto& presentation = state.presentation;
    presentation.attempted = false;
    presentation.zeroSizedDrawable = false;
    presentation.rateLimited = false;
    presentation.drawableWaitMs = 0;
    presentation.sdlNonpresenting = request.sdlNonpresenting;
    presentation.nativeKnown = request.nativeKnown;
    presentation.nativeVisible = request.nativeVisible;
    presentation.nativeMinimized = request.nativeMinimized;
    presentation.nativeUnoccluded = request.nativeUnoccluded;
    const bool windowCanPresent = request.windowCanPresent;
    const bool preserveAspect = request.preserveAspect;
    // Preparing lets the helper thread fetch drawables, which a hidden window never supplies.
    if (windowCanPresent || !headless::Enabled()) {
        state.surface->Prepare(state.presentMode == SDL_GPU_PRESENTMODE_VSYNC);
    }
    const bool acquireWaits = state.surface->AcquireWaits();
    const int drawableWidth = request.drawableWidth;
    const int drawableHeight = request.drawableHeight;
    if (drawableWidth <= 0 || drawableHeight <= 0) {
        presentation.zeroSizedDrawable = true;
        if (!state.Submit(error)) {
            return false;
        }
        error.clear();
        return true;
    }
    const auto ensureFinalColor = [&state, &error](Uint32 width, Uint32 height) {
        if (width > kTextureDimension || height > kTextureDimension ||
            static_cast<std::uint64_t>(width) * height * kRgbaComponents > kMaximumStreamingBytes) {
            return Fail(error, "GPU drawable exceeds retained final-color budget");
        }
        if (state.CanPresentResolve(width, height)) {
            return true;
        }
        if (!state.presented || state.PresentedUsesResolve() ||
            state.presentedWidth != width || state.presentedHeight != height) {
            auto* presented = state.CreateResolvedColor(width, height);
            if (!presented) {
                return DeviceFailure(error, "Create retained GPU final-color target");
            }
            if (state.presented && !state.PresentedUsesResolve()) {
                SDL_ReleaseGPUTexture(state.device, state.presented);
            }
            state.presented = presented;
            state.presentedWidth = width;
            state.presentedHeight = height;
            state.presentedValid = false;
        }
        return true;
    };
    // Validate and allocate the expected drawable before acquiring a swapchain command.
    if (!ensureFinalColor(static_cast<Uint32>(drawableWidth), static_cast<Uint32>(drawableHeight))) {
        return false;
    }
    const auto presentStart = state.diagnosticsEnabled ? Impl::Clock::now() : Impl::Clock::time_point{};
    // Scale or copy the scene into the retained final color for a drawable of the given size.
    const auto encodeFinalColor = [&state, &error, preserveAspect](SDL_GPUCommandBuffer* command, Uint32 width,
        Uint32 height) {
        unsigned destinationWidth = width;
        unsigned destinationHeight = height;
        if (preserveAspect) {
            const auto widthBySceneHeight = static_cast<std::uint64_t>(width) * state.height;
            const auto heightBySceneWidth = static_cast<std::uint64_t>(height) * state.width;
            if (widthBySceneHeight > heightBySceneWidth) {
                destinationWidth = std::max(1u, static_cast<unsigned>(heightBySceneWidth / state.height));
            } else {
                destinationHeight = std::max(1u, static_cast<unsigned>(widthBySceneHeight / state.width));
            }
        }
        if (destinationWidth == state.width && destinationHeight == state.height && width == state.width &&
            height == state.height) {
            // An unscaled single-sample scene needs an exact copy, which avoids a full-screen render pass.
            auto* copy = SDL_BeginGPUCopyPass(command);
            if (copy) {
                SDL_GPUTextureLocation source{};
                source.texture = state.color;
                SDL_GPUTextureLocation destination{};
                destination.texture = state.presented;
                SDL_CopyGPUTextureToTexture(copy, &source, &destination, width, height, 1, false);
                SDL_EndGPUCopyPass(copy);
                if (state.diagnosticsEnabled) {
                    ++state.counters.copyPasses;
                }
                return true;
            }
        }
        SDL_GPUBlitInfo info{};
        info.source.texture = state.color;
        info.source.w = state.width;
        info.source.h = state.height;
        info.destination.texture = state.presented;
        info.destination.x = (width - destinationWidth) / 2;
        info.destination.y = (height - destinationHeight) / 2;
        info.destination.w = destinationWidth;
        info.destination.h = destinationHeight;
        const bool wholeDrawable = destinationWidth == width && destinationHeight == height;
        info.load_op = wholeDrawable ? SDL_GPU_LOADOP_DONT_CARE : SDL_GPU_LOADOP_CLEAR;
        info.clear_color = {0, 0, 0, 1};
        info.filter = SDL_GPU_FILTER_LINEAR;
        if (!state.blit.Blit(command, info, state.width, state.height, kSceneFormat, error)) {
            return false;
        }
        if (state.diagnosticsEnabled) {
            ++state.counters.renderPasses;
        }
        return true;
    };
    // At 1:1 the resolve is already the final image. Keep it for readback and
    // copy straight to the drawable. Scaling and single-sample scenes keep a
    // separate retained image, since the next scene may load their color.
    auto width = static_cast<Uint32>(drawableWidth);
    auto height = static_cast<Uint32>(drawableHeight);
    bool presentResolve = state.CanPresentResolve(width, height);
    if (!presentResolve) {
        auto* command = state.Commands(error);
        if (!command || !encodeFinalColor(command, width, height)) {
            return false;
        }
    }
    // Commit the scene before waiting for a drawable so the GPU renders while the CPU waits.
    if (!state.Submit(error)) {
        return false;
    }
    const auto previousDrawableWait = state.counters.drawableWaitMs;
    const bool limitRate = windowCanPresent && request.limitToRefreshRate && !PacedByDisplay(request);
    const double presentSeconds = std::chrono::duration<double>(Impl::Clock::now().time_since_epoch()).count();
    presentation.rateLimited = limitRate && !state.presentRateLimit.IsDue(presentSeconds, request.refreshRate);
    if (windowCanPresent && !presentation.rateLimited) {
        // This short command buffer owns only drawable work. It uses no stream slot or fence,
        // and queue order runs it after the scene submitted above.
        auto* command = SDL_AcquireGPUCommandBuffer(state.device);
        if (!command) {
            return DeviceFailure(error, "Acquire GPU presentation commands");
        }
        const auto retireFailure = [&state, command]() {
            // Submission also retires any acquired drawable.
            SDL_SubmitGPUCommandBuffer(command);
            if (state.diagnosticsEnabled) {
                ++state.counters.commandBuffers;
            }
            return false;
        };
        SDL_GPUTexture* swapchain = nullptr;
        Uint32 acquiredWidth = 0;
        Uint32 acquiredHeight = 0;
        {
            Impl::Timer drawableTimer(state.diagnosticsEnabled ? &state.counters.drawableWaitMs : nullptr);
            // A prefetching acquisition also skips, rather than waits for, a presentation still in flight.
            const auto acquire = acquireWaits ? SDL_WaitAndAcquireGPUSwapchainTexture : SDL_AcquireGPUSwapchainTexture;
            SDL_ClearError();
            if (!acquire(command, state.window, &swapchain, &acquiredWidth, &acquiredHeight)) {
                SubmissionFailure(error, "Acquire GPU swapchain image");
                return retireFailure();
            }
        }
        presentation.attempted = true;
        if (!acquireWaits) {
            // The helper thread reports drawables the layer failed to supply; an unready one is a skip.
            presentation.consecutiveDrawableMisses = state.surface->ConsecutiveMisses();
            const auto helperMisses = state.surface->HelperMisses();
            if (state.diagnosticsEnabled) {
                state.counters.drawableMisses += helperMisses - state.countedHelperMisses;
                if (!swapchain) {
                    ++state.counters.drawablesNotReady;
                }
            }
            state.countedHelperMisses = helperMisses;
        } else if (swapchain) {
            presentation.consecutiveDrawableMisses = 0;
        } else {
            ++presentation.consecutiveDrawableMisses;
            if (state.diagnosticsEnabled) {
                ++state.counters.drawableMisses;
            }
        }
        if (acquiredWidth && acquiredHeight && (acquiredWidth != width || acquiredHeight != height)) {
            // A resize raced preflight. Rebuild the retained image at the drawable's size.
            width = acquiredWidth;
            height = acquiredHeight;
            if (!ensureFinalColor(width, height)) {
                return retireFailure();
            }
            presentResolve = state.CanPresentResolve(width, height);
            if (!presentResolve && !encodeFinalColor(command, width, height)) {
                return retireFailure();
            }
        }
        if (swapchain) {
            if (limitRate) {
                state.presentRateLimit.CountShown(presentSeconds, request.refreshRate);
            }
            SDL_GPUBlitInfo info{};
            info.source.texture = presentResolve ? state.color : state.presented;
            info.source.w = width;
            info.source.h = height;
            info.destination.texture = swapchain;
            info.destination.w = width;
            info.destination.h = height;
            info.load_op = SDL_GPU_LOADOP_DONT_CARE;
            info.filter = SDL_GPU_FILTER_LINEAR;
            const auto format = SDL_GetGPUSwapchainTextureFormat(state.device, state.window);
            if (!state.blit.Blit(command, info, width, height, format, error)) {
                return retireFailure();
            }
            CountRenderPass();
        }
        SDL_ClearError();
        if (!SDL_SubmitGPUCommandBuffer(command)) {
            return SubmissionFailure(error, "Submit GPU presentation");
        }
        if (state.diagnosticsEnabled) {
            ++state.counters.commandBuffers;
        }
    }
    if (state.diagnosticsEnabled) {
        state.counters.presentMs += std::chrono::duration<double, std::milli>(Impl::Clock::now() - presentStart).count();
    }
    presentation.drawableWaitMs = state.counters.drawableWaitMs - previousDrawableWait;
    if (state.diagnosticsFile) {
        const auto& c = state.counters;
        std::fprintf(state.diagnosticsFile,
            "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
            "%.6f,%.6f,%.6f,%.6f,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
            "%.6f,%d,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%zu,%zu,"
            "%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
            static_cast<unsigned long long>(state.serial), static_cast<unsigned long long>(c.drawPackets),
            static_cast<unsigned long long>(c.gpuDraws), static_cast<unsigned long long>(c.effectDraws),
            static_cast<unsigned long long>(c.commandBuffers), static_cast<unsigned long long>(c.renderPasses),
            static_cast<unsigned long long>(c.sceneResolves), static_cast<unsigned long long>(c.copyPasses), static_cast<unsigned long long>(c.uploadBytes),
            static_cast<unsigned long long>(c.fenceWaits), static_cast<unsigned long long>(c.preparationAllocations),
            static_cast<unsigned long long>(c.streamAllocations),
            static_cast<unsigned long long>(c.streamEvictions), static_cast<unsigned long long>(c.streamCacheBytes),
            static_cast<unsigned long long>(c.streamWorkingBytes), c.prepareMs, c.encodeMs, c.waitMs, c.presentMs,
            static_cast<unsigned long long>(c.textureLookups), static_cast<unsigned long long>(c.samplerLookups),
            static_cast<unsigned long long>(c.pipelineLookups),
            static_cast<unsigned long long>(c.disconnectedMeshRanges),
            static_cast<unsigned long long>(c.emptyUploadSegments),
            static_cast<unsigned long long>(c.meshOwnerChecks),
            static_cast<unsigned long long>(c.unusedTextureUnits),
            static_cast<unsigned long long>(c.alphaDiscardDraws),
            static_cast<unsigned long long>(c.borderSamplingDraws),
            static_cast<unsigned long long>(c.leadingUnscissoredClears), c.drawableWaitMs,
            static_cast<int>(state.presentMode == SDL_GPU_PRESENTMODE_VSYNC),
            static_cast<unsigned long long>(c.streamedVertexBytes),
            static_cast<unsigned long long>(c.streamedIndexBytes),
            static_cast<unsigned long long>(c.residentMeshBytes),
            static_cast<unsigned long long>(c.legacyTextureBytes),
            static_cast<unsigned long long>(c.effectUploadBytes),
            static_cast<unsigned long long>(c.quadVertexBytes),
            static_cast<unsigned long long>(c.borrowedGeometryBytes),
            static_cast<unsigned long long>(c.sampledTextureAllocations),
            static_cast<unsigned long long>(c.sampledTextureExpirations),
            static_cast<unsigned long long>(c.sampledTextureCapacityEvictions),
            static_cast<unsigned long long>(c.sampledTextureByteLimitEvictions),
            state.textures.size(), state.textureBytes,
            static_cast<unsigned long long>(c.colorOnlyScenePasses),
            static_cast<unsigned long long>(c.singleTextureVertexBytes),
            static_cast<unsigned long long>(c.twoTextureEligibleVertexBytes),
            static_cast<unsigned long long>(c.otherVertexBytes),
            static_cast<unsigned long long>(c.drawableMisses),
            static_cast<unsigned long long>(c.sampledTexturePatches),
            static_cast<unsigned long long>(c.drawablesNotReady));
        // Counters are cumulative, so callers can difference consecutive rows without per-frame reset races.
    }
    if (presentResolve) {
        if (state.presented && !state.PresentedUsesResolve()) {
            SDL_ReleaseGPUTexture(state.device, state.presented);
        }
        state.presented = state.color;
        state.presentedWidth = width;
        state.presentedHeight = height;
    } else if (state.spareResolve) {
        // A separate scaled presentation owns the retained pixels now.
        SDL_ReleaseGPUTexture(state.device, state.spareResolve);
        state.spareResolve = nullptr;
    }
    state.presentedValid = true;
    error.clear();
    return true;
}

namespace {
bool ReadTarget(SDL_GPUDevice* device, SDL_GPUTexture* target, unsigned targetWidth, unsigned targetHeight,
    int x, int y, int width, int height, unsigned components, unsigned alignment,
    void* output, std::string& error) {
    if (!device || !target || x < 0 || y < 0 || width < 0 || height < 0 ||
        static_cast<std::uint64_t>(x) + width > targetWidth || static_cast<std::uint64_t>(y) + height > targetHeight ||
        (components != 3 && components != 4) ||
        (alignment != 1 && alignment != 2 && alignment != 4 && alignment != 8) ||
        ((width && height) && !output)) {
        return Fail(error, "Invalid GPU ReadPixels rectangle, components, packing or destination");
    }
    if (!width || !height) {
        error.clear();
        return true;
    }
    const auto rowBytes = Align(static_cast<std::size_t>(width) * kRgbaComponents, kReadbackRowAlignment);
    const auto bytes = rowBytes * height;
    if (bytes > kMaximumStreamingBytes) {
        return Fail(error, "GPU ReadPixels exceeds transfer budget");
    }
    SDL_GPUTransferBufferCreateInfo transfer{};
    transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transfer.size = static_cast<Uint32>(bytes);
    auto* download = SDL_CreateGPUTransferBuffer(device, &transfer);
    if (!download) {
        return DeviceFailure(error, "Create GPU readback transfer");
    }
    auto* command = SDL_AcquireGPUCommandBuffer(device);
    if (!command) {
        SDL_ReleaseGPUTransferBuffer(device, download);
        return DeviceFailure(error, "Acquire GPU readback commands");
    }
    auto* copy = SDL_BeginGPUCopyPass(command);
    if (!copy) {
        SDL_CancelGPUCommandBuffer(command);
        SDL_ReleaseGPUTransferBuffer(device, download);
        return DeviceFailure(error, "Begin GPU readback copy");
    }
    SDL_GPUTextureRegion source{};
    source.texture = target;
    source.x = x;
    source.y = targetHeight - y - height;
    source.w = width;
    source.h = height;
    source.d = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = download;
    destination.pixels_per_row = static_cast<Uint32>(rowBytes / kRgbaComponents);
    destination.rows_per_layer = height;
    SDL_DownloadFromGPUTexture(copy, &source, &destination);
    SDL_EndGPUCopyPass(copy);
    SDL_ClearError();
    auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence || !SDL_WaitForGPUFences(device, true, &fence, 1)) {
        SubmissionFailure(error, "Wait GPU synchronous readback");
        if (fence) {
            SDL_ReleaseGPUFence(device, fence);
        }
        SDL_ReleaseGPUTransferBuffer(device, download);
        return false;
    }
    const auto* mapped = static_cast<const std::uint8_t*>(SDL_MapGPUTransferBuffer(device, download, false));
    if (!mapped) {
        SDL_ReleaseGPUFence(device, fence);
        SDL_ReleaseGPUTransferBuffer(device, download);
        return DeviceFailure(error, "Map GPU readback");
    }
    const auto pitch = Align(static_cast<std::size_t>(width) * components, alignment);
    auto* pixels = static_cast<std::uint8_t*>(output);
    for (int row = 0; row < height; ++row) {
        const auto* sourceRow = mapped + static_cast<std::size_t>(height - 1 - row) * rowBytes;
        for (int column = 0; column < width; ++column) {
            std::memcpy(pixels + static_cast<std::size_t>(row) * pitch + column * components,
                sourceRow + column * kRgbaComponents, components);
        }
    }
    SDL_UnmapGPUTransferBuffer(device, download);
    SDL_ReleaseGPUFence(device, fence);
    SDL_ReleaseGPUTransferBuffer(device, download);
    error.clear();
    return true;
}

}

bool GpuSession::ReadPixels(int x, int y, int width, int height, unsigned components, unsigned alignment,
    void* output, std::string& error) {
    return CapturePixels(ReadbackStage::SceneColor, x, y, width, height, components, alignment, output, error) ==
        ReadbackResult::Success;
}

bool GpuSession::PresentedSize(int& width, int& height) const {
    const auto& state = *impl_;
    width = state.presentedValid ? static_cast<int>(state.presentedWidth) : 0;
    height = state.presentedValid ? static_cast<int>(state.presentedHeight) : 0;
    return state.presentedValid;
}

bool GpuSession::ReadPresentedPixels(int x, int y, int width, int height, unsigned components, unsigned alignment,
    void* output, std::string& error) {
    return CapturePixels(ReadbackStage::PresentedColor, x, y, width, height, components, alignment, output, error) ==
        ReadbackResult::Success;
}

ReadbackResult GpuSession::CapturePixels(ReadbackStage stage, int x, int y, int width, int height,
    unsigned components, unsigned alignment, void* output, std::string& error) {
    auto& state = *impl_;
    const bool presented = stage == ReadbackStage::PresentedColor;
    if (presented ? !state.presentedValid : !state.initializedTarget) {
        error = presented ? "GPU final color has not been presented" : "GPU scene has not been rendered";
        return ReadbackResult::CaptureFailed;
    }
    if ((!presented && !ResolveScene(error)) || !state.Submit(error)) {
        return ReadbackResult::FrameFailed;
    }
    if (state.diagnosticsEnabled && width && height) {
        ++state.counters.commandBuffers;
        ++state.counters.copyPasses;
    }
    const bool copied = ReadTarget(state.device, presented ? state.presented : state.color,
        presented ? state.presentedWidth : state.width, presented ? state.presentedHeight : state.height,
        x, y, width, height, components, alignment, output, error);
    return copied ? ReadbackResult::Success : ReadbackResult::CaptureFailed;
}

bool GpuSession::Finish(std::string& error) {
    auto& state = *impl_;
    if (!state.device) {
        return Fail(error, "GPU session is not initialized");
    }
    if (!state.Submit(error)) {
        return false;
    }
    for (auto& stream : state.streams) {
        if (!state.Wait(stream, error)) {
            return false;
        }
    }
    SDL_ClearError();
    if (!SDL_WaitForGPUIdle(state.device)) {
        return SubmissionFailure(error, "Finish GPU queue");
    }
    error.clear();
    return true;
}

void GpuSession::Shutdown() {
    auto& state = *impl_;
    if (!state.device) {
        return;
    }
    std::string error;
    state.Submit(error);
    SDL_WaitForGPUIdle(state.device);
    if (state.diagnosticsFile) {
        std::fclose(state.diagnosticsFile);
        state.diagnosticsFile = nullptr;
    }
    state.effects.reset();
    state.meshes.clear();
    state.activeMeshPages = {};
    state.meshPages.clear();
    for (auto& frame : state.streams) {
        if (frame.fence) {
            SDL_ReleaseGPUFence(state.device, frame.fence);
        }
        for (auto& stream : frame.chunks) {
            if (stream.vertices) {
                SDL_ReleaseGPUBuffer(state.device, stream.vertices);
            }
            if (stream.indices) {
                SDL_ReleaseGPUBuffer(state.device, stream.indices);
            }
            if (stream.upload) {
                SDL_ReleaseGPUTransferBuffer(state.device, stream.upload);
            }
        }
    }
    for (const auto& pair : state.pipelines) {
        SDL_ReleaseGPUGraphicsPipeline(state.device, pair.second.object);
    }
    for (const auto& pair : state.samplers) {
        SDL_ReleaseGPUSampler(state.device, pair.second.object);
    }
    for (const auto& pair : state.textures) {
        SDL_ReleaseGPUTexture(state.device, pair.second.texture);
    }
    if (state.presented && !state.PresentedUsesResolve()) {
        SDL_ReleaseGPUTexture(state.device, state.presented);
    }
    if (state.spareResolve) {
        SDL_ReleaseGPUTexture(state.device, state.spareResolve);
    }
    if (state.color) {
        SDL_ReleaseGPUTexture(state.device, state.color);
    }
    if (state.depth) {
        SDL_ReleaseGPUTexture(state.device, state.depth);
    }
    if (state.multisample) {
        SDL_ReleaseGPUTexture(state.device, state.multisample);
    }
    if (state.vertex) {
        SDL_ReleaseGPUShader(state.device, state.vertex);
    }
    if (state.worldVertex) {
        SDL_ReleaseGPUShader(state.device, state.worldVertex);
    }
    if (state.singleTextureVertex) {
        SDL_ReleaseGPUShader(state.device, state.singleTextureVertex);
    }
    if (state.compactSingleTextureVertex) {
        SDL_ReleaseGPUShader(state.device, state.compactSingleTextureVertex);
    }
    for (auto* fragment : state.fragments) {
        if (fragment) {
            SDL_ReleaseGPUShader(state.device, fragment);
        }
    }
    for (auto* fragment : state.fogFragments) {
        if (fragment) {
            SDL_ReleaseGPUShader(state.device, fragment);
        }
    }
    for (auto* fragment : state.smoothFragments) {
        if (fragment) {
            SDL_ReleaseGPUShader(state.device, fragment);
        }
    }
    state.blit.Shutdown();
    // Stop any image helper before SDL gives up the window's swapchain.
    state.surface.reset();
    if (state.window) {
        SDL_ReleaseWindowFromGPUDevice(state.device, state.window);
    }
    SDL_DestroyGPUDevice(state.device);
    impl_.reset(new Impl);
}
}
}
