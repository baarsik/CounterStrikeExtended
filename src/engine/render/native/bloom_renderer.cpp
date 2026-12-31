#include "bloom_renderer.h"
#include "gpu_effect_access.h"
#include "gpu_effect_fog.h"
#include "gpu_effect_pass.h"
#include "gpu_session.h"
#include "gpu_shader_catalog.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace cse {
namespace bloom {
namespace {

using render::GpuEffectPass;
using render::GpuShaderId;

// The uniform block of shared/bloom.h, which explains the members.
struct BloomConstants {
    float scene[4];
    float bounds[4];
    float depthRange[4];
    float lamps[4];
    float texels[4];
    float values[4];
};
static_assert(sizeof(BloomConstants) == 96, "Bloom uniform layout");

constexpr Uint32 kTriangleVertices = 3;

constexpr SDL_GPUTextureFormat kLampFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kLightFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
// Of a grid that no shader reads.
constexpr SDL_GPUTextureFormat kUnreadFormat = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
constexpr SDL_GPUTextureUsageFlags kTargetUsage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

// Each is half as large as the one before, the first half as large as the picture of the lamps.
constexpr std::size_t kLevels = 5;
// Of the levels 1 to 4 in the glow. The first is the narrowest.
constexpr std::array<float, kLevels - 1> kShares{{0.22f, 0.29f, 0.27f, 0.22f}};
// The glow of all levels is put together in the size of level 1.
constexpr float kLampTexelsOfGlow = 4.0f;
// Texels of the smallest level from a lamp to where its glow ends for sure.
constexpr double kReach = 5.0;
constexpr double kLampTexelsOfSmallest = 32.0;

struct Extent {
    int columns = 0;
    int rows = 0;

    bool operator==(const Extent& other) const {
        return columns == other.columns && rows == other.rows;
    }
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

bool ValidFrame(const BloomFrame& frame, const render::GpuEffectAccess& access, std::string& error) {
    const render::EffectView& view = frame.view;
    const render::EffectViewport& viewport = view.viewport;
    if (viewport.x < 0 || viewport.y < 0 || viewport.width <= 0 || viewport.height <= 0 ||
        static_cast<std::uint64_t>(viewport.x) + static_cast<unsigned>(viewport.width) > access.width ||
        static_cast<std::uint64_t>(viewport.y) + static_cast<unsigned>(viewport.height) > access.height) {
        error = "the view of the bloom does not lie in the scene";
        return false;
    }
    // Written so that a value that is not a number fails.
    if (!(view.tanHalfWidth > 0.0f && view.tanHalfHeight > 0.0f)) {
        error = "the bloom has a view without a width or a height";
        return false;
    }
    if (!(view.nearPlane > 0.0f && view.farPlane > view.nearPlane) || view.depthRange[0] == view.depthRange[1]) {
        error = "the depths of the bloom's view are not usable";
        return false;
    }
    if (!(frame.strength >= 0.0f && frame.strength <= 1.0f)) {
        error = "the strength of the bloom is not usable";
        return false;
    }
    if (!access.depth) {
        error = "the depth of the scene cannot be read";
        return false;
    }
    return true;
}

bool IsTooSmall(const render::EffectViewport& viewport) {
    return std::min(viewport.width, viewport.height) < BloomRenderer::kSmallestView;
}

bool IsSameView(const render::EffectViewport& a, const render::EffectViewport& b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

void SetTexels(BloomConstants& constants, Extent texture) {
    constants.texels[0] = static_cast<float>(texture.columns);
    constants.texels[1] = static_cast<float>(texture.rows);
    constants.texels[2] = 1.0f / static_cast<float>(texture.columns);
    constants.texels[3] = 1.0f / static_cast<float>(texture.rows);
}

// For the passes that read the scene.
BloomConstants MakeSceneConstants(const BloomFrame& frame, const render::GpuEffectAccess& access,
    const LampGrid& grid) {
    constexpr float kHalfPixel = 0.5f;
    const render::EffectView& view = frame.view;
    const float left = static_cast<float>(view.viewport.x);
    const float top = static_cast<float>(view.viewport.y);
    // SDL_GPUSampleCount counts up in powers of two.
    const float samples = static_cast<float>(1 << static_cast<int>(access.samples));
    return {{left, top, 1.0f / static_cast<float>(access.width), 1.0f / static_cast<float>(access.height)},
        {left + kHalfPixel, top + kHalfPixel, left + static_cast<float>(view.viewport.width) - kHalfPixel,
            top + static_cast<float>(view.viewport.height) - kHalfPixel},
        {view.depthRange[0], 1.0f / (view.depthRange[1] - view.depthRange[0]), view.nearPlane, view.farPlane},
        {static_cast<float>(grid.pixels), samples, 0.0f, 0.0f},
        {},
        {0.0f, 0.0f, 0.0f, frame.strength}};
}

// Pixels of the scene that the glow of the lamps can reach.
SDL_Rect ReachOf(const LampTriangles& triangles, const render::EffectViewport& viewport, const LampGrid& grid) {
    const double reach = kReach * kLampTexelsOfSmallest * grid.pixels;
    const auto inView = [](double pixel, int size) {
        return static_cast<int>(std::clamp(pixel, 0.0, static_cast<double>(size)));
    };
    const int left = inView(std::floor(triangles.left - reach), viewport.width);
    const int top = inView(std::floor(triangles.top - reach), viewport.height);
    const int right = inView(std::ceil(triangles.right + reach), viewport.width);
    const int bottom = inView(std::ceil(triangles.bottom + reach), viewport.height);
    return {viewport.x + left, viewport.y + top, right - left, bottom - top};
}

} // namespace

struct BloomRenderer::Resources {
    explicit Resources(SDL_GPUDevice* owner) : device(owner) {
    }
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    bool CreateFixedParts(std::string& error);
    bool CreateScenePipelines(SDL_GPUTextureFormat newFormat, SDL_GPUSampleCount newSamples, std::string& error);
    bool EnsurePictures(Extent largest, std::string& error);
    bool FindLamps(render::GpuSession& session, const BloomFrame& frame, std::string& error);
    bool DrawPasses(render::GpuSession& session, const BloomFrame& frame, const render::SceneFog& fog,
        std::string& error);

    SDL_GPUDevice* device;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    // Set when every pipeline exists.
    bool ready = false;

    // The lamps of the view that is being drawn.
    bool hasLamps = false;
    render::EffectViewport lampsOf;
    LampGrid grid;
    LampTriangles triangles;
    // What they had in the last picture.
    LampLights lights;

private:
    struct Picture {
        SDL_GPUTexture* texture = nullptr;
        Extent size;
    };
    enum class Blend { None, Add, OverScene };
    // The fog in front of the lamps: of the view, and of the scene, which has the grid.
    struct LampFog {
        const render::EffectFog& view;
        const render::SceneFog& scene;
    };

    SDL_GPUGraphicsPipeline* CreatePipeline(GpuShaderId fragment, SDL_GPUTextureFormat target,
        SDL_GPUSampleCount targetSamples, Blend blending) const;
    SDL_GPUTexture* CreateTexture(SDL_GPUTextureFormat textureFormat, SDL_GPUTextureUsageFlags usage, Extent size,
        SDL_GPUTextureType type = SDL_GPU_TEXTURETYPE_2D) const;
    bool CreatePicture(Picture& picture, SDL_GPUTextureFormat pictureFormat, Extent size) const {
        picture.size = size;
        picture.texture = CreateTexture(pictureFormat, kTargetUsage, size);
        return picture.texture != nullptr;
    }
    // Draws the first triangles of the lamps on black.
    bool DrawLamps(render::GpuSession& session, SDL_GPUGraphicsPipeline* pipeline, const Picture& target,
        std::size_t vertices, const SDL_GPUTextureSamplerBinding* textures, Uint32 textureCount,
        const BloomConstants& constants, const LampFog* fog, std::string& error) const;
    // Draws one triangle over a small picture. first is read smoothly; the second source is optional.
    bool DrawPicture(render::GpuSession& session, SDL_GPUGraphicsPipeline* pipeline, const Picture& target,
        const Picture& first, const Picture* second, BloomConstants constants, std::string& error) const;
    void ReleasePictures();
    void ReleaseScenePipelines();

    template<typename Handle>
    void Release(void (*release)(SDL_GPUDevice*, Handle*), Handle*& handle) const {
        if (handle) {
            release(device, handle);
            handle = nullptr;
        }
    }

    SDL_GPUSampler* smooth = nullptr;
    // Takes the place of the three grids in a view without them, whose shader does not read its slots for them.
    SDL_GPUTexture* noGrid = nullptr;

    // The color of the lamps before anything is drawn over them.
    Picture found;
    // The light of those that are still in view.
    Picture shown;
    // The same smaller and smaller.
    std::array<Picture, kLevels> levels;
    // The levels from this one on together, in its size. The first is that of level 1.
    std::array<Picture, kLevels - 2> mixed;

    SDL_GPUGraphicsPipeline* findLamps = nullptr;
    SDL_GPUGraphicsPipeline* showLamps = nullptr;
    SDL_GPUGraphicsPipeline* reduce = nullptr;
    SDL_GPUGraphicsPipeline* mix = nullptr;
    SDL_GPUGraphicsPipeline* composite = nullptr;
};

BloomRenderer::Resources::~Resources() {
    ReleasePictures();
    ReleaseScenePipelines();
    Release(SDL_ReleaseGPUGraphicsPipeline, reduce);
    Release(SDL_ReleaseGPUGraphicsPipeline, mix);
    Release(SDL_ReleaseGPUTexture, noGrid);
    Release(SDL_ReleaseGPUSampler, smooth);
}

void BloomRenderer::Resources::ReleasePictures() {
    for (Picture* picture : {&found, &shown}) {
        Release(SDL_ReleaseGPUTexture, picture->texture);
    }
    for (Picture& level : levels) {
        Release(SDL_ReleaseGPUTexture, level.texture);
    }
    for (Picture& picture : mixed) {
        Release(SDL_ReleaseGPUTexture, picture.texture);
    }
}

void BloomRenderer::Resources::ReleaseScenePipelines() {
    for (SDL_GPUGraphicsPipeline** pipeline : {&findLamps, &showLamps, &composite}) {
        Release(SDL_ReleaseGPUGraphicsPipeline, *pipeline);
    }
}

SDL_GPUGraphicsPipeline* BloomRenderer::Resources::CreatePipeline(GpuShaderId fragment, SDL_GPUTextureFormat target,
    SDL_GPUSampleCount targetSamples, Blend blending) const {
    const bool drawsLamps = blending == Blend::Add;
    const SDL_GPUShaderFormat shaderFormat = ShaderFormat(device);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = render::CreateGpuShader(device, shaderFormat,
        drawsLamps ? GpuShaderId::BloomLampVertex : GpuShaderId::BloomVertex);
    info.fragment_shader = info.vertex_shader ? render::CreateGpuShader(device, shaderFormat, fragment) : nullptr;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (info.fragment_shader) {
        SDL_GPUColorTargetDescription description{};
        description.format = target;
        auto& blend = description.blend_state;
        blend.enable_blend = blending != Blend::None;
        blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        if (blending == Blend::OverScene) {
            // The glow takes its share of the way to white, so nothing passes white and nothing gets darker.
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
            blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        }
        SDL_GPUVertexBufferDescription buffer{};
        buffer.pitch = sizeof(LampVertex);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        const std::array<SDL_GPUVertexAttribute, 4> attributes{{
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(LampVertex, position)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(LampVertex, edge)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(LampVertex, plane)},
            {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(LampVertex, most)}}};
        if (drawsLamps) {
            info.vertex_input_state = {&buffer, 1, attributes.data(), static_cast<Uint32>(attributes.size())};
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

SDL_GPUTexture* BloomRenderer::Resources::CreateTexture(SDL_GPUTextureFormat textureFormat,
    SDL_GPUTextureUsageFlags usage, Extent size, SDL_GPUTextureType type) const {
    if (!SDL_GPUTextureSupportsFormat(device, textureFormat, type, usage)) {
        SDL_SetError("the device does not support texture format %d", static_cast<int>(textureFormat));
        return nullptr;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = type;
    info.format = textureFormat;
    info.usage = usage;
    info.width = static_cast<Uint32>(size.columns);
    info.height = static_cast<Uint32>(size.rows);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(device, &info);
}

bool BloomRenderer::Resources::CreateFixedParts(std::string& error) {
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = SDL_GPU_FILTER_LINEAR;
    info.mag_filter = SDL_GPU_FILTER_LINEAR;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smooth = SDL_CreateGPUSampler(device, &info);
    if (!smooth) {
        return SdlFailure(error, "Create the bloom sampler");
    }
    noGrid = CreateTexture(kUnreadFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER, {1, 1}, SDL_GPU_TEXTURETYPE_3D);
    if (!noGrid) {
        return SdlFailure(error, "Create the bloom texture for views without a grid");
    }
    reduce = CreatePipeline(GpuShaderId::BloomReduce, kLightFormat, SDL_GPU_SAMPLECOUNT_1, Blend::None);
    mix = reduce ? CreatePipeline(GpuShaderId::BloomMix, kLightFormat, SDL_GPU_SAMPLECOUNT_1, Blend::None) : nullptr;
    return mix || SdlFailure(error, "Create bloom pipelines");
}

bool BloomRenderer::Resources::CreateScenePipelines(SDL_GPUTextureFormat newFormat, SDL_GPUSampleCount newSamples,
    std::string& error) {
    if (composite && format == newFormat && samples == newSamples) {
        return true;
    }
    ReleaseScenePipelines();
    format = newFormat;
    samples = newSamples;
    const bool single = samples == SDL_GPU_SAMPLECOUNT_1;
    findLamps = CreatePipeline(single ? GpuShaderId::BloomFindLampsSingle : GpuShaderId::BloomFindLampsSamples,
        kLampFormat, SDL_GPU_SAMPLECOUNT_1, Blend::Add);
    showLamps = findLamps ? CreatePipeline(single ? GpuShaderId::BloomShowLampsSingle :
        GpuShaderId::BloomShowLampsSamples, kLampFormat, SDL_GPU_SAMPLECOUNT_1, Blend::Add) : nullptr;
    // Last, because its presence says that all are there.
    composite = showLamps ? CreatePipeline(GpuShaderId::BloomComposite, format, samples, Blend::OverScene) : nullptr;
    return composite || SdlFailure(error, "Create bloom pipelines for the scene");
}

bool BloomRenderer::Resources::EnsurePictures(Extent largest, std::string& error) {
    // The last one says that all are there.
    if (mixed.back().texture && found.size == largest) {
        return true;
    }
    ReleasePictures();
    bool complete = CreatePicture(found, kLampFormat, largest) && CreatePicture(shown, kLampFormat, largest);
    Extent size = largest;
    for (Picture& level : levels) {
        size = {(size.columns + 1) / 2, (size.rows + 1) / 2};
        complete = complete && CreatePicture(level, kLightFormat, size);
    }
    for (std::size_t index = 0; index < mixed.size(); ++index) {
        complete = complete && CreatePicture(mixed[index], kLightFormat, levels[index + 1].size);
    }
    if (complete) {
        return true;
    }
    SdlFailure(error, "Create bloom targets");
    ReleasePictures();
    return false;
}

bool BloomRenderer::Resources::DrawLamps(render::GpuSession& session, SDL_GPUGraphicsPipeline* pipeline,
    const Picture& target, std::size_t vertices, const SDL_GPUTextureSamplerBinding* textures, Uint32 textureCount,
    const BloomConstants& constants, const LampFog* fog, std::string& error) const {
    SDL_GPUBufferBinding binding{};
    if (!session.UploadEffectVertices(triangles.vertices.data(), vertices * sizeof(LampVertex), binding, error)) {
        return false;
    }
    SDL_GPUCommandBuffer* command = session.Commands(error);
    if (!command) {
        return false;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = target.texture;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    GpuEffectPass pass;
    if (!pass.Begin(command, &color, 1, nullptr, error)) {
        return false;
    }
    session.CountRenderPass();
    SDL_BindGPUGraphicsPipeline(pass.Handle(), pipeline);
    if (!pass.BindFragmentTextures(0, textures, textureCount, error)) {
        return false;
    }
    SDL_BindGPUVertexBuffers(pass.Handle(), 0, &binding, 1);
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    if (fog) {
        render::PushEffectFog(command, fog->view, fog->scene);
    }
    SDL_DrawGPUPrimitives(pass.Handle(), static_cast<Uint32>(vertices), 1, 0, 0);
    return true;
}

bool BloomRenderer::Resources::DrawPicture(render::GpuSession& session, SDL_GPUGraphicsPipeline* pipeline,
    const Picture& target, const Picture& first, const Picture* second, BloomConstants constants,
    std::string& error) const {
    SDL_GPUCommandBuffer* command = session.Commands(error);
    if (!command) {
        return false;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = target.texture;
    color.load_op = SDL_GPU_LOADOP_DONT_CARE;
    color.store_op = SDL_GPU_STOREOP_STORE;
    GpuEffectPass pass;
    if (!pass.Begin(command, &color, 1, nullptr, error)) {
        return false;
    }
    session.CountRenderPass();
    SDL_BindGPUGraphicsPipeline(pass.Handle(), pipeline);
    const std::array<SDL_GPUTextureSamplerBinding, 2> textures{{{first.texture, smooth},
        {second ? second->texture : nullptr, smooth}}};
    if (!pass.BindFragmentTextures(0, textures.data(), second ? 2 : 1, error)) {
        return false;
    }
    SetTexels(constants, first.size);
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    return true;
}

bool BloomRenderer::Resources::FindLamps(render::GpuSession& session, const BloomFrame& frame, std::string& error) {
    if (!EnsurePictures({grid.columns, grid.rows}, error)) {
        return false;
    }
    if (triangles.earlyVertices == 0) {
        return true;
    }
    const std::uint64_t start = session.EffectClock();
    if (!session.ResolveScene(error)) {
        return false;
    }
    const render::GpuEffectAccess access = session.EffectAccess();
    const std::array<SDL_GPUTextureSamplerBinding, 2> textures{{{access.color, smooth}, {access.depth, smooth}}};
    if (!DrawLamps(session, findLamps, found, triangles.earlyVertices, textures.data(),
        static_cast<Uint32>(textures.size()), MakeSceneConstants(frame, access, grid), nullptr, error)) {
        return false;
    }
    session.CountEffectDraw(start, false);
    return true;
}

bool BloomRenderer::Resources::DrawPasses(render::GpuSession& session, const BloomFrame& frame,
    const render::SceneFog& fog, std::string& error) {
    const std::uint64_t start = session.EffectClock();
    if (!session.ResolveScene(error)) {
        return false;
    }
    const render::GpuEffectAccess access = session.EffectAccess();
    BloomConstants constants = MakeSceneConstants(frame, access, grid);
    const auto fogTextures = render::EffectFogTextures(fog, {noGrid, smooth});
    const std::array<SDL_GPUTextureSamplerBinding, 6> textures{{{access.color, smooth}, {access.depth, smooth},
        {found.texture, smooth}, fogTextures[0], fogTextures[1], fogTextures[2]}};
    const LampFog lampFog{frame.view.fog, fog};
    if (!DrawLamps(session, showLamps, shown, triangles.vertices.size(), textures.data(),
        static_cast<Uint32>(textures.size()), constants, &lampFog, error)) {
        return false;
    }
    const Picture* larger = &shown;
    for (const Picture& level : levels) {
        if (!DrawPicture(session, reduce, level, *larger, nullptr, constants, error)) {
            return false;
        }
        larger = &level;
    }
    const Picture* smaller = &levels.back();
    constants.values[0] = kShares.back();
    for (std::size_t index = mixed.size(); index-- > 0;) {
        constants.values[1] = kShares[index];
        if (!DrawPicture(session, mix, mixed[index], *smaller, &levels[index + 1], constants, error)) {
            return false;
        }
        smaller = &mixed[index];
        constants.values[0] = 1.0f;
    }

    SDL_GPUCommandBuffer* command = session.Commands(error);
    if (!command) {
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
    const SDL_Rect scissor = ReachOf(triangles, frame.view.viewport, grid);
    SDL_SetGPUScissor(pass.Handle(), &scissor);
    SDL_BindGPUGraphicsPipeline(pass.Handle(), composite);
    const SDL_GPUTextureSamplerBinding texture{smaller->texture, smooth};
    if (!pass.BindFragmentTextures(0, &texture, 1, error)) {
        return false;
    }
    SetTexels(constants, smaller->size);
    constants.values[2] = kLampTexelsOfGlow * static_cast<float>(grid.pixels);
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    session.CountEffectDraw(start);
    return true;
}

BloomRenderer::BloomRenderer() = default;

BloomRenderer::~BloomRenderer() = default;

bool BloomRenderer::Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples,
    std::string& error) {
    if (!device) {
        error = "bloom needs a graphics device";
        return false;
    }
    if (resources_ && resources_->device != device) {
        error = "bloom still belongs to another graphics device";
        return false;
    }
    const bool created = !resources_;
    if (created) {
        resources_ = std::make_unique<Resources>(device);
    }
    if ((created && !resources_->CreateFixedParts(error)) ||
        !resources_->CreateScenePipelines(format, samples, error)) {
        Release();
        return false;
    }
    resources_->ready = true;
    return true;
}

bool BloomRenderer::Ready() const {
    return resources_ && resources_->ready;
}

bool BloomRenderer::FindLamps(render::GpuSession& session, const render::GpuEffectAccess& access,
    const BloomFrame& frame, const BloomLamps& lamps, std::string& error) {
    if (!Ready()) {
        error = "bloom is not prepared";
        return false;
    }
    resources_->hasLamps = false;
    if (!ValidFrame(frame, access, error)) {
        return false;
    }
    resources_->lampsOf = frame.view.viewport;
    resources_->triangles = {};
    const bool hasGlow = frame.strength > 0.0f && !IsTooSmall(frame.view.viewport);
    if (!hasGlow || !frame.isNextPicture) {
        resources_->lights = {};
    }
    if (hasGlow) {
        resources_->grid = GridOf(frame.view.viewport);
        resources_->triangles = MakeLampTriangles(lamps, frame.view, resources_->grid, resources_->lights);
    }
    // The scene may have another sample count since the last call.
    if (!resources_->triangles.vertices.empty() &&
        (!Prepare(access.device, resources_->format, access.samples, error) ||
            !resources_->FindLamps(session, frame, error))) {
        return false;
    }
    resources_->hasLamps = true;
    return true;
}

bool BloomRenderer::Draw(render::GpuSession& session, const render::GpuEffectAccess& access, const BloomFrame& frame,
    const render::SceneFog& fog, std::string& error) {
    if (!Ready()) {
        error = "bloom is not prepared";
        return false;
    }
    if (!ValidFrame(frame, access, error)) {
        return false;
    }
    if (!resources_->hasLamps || !IsSameView(resources_->lampsOf, frame.view.viewport)) {
        error = "nobody has looked for the lamps of the view";
        return false;
    }
    resources_->hasLamps = false;
    if (resources_->triangles.vertices.empty()) {
        return true;
    }
    return Prepare(access.device, resources_->format, access.samples, error) &&
        resources_->DrawPasses(session, frame, fog, error);
}

void BloomRenderer::Release() {
    resources_.reset();
}

} // namespace bloom
} // namespace cse
