#include "ambient_occlusion_renderer.h"
#include "gpu_effect_access.h"
#include "gpu_effect_fog.h"
#include "gpu_effect_pass.h"
#include "gpu_session.h"
#include "gpu_shader_catalog.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstddef>

namespace cse {
namespace occlusion {
namespace {

using render::GpuEffectPass;
using render::GpuShaderId;

// The uniform block of shared/ambient_occlusion.h, which explains the members.
struct OcclusionConstants {
    float viewport[4];
    float depthRange[4];
    float view[4];
    float texel[4];
    float shade[4];
    float search[4];
};
static_assert(sizeof(OcclusionConstants) == 96, "Occlusion uniform layout");

constexpr Uint32 kTriangleVertices = 3;

constexpr SDL_GPUTextureFormat kDepthFormat = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
constexpr SDL_GPUTextureFormat kVisibilityFormat = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
// Of a picture that no shader reads.
constexpr SDL_GPUTextureFormat kUnreadFormat = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
constexpr SDL_GPUTextureUsageFlags kTargetUsage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

// Pixels along the edge of a texel. Views with more rows use twice as many, so that the work stays about the same.
constexpr int kEdgeHigh = 2;
constexpr int kEdgeLow = 4;
constexpr int kMostUsualRows = 1600;

// The search.
constexpr float kRadius = 40.0f;              // Units: the farthest surface that shades.
constexpr float kLargestReachShare = 0.1185f; // Of the rows of the small pictures.
constexpr float kLargestReach = 64.0f;        // Texels
constexpr float kBias = 0.02f;                // Hides that depths are rounded.
constexpr float kFilterTolerance = 8.0f;      // Units

// The shade.
constexpr float kLargestShade = 0.35f; // No pixel loses more of its light, whatever the strength.
constexpr float kFadeStart = 1000.0f;  // Units
constexpr float kFadeEnd = 2000.0f;

constexpr int DivideUp(int value, int divisor) {
    return (value + divisor - 1) / divisor;
}

int EdgeOf(OcclusionQuality quality, int viewRows) {
    const int edge = quality == OcclusionQuality::Low ? kEdgeLow : kEdgeHigh;
    return viewRows > kMostUsualRows ? 2 * edge : edge;
}

// Of a texture or of the part of it in use.
struct Extent {
    int columns = 0;
    int rows = 0;
};

bool SdlFailure(std::string& error, const char* stage) {
    const char* reason = SDL_GetError();
    error = std::string(stage) + ": " + (*reason ? reason : "SDL gave no reason");
    return false;
}

// The format of the catalog that the device takes.
SDL_GPUShaderFormat ShaderFormat(SDL_GPUDevice* device) {
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(device);
    for (const SDL_GPUShaderFormat format : {SDL_GPU_SHADERFORMAT_METALLIB, SDL_GPU_SHADERFORMAT_DXBC,
        SDL_GPU_SHADERFORMAT_SPIRV}) {
        if (supported & format) {
            return format;
        }
    }
    return SDL_GPU_SHADERFORMAT_INVALID;
}

SDL_GPUTexture* CreateTexture(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage,
    Extent size, SDL_GPUTextureType type = SDL_GPU_TEXTURETYPE_2D) {
    if (!SDL_GPUTextureSupportsFormat(device, format, type, usage)) {
        SDL_SetError("the device does not support texture format %d", static_cast<int>(format));
        return nullptr;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = type;
    info.format = format;
    info.usage = usage;
    info.width = static_cast<Uint32>(size.columns);
    info.height = static_cast<Uint32>(size.rows);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(device, &info);
}

bool ValidFrame(const OcclusionFrame& frame, const render::GpuEffectAccess& access, std::string& error) {
    const render::EffectViewport& viewport = frame.viewport;
    if (viewport.x < 0 || viewport.y < 0 || viewport.width <= 0 || viewport.height <= 0 ||
        static_cast<std::uint64_t>(viewport.x) + static_cast<unsigned>(viewport.width) > access.width ||
        static_cast<std::uint64_t>(viewport.y) + static_cast<unsigned>(viewport.height) > access.height) {
        error = "the view of the ambient occlusion does not lie in the scene";
        return false;
    }
    // Written so that a value that is not a number fails.
    if (!(frame.tanHalfWidth > 0.0f && frame.tanHalfHeight > 0.0f)) {
        error = "the ambient occlusion has a view without a width or a height";
        return false;
    }
    if (!(frame.nearPlane > 0.0f && frame.farPlane > frame.nearPlane) || frame.depthRange[0] == frame.depthRange[1]) {
        error = "the depths of the ambient occlusion's view are not usable";
        return false;
    }
    if (!(frame.strength >= 0.0f && frame.strength <= 1.0f)) {
        error = "the strength of the ambient occlusion is not usable";
        return false;
    }
    return true;
}

OcclusionConstants MakeConstants(const OcclusionFrame& frame, int edge, Extent texels) {
    const render::EffectViewport& viewport = frame.viewport;
    const float rows = static_cast<float>(texels.rows);
    const float texelsPerUnit = static_cast<float>(viewport.height) / static_cast<float>(edge) /
        (2.0f * frame.tanHalfHeight);
    return {{static_cast<float>(viewport.x), static_cast<float>(viewport.y), static_cast<float>(viewport.width),
            static_cast<float>(viewport.height)},
        {frame.depthRange[0], 1.0f / (frame.depthRange[1] - frame.depthRange[0]), frame.nearPlane, frame.farPlane},
        {frame.tanHalfWidth, frame.tanHalfHeight, static_cast<float>(texels.columns), rows},
        {static_cast<float>(edge), texelsPerUnit, std::min(kLargestReachShare * rows, kLargestReach),
            1.0f / static_cast<float>(edge)},
        {frame.strength, kLargestShade, kFadeStart, kFadeEnd},
        {kRadius, kBias, kFilterTolerance, 0.0f}};
}

} // namespace

struct AmbientOcclusionRenderer::Resources {
    explicit Resources(SDL_GPUDevice* owner) : device(owner) {
    }
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    bool CreateFixedParts(std::string& error);
    bool CreateScenePipelines(SDL_GPUTextureFormat newFormat, SDL_GPUSampleCount newSamples, std::string& error);
    // For views that fill a scene of this size.
    bool CreateTargets(Extent newScene, OcclusionQuality newQuality, std::string& error);
    // A view in a part of a tall scene can need more texels than one that fills it.
    bool EnsureTexels(Extent wanted, std::string& error);
    // Only a scene without multisampling needs the copy.
    bool EnsureSceneCopy(std::string& error);
    bool DrawPasses(render::GpuSession& session, const render::GpuEffectAccess& access, const OcclusionFrame& frame,
        std::string& error);

    SDL_GPUDevice* device;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    // Set when everything exists.
    bool ready = false;

private:
    SDL_GPUGraphicsPipeline* CreatePipeline(GpuShaderId fragment, SDL_GPUTextureFormat target,
        SDL_GPUSampleCount targetSamples, bool overScene) const;
    // Draws one triangle over the upper left part of a small picture. The pass does not need to keep the rest.
    bool DrawTexels(render::GpuSession& session, SDL_GPUCommandBuffer* command, SDL_GPUGraphicsPipeline* pipeline,
        SDL_GPUTexture* target, Extent texels, const SDL_GPUTextureSamplerBinding* textures, Uint32 textureCount,
        const OcclusionConstants& constants, std::string& error) const;
    // Gives the scene as it looks now in a texture that the last pass can read while it draws over the scene.
    SDL_GPUTexture* ReadableScene(render::GpuSession& session, const render::EffectViewport& viewport,
        std::string& error) const;
    // The last pass for one kind of pixel.
    SDL_GPUGraphicsPipeline* CreateComposite(GpuShaderId fragment) const {
        return CreatePipeline(fragment, format, samples, true);
    }
    void ReleaseScenePipelines();
    void ReleaseTexels();

    template<typename Handle>
    void Release(void (*release)(SDL_GPUDevice*, Handle*), Handle*& handle) const {
        if (handle) {
            release(device, handle);
            handle = nullptr;
        }
    }

    SDL_GPUSampler* nearest = nullptr;
    // Takes the place of the grid in flat fog, whose shader has a slot for it and does not read it.
    SDL_GPUTexture* noGrid = nullptr;

    Extent scene;
    OcclusionQuality quality = OcclusionQuality::High;
    // The sizes of the next three.
    Extent size;
    SDL_GPUTexture* depths = nullptr;
    SDL_GPUTexture* visibilities = nullptr;
    SDL_GPUTexture* filtered = nullptr;
    SDL_GPUTexture* sceneCopy = nullptr;

    SDL_GPUGraphicsPipeline* depth = nullptr;
    SDL_GPUGraphicsPipeline* searchHigh = nullptr;
    SDL_GPUGraphicsPipeline* searchLow = nullptr;
    SDL_GPUGraphicsPipeline* filter = nullptr;
    struct Composite {
        SDL_GPUGraphicsPipeline* plain = nullptr;
        SDL_GPUGraphicsPipeline* inFog = nullptr;
    };
    // Reads the first sample of each pixel, the other one all four. That one is null with another sample count.
    Composite composite;
    Composite compositeAllSamples;
};

AmbientOcclusionRenderer::Resources::~Resources() {
    ReleaseScenePipelines();
    ReleaseTexels();
    Release(SDL_ReleaseGPUTexture, sceneCopy);
    Release(SDL_ReleaseGPUTexture, noGrid);
    Release(SDL_ReleaseGPUGraphicsPipeline, searchHigh);
    Release(SDL_ReleaseGPUGraphicsPipeline, searchLow);
    Release(SDL_ReleaseGPUGraphicsPipeline, filter);
    Release(SDL_ReleaseGPUSampler, nearest);
}

void AmbientOcclusionRenderer::Resources::ReleaseScenePipelines() {
    Release(SDL_ReleaseGPUGraphicsPipeline, depth);
    for (Composite* pipelines : {&composite, &compositeAllSamples}) {
        Release(SDL_ReleaseGPUGraphicsPipeline, pipelines->plain);
        Release(SDL_ReleaseGPUGraphicsPipeline, pipelines->inFog);
    }
}

void AmbientOcclusionRenderer::Resources::ReleaseTexels() {
    Release(SDL_ReleaseGPUTexture, depths);
    Release(SDL_ReleaseGPUTexture, visibilities);
    Release(SDL_ReleaseGPUTexture, filtered);
}

SDL_GPUGraphicsPipeline* AmbientOcclusionRenderer::Resources::CreatePipeline(GpuShaderId fragment,
    SDL_GPUTextureFormat target, SDL_GPUSampleCount targetSamples, bool overScene) const {
    const SDL_GPUShaderFormat shaderFormat = ShaderFormat(device);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = render::CreateGpuShader(device, shaderFormat, GpuShaderId::OcclusionVertex);
    info.fragment_shader = info.vertex_shader ? render::CreateGpuShader(device, shaderFormat, fragment) : nullptr;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (info.fragment_shader) {
        SDL_GPUColorTargetDescription description{};
        description.format = target;
        if (overScene) {
            // The shader gives the light to add and the share of the scene that stays.
            auto& blend = description.blend_state;
            blend.enable_blend = true;
            blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
            blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        }
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.enable_depth_clip = true;
        info.multisample_state.sample_count = targetSamples;
        info.target_info.color_target_descriptions = &description;
        info.target_info.num_color_targets = 1;
        pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
        SDL_ReleaseGPUShader(device, info.fragment_shader);
    }
    if (info.vertex_shader) {
        SDL_ReleaseGPUShader(device, info.vertex_shader);
    }
    return pipeline;
}

bool AmbientOcclusionRenderer::Resources::CreateFixedParts(std::string& error) {
    // The shaders read every texture without filtering, but each needs a sampler.
    const SDL_GPUSamplerCreateInfo info{};
    nearest = SDL_CreateGPUSampler(device, &info);
    if (!nearest) {
        return SdlFailure(error, "Create the ambient occlusion sampler");
    }
    noGrid = CreateTexture(device, kUnreadFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER, {1, 1}, SDL_GPU_TEXTURETYPE_3D);
    if (!noGrid) {
        return SdlFailure(error, "Create the ambient occlusion texture for flat fog");
    }
    // Both qualities, so a change of it makes no pipelines.
    searchHigh = CreatePipeline(GpuShaderId::OcclusionSearchHigh, kVisibilityFormat, SDL_GPU_SAMPLECOUNT_1, false);
    searchLow = searchHigh ? CreatePipeline(GpuShaderId::OcclusionSearchLow, kVisibilityFormat, SDL_GPU_SAMPLECOUNT_1,
        false) : nullptr;
    filter = searchLow ? CreatePipeline(GpuShaderId::OcclusionFilter, kVisibilityFormat, SDL_GPU_SAMPLECOUNT_1,
        false) : nullptr;
    return filter || SdlFailure(error, "Create ambient occlusion pipelines");
}

bool AmbientOcclusionRenderer::Resources::CreateScenePipelines(SDL_GPUTextureFormat newFormat,
    SDL_GPUSampleCount newSamples, std::string& error) {
    if (composite.inFog && format == newFormat && samples == newSamples) {
        return true;
    }
    ReleaseScenePipelines();
    if (format != newFormat) {
        // A copy needs the format of its source.
        Release(SDL_ReleaseGPUTexture, sceneCopy);
    }
    format = newFormat;
    samples = newSamples;
    const bool single = samples == SDL_GPU_SAMPLECOUNT_1;
    depth = CreatePipeline(single ? GpuShaderId::OcclusionDepthSingle : GpuShaderId::OcclusionDepthSamples,
        kDepthFormat, SDL_GPU_SAMPLECOUNT_1, false);
    bool complete = depth != nullptr;
    if (complete && samples == SDL_GPU_SAMPLECOUNT_4) {
        compositeAllSamples.plain = CreateComposite(GpuShaderId::OcclusionCompositeUsualSamples);
        compositeAllSamples.inFog = compositeAllSamples.plain ?
            CreateComposite(GpuShaderId::OcclusionCompositeUsualSamplesFog) : nullptr;
        complete = compositeAllSamples.inFog != nullptr;
    }
    composite.plain = complete ? CreateComposite(single ? GpuShaderId::OcclusionCompositeSingle :
        GpuShaderId::OcclusionCompositeFirstSample) : nullptr;
    // Last, because its presence says that all are there.
    composite.inFog = composite.plain ? CreateComposite(single ? GpuShaderId::OcclusionCompositeSingleFog :
        GpuShaderId::OcclusionCompositeFirstSampleFog) : nullptr;
    return composite.inFog || SdlFailure(error, "Create ambient occlusion pipelines for the scene");
}

bool AmbientOcclusionRenderer::Resources::CreateTargets(Extent newScene, OcclusionQuality newQuality,
    std::string& error) {
    if (newScene.columns <= 0 || newScene.rows <= 0) {
        error = "ambient occlusion needs a scene";
        return false;
    }
    const bool resized = scene.columns != newScene.columns || scene.rows != newScene.rows;
    if (resized) {
        Release(SDL_ReleaseGPUTexture, sceneCopy);
    }
    if (resized || quality != newQuality) {
        ReleaseTexels();
    }
    scene = newScene;
    quality = newQuality;
    const int edge = EdgeOf(quality, scene.rows);
    return EnsureTexels({DivideUp(scene.columns, edge), DivideUp(scene.rows, edge)}, error) && EnsureSceneCopy(error);
}

bool AmbientOcclusionRenderer::Resources::EnsureTexels(Extent wanted, std::string& error) {
    if (filtered && size.columns >= wanted.columns && size.rows >= wanted.rows) {
        return true;
    }
    if (filtered) {
        // Different views may need the larger width and the larger height.
        wanted = {std::max(size.columns, wanted.columns), std::max(size.rows, wanted.rows)};
    }
    ReleaseTexels();
    size = wanted;
    depths = CreateTexture(device, kDepthFormat, kTargetUsage, size);
    visibilities = depths ? CreateTexture(device, kVisibilityFormat, kTargetUsage, size) : nullptr;
    // Last, because its presence says that all are there.
    filtered = visibilities ? CreateTexture(device, kVisibilityFormat, kTargetUsage, size) : nullptr;
    return filtered || SdlFailure(error, "Create ambient occlusion targets");
}

bool AmbientOcclusionRenderer::Resources::EnsureSceneCopy(std::string& error) {
    if (samples != SDL_GPU_SAMPLECOUNT_1) {
        Release(SDL_ReleaseGPUTexture, sceneCopy);
        return true;
    }
    if (!sceneCopy) {
        sceneCopy = CreateTexture(device, format, SDL_GPU_TEXTUREUSAGE_SAMPLER, scene);
    }
    return sceneCopy || SdlFailure(error, "Create the ambient occlusion copy of the scene");
}

bool AmbientOcclusionRenderer::Resources::DrawTexels(render::GpuSession& session, SDL_GPUCommandBuffer* command,
    SDL_GPUGraphicsPipeline* pipeline, SDL_GPUTexture* target, Extent texels,
    const SDL_GPUTextureSamplerBinding* textures, Uint32 textureCount, const OcclusionConstants& constants,
    std::string& error) const {
    SDL_GPUColorTargetInfo color{};
    color.texture = target;
    color.load_op = SDL_GPU_LOADOP_DONT_CARE;
    color.store_op = SDL_GPU_STOREOP_STORE;
    GpuEffectPass pass;
    if (!pass.Begin(command, &color, 1, nullptr, error)) {
        return false;
    }
    session.CountRenderPass();
    const SDL_Rect scissor{0, 0, texels.columns, texels.rows};
    SDL_SetGPUScissor(pass.Handle(), &scissor);
    SDL_BindGPUGraphicsPipeline(pass.Handle(), pipeline);
    if (!pass.BindFragmentTextures(0, textures, textureCount, error)) {
        return false;
    }
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    return true;
}

SDL_GPUTexture* AmbientOcclusionRenderer::Resources::ReadableScene(render::GpuSession& session,
    const render::EffectViewport& viewport, std::string& error) const {
    if (!sceneCopy) {
        return session.ResolveScene(error) ? session.EffectAccess().color : nullptr;
    }
    SDL_GPUCommandBuffer* command = session.Commands(error);
    if (!command) {
        return nullptr;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(command);
    if (!copy) {
        SdlFailure(error, "Copy the scene for ambient occlusion");
        return nullptr;
    }
    SDL_GPUTextureLocation source{};
    source.texture = session.EffectAccess().color;
    source.x = static_cast<Uint32>(viewport.x);
    source.y = static_cast<Uint32>(viewport.y);
    // To the same place, so the shader needs only one.
    SDL_GPUTextureLocation target = source;
    target.texture = sceneCopy;
    SDL_CopyGPUTextureToTexture(copy, &source, &target, static_cast<Uint32>(viewport.width),
        static_cast<Uint32>(viewport.height), 1, false);
    SDL_EndGPUCopyPass(copy);
    session.CountCopyPass();
    return sceneCopy;
}

bool AmbientOcclusionRenderer::Resources::DrawPasses(render::GpuSession& session,
    const render::GpuEffectAccess& access, const OcclusionFrame& frame, std::string& error) {
    const render::EffectViewport& viewport = frame.viewport;
    const int edge = EdgeOf(frame.quality, viewport.height);
    const Extent texels{DivideUp(viewport.width, edge), DivideUp(viewport.height, edge)};
    if (!EnsureTexels(texels, error)) {
        return false;
    }
    SDL_GPUCommandBuffer* command = session.Commands(error);
    if (!command) {
        return false;
    }
    const std::uint64_t start = session.EffectClock();
    const OcclusionConstants constants = MakeConstants(frame, edge, texels);
    const bool low = frame.quality == OcclusionQuality::Low;
    const SDL_GPUTextureSamplerBinding sceneDepth{access.depth, nearest};
    const std::array<SDL_GPUTextureSamplerBinding, 2> small{{{depths, nearest}, {visibilities, nearest}}};
    if (!DrawTexels(session, command, depth, depths, texels, &sceneDepth, 1, constants, error) ||
        !DrawTexels(session, command, low ? searchLow : searchHigh, visibilities, texels, small.data(), 1, constants,
            error) ||
        !DrawTexels(session, command, filter, filtered, texels, small.data(), static_cast<Uint32>(small.size()),
            constants, error)) {
        return false;
    }

    SDL_GPUTexture* sceneColor = ReadableScene(session, viewport, error);
    if (!sceneColor) {
        return false;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = access.multisample ? access.multisample : access.color;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    GpuEffectPass pass;
    if (!pass.Begin(command, &color, 1, nullptr, error)) {
        return false;
    }
    session.CountRenderPass();
    const SDL_Rect scissor{viewport.x, viewport.y, viewport.width, viewport.height};
    SDL_SetGPUScissor(pass.Handle(), &scissor);
    const bool inFog = frame.fog.kind != render::EffectFogKind::None;
    const Composite& pipelines = compositeAllSamples.inFog && !low ? compositeAllSamples : composite;
    SDL_BindGPUGraphicsPipeline(pass.Handle(), inFog ? pipelines.inFog : pipelines.plain);
    // Read now, because the grid changes with the quality of the fog.
    const render::SceneFog& sceneFog = session.CurrentSceneFog();
    const SDL_GPUTextureSamplerBinding grid = sceneFog.grid ?
        SDL_GPUTextureSamplerBinding{sceneFog.grid, sceneFog.sampler} : SDL_GPUTextureSamplerBinding{noGrid, nearest};
    // Only the fog variants have a slot for the last one.
    const std::array<SDL_GPUTextureSamplerBinding, 5> textures{{sceneDepth, {filtered, nearest}, {depths, nearest},
        {sceneColor, nearest}, grid}};
    if (!pass.BindFragmentTextures(0, textures.data(), static_cast<Uint32>(textures.size()) - (inFog ? 0 : 1),
        error)) {
        return false;
    }
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    if (inFog) {
        const render::EffectFogConstants fogConstants = render::MakeEffectFogConstants(frame.fog, sceneFog);
        SDL_PushGPUFragmentUniformData(command, 1, &fogConstants, sizeof(fogConstants));
    }
    SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    session.CountEffectDraw(start);
    return true;
}

AmbientOcclusionRenderer::AmbientOcclusionRenderer() = default;

AmbientOcclusionRenderer::~AmbientOcclusionRenderer() = default;

bool AmbientOcclusionRenderer::Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples,
    std::uint32_t width, std::uint32_t height, OcclusionQuality quality, std::string& error) {
    if (!device) {
        error = "ambient occlusion needs a graphics device";
        return false;
    }
    if (resources_ && resources_->device != device) {
        error = "ambient occlusion still belongs to another graphics device";
        return false;
    }
    const bool created = !resources_;
    if (created) {
        resources_ = std::make_unique<Resources>(device);
    }
    if ((created && !resources_->CreateFixedParts(error)) ||
        !resources_->CreateScenePipelines(format, samples, error) ||
        !resources_->CreateTargets({static_cast<int>(width), static_cast<int>(height)}, quality, error)) {
        Release();
        return false;
    }
    resources_->ready = true;
    return true;
}

bool AmbientOcclusionRenderer::Ready() const {
    return resources_ && resources_->ready;
}

bool AmbientOcclusionRenderer::Draw(render::GpuSession& session, const render::GpuEffectAccess& access,
    const OcclusionFrame& frame, std::string& error) {
    if (!Ready()) {
        error = "ambient occlusion is not prepared";
        return false;
    }
    if (!access.depth) {
        error = "the depth of the scene cannot be read";
        return false;
    }
    // The scene may have another size or sample count since the last call, and the view another quality.
    if (!ValidFrame(frame, access, error) || !Prepare(access.device, resources_->format, access.samples, access.width,
        access.height, frame.quality, error)) {
        return false;
    }
    return resources_->DrawPasses(session, access, frame, error);
}

void AmbientOcclusionRenderer::Release() {
    resources_.reset();
}

} // namespace occlusion
} // namespace cse
