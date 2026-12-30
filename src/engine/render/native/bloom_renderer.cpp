#include "bloom_renderer.h"
#include "gpu_effect_access.h"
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
    float view[4];
    float bounds[4];
    float target[4];
    float texels[4];
    float values[4];
};
static_assert(sizeof(BloomConstants) == 80, "Bloom uniform layout");

constexpr Uint32 kTriangleVertices = 3;
constexpr Uint32 kMostTextures = 2;

constexpr SDL_GPUTextureFormat kLightFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureUsageFlags kTargetUsage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

// About the rows of the largest small pictures, which gives the glow nearly the same size in the view at every
// resolution. Their texels cover whole pixels: otherwise the glow of a small lamp pulses while the view turns.
constexpr int kRows = 270;
constexpr std::size_t kLevels = 5;
// In each direction. Up to here a texel reads its pixels one by one, so that each is a lamp or none.
constexpr int kMostSingleReads = 6;
// Of the levels 1 to 3 in the glow. The first is the narrowest. shared/bloom.h adds the smallest level.
constexpr std::array<float, 3> kShares{{0.05f, 0.20f, 0.30f}};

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

// The pixels of the view that a texel of the largest small pictures covers in each direction.
int PixelsOfTexel(const render::EffectViewport& viewport) {
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(viewport.height) / kRows)));
}

// The largest small pictures of a view.
Extent LargestLevel(const render::EffectViewport& viewport) {
    const int rows = static_cast<int>(std::lround(static_cast<double>(viewport.height) / PixelsOfTexel(viewport)));
    const double columns = static_cast<double>(rows) * viewport.width / viewport.height;
    return {std::max(1, static_cast<int>(std::lround(columns))), rows};
}

// In each direction, for one texel of the largest level. A read between pixels takes the mean of 2x2.
int ReadsOf(const render::EffectViewport& viewport) {
    const int pixels = PixelsOfTexel(viewport);
    return pixels <= kMostSingleReads ? pixels : (pixels + 1) / 2;
}

bool ValidFrame(const BloomFrame& frame, const render::GpuEffectAccess& access, std::string& error) {
    const render::EffectViewport& viewport = frame.viewport;
    if (viewport.x < 0 || viewport.y < 0 || viewport.width < BloomRenderer::kSmallestView ||
        viewport.height < BloomRenderer::kSmallestView ||
        static_cast<std::uint64_t>(viewport.x) + static_cast<unsigned>(viewport.width) > access.width ||
        static_cast<std::uint64_t>(viewport.y) + static_cast<unsigned>(viewport.height) > access.height) {
        error = "the view of the bloom is too small or does not lie in the scene";
        return false;
    }
    // Written so that a value that is not a number fails.
    if (!(frame.strength >= 0.0f && frame.strength <= 1.0f)) {
        error = "the strength of the bloom is not usable";
        return false;
    }
    return true;
}

// For a pass that covers a whole target.
BloomConstants MakeConstants(Extent target) {
    BloomConstants constants{};
    constants.target[2] = 1.0f / static_cast<float>(target.columns);
    constants.target[3] = 1.0f / static_cast<float>(target.rows);
    return constants;
}

void SetTexel(float* texel, Extent texture) {
    texel[0] = 1.0f / static_cast<float>(texture.columns);
    texel[1] = 1.0f / static_cast<float>(texture.rows);
}

// For the passes that read the scene.
BloomConstants MakeSceneConstants(const BloomFrame& frame, const render::GpuEffectAccess& access, Extent target) {
    constexpr float kHalfPixel = 0.5f;
    const render::EffectViewport& viewport = frame.viewport;
    const float left = static_cast<float>(viewport.x);
    const float top = static_cast<float>(viewport.y);
    const float columns = static_cast<float>(viewport.width);
    const float rows = static_cast<float>(viewport.height);
    const float sceneColumns = static_cast<float>(access.width);
    const float sceneRows = static_cast<float>(access.height);
    BloomConstants constants = MakeConstants(target);
    constants.view[0] = left / sceneColumns;
    constants.view[1] = top / sceneRows;
    constants.view[2] = columns / sceneColumns;
    constants.view[3] = rows / sceneRows;
    constants.bounds[0] = (left + kHalfPixel) / sceneColumns;
    constants.bounds[1] = (top + kHalfPixel) / sceneRows;
    constants.bounds[2] = (left + columns - kHalfPixel) / sceneColumns;
    constants.bounds[3] = (top + rows - kHalfPixel) / sceneRows;
    constants.values[0] = static_cast<float>(ReadsOf(viewport));
    return constants;
}

} // namespace

struct BloomRenderer::Resources {
    explicit Resources(SDL_GPUDevice* owner) : device(owner) {
    }
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    bool CreateFixedParts(std::string& error);
    bool CreateScenePipeline(SDL_GPUTextureFormat newFormat, SDL_GPUSampleCount newSamples, std::string& error);
    bool EnsurePictures(Extent largest, std::string& error);
    bool HasLampsOf(Extent largest) const {
        return hasLamps && lamps.size == largest;
    }
    bool FindLamps(render::GpuSession& session, const BloomFrame& frame, std::string& error);
    bool DrawPasses(render::GpuSession& session, const BloomFrame& frame, std::string& error);

    SDL_GPUDevice* device;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    // Set when every pipeline exists.
    bool ready = false;
    // Whether lamps holds those of the view that is being drawn.
    bool hasLamps = false;

private:
    struct Picture {
        SDL_GPUTexture* texture = nullptr;
        Extent size;
    };

    SDL_GPUGraphicsPipeline* CreatePipeline(GpuShaderId fragment, SDL_GPUTextureFormat target,
        SDL_GPUSampleCount targetSamples, bool overScene) const;
    bool CreatePicture(Picture& picture, Extent size) const;
    // Draws one triangle over a small picture. The second source is optional.
    bool DrawPicture(render::GpuSession& session, SDL_GPUGraphicsPipeline* pipeline, const Picture& target,
        SDL_GPUTexture* first, SDL_GPUTexture* second, const BloomConstants& constants, std::string& error) const;
    // The scene as it looks now, without its samples.
    SDL_GPUTexture* ReadableScene(render::GpuSession& session, std::string& error) const;
    void ReleasePictures();

    template<typename Handle>
    void Release(void (*release)(SDL_GPUDevice*, Handle*), Handle*& handle) const {
        if (handle) {
            release(device, handle);
            handle = nullptr;
        }
    }

    SDL_GPUSampler* smooth = nullptr;

    Picture lamps;
    // The lamps that are still in view, and the same smaller and smaller.
    std::array<Picture, kLevels> levels;
    // The levels 3 and 2 together, in the size of level 2, and then with level 1 in the size of that.
    Picture mixedTwo;
    Picture mixedOne;
    Picture glow;

    SDL_GPUGraphicsPipeline* findLamps = nullptr;
    SDL_GPUGraphicsPipeline* keepVisible = nullptr;
    SDL_GPUGraphicsPipeline* reduce = nullptr;
    SDL_GPUGraphicsPipeline* mix = nullptr;
    SDL_GPUGraphicsPipeline* makeGlow = nullptr;
    SDL_GPUGraphicsPipeline* composite = nullptr;
};

BloomRenderer::Resources::~Resources() {
    ReleasePictures();
    for (SDL_GPUGraphicsPipeline** pipeline : {&findLamps, &keepVisible, &reduce, &mix, &makeGlow, &composite}) {
        Release(SDL_ReleaseGPUGraphicsPipeline, *pipeline);
    }
    Release(SDL_ReleaseGPUSampler, smooth);
}

void BloomRenderer::Resources::ReleasePictures() {
    hasLamps = false;
    for (Picture* picture : {&lamps, &mixedTwo, &mixedOne, &glow}) {
        Release(SDL_ReleaseGPUTexture, picture->texture);
    }
    for (Picture& level : levels) {
        Release(SDL_ReleaseGPUTexture, level.texture);
    }
}

SDL_GPUGraphicsPipeline* BloomRenderer::Resources::CreatePipeline(GpuShaderId fragment, SDL_GPUTextureFormat target,
    SDL_GPUSampleCount targetSamples, bool overScene) const {
    const SDL_GPUShaderFormat shaderFormat = ShaderFormat(device);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = render::CreateGpuShader(device, shaderFormat, GpuShaderId::BloomVertex);
    info.fragment_shader = info.vertex_shader ? render::CreateGpuShader(device, shaderFormat, fragment) : nullptr;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (info.fragment_shader) {
        SDL_GPUColorTargetDescription description{};
        description.format = target;
        if (overScene) {
            // The glow takes its share of the way to white, so nothing passes white and nothing gets darker.
            auto& blend = description.blend_state;
            blend.enable_blend = true;
            blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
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
    struct Part {
        SDL_GPUGraphicsPipeline*& pipeline;
        GpuShaderId fragment;
    };
    for (const Part& part : {Part{findLamps, GpuShaderId::BloomFindLamps},
        Part{keepVisible, GpuShaderId::BloomKeepVisible}, Part{reduce, GpuShaderId::BloomReduce},
        Part{mix, GpuShaderId::BloomMix}, Part{makeGlow, GpuShaderId::BloomGlow}}) {
        part.pipeline = CreatePipeline(part.fragment, kLightFormat, SDL_GPU_SAMPLECOUNT_1, false);
        if (!part.pipeline) {
            return SdlFailure(error, "Create bloom pipelines");
        }
    }
    return true;
}

bool BloomRenderer::Resources::CreateScenePipeline(SDL_GPUTextureFormat newFormat, SDL_GPUSampleCount newSamples,
    std::string& error) {
    if (composite && format == newFormat && samples == newSamples) {
        return true;
    }
    Release(SDL_ReleaseGPUGraphicsPipeline, composite);
    format = newFormat;
    samples = newSamples;
    composite = CreatePipeline(GpuShaderId::BloomComposite, format, samples, true);
    return composite || SdlFailure(error, "Create the bloom pipeline for the scene");
}

bool BloomRenderer::Resources::CreatePicture(Picture& picture, Extent size) const {
    if (!SDL_GPUTextureSupportsFormat(device, kLightFormat, SDL_GPU_TEXTURETYPE_2D, kTargetUsage)) {
        SDL_SetError("the device does not support texture format %d", static_cast<int>(kLightFormat));
        return false;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = kLightFormat;
    info.usage = kTargetUsage;
    info.width = static_cast<Uint32>(size.columns);
    info.height = static_cast<Uint32>(size.rows);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    picture.size = size;
    picture.texture = SDL_CreateGPUTexture(device, &info);
    return picture.texture != nullptr;
}

bool BloomRenderer::Resources::EnsurePictures(Extent largest, std::string& error) {
    // The glow is made last, so its presence says that all are there.
    if (glow.texture && glow.size == largest) {
        return true;
    }
    ReleasePictures();
    const auto half = [](Extent size) {
        return Extent{(size.columns + 1) / 2, (size.rows + 1) / 2};
    };
    bool complete = CreatePicture(lamps, largest);
    Extent size = largest;
    for (std::size_t level = 0; complete && level < kLevels; ++level) {
        complete = CreatePicture(levels[level], size);
        size = half(size);
    }
    complete = complete && CreatePicture(mixedTwo, levels[2].size) && CreatePicture(mixedOne, levels[1].size) &&
        CreatePicture(glow, largest);
    if (complete) {
        return true;
    }
    SdlFailure(error, "Create bloom targets");
    ReleasePictures();
    return false;
}

bool BloomRenderer::Resources::DrawPicture(render::GpuSession& session, SDL_GPUGraphicsPipeline* pipeline,
    const Picture& target, SDL_GPUTexture* first, SDL_GPUTexture* second, const BloomConstants& constants,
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
    const std::array<SDL_GPUTextureSamplerBinding, kMostTextures> textures{{{first, smooth}, {second, smooth}}};
    if (!pass.BindFragmentTextures(0, textures.data(), second ? 2 : 1, error)) {
        return false;
    }
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    return true;
}

SDL_GPUTexture* BloomRenderer::Resources::ReadableScene(render::GpuSession& session, std::string& error) const {
    return session.ResolveScene(error) ? session.EffectAccess().color : nullptr;
}

bool BloomRenderer::Resources::FindLamps(render::GpuSession& session, const BloomFrame& frame, std::string& error) {
    hasLamps = false;
    if (!EnsurePictures(LargestLevel(frame.viewport), error)) {
        return false;
    }
    SDL_GPUTexture* scene = ReadableScene(session, error);
    hasLamps = scene && DrawPicture(session, findLamps, lamps, scene, nullptr,
        MakeSceneConstants(frame, session.EffectAccess(), lamps.size), error);
    return hasLamps;
}

bool BloomRenderer::Resources::DrawPasses(render::GpuSession& session, const BloomFrame& frame, std::string& error) {
    const std::uint64_t start = session.EffectClock();
    SDL_GPUTexture* scene = ReadableScene(session, error);
    const render::GpuEffectAccess access = session.EffectAccess();
    if (!scene || !DrawPicture(session, keepVisible, levels[0], scene, lamps.texture,
        MakeSceneConstants(frame, access, levels[0].size), error)) {
        return false;
    }
    for (std::size_t level = 1; level < kLevels; ++level) {
        const Picture& larger = levels[level - 1];
        BloomConstants constants = MakeConstants(levels[level].size);
        SetTexel(constants.texels, larger.size);
        if (!DrawPicture(session, reduce, levels[level], larger.texture, nullptr, constants, error)) {
            return false;
        }
    }
    const auto drawMix = [&](const Picture& target, const Picture& smaller, float smallerShare, const Picture& same,
        float sameShare) {
        BloomConstants constants = MakeConstants(target.size);
        SetTexel(constants.texels, smaller.size);
        constants.values[1] = smallerShare;
        constants.values[2] = sameShare;
        return DrawPicture(session, mix, target, smaller.texture, same.texture, constants, error);
    };
    BloomConstants constants = MakeConstants(glow.size);
    const Picture& smallest = levels[kLevels - 1];
    SetTexel(constants.texels, mixedOne.size);
    SetTexel(constants.texels + 2, smallest.size);
    constants.values[3] = frame.strength;
    if (!drawMix(mixedTwo, levels[3], kShares[2], levels[2], kShares[1]) ||
        !drawMix(mixedOne, mixedTwo, 1.0f, levels[1], kShares[0]) ||
        !DrawPicture(session, makeGlow, glow, mixedOne.texture, smallest.texture, constants, error)) {
        return false;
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
    const render::EffectViewport& viewport = frame.viewport;
    const SDL_Rect scissor{viewport.x, viewport.y, viewport.width, viewport.height};
    SDL_SetGPUScissor(pass.Handle(), &scissor);
    SDL_BindGPUGraphicsPipeline(pass.Handle(), composite);
    const SDL_GPUTextureSamplerBinding texture{glow.texture, smooth};
    if (!pass.BindFragmentTextures(0, &texture, 1, error)) {
        return false;
    }
    constants = MakeConstants({viewport.width, viewport.height});
    constants.target[0] = static_cast<float>(viewport.x);
    constants.target[1] = static_cast<float>(viewport.y);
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
        !resources_->CreateScenePipeline(format, samples, error)) {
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
    const BloomFrame& frame, std::string& error) {
    if (!Ready()) {
        error = "bloom is not prepared";
        return false;
    }
    resources_->hasLamps = false;
    // The scene may have another sample count since the last call.
    return ValidFrame(frame, access, error) && Prepare(access.device, resources_->format, access.samples, error) &&
        resources_->FindLamps(session, frame, error);
}

bool BloomRenderer::Draw(render::GpuSession& session, const render::GpuEffectAccess& access, const BloomFrame& frame,
    std::string& error) {
    if (!Ready()) {
        error = "bloom is not prepared";
        return false;
    }
    if (!ValidFrame(frame, access, error)) {
        return false;
    }
    const Extent largest = LargestLevel(frame.viewport);
    if (!resources_->HasLampsOf(largest)) {
        error = "nobody has looked for the lamps of the view";
        return false;
    }
    resources_->hasLamps = false;
    return Prepare(access.device, resources_->format, access.samples, error) &&
        resources_->DrawPasses(session, frame, error);
}

void BloomRenderer::Release() {
    resources_.reset();
}

} // namespace bloom
} // namespace cse
