#pragma once
// Private shared implementation for descriptor, streaming-resource and blur effect owners.
#include "radar_renderer_gpu.h"
#include "gpu_session.h"
#include "gpu_effect_access.h"
#include "gpu_shader_catalog.h"
#include "render_thread.h"
#include "scene_draw.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <new>
#include <vector>
namespace cse {
namespace render {
namespace radar_gpu {

constexpr std::size_t kMaximumVertexBytes = 16 * 1024 * 1024;
constexpr std::size_t kInitialStreamBytes = 4096;
constexpr std::size_t kVerticesPerQuad = 4;
constexpr std::array<unsigned, 6> kQuadTriangles{{0, 1, 2, 0, 2, 3}};
constexpr float kUnboundedClipRadius = 1.0e9f;

// Fragment effects (indices into Impl::fragments and kEffectShaders) that other code refers to.
constexpr unsigned kMeshEffect = 2;
constexpr unsigned kFilterEffect = 4;
constexpr unsigned kBackdropEffect = 5;
constexpr unsigned kNightVisionBrightEffect = 6;
constexpr unsigned kNightVisionAdaptEffect = 7;
constexpr unsigned kNightVisionCompositeEffect = 8;
// The Smoked glass composite: GlassVertex measures the coarse blur level, GlassFragment reads both levels.
constexpr unsigned kGlassEffect = 9;
constexpr unsigned kEffectCount = 10;
// The scene, blur levels, map images and night vision copies.
constexpr SDL_GPUTextureFormat kEffectColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
// The adapted brightness keeps full float precision: half floats stall at high frame rates, where one frame's step
// falls below half a half-float ULP.
constexpr SDL_GPUTextureFormat kNightVisionAdaptationFormat = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;

constexpr std::array<GpuShaderId, kEffectCount> kEffectShaders{{GpuShaderId::RadarPrimitive, GpuShaderId::RadarMask,
    GpuShaderId::RadarMesh, GpuShaderId::RadarTone, GpuShaderId::RadarFilter, GpuShaderId::RadarBackdrop,
    GpuShaderId::NightVisionBright, GpuShaderId::NightVisionAdapt, GpuShaderId::NightVisionComposite,
    GpuShaderId::GlassFragment}};

// Fragment samplers an effect reads.
inline unsigned SamplerCount(unsigned effect) {
    return ShaderInfo(kEffectShaders[effect]).samplers;
}

struct Uniforms {
    std::array<float, 4> transform{};
    std::array<float, 4> clip{};
    std::array<float, 4> fade{};
    std::array<float, 4> effects{};
    std::array<float, 4> effectMode{};
    std::array<float, 4> color{};
    std::array<float, 4> alpha{};
    std::array<float, 4> depth{};
    // Smoked glass composite only; the layout matches EffectConstants in shaders/shared/effect_constants.h.
    std::array<float, 4> glassRect{};
    std::array<float, 4> glassShape{};
    std::array<float, 4> glassOptics{};
    std::array<float, 4> glassTone{};
    std::array<float, 4> glassFade{};
};
static_assert(sizeof(Uniforms) == 208, "Radar and effect shader uniform layout");

inline bool Finite(const float* values, std::size_t count) {
    for (std::size_t index = 0; index < count; ++index) {
        if (!std::isfinite(values[index])) {
            return false;
        }
    }
    return true;
}

inline bool ValidHud(CseRadarHudSpace hud) {
    return std::isfinite(hud.width) && std::isfinite(hud.height) && hud.width > 0 && hud.height > 0;
}

inline bool ValidFade(const CseRadarFade& fade) {
    return Finite(fade.rgb, 3) && std::isfinite(fade.amount) && fade.amount >= 0 && fade.amount <= 1;
}

inline SDL_Rect SceneScissor(const RasterState& raster, const GpuEffectAccess& access) {
    // HUD positions are transformed into full-target coordinates, so preserve GL's viewport clipping explicitly.
    std::int64_t left = std::max(0, raster.viewport[0]);
    std::int64_t bottom = std::max(0, raster.viewport[1]);
    std::int64_t right = std::min<std::int64_t>(access.width, std::int64_t(raster.viewport[0]) + raster.viewport[2]);
    std::int64_t top = std::min<std::int64_t>(access.height, std::int64_t(raster.viewport[1]) + raster.viewport[3]);
    if (raster.enabled[static_cast<std::size_t>(Capability::ScissorTest)]) {
        left = std::max<std::int64_t>(left, raster.scissor[0]);
        bottom = std::max<std::int64_t>(bottom, raster.scissor[1]);
        right = std::min<std::int64_t>(right, std::int64_t(raster.scissor[0]) + raster.scissor[2]);
        top = std::min<std::int64_t>(top, std::int64_t(raster.scissor[1]) + raster.scissor[3]);
    }
    left = std::min<std::int64_t>(access.width, left);
    bottom = std::min<std::int64_t>(access.height, bottom);
    right = std::max(left, right);
    top = std::max(bottom, top);
    return {static_cast<int>(left), static_cast<int>(access.height - top), static_cast<int>(right - left),
        static_cast<int>(top - bottom)};
}
inline void CopyFade(Uniforms& uniforms, const CseRadarFade& fade) {
    std::copy(fade.rgb, fade.rgb + 3, uniforms.fade.begin());
    uniforms.fade[3] = fade.amount;
}

inline void InheritAlpha(Uniforms& uniforms, const RasterState& raster) {
    uniforms.alpha = {{raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] ? 1.0f : 0.0f,
        static_cast<float>(raster.alphaFunction), raster.alphaReference, 0}};
}

inline bool ValidMask(const CseRadarMask& mask) {
    return !mask.reserved && Finite(mask.center, 2) && std::isfinite(mask.radius) && mask.radius > 0 &&
        std::isfinite(mask.feather) && mask.feather > 0 &&
        (mask.shape == CSE_RADAR_SHAPE_CIRCLE || mask.shape == CSE_RADAR_SHAPE_SQUARE);
}

inline void CopyMask(Uniforms& uniforms, const CseRadarMask& mask) {
    uniforms.clip = {{mask.center[0], mask.center[1], mask.radius,
        mask.shape == CSE_RADAR_SHAPE_SQUARE ? 1.0f : 0.0f}};
    uniforms.effects[0] = mask.feather;
}

inline std::vector<CseRadarPrimitiveVertex> Quad(float x, float y, float width, float height) {
    CseRadarPrimitiveVertex corners[4]{};
    constexpr float kCoordinates[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (unsigned index = 0; index < 4; ++index) {
        corners[index].position[0] = x + kCoordinates[index][0] * width;
        corners[index].position[1] = y + kCoordinates[index][1] * height;
        corners[index].triangle[0] = kCoordinates[index][0];
        corners[index].triangle[1] = kCoordinates[index][1];
    }
    std::vector<CseRadarPrimitiveVertex> result;
    for (auto index : kQuadTriangles) {
        result.push_back(corners[index]);
    }
    return result;
}
}
using namespace radar_gpu;

// A texture for GPU work, holding the version that was current when the work was recorded. A zero serial is no texture.
struct TextureUse {
    std::uint64_t serial = 0;
    // Owned images exist only on the GPU, so they have no source here.
    bool owned = false;
    std::uint32_t identity = 0;
    RadarRendererGpu::TextureRole role = RadarRendererGpu::TextureRole::World;
    std::shared_ptr<const TextureObject> object;
    std::shared_ptr<const SharedPalette> palette;
};

using PanelKey = std::array<std::uint32_t, 10>;

struct RadarRendererGpu::Impl {
    struct Texture {
        std::uint32_t identity = 0;
        TextureRole role = TextureRole::World;
        // Engine-owned snapshots must not remain charged to TextureStore after map retirement.
        std::weak_ptr<const TextureObject> object;
        std::shared_ptr<const SharedPalette> palette;
        SDL_GPUTexture* gpu = nullptr;
        SDL_GPUSampler* sampler = nullptr;
    };
    // GPU copies by serial. A copy is discarded when its source changes, and its next use uploads it again.
    std::map<std::uint64_t, Texture> textures;
    Texture white;
    struct Blur {
        // Smoked only: the reduced scene before filtering, so that parts of it can be replaced and all of it filtered
        // again. Never cycled, because a partial copy keeps the rest.
        Texture base;
        Texture filtered;
        Texture scratch;
        // Smoked only: a second level GlassCoarseScale times smaller, filtered again, for the frosted glass face
        // and the backdrop measurement.
        Texture coarse;
        Texture coarseScratch;
        unsigned coarseWidth = 0;
        unsigned coarseHeight = 0;
        unsigned width = 0;
        unsigned height = 0;
        int originX = 0;
        int originY = 0;
    } radarBlur, smokedBlur;
    SDL_GPUBuffer* filterVertices = nullptr;
    struct PanelMesh {
        std::vector<CseRadarPrimitiveVertex> vertices;
        SDL_GPUBuffer* gpu = nullptr;
    };
    std::map<PanelKey, PanelMesh> panels;
    std::size_t panelBytes = 0;
    void ClearPanels();
    // Whether smokedBlur holds the last requested capture.
    bool smokedCaptured = false;
    // Whether a panel or a repeated capture failed since this frame's first capture. Render thread only.
    bool panelFailed = false;
    // Night vision render targets, created on first use and again whenever the rectangle or scene size changes.
    struct NightVision {
        Texture scene;
        Texture quarter;
        Texture haloA;
        Texture haloB;
        // Linear halvings of the quarter copy down to one texel; empty when the quarter copy is one texel.
        std::vector<Texture> measureChain;
        // 1x1 ping-pong pair holding the adapted brightness in red.
        std::array<Texture, 2> adapted;
        unsigned currentAdapted = 0;
        // True until an adapt pass has written a value the next frame can continue from.
        bool adaptedEmpty = true;
        unsigned width = 0;
        unsigned height = 0;
        unsigned sceneWidth = 0;
        unsigned sceneHeight = 0;
    } nightVision;
    GpuSession& session;
    SDL_GPUDevice* device;
    SDL_GPUShader* vertex = nullptr;
    SDL_GPUShader* glassVertex = nullptr;
    std::array<SDL_GPUShader*, kEffectCount> fragments{};
    std::map<unsigned, SDL_GPUGraphicsPipeline*> pipelines;

    explicit Impl(GpuSession& owner);

    ~Impl();

    void Release(Texture& texture);

    void Discard(const std::vector<std::uint64_t>& serials);

    // The GPU copy that a draw samples, or null for no texture. The use must live until the draw has run.
    Texture* Find(const TextureUse& use);

    bool Upload(Texture& texture);

    bool CaptureBlur(Blur& blur, int x, int y, unsigned width, unsigned height, bool smoked);

    // Replaces parts of the captured scene and filters it again.
    bool CaptureSurfaces(Blur& blur, const std::vector<ui::BackdropRect>& surfaces, int width, int height);
    bool ReduceCoveredSurface(Blur& blur, const GpuEffectAccess& scene, const ui::BackdropRect& from,
        const ui::BackdropRect& to, unsigned width, unsigned height);
    bool SmoothCoveredSurface(Blur& blur, const ui::BackdropRect& area, unsigned width, unsigned height);
    bool DrawCoveredEdge(Blur& blur, const ui::BackdropRect& surface, int screenWidth, int screenHeight,
        unsigned width, unsigned height);
    bool DrawIntoBase(Blur& blur, const std::vector<CseRadarPrimitiveVertex>& vertices, Texture& texture,
        unsigned width, unsigned height);

    // Filters the base into both levels.
    bool FilterSmoked(Blur& blur);

    bool CaptureCoarse(Blur& blur);

    // The source may be the level itself.
    bool FilterLevel(Texture& source, Texture& level, Texture& scratch, unsigned width, unsigned height, bool smoked);

    bool AllocateLevel(Texture& texture, unsigned width, unsigned height);

    void ReleaseBlur(Blur& blur);

    void ReleaseNightVision();

    bool AllocateNightVision(unsigned width, unsigned height, unsigned sceneWidth, unsigned sceneHeight);

    bool DrawPanel(const PanelKey& key, const std::vector<CseRadarPrimitiveVertex>& quad, CseRadarHudSpace hud,
        const Uniforms& uniforms, const RasterState& raster);

    bool DrawNightVision(const nightvision::Frame& frame, int x, int y, unsigned width, unsigned height);

    // Draws a checked build into a new image. A material holds the serials of a draw's base and lightmap; firstVertices
    // says where each draw starts in the expanded vertices, followed by their total.
    CseRadarResult BuildMap(const CseRadarMapImageBuild& build, const std::vector<Uint32>& firstVertices,
        const std::vector<std::array<std::uint64_t, 2>>& materials, const std::map<std::uint64_t, TextureUse>& uses,
        std::uint64_t serial);

    SDL_GPUTexture* Target(unsigned width, unsigned height, bool depth = false,
        SDL_GPUTextureFormat format = kEffectColorFormat);

    SDL_GPUSampler* LinearSampler();

    SDL_GPUSampler* NearestSampler();

    SDL_GPUGraphicsPipeline* Pipeline(unsigned blend, SDL_GPUSampleCount samples, unsigned effect, bool bottom);

    // Draws vertexCount vertices from firstVertex, or all of them when vertexCount is zero. retainedVertices, when set,
    // is a buffer that already holds the same vertices.
    CseRadarResult Draw(const std::vector<CseRadarPrimitiveVertex>& vertices, CseRadarHudSpace hud,
        const Uniforms& parameters, unsigned blend, const RasterState& raster, Texture* texture,
        unsigned effect = 0, const GpuEffectAccess* privateTarget = nullptr, Texture* lightmap = nullptr,
        SDL_GPUTexture* depthTarget = nullptr, bool clearColor = false, bool clearDepth = false, bool bottom = false,
        SDL_GPUBuffer* retainedVertices = nullptr, Texture* third = nullptr, Uint32 firstVertex = 0,
        Uint32 vertexCount = 0);
};

struct RadarRendererGpu::Front {
    struct Texture {
        bool owned = false;
        std::uint32_t identity = 0;
        TextureRole role = TextureRole::World;
        // Engine-owned snapshots must not remain charged to TextureStore after map retirement.
        std::weak_ptr<const TextureObject> object;
        // Logical identity outlives an individual immutable source version.
        std::uint64_t generation = 0;
        std::shared_ptr<const SharedPalette> palette;
    };
    const TextureStore* textureSource = nullptr;
    const LegacyState* sourceState = nullptr;
    PaletteProvider paletteSource = nullptr;
    std::map<std::uint64_t, Texture> textures;
    std::uint64_t nextTexture = 1;
    // Whether a panel was drawn since the last frame's capture.
    bool smokedRequested = false;
    // Whether panels requested this frame's capture. It outlasts that capture, so that the frame can be captured again.
    bool smokedFrameRequested = false;
    // Whether a capture of this frame has started the count of its panel failures.
    bool smokedFrameStarted = false;
    // On a render thread this expects the capture to succeed; smokedCaptureFailed corrects it later.
    bool smokedCaptured = false;
    SceneExtent capturedScene;
    GpuSession& session;
    Impl& gpu;
    const std::uint64_t epoch;
    RenderThread* const thread;

    // Written by the render thread. The first failed draw that no call has reported yet.
    std::atomic<CseRadarResult> drawResult{CSE_RADAR_OK};
    // Whether the last capture failed, and whether a panel or a repeated capture failed since the frame before.
    std::atomic<bool> smokedCaptureFailed{false};
    std::atomic<bool> smokedDrawFailed{false};
    std::atomic<bool> nightVisionFailed{false};

    Front(GpuSession& owner, Impl& impl, std::uint64_t generation, RenderThread* renderThread);

    // Whether GPU work runs later, on the render thread.
    bool Threaded() const;

    // Whether a rectangle in GL window coordinates lies inside the scene.
    bool InsideScene(int x, int y, int width, int height) const;

    CseRadarResult Resolve(CseRadarTexture handle, Texture*& texture, bool allowNull = false);

    static TextureUse Use(std::uint64_t serial, const Texture* texture);

    void RetireBorrowedTextures();

    // Captures the scene for the panels that follow, for the first time in this frame or again.
    bool CaptureSmoked(int x, int y, int width, int height);

    // Whether this frame has a capture that fits the scene.
    bool SmokedCaptured() const;

    // Records the result of a capture. Runs with the GPU work.
    void FinishSmokedCapture(bool captured, bool first);

    // Releases GPU copies after the work that was recorded before.
    void Discard(std::vector<std::uint64_t> serials);

    // Runs a draw that returns a CseRadarResult.
    template<typename Work>
    CseRadarResult Draw(Work work) {
        const auto scene = session.Extent();
        if (!scene.width || !scene.height) {
            return CSE_RADAR_NO_DRAW_TARGET;
        }
        if (!Threaded()) {
            return work();
        }
        // Taken before posting, so that the result does not depend on how soon the work runs.
        const CseRadarResult earlier = drawResult.exchange(CSE_RADAR_OK);
        thread->Post([this, work = std::move(work)]() {
            CseRadarResult result = CSE_RADAR_DEVICE_LOST;
            try {
                result = work();
            } catch (const std::bad_alloc&) {
                result = CSE_RADAR_OUT_OF_MEMORY;
            }
            CseRadarResult unreported = CSE_RADAR_OK;
            if (result != CSE_RADAR_OK) {
                drawResult.compare_exchange_strong(unreported, result);
            }
        });
        return earlier;
    }
};
}
}
