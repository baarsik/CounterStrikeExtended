#include "soft_smoke_renderer.h"
#include "gpu_device.h"
#include "gpu_effect_access.h"
#include "gpu_effect_pass.h"
#include "gpu_session.h"
#include "gpu_shader_catalog.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>

namespace cse {
namespace softsmoke {
namespace {

using render::GpuEffectPass;
using render::GpuShaderId;

// The uniform block of shared/soft_smoke.h, which explains the members.
struct SmokeConstants {
    float forward[4];
    float right[4];
    float up[4];
    float noiseOrigin[4];
    float viewport[4];
    float depthRange[4];
    float texels[4];
    float tiles[4];
    float limits[4];
};
static_assert(sizeof(SmokeConstants) == 144, "Smoke uniform layout");

// The same for its second block.
struct SmokeFogConstants {
    float color[4];
    float viewport[4];
    float kind[4];
};
static_assert(sizeof(SmokeFogConstants) == 48, "Smoke fog uniform layout");

constexpr Uint32 kTriangleVertices = 3;

// Textures ------------------------------------------------------------------------------------------------------------

constexpr SDL_GPUTextureFormat kDepthRangeFormat = SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
constexpr SDL_GPUTextureFormat kSmokeFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kVisibleFormat = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
constexpr SDL_GPUTextureFormat kPuffFormat = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
// SDL does not let shaders sample integers, so each word is a texel of four bytes.
constexpr SDL_GPUTextureFormat kWordFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kSpriteFormat = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
constexpr SDL_GPUTextureFormat kNoiseFormat = SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
constexpr SDL_GPUTextureUsageFlags kTargetUsage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

// The shaders repeat these widths. A row of either texture has 4096 bytes.
constexpr std::size_t kWordsPerRow = 1024;
constexpr std::size_t kPuffsPerRow = 64;
constexpr std::size_t kTexelsPerPuff = 4;
constexpr std::size_t kWordRowBytes = kWordsPerRow * sizeof(std::uint32_t);
constexpr std::size_t kPuffRowBytes = kPuffsPerRow * sizeof(PuffConstants);
// The client library cannot hold more puffs. The textures have room for them from the start, and grow if it changes.
constexpr std::size_t kUsualMostPuffs = 1875;

// Direct3D 12 copies rows and pictures at these alignments; the other backends take any.
constexpr std::size_t kRowAlignment = 256;
constexpr std::size_t kPictureAlignment = 512;
static_assert(kWordRowBytes % kRowAlignment == 0 && kPuffRowBytes % kRowAlignment == 0, "Rows are copied as they are");
static_assert(NoiseSize * NoiseChannels % kRowAlignment == 0, "Rows of the noise are copied as they are");

// Pixels of the scene along the edge of a texel.
constexpr int kHalfSize = 2;
constexpr int kQuarterSize = 4;

// How far off the smoke texels may be for the composite to use them, in levels of a white background or of grey: what
// they leave open about a depth, and how much tau and the light differ between the four around a pixel. The gap is how
// far a pixel may lie from the texels that know its depth. Beyond any of these it goes through the puffs. The picture
// then stays within 2 levels at high quality and 7 at low.
struct TexelLimits {
    float unknown;
    float spread;
    float shading;
    float gap; // Units
};
constexpr TexelLimits kHighLimits{2.0f, 5.0f, 2.0f, 0.5f};
constexpr TexelLimits kLowLimits{6.0f, 20.0f, 10.0f, 1.0f};
constexpr float kLevels = 255.0f;
// Larger texels, in units at the nearest puff, skip details of the smoke. The limits shrink as they grow, and very
// large ones, which only a picture of a few pixels has, are never used.
constexpr float kFineTexel = 2.0f;
constexpr float kLargestTexel = 40.0f;
constexpr float kNearestCounted = 64.0f; // Closer puffs also have parts at this distance.
constexpr float kNoLight = -1.0f; // Less than any difference

// The size of the noise in units of the game, and how fast it rises. The shaders repeat the size.
constexpr double kNoiseUnits[3] = {288.0, 288.0, 201.6};
constexpr double kNoiseRise = 6.0;

constexpr std::size_t DivideUp(std::size_t value, std::size_t divisor) {
    return (value + divisor - 1) / divisor;
}

constexpr int DivideUp(int value, int divisor) {
    return (value + divisor - 1) / divisor;
}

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

SDL_GPUTexture* CreateTexture(SDL_GPUDevice* device, SDL_GPUTextureType type, SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage, std::size_t width, std::size_t height, std::size_t layers) {
    if (!SDL_GPUTextureSupportsFormat(device, format, type, usage)) {
        SDL_SetError("the device does not support texture format %d", static_cast<int>(format));
        return nullptr;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = type;
    info.format = format;
    info.usage = usage;
    info.width = static_cast<Uint32>(width);
    info.height = static_cast<Uint32>(height);
    info.layer_count_or_depth = static_cast<Uint32>(layers);
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(device, &info);
}

SDL_GPUSampler* CreateSampler(SDL_GPUDevice* device, SDL_GPUFilter filter, SDL_GPUSamplerAddressMode address) {
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = address;
    info.address_mode_v = address;
    info.address_mode_w = address;
    return SDL_CreateGPUSampler(device, &info);
}

// One picture or volume from a buffer to a texture. Older content of the texture may still be in use, so this replaces
// all of it. The rows follow each other without a gap, because SDL's Metal driver ignores any other row length.
void Upload(SDL_GPUCopyPass* copy, SDL_GPUTransferBuffer* buffer, std::size_t offset, SDL_GPUTexture* texture,
    std::size_t width, std::size_t height, std::size_t depth) {
    SDL_GPUTextureTransferInfo source{};
    source.transfer_buffer = buffer;
    source.offset = static_cast<Uint32>(offset);
    source.pixels_per_row = static_cast<Uint32>(width);
    source.rows_per_layer = static_cast<Uint32>(height);
    SDL_GPUTextureRegion target{};
    target.texture = texture;
    target.w = static_cast<Uint32>(width);
    target.h = static_cast<Uint32>(height);
    target.d = static_cast<Uint32>(depth);
    SDL_UploadToGPUTexture(copy, &source, &target, true);
}

SDL_GPUTransferBuffer* CreateUploadBuffer(SDL_GPUDevice* device, std::size_t bytes) {
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = static_cast<Uint32>(bytes);
    return SDL_CreateGPUTransferBuffer(device, &info);
}

// Part of a pass's target. Empty if nothing is in it.
struct Area {
    int left;
    int top;
    int right;
    int bottom;
};

struct Extent {
    int columns;
    int rows;
};

Extent Shrink(Extent extent, int divisor) {
    return {DivideUp(extent.columns, divisor), DivideUp(extent.rows, divisor)};
}

// The texels of a target with so many pixels in each that touch the area, with a border around them.
Area Shrink(const Area& area, int divisor, int border, Extent extent) {
    return {std::max(area.left / divisor - border, 0), std::max(area.top / divisor - border, 0),
        std::min(DivideUp(area.right, divisor) + border, extent.columns),
        std::min(DivideUp(area.bottom, divisor) + border, extent.rows)};
}

bool ValidFrame(const SoftSmokeFrame& frame, const render::GpuEffectAccess& access, std::string& error) {
    const auto& tiles = frame.tiles;
    const auto& viewport = frame.viewport;
    const auto& bounds = tiles.bounds;
    if (viewport.x < 0 || viewport.y < 0 || viewport.width <= 0 || viewport.height <= 0 ||
        static_cast<std::uint64_t>(viewport.x) + static_cast<unsigned>(viewport.width) > access.width ||
        static_cast<std::uint64_t>(viewport.y) + static_cast<unsigned>(viewport.height) > access.height) {
        error = "the view of the smoke does not lie in the scene";
        return false;
    }
    if (tiles.columns != DivideUp(viewport.width, TileLists::TileSize) ||
        tiles.rows != DivideUp(viewport.height, TileLists::TileSize) ||
        tiles.wordsPerTile != DivideUp(frame.puffs.size(), TileLists::PuffsPerWord) ||
        tiles.words.size() != static_cast<std::size_t>(tiles.columns) * tiles.rows * tiles.wordsPerTile ||
        bounds.left < 0 || bounds.top < 0 || bounds.right > viewport.width || bounds.bottom > viewport.height) {
        error = "the tile lists of the smoke do not fit its view";
        return false;
    }
    const auto& sprite = frame.sprite;
    if (!sprite || sprite->width == 0 || sprite->height == 0 || sprite->frames == 0 ||
        sprite->pixels.size() != static_cast<std::size_t>(sprite->width) * sprite->height * sprite->frames) {
        error = "the smoke has no sprite";
        return false;
    }
    if (!(frame.nearPlane > 0.0f && frame.farPlane > frame.nearPlane) || frame.depthRange[0] == frame.depthRange[1]) {
        error = "the depths of the smoke's view are not usable";
        return false;
    }
    return true;
}

SmokeConstants MakeConstants(const SoftSmokeFrame& frame, SDL_GPUSampleCount samples) {
    SmokeConstants constants{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        constants.forward[axis] = frame.forward[axis];
        constants.right[axis] = frame.right[axis] * frame.tanHalfWidth;
        constants.up[axis] = frame.up[axis] * frame.tanHalfHeight;
        // The noise repeats, so whole tiles do not matter, and small numbers keep their precision.
        const double rise = axis == 2 ? static_cast<double>(frame.time) * kNoiseRise : 0.0;
        const double place = (frame.eye[axis] - rise) / kNoiseUnits[axis];
        constants.noiseOrigin[axis] = static_cast<float>(place - std::floor(place));
    }
    constants.viewport[0] = static_cast<float>(frame.viewport.x);
    constants.viewport[1] = static_cast<float>(frame.viewport.y);
    constants.viewport[2] = static_cast<float>(frame.viewport.width);
    constants.viewport[3] = static_cast<float>(frame.viewport.height);
    constants.depthRange[0] = frame.depthRange[0];
    constants.depthRange[1] = 1.0f / (frame.depthRange[1] - frame.depthRange[0]);
    constants.depthRange[2] = frame.nearPlane;
    constants.depthRange[3] = frame.farPlane;
    constants.tiles[0] = static_cast<float>(frame.tiles.columns);
    constants.tiles[1] = static_cast<float>(frame.tiles.rows);
    constants.tiles[2] = static_cast<float>(frame.tiles.wordsPerTile);
    constants.tiles[3] = static_cast<float>(TileLists::TileSize);
    // SDL_GPUSampleCount counts in powers of two.
    constants.right[3] = static_cast<float>(1u << static_cast<unsigned>(samples));
    return constants;
}

SmokeFogConstants MakeFogConstants(const SmokeFog& fog, const render::SceneFog& scene) {
    SmokeFogConstants constants{};
    std::copy(std::begin(fog.color), std::end(fog.color), constants.color);
    constants.color[3] = fog.density;
    std::copy(scene.constants.viewport.begin(), scene.constants.viewport.end(), constants.viewport);
    constants.kind[0] = static_cast<float>(scene.grid ? fog.kind : SmokeFogKind::Flat);
    return constants;
}

void SetSource(SmokeConstants& constants, Extent source) {
    constants.texels[0] = static_cast<float>(source.columns);
    constants.texels[1] = static_cast<float>(source.rows);
}

void SetTexels(SmokeConstants& constants, const SoftSmokeFrame& frame, int pixelsPerTexel) {
    float nearest = frame.farPlane;
    for (const PuffConstants& puff : frame.puffs) {
        nearest = std::min(nearest, std::max(std::sqrt(puff.distanceSquared) - puff.halfSide, kNearestCounted));
    }
    const float edge = static_cast<float>(pixelsPerTexel) * 2.0f * frame.tanHalfWidth /
        static_cast<float>(frame.viewport.width);
    const float texelSize = edge * nearest;
    const float finer = std::min(kFineTexel / std::max(texelSize, kFineTexel), 1.0f);
    const TexelLimits& limits = frame.quality == SmokeQualityLow ? kLowLimits : kHighLimits;
    constants.forward[3] = static_cast<float>(pixelsPerTexel);
    constants.texels[2] = edge;
    constants.limits[0] = limits.unknown / kLevels;
    constants.limits[1] = limits.spread * finer / kLevels;
    constants.limits[2] = texelSize > kLargestTexel ? kNoLight : limits.shading * finer / kLevels;
    constants.limits[3] = limits.gap;
}

} // namespace

struct SoftSmokeRenderer::Resources {
    // A texture whose rows have a fixed width and that grows downward.
    struct Table {
        SDL_GPUTexture* texture = nullptr;
        std::size_t rows = 0;
    };

    explicit Resources(SDL_GPUDevice* owner) : device(owner) {
    }
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    bool CreateFixedParts(std::string& error);
    bool CreateScenePipelines(SDL_GPUTextureFormat newFormat, SDL_GPUSampleCount newSamples, std::string& error);
    bool CreateTargets(std::uint32_t newWidth, std::uint32_t newHeight, std::string& error);
    bool UploadFrame(render::GpuSession& session, const SoftSmokeFrame& frame, std::string& error);
    bool DrawPasses(render::GpuSession& session, const render::GpuEffectAccess& access, const SoftSmokeFrame& frame,
        std::string& error);

    SDL_GPUDevice* device;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // Set when everything exists.
    bool ready = false;

private:
    bool CreateNoise(std::string& error);
    bool EnsureRows(Table& table, SDL_GPUTextureFormat tableFormat, std::size_t texelsPerRow, std::size_t rows,
        std::string& error);
    bool EnsureUploadBuffer(std::size_t bytes, std::string& error);
    bool EnsureSprite(render::GpuSession& session, const std::shared_ptr<const SmokeSprite>& wanted,
        std::string& error);
    // The second target, if there is one, belongs to the depths of the visible smoke.
    SDL_GPUGraphicsPipeline* CreatePipeline(GpuShaderId fragment, SDL_GPUTextureFormat target,
        SDL_GPUSampleCount targetSamples, bool overScene, bool withVisible = false) const;
    // Creates or releases the target that only views in fog need. False if there is none.
    bool EnsureVisible(bool wanted);
    // Draws one triangle over an area of targets that the pass does not need to keep. The second one can be null.
    bool DrawPart(render::GpuSession& session, SDL_GPUCommandBuffer* command, SDL_GPUGraphicsPipeline* pipeline,
        const std::array<SDL_GPUTexture*, 2>& targets, const Area& area, const SDL_GPUTextureSamplerBinding* textures,
        Uint32 textureCount, const SmokeConstants& constants, std::string& error) const;
    void ReleaseScenePipelines();
    void ReleaseTargets();

    template<typename Handle>
    void Release(void (*release)(SDL_GPUDevice*, Handle*), Handle*& handle) const {
        if (handle) {
            release(device, handle);
            handle = nullptr;
        }
    }

    SDL_GPUSampler* nearest = nullptr;
    SDL_GPUSampler* linear = nullptr;
    SDL_GPUSampler* repeating = nullptr;
    SDL_GPUTexture* noise = nullptr;
    SDL_GPUTexture* sprite = nullptr;
    // What the sprite texture holds.
    std::shared_ptr<const SmokeSprite> spriteSource;
    Table puffs;
    Table words;
    SDL_GPUTransferBuffer* upload = nullptr;
    std::size_t uploadBytes = 0;

    // Both depth ranges exist at any quality, so a change applies at once. Low quality uses a quarter of the smoke
    // texture.
    SDL_GPUTexture* halfDepthRange = nullptr;
    SDL_GPUTexture* quarterDepthRange = nullptr;
    SDL_GPUTexture* smoke = nullptr;
    // The mean depths of the visible smoke, as large as the smoke. Null while views have no fog.
    SDL_GPUTexture* visible = nullptr;

    SDL_GPUGraphicsPipeline* depthRange = nullptr;
    SDL_GPUGraphicsPipeline* depthRangeReduce = nullptr;
    SDL_GPUGraphicsPipeline* volume = nullptr;
    SDL_GPUGraphicsPipeline* volumeInFog = nullptr;
    SDL_GPUGraphicsPipeline* composite = nullptr;
    SDL_GPUGraphicsPipeline* compositeInFog = nullptr;
};

SoftSmokeRenderer::Resources::~Resources() {
    ReleaseScenePipelines();
    ReleaseTargets();
    Release(SDL_ReleaseGPUGraphicsPipeline, depthRangeReduce);
    Release(SDL_ReleaseGPUGraphicsPipeline, volume);
    Release(SDL_ReleaseGPUGraphicsPipeline, volumeInFog);
    Release(SDL_ReleaseGPUTexture, noise);
    Release(SDL_ReleaseGPUTexture, sprite);
    Release(SDL_ReleaseGPUTexture, puffs.texture);
    Release(SDL_ReleaseGPUTexture, words.texture);
    Release(SDL_ReleaseGPUTransferBuffer, upload);
    Release(SDL_ReleaseGPUSampler, nearest);
    Release(SDL_ReleaseGPUSampler, linear);
    Release(SDL_ReleaseGPUSampler, repeating);
}

void SoftSmokeRenderer::Resources::ReleaseScenePipelines() {
    Release(SDL_ReleaseGPUGraphicsPipeline, depthRange);
    Release(SDL_ReleaseGPUGraphicsPipeline, composite);
    Release(SDL_ReleaseGPUGraphicsPipeline, compositeInFog);
}

void SoftSmokeRenderer::Resources::ReleaseTargets() {
    Release(SDL_ReleaseGPUTexture, halfDepthRange);
    Release(SDL_ReleaseGPUTexture, quarterDepthRange);
    Release(SDL_ReleaseGPUTexture, smoke);
    Release(SDL_ReleaseGPUTexture, visible);
}

SDL_GPUGraphicsPipeline* SoftSmokeRenderer::Resources::CreatePipeline(GpuShaderId fragment,
    SDL_GPUTextureFormat target, SDL_GPUSampleCount targetSamples, bool overScene, bool withVisible) const {
    const SDL_GPUShaderFormat shaderFormat = ShaderFormat(device);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = render::CreateGpuShader(device, shaderFormat, GpuShaderId::SmokeVertex);
    info.fragment_shader = info.vertex_shader ? render::CreateGpuShader(device, shaderFormat, fragment) : nullptr;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (info.fragment_shader) {
        std::array<SDL_GPUColorTargetDescription, 2> descriptions{};
        descriptions[0].format = target;
        descriptions[1].format = kVisibleFormat;
        if (overScene) {
            // The shader gives the light to add and the share of the background that stays.
            auto& blend = descriptions[0].blend_state;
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
        info.target_info.color_target_descriptions = descriptions.data();
        info.target_info.num_color_targets = withVisible ? 2 : 1;
        pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
        SDL_ReleaseGPUShader(device, info.fragment_shader);
    }
    if (info.vertex_shader) {
        SDL_ReleaseGPUShader(device, info.vertex_shader);
    }
    return pipeline;
}

bool SoftSmokeRenderer::Resources::CreateFixedParts(std::string& error) {
    nearest = CreateSampler(device, SDL_GPU_FILTER_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE);
    linear = nearest ? CreateSampler(device, SDL_GPU_FILTER_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE) : nullptr;
    repeating = linear ? CreateSampler(device, SDL_GPU_FILTER_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_REPEAT) : nullptr;
    if (!repeating) {
        return SdlFailure(error, "Create soft smoke samplers");
    }
    depthRangeReduce = CreatePipeline(GpuShaderId::SmokeDepthRangeReduce, kDepthRangeFormat, SDL_GPU_SAMPLECOUNT_1,
        false);
    volume = depthRangeReduce ? CreatePipeline(GpuShaderId::SmokeVolume, kSmokeFormat, SDL_GPU_SAMPLECOUNT_1, false) :
        nullptr;
    volumeInFog = volume ? CreatePipeline(GpuShaderId::SmokeVolumeFog, kSmokeFormat, SDL_GPU_SAMPLECOUNT_1, false,
        true) : nullptr;
    if (!volumeInFog) {
        return SdlFailure(error, "Create soft smoke pipelines");
    }
    return EnsureRows(puffs, kPuffFormat, kPuffsPerRow * kTexelsPerPuff, DivideUp(kUsualMostPuffs, kPuffsPerRow),
        error) && CreateNoise(error);
}

bool SoftSmokeRenderer::Resources::CreateNoise(std::string& error) {
    const std::vector<std::uint8_t> tile = BuildNoiseTile();
    noise = CreateTexture(device, SDL_GPU_TEXTURETYPE_3D, kNoiseFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER, NoiseSize,
        NoiseSize, NoiseSize);
    SDL_GPUTransferBuffer* buffer = noise ? CreateUploadBuffer(device, tile.size()) : nullptr;
    void* mapped = buffer ? SDL_MapGPUTransferBuffer(device, buffer, false) : nullptr;
    SDL_GPUCommandBuffer* command = nullptr;
    if (mapped) {
        std::memcpy(mapped, tile.data(), tile.size());
        SDL_UnmapGPUTransferBuffer(device, buffer);
        command = SDL_AcquireGPUCommandBuffer(device);
    }
    bool submitted = false;
    if (command) {
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(command);
        if (copy) {
            Upload(copy, buffer, 0, noise, NoiseSize, NoiseSize, NoiseSize);
            SDL_EndGPUCopyPass(copy);
        }
        // An acquired command buffer has to go back even without content.
        submitted = SDL_SubmitGPUCommandBuffer(command) && copy;
    }
    // The submission keeps the buffer as long as it needs it.
    Release(SDL_ReleaseGPUTransferBuffer, buffer);
    return submitted || SdlFailure(error, "Create soft smoke noise");
}

bool SoftSmokeRenderer::Resources::CreateScenePipelines(SDL_GPUTextureFormat newFormat, SDL_GPUSampleCount newSamples,
    std::string& error) {
    if (compositeInFog && format == newFormat && samples == newSamples) {
        return true;
    }
    ReleaseScenePipelines();
    format = newFormat;
    samples = newSamples;
    GpuShaderId rangeShader = GpuShaderId::SmokeDepthRangeSamples;
    GpuShaderId compositeShader = GpuShaderId::SmokeCompositeSamples;
    GpuShaderId fogShader = GpuShaderId::SmokeCompositeSamplesFog;
    if (samples == SDL_GPU_SAMPLECOUNT_1) {
        rangeShader = GpuShaderId::SmokeDepthRangeSingle;
        compositeShader = GpuShaderId::SmokeCompositeSingle;
        fogShader = GpuShaderId::SmokeCompositeSingleFog;
    } else if (samples == SDL_GPU_SAMPLECOUNT_4) {
        rangeShader = GpuShaderId::SmokeDepthRangeUsualSamples;
        compositeShader = GpuShaderId::SmokeCompositeUsualSamples;
        fogShader = GpuShaderId::SmokeCompositeUsualSamplesFog;
    }
    depthRange = CreatePipeline(rangeShader, kDepthRangeFormat, SDL_GPU_SAMPLECOUNT_1, false);
    composite = depthRange ? CreatePipeline(compositeShader, format, samples, true) : nullptr;
    // Last, because its presence says that all are there.
    compositeInFog = composite ? CreatePipeline(fogShader, format, samples, true) : nullptr;
    return compositeInFog || SdlFailure(error, "Create soft smoke pipelines for the scene");
}

bool SoftSmokeRenderer::Resources::CreateTargets(std::uint32_t newWidth, std::uint32_t newHeight, std::string& error) {
    if (smoke && width == newWidth && height == newHeight) {
        return true;
    }
    if (newWidth == 0 || newHeight == 0) {
        error = "soft smoke needs a scene";
        return false;
    }
    ReleaseTargets();
    width = newWidth;
    height = newHeight;
    const std::size_t halfWidth = DivideUp(std::size_t{width}, std::size_t{kHalfSize});
    const std::size_t halfHeight = DivideUp(std::size_t{height}, std::size_t{kHalfSize});
    const std::size_t quarterWidth = DivideUp(std::size_t{width}, std::size_t{kQuarterSize});
    const std::size_t quarterHeight = DivideUp(std::size_t{height}, std::size_t{kQuarterSize});
    halfDepthRange = CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, kDepthRangeFormat, kTargetUsage, halfWidth,
        halfHeight, 1);
    quarterDepthRange = halfDepthRange ? CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, kDepthRangeFormat, kTargetUsage,
        quarterWidth, quarterHeight, 1) : nullptr;
    // Last, because its presence says that all are there.
    smoke = quarterDepthRange ? CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, kSmokeFormat, kTargetUsage, halfWidth,
        halfHeight, 1) : nullptr;
    if (!smoke) {
        return SdlFailure(error, "Create soft smoke targets");
    }
    const std::size_t tiles = DivideUp(std::size_t{width}, std::size_t{TileLists::TileSize}) *
        DivideUp(std::size_t{height}, std::size_t{TileLists::TileSize});
    const std::size_t mostWords = tiles * DivideUp(kUsualMostPuffs, TileLists::PuffsPerWord);
    return EnsureRows(words, kWordFormat, kWordsPerRow, DivideUp(mostWords, kWordsPerRow), error);
}

bool SoftSmokeRenderer::Resources::EnsureVisible(bool wanted) {
    if (!wanted) {
        Release(SDL_ReleaseGPUTexture, visible);
    } else if (!visible) {
        visible = CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, kVisibleFormat, kTargetUsage,
            DivideUp(std::size_t{width}, std::size_t{kHalfSize}), DivideUp(std::size_t{height}, std::size_t{kHalfSize}),
            1);
    }
    return visible != nullptr;
}

bool SoftSmokeRenderer::Resources::EnsureRows(Table& table, SDL_GPUTextureFormat tableFormat, std::size_t texelsPerRow,
    std::size_t rows, std::string& error) {
    if (table.texture && table.rows >= rows) {
        return true;
    }
    Release(SDL_ReleaseGPUTexture, table.texture);
    table.rows = rows;
    table.texture = CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, tableFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER,
        texelsPerRow, rows, 1);
    return table.texture || SdlFailure(error, "Create soft smoke lists");
}

bool SoftSmokeRenderer::Resources::EnsureUploadBuffer(std::size_t bytes, std::string& error) {
    if (upload && uploadBytes >= bytes) {
        return true;
    }
    Release(SDL_ReleaseGPUTransferBuffer, upload);
    uploadBytes = bytes;
    upload = CreateUploadBuffer(device, bytes);
    return upload || SdlFailure(error, "Create soft smoke upload buffer");
}

bool SoftSmokeRenderer::Resources::EnsureSprite(render::GpuSession& session,
    const std::shared_ptr<const SmokeSprite>& wanted, std::string& error) {
    if (sprite && spriteSource == wanted) {
        return true;
    }
    Release(SDL_ReleaseGPUTexture, sprite);
    spriteSource.reset();
    // Rows without a gap, as in Upload. For Direct3D 12 SDL aligns them in a buffer of its own, which is fine for the
    // one upload of a sprite.
    const std::size_t frameBytes = static_cast<std::size_t>(wanted->width) * wanted->height;
    const std::size_t bytes = wanted->pixels.size();
    SDL_GPUCommandBuffer* command = session.UploadCommands(bytes, error);
    if (!command) {
        return false;
    }
    auto* texture = CreateTexture(device, SDL_GPU_TEXTURETYPE_2D_ARRAY, kSpriteFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER,
        wanted->width, wanted->height, wanted->frames);
    SDL_GPUTransferBuffer* buffer = texture ? CreateUploadBuffer(device, bytes) : nullptr;
    void* mapped = buffer ? SDL_MapGPUTransferBuffer(device, buffer, false) : nullptr;
    SDL_GPUCopyPass* copy = nullptr;
    if (mapped) {
        std::memcpy(mapped, wanted->pixels.data(), bytes);
        SDL_UnmapGPUTransferBuffer(device, buffer);
        copy = SDL_BeginGPUCopyPass(command);
    }
    if (copy) {
        for (std::size_t frame = 0; frame < wanted->frames; ++frame) {
            SDL_GPUTextureTransferInfo source{};
            source.transfer_buffer = buffer;
            source.offset = static_cast<Uint32>(frame * frameBytes);
            source.pixels_per_row = wanted->width;
            source.rows_per_layer = wanted->height;
            SDL_GPUTextureRegion target{};
            target.texture = texture;
            target.layer = static_cast<Uint32>(frame);
            target.w = wanted->width;
            target.h = wanted->height;
            target.d = 1;
            SDL_UploadToGPUTexture(copy, &source, &target, false);
        }
        SDL_EndGPUCopyPass(copy);
        session.CountCopyPass(bytes);
        sprite = texture;
        spriteSource = wanted;
    } else {
        SdlFailure(error, "Upload soft smoke sprite");
        Release(SDL_ReleaseGPUTexture, texture);
    }
    Release(SDL_ReleaseGPUTransferBuffer, buffer);
    return sprite != nullptr;
}

bool SoftSmokeRenderer::Resources::UploadFrame(render::GpuSession& session, const SoftSmokeFrame& frame,
    std::string& error) {
    if (!EnsureSprite(session, frame.sprite, error)) {
        return false;
    }
    const std::size_t puffRows = DivideUp(frame.puffs.size(), kPuffsPerRow);
    const std::size_t wordRows = DivideUp(frame.tiles.words.size(), kWordsPerRow);
    const std::size_t puffBytes = DivideUp(puffRows * kPuffRowBytes, kPictureAlignment) * kPictureAlignment;
    const std::size_t bytes = puffBytes + wordRows * kWordRowBytes;
    if (!EnsureRows(puffs, kPuffFormat, kPuffsPerRow * kTexelsPerPuff, puffRows, error) ||
        !EnsureRows(words, kWordFormat, kWordsPerRow, wordRows, error) || !EnsureUploadBuffer(bytes, error)) {
        return false;
    }
    SDL_GPUCommandBuffer* command = session.UploadCommands(bytes, error);
    if (!command) {
        return false;
    }
    // Other views of this frame and earlier frames may still read the buffer and the textures, so take fresh ones.
    auto* mapped = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device, upload, true));
    if (!mapped) {
        return SdlFailure(error, "Map soft smoke lists");
    }
    // The shader puts the bytes of a word together from the lowest up, as all our processors store them.
    std::memcpy(mapped, frame.puffs.data(), frame.puffs.size() * sizeof(PuffConstants));
    std::memcpy(mapped + puffBytes, frame.tiles.words.data(), frame.tiles.words.size() * sizeof(std::uint32_t));
    SDL_UnmapGPUTransferBuffer(device, upload);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(command);
    if (!copy) {
        return SdlFailure(error, "Upload soft smoke lists");
    }
    constexpr std::size_t kPuffRowTexels = kPuffsPerRow * kTexelsPerPuff;
    Upload(copy, upload, 0, puffs.texture, kPuffRowTexels, puffRows, 1);
    Upload(copy, upload, puffBytes, words.texture, kWordsPerRow, wordRows, 1);
    SDL_EndGPUCopyPass(copy);
    session.CountCopyPass(bytes);
    return true;
}

bool SoftSmokeRenderer::Resources::DrawPart(render::GpuSession& session, SDL_GPUCommandBuffer* command,
    SDL_GPUGraphicsPipeline* pipeline, const std::array<SDL_GPUTexture*, 2>& targets, const Area& area,
    const SDL_GPUTextureSamplerBinding* textures, Uint32 textureCount, const SmokeConstants& constants,
    std::string& error) const {
    std::array<SDL_GPUColorTargetInfo, 2> colors{};
    for (std::size_t index = 0; index < colors.size(); ++index) {
        colors[index].texture = targets[index];
        colors[index].load_op = SDL_GPU_LOADOP_DONT_CARE;
        colors[index].store_op = SDL_GPU_STOREOP_STORE;
    }
    GpuEffectPass pass;
    if (!pass.Begin(command, colors.data(), targets[1] ? 2 : 1, nullptr, error)) {
        return false;
    }
    session.CountRenderPass();
    const SDL_Rect scissor{area.left, area.top, area.right - area.left, area.bottom - area.top};
    SDL_SetGPUScissor(pass.Handle(), &scissor);
    SDL_BindGPUGraphicsPipeline(pass.Handle(), pipeline);
    if (!pass.BindFragmentTextures(0, textures, textureCount, error)) {
        return false;
    }
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    return true;
}

bool SoftSmokeRenderer::Resources::DrawPasses(render::GpuSession& session, const render::GpuEffectAccess& access,
    const SoftSmokeFrame& frame, std::string& error) {
    // Without memory for the target the smoke stays grey in fog and hides as much, which is no reason to end the game.
    const bool inFog = EnsureVisible(frame.fog.kind != SmokeFogKind::None);
    SDL_GPUCommandBuffer* command = session.Commands(error);
    if (!command) {
        return false;
    }
    const std::uint64_t start = session.EffectClock();
    const bool low = frame.quality == SmokeQualityLow;
    const int pixelsPerTexel = low ? kQuarterSize : kHalfSize;
    const PixelRect& bounds = frame.tiles.bounds;
    const Area scene{bounds.left, bounds.top, bounds.right, bounds.bottom};
    const Extent view{frame.viewport.width, frame.viewport.height};
    const Extent half = Shrink(view, kHalfSize);
    const Extent texels = Shrink(view, pixelsPerTexel);
    // A pixel at the edge of the area reads one texel beyond it, and that texel compares its depth with its neighbours.
    constexpr int kReadBorder = 1;
    const Area smokeArea = Shrink(scene, pixelsPerTexel, kReadBorder, texels);
    const Area depthArea = Shrink(scene, pixelsPerTexel, 2 * kReadBorder, texels);

    SmokeConstants constants = MakeConstants(frame, access.samples);
    SetTexels(constants, frame, pixelsPerTexel);

    Area halfArea = depthArea;
    if (low) {
        constexpr int kHalfPerQuarter = kQuarterSize / kHalfSize;
        halfArea = {depthArea.left * kHalfPerQuarter, depthArea.top * kHalfPerQuarter,
            std::min(depthArea.right * kHalfPerQuarter, half.columns),
            std::min(depthArea.bottom * kHalfPerQuarter, half.rows)};
    }
    const SDL_GPUTextureSamplerBinding sceneDepth{access.depth, nearest};
    if (!DrawPart(session, command, depthRange, {{halfDepthRange, nullptr}}, halfArea, &sceneDepth, 1, constants,
        error)) {
        return false;
    }
    if (low) {
        const SDL_GPUTextureSamplerBinding source{halfDepthRange, nearest};
        SetSource(constants, half);
        if (!DrawPart(session, command, depthRangeReduce, {{quarterDepthRange, nullptr}}, depthArea, &source, 1,
            constants, error)) {
            return false;
        }
    }

    SDL_GPUTexture* depths = low ? quarterDepthRange : halfDepthRange;
    // Read now, because the grid changes with the quality of the fog. Flat fog leaves its slot unread, but there has to
    // be a volume in it.
    const render::SceneFog& sceneFog = session.CurrentSceneFog();
    const SDL_GPUTextureSamplerBinding grid = sceneFog.grid ?
        SDL_GPUTextureSamplerBinding{sceneFog.grid, sceneFog.sampler} : SDL_GPUTextureSamplerBinding{noise, repeating};
    // The smoke pass reads the first five, and the composite the last two only in fog.
    const std::array<SDL_GPUTextureSamplerBinding, 9> textures{{{puffs.texture, nearest}, {words.texture, nearest},
        {sprite, linear}, {noise, repeating}, {depths, nearest}, {smoke, nearest}, sceneDepth,
        {visible, nearest}, grid}};
    constexpr Uint32 kVolumeTextures = 5;
    constexpr Uint32 kFogTextures = 2;
    const Uint32 compositeTextures = static_cast<Uint32>(textures.size()) - (inFog ? 0 : kFogTextures);
    SetSource(constants, texels);
    // Without fog there is no second target.
    if (!DrawPart(session, command, inFog ? volumeInFog : volume, {{smoke, visible}}, smokeArea, textures.data(),
        kVolumeTextures, constants, error)) {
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
    const SDL_Rect scissor{frame.viewport.x + scene.left, frame.viewport.y + scene.top, scene.right - scene.left,
        scene.bottom - scene.top};
    SDL_SetGPUScissor(pass.Handle(), &scissor);
    SDL_BindGPUGraphicsPipeline(pass.Handle(), inFog ? compositeInFog : composite);
    if (!pass.BindFragmentTextures(0, textures.data(), compositeTextures, error)) {
        return false;
    }
    if (inFog) {
        const SmokeFogConstants fogConstants = MakeFogConstants(frame.fog, sceneFog);
        SDL_PushGPUFragmentUniformData(command, 1, &fogConstants, sizeof(fogConstants));
    }
    // Each draw covers one sample of a pixel; the first covers pixels on a single surface as a whole.
    const int draws = 1 << static_cast<int>(access.samples);
    for (int sample = 0; sample < draws; ++sample) {
        constants.texels[3] = static_cast<float>(sample);
        SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
        SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    }
    session.CountEffectDraw(start);
    return true;
}

SoftSmokeRenderer::SoftSmokeRenderer() = default;

SoftSmokeRenderer::~SoftSmokeRenderer() = default;

bool SoftSmokeRenderer::Prepare(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUSampleCount samples,
    std::uint32_t width, std::uint32_t height, std::string& error) {
    if (!device) {
        error = "soft smoke needs a graphics device";
        return false;
    }
    if (resources_ && resources_->device != device) {
        error = "soft smoke still belongs to another graphics device";
        return false;
    }
    const bool created = !resources_;
    if (created) {
        resources_ = std::make_unique<Resources>(device);
    }
    if ((created && !resources_->CreateFixedParts(error)) ||
        !resources_->CreateScenePipelines(format, samples, error) ||
        !resources_->CreateTargets(width, height, error)) {
        Release();
        return false;
    }
    resources_->ready = true;
    return true;
}

bool SoftSmokeRenderer::Ready() const {
    return resources_ && resources_->ready;
}

bool SoftSmokeRenderer::Draw(render::GpuSession& session, const render::GpuEffectAccess& access,
    const SoftSmokeFrame& frame, std::string& error) {
    const PixelRect& bounds = frame.tiles.bounds;
    if (frame.puffs.empty() || bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
        return true;
    }
    if (!Ready()) {
        error = "soft smoke is not prepared";
        return false;
    }
    if (!access.depth) {
        error = "the depth of the scene cannot be read";
        return false;
    }
    // The scene may have another size or sample count since the last call.
    return ValidFrame(frame, access, error) && Prepare(access.device, resources_->format, access.samples,
        access.width, access.height, error) && resources_->UploadFrame(session, frame, error) &&
        resources_->DrawPasses(session, access, frame, error);
}

void SoftSmokeRenderer::Release() {
    resources_.reset();
}

} // namespace softsmoke
} // namespace cse
