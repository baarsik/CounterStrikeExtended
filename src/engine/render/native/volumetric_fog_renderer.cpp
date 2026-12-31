#include "volumetric_fog_renderer.h"
#include "gpu_device.h"
#include "gpu_effect_access.h"
#include "gpu_effect_pass.h"
#include "gpu_shader_catalog.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace cse {
namespace volfog {
namespace {

using render::FogFillConstants;
using render::GpuEffectPass;
using render::GpuShaderId;

constexpr std::size_t kAxes = 3;

// Textures ------------------------------------------------------------------------------------------------------------

constexpr SDL_GPUTextureFormat kLightFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kSkyDepthFormat = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
constexpr SDL_GPUTextureFormat kMapFormat = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
constexpr SDL_GPUTextureUsageFlags kTargetUsage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

// The shaders repeat the number of layers: 64 slices along the view and the fog in front of the sky.
constexpr Uint32 kLayers = 65;
// Tiles of an atlas, one for each layer.
constexpr Uint32 kTilesPerRow = 8;
constexpr Uint32 kTileRows = 9;
static_assert(kTilesPerRow * kTileRows >= kLayers, "Every layer needs a tile");
// The depth of a cell without a surface of the sky. The shaders repeat it.
constexpr float kNoSky = 65504.0f;

constexpr Uint32 kTriangleVertices = 3;
constexpr std::size_t kFloatsPerVertex = 3;
constexpr std::size_t kFloatsPerTriangle = kFloatsPerVertex * kTriangleVertices;

// The grids of a map go to the graphics card in pieces of whole layers with about this many bytes.
constexpr std::size_t kPieceBytes = 4 * 1024 * 1024;
// SDL refuses smaller buffers. A map without a sun has a grid of a single byte.
constexpr std::size_t kSmallestBuffer = 4;
// The baker keeps to it, and every graphics card takes 3D textures of this size.
constexpr int kMostCubesPerEdge = 2048;

struct ViewSize {
    Uint32 columns;
    Uint32 rows;
    // In which the light of each layer is added up.
    int steps;
};
constexpr std::size_t kQualities = 2;
// By FogQuality.
constexpr std::array<ViewSize, kQualities> kViewSizes{{{96, 54, 2}, {160, 90, 4}}};
static_assert(FogQualityLow == 0 && FogQualityHigh == 1, "The sizes follow the qualities");

// Colors --------------------------------------------------------------------------------------------------------------

constexpr float kPercent = 0.01f;
constexpr float kWhite = 255.0f;

using Color = std::array<float, 3>;
constexpr Color kBrightnessWeights{{0.299f, 0.587f, 0.114f}};
constexpr float kGrey = 200.0f;
constexpr Color kYellowLight{{255.0f, 214.0f, 150.0f}};
constexpr Color kBlueLight{{150.0f, 176.0f, 215.0f}};

// The soft limit of free fog at two densities, with a straight line between them.
constexpr float kThinDensity = 0.0004f;
constexpr float kDenseDensity = 0.0008f;
constexpr float kThinLimit = 140.0f;
constexpr float kDenseLimit = 180.0f;

// How far away the sky counts as when matched fog is laid over it.
constexpr float kSkyDistance = 3000.0f;

float Brightness(const Color& color) {
    float sum = 0.0f;
    for (std::size_t channel = 0; channel < color.size(); ++channel) {
        sum += color[channel] * kBrightnessWeights[channel];
    }
    return sum;
}

// Grey, moved toward a color and made as bright as the fog.
Color TintedLight(const Color& toward, float share, float brightness) {
    Color light{};
    for (std::size_t channel = 0; channel < light.size(); ++channel) {
        light[channel] = kGrey + (toward[channel] - kGrey) * share;
    }
    const float scale = brightness / Brightness(light);
    for (float& channel : light) {
        channel *= scale;
    }
    return light;
}

float DensityOf(const cse::fog::Fog& fog) {
    return static_cast<float>(fog.density) / static_cast<float>(cse::fog::kDensityScale);
}

// How far the brightness of matched fog follows the light without running into white.
float LightRange(const cse::fog::Fog& fog) {
    const int largest = *std::max_element(fog.color.begin(), fog.color.end());
    const float room = kWhite / static_cast<float>(std::max(largest, 1)) - 1.0f;
    return std::max(std::min(static_cast<float>(fog.light) * kPercent, room), 0.0f);
}

float SoftLimit(float density) {
    const float share = (density - kThinDensity) / (kDenseDensity - kThinDensity);
    return kThinLimit + (kDenseLimit - kThinLimit) * std::min(std::max(share, 0.0f), 1.0f);
}

// Constants -----------------------------------------------------------------------------------------------------------

void Set(std::array<float, 4>& row, const float* values, float scale, float last) {
    for (std::size_t axis = 0; axis < kAxes; ++axis) {
        row[axis] = values[axis] * scale;
    }
    row[kAxes] = last;
}

void SetGrid(const Grid& grid, std::array<float, 4>& origin, std::array<float, 4>& scale) {
    Set(origin, grid.origin, 1.0f, 0.0f);
    for (std::size_t axis = 0; axis < kAxes; ++axis) {
        scale[axis] = 1.0f / (grid.cell * static_cast<float>(grid.size[axis]));
    }
}

FogFillConstants MakeFillConstants(const FogViewFrame& frame, const FogMap& map, const ViewSize& size) {
    const cse::fog::Fog& fog = frame.fog;
    const float density = DensityOf(fog);
    const float falloff = static_cast<float>(fog.falloff);
    // Without a usable sun nothing is in the sun, not even the air behind the sky.
    const float sunStrength = map.sun.usable ? static_cast<float>(fog.sun) * kPercent : 0.0f;
    Color color{};
    for (std::size_t channel = 0; channel < color.size(); ++channel) {
        color[channel] = static_cast<float>(fog.color[channel]);
    }
    // A blue sun gives blue light and leaves the shade grey.
    const float warmth = map.sun.warmth;
    const float brightness = Brightness(color);
    const Color warm = TintedLight(warmth < 0.0f ? kBlueLight : kYellowLight, std::fabs(warmth), brightness);
    const Color cool = TintedLight(kBlueLight, std::max(warmth, 0.0f), brightness);

    FogFillConstants constants{};
    Set(constants.eye, frame.eye, 1.0f, fog.kind == cse::fog::Kind::Free ? 1.0f : 0.0f);
    Set(constants.forward, frame.forward, 1.0f, LightRange(fog));
    Set(constants.right, frame.right, frame.tanHalfWidth, static_cast<float>(fog.tint) * kPercent);
    Set(constants.up, frame.up, frame.tanHalfHeight, SoftLimit(density));
    Set(constants.toSun, map.sun.direction, 1.0f, sunStrength);
    Set(constants.color, color.data(), 1.0f, density);
    Set(constants.warm, warm.data(), 1.0f, 0.0f);
    Set(constants.cool, cool.data(), 1.0f, 0.0f);
    constants.height[0] = static_cast<float>(fog.base);
    constants.height[1] = falloff;
    constants.height[2] = fog.falloff > 0 ? 1.0f / falloff : 0.0f;
    SetGrid(map.sunGrid, constants.sunOrigin, constants.sunScale);
    SetGrid(map.skyGrid, constants.skyOrigin, constants.skyScale);
    constants.tiles[0] = static_cast<float>(size.columns);
    constants.tiles[1] = static_cast<float>(size.rows);
    constants.tiles[2] = static_cast<float>(kTilesPerRow);
    constants.tiles[3] = static_cast<float>(size.steps);
    return constants;
}

render::FogSurfaceConstants MakeSurfaceConstants(const FogViewFrame& frame, render::SceneExtent scene) {
    constexpr std::size_t kUp = 2;
    const cse::fog::Fog& fog = frame.fog;
    const FogViewport& viewport = frame.viewport;
    const float reach = kSkyDistance * DensityOf(fog);
    // OpenGL counts from the bottom of the scene, shaders from its top.
    const int top = static_cast<int>(scene.height) - viewport.y - viewport.height;
    render::FogSurfaceConstants constants;
    constants.viewport = {{static_cast<float>(viewport.x), static_cast<float>(top),
        1.0f / static_cast<float>(viewport.width), 1.0f / static_cast<float>(viewport.height)}};
    constants.sky = {{fog.kind == cse::fog::Kind::Free ? 1.0f : 0.0f, 1.0f - std::exp(-reach * reach),
        static_cast<float>(fog.skyColor) * kPercent, static_cast<float>(fog.skyBrightness) * kPercent}};
    constants.rise = {{frame.forward[kUp], frame.right[kUp] * frame.tanHalfWidth, frame.up[kUp] * frame.tanHalfHeight,
        0.0f}};
    constants.spread = {{frame.tanHalfWidth, frame.tanHalfHeight, 0.0f, 0.0f}};
    return constants;
}

// Checks --------------------------------------------------------------------------------------------------------------

bool ValidGrid(const Grid& grid) {
    std::size_t cubes = 1;
    for (const int edge : grid.size) {
        if (edge < 1 || edge > kMostCubesPerEdge) {
            return false;
        }
        cubes *= static_cast<std::size_t>(edge);
    }
    return grid.cell > 0.0f && grid.values.size() == cubes;
}

bool ValidMap(const FogMap& map, std::string& error) {
    if (!ValidGrid(map.sunGrid) || !ValidGrid(map.skyGrid) || map.skyTriangles.size() % kFloatsPerTriangle != 0) {
        error = "the light of the map is not usable for volumetric fog";
        return false;
    }
    return true;
}

bool ValidFrame(const FogViewFrame& frame, render::SceneExtent scene, std::string& error) {
    if (scene.width == 0 || scene.height == 0) {
        error = "volumetric fog needs a scene";
        return false;
    }
    if (frame.viewport.width <= 0 || frame.viewport.height <= 0 || !(frame.tanHalfWidth > 0.0f) ||
        !(frame.tanHalfHeight > 0.0f)) {
        error = "the view of volumetric fog is empty";
        return false;
    }
    return true;
}

// SDL -----------------------------------------------------------------------------------------------------------------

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

bool Supports(SDL_GPUDevice* device, SDL_GPUTextureType type, SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage) {
    if (SDL_GPUTextureSupportsFormat(device, format, type, usage)) {
        return true;
    }
    return SDL_SetError("the device does not support texture format %d", static_cast<int>(format));
}

// For every texture below.
bool SupportsTextures(SDL_GPUDevice* device) {
    return Supports(device, SDL_GPU_TEXTURETYPE_2D, kSkyDepthFormat, kTargetUsage) &&
        Supports(device, SDL_GPU_TEXTURETYPE_2D, kLightFormat, kTargetUsage) &&
        Supports(device, SDL_GPU_TEXTURETYPE_3D, kLightFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER) &&
        Supports(device, SDL_GPU_TEXTURETYPE_3D, kMapFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

SDL_GPUTexture* CreateTexture(SDL_GPUDevice* device, SDL_GPUTextureType type, SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage, Uint32 width, Uint32 height, Uint32 layers, SDL_PropertiesID properties = 0) {
    SDL_GPUTextureCreateInfo info{};
    info.type = type;
    info.format = format;
    info.usage = usage;
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = layers;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.props = properties;
    return SDL_CreateGPUTexture(device, &info);
}

SDL_GPUTexture* CreateSkyDepth(SDL_GPUDevice* device, const ViewSize& size) {
    // Direct3D 12 clears fast only to the value named at creation, and SDL's default is zero.
    // Without the properties the texture still works.
    const SDL_PropertiesID properties = SDL_CreateProperties();
    if (properties) {
        SDL_SetFloatProperty(properties, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT, kNoSky);
    }
    SDL_GPUTexture* texture = CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, kSkyDepthFormat, kTargetUsage,
        size.columns, size.rows, 1, properties);
    if (properties) {
        SDL_DestroyProperties(properties);
    }
    return texture;
}

} // namespace

struct VolumetricFogRenderer::Resources {
    // What a view is drawn into.
    struct ViewTextures {
        SDL_GPUTexture* skyDepth = nullptr;
        // Atlases that take turns: the light of each layer in the first, the sums of blocks in the second, and then
        // the sums from the eye on in the first again.
        SDL_GPUTexture* layers = nullptr;
        SDL_GPUTexture* blocks = nullptr;
        // The one that marked draws read. Views of one frame fill it one after another, each before its own draws.
        SDL_GPUTexture* grid = nullptr;
    };

    explicit Resources(SDL_GPUDevice* owner) : device(owner) {
    }
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    bool CreateFixedParts(std::string& error);
    bool UploadMap(render::GpuSession& session, std::shared_ptr<const FogMap> wanted, std::string& error);
    // Takes the textures of the views along. They are large, and no map without fog needs them.
    void ReleaseMap();
    bool FillView(render::GpuSession& session, const FogViewFrame& frame, std::string& error);

    SDL_GPUDevice* device;
    // Set when everything of a fixed size exists.
    bool ready = false;
    // What the textures of the map hold. Null without them.
    std::shared_ptr<const FogMap> map;
    render::SceneFog current;

private:
    // Costs nothing if the last view had the same quality.
    bool PrepareView(std::size_t quality, std::string& error);
    void ReleaseView();
    SDL_GPUGraphicsPipeline* CreatePipeline(GpuShaderId vertex, GpuShaderId fragment, SDL_GPUTextureFormat target,
        bool nearestSky) const;
    SDL_GPUTexture* UploadGrid(render::GpuSession& session, const Grid& grid, std::string& error) const;
    bool DrawSkyDepth(render::GpuSession& session, SDL_GPUCommandBuffer* command, const FogFillConstants& constants,
        std::string& error) const;
    // Draws one triangle over an atlas.
    bool DrawAtlas(render::GpuSession& session, SDL_GPUCommandBuffer* command, SDL_GPUGraphicsPipeline* pipeline,
        SDL_GPUTexture* target, const SDL_GPUTextureSamplerBinding* textures, Uint32 textureCount,
        const FogFillConstants& constants, std::string& error) const;
    bool CopyLayers(render::GpuSession& session, SDL_GPUCommandBuffer* command, const ViewSize& size,
        std::string& error) const;

    template<typename Handle>
    void Release(void (*release)(SDL_GPUDevice*, Handle*), Handle*& handle) const {
        if (handle) {
            release(device, handle);
            handle = nullptr;
        }
    }

    SDL_GPUSampler* linear = nullptr;
    SDL_GPUSampler* nearest = nullptr;
    SDL_GPUGraphicsPipeline* skyDepthPipeline = nullptr;
    SDL_GPUGraphicsPipeline* lightPipeline = nullptr;
    SDL_GPUGraphicsPipeline* blockPipeline = nullptr;
    SDL_GPUGraphicsPipeline* sumPipeline = nullptr;
    // All or none exist, in the size of this quality.
    ViewTextures view;
    std::size_t viewQuality = FogQualityHigh;

    SDL_GPUTexture* sunGrid = nullptr;
    SDL_GPUTexture* skyGrid = nullptr;
    // Null on a map without a surface of the sky.
    SDL_GPUBuffer* skyTriangles = nullptr;
};

VolumetricFogRenderer::Resources::~Resources() {
    ReleaseMap();
    Release(SDL_ReleaseGPUGraphicsPipeline, skyDepthPipeline);
    Release(SDL_ReleaseGPUGraphicsPipeline, lightPipeline);
    Release(SDL_ReleaseGPUGraphicsPipeline, blockPipeline);
    Release(SDL_ReleaseGPUGraphicsPipeline, sumPipeline);
    Release(SDL_ReleaseGPUSampler, linear);
    Release(SDL_ReleaseGPUSampler, nearest);
}

void VolumetricFogRenderer::Resources::ReleaseView() {
    Release(SDL_ReleaseGPUTexture, view.skyDepth);
    Release(SDL_ReleaseGPUTexture, view.layers);
    Release(SDL_ReleaseGPUTexture, view.blocks);
    Release(SDL_ReleaseGPUTexture, view.grid);
}

void VolumetricFogRenderer::Resources::ReleaseMap() {
    ReleaseView();
    Release(SDL_ReleaseGPUTexture, sunGrid);
    Release(SDL_ReleaseGPUTexture, skyGrid);
    Release(SDL_ReleaseGPUBuffer, skyTriangles);
    map.reset();
}

SDL_GPUGraphicsPipeline* VolumetricFogRenderer::Resources::CreatePipeline(GpuShaderId vertex, GpuShaderId fragment,
    SDL_GPUTextureFormat target, bool nearestSky) const {
    const SDL_GPUShaderFormat shaderFormat = ShaderFormat(device);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = render::CreateGpuShader(device, shaderFormat, vertex);
    info.fragment_shader = info.vertex_shader ? render::CreateGpuShader(device, shaderFormat, fragment) : nullptr;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (info.fragment_shader) {
        SDL_GPUColorTargetDescription description{};
        description.format = target;
        SDL_GPUVertexBufferDescription buffer{};
        SDL_GPUVertexAttribute position{};
        if (nearestSky) {
            // The nearest surface of the sky wins, without a depth buffer.
            auto& blend = description.blend_state;
            blend.enable_blend = true;
            blend.color_blend_op = SDL_GPU_BLENDOP_MIN;
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.alpha_blend_op = SDL_GPU_BLENDOP_MIN;
            blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            buffer.pitch = kFloatsPerVertex * sizeof(float);
            buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
            position.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
            info.vertex_input_state.vertex_buffer_descriptions = &buffer;
            info.vertex_input_state.num_vertex_buffers = 1;
            info.vertex_input_state.vertex_attributes = &position;
            info.vertex_input_state.num_vertex_attributes = 1;
        }
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.enable_depth_clip = true;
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

bool VolumetricFogRenderer::Resources::CreateFixedParts(std::string& error) {
    if (!SupportsTextures(device)) {
        return SdlFailure(error, "Check volumetric fog textures");
    }
    SDL_GPUSamplerCreateInfo sampler{};
    sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.min_filter = SDL_GPU_FILTER_NEAREST;
    sampler.mag_filter = SDL_GPU_FILTER_NEAREST;
    nearest = SDL_CreateGPUSampler(device, &sampler);
    sampler.min_filter = SDL_GPU_FILTER_LINEAR;
    sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
    linear = nearest ? SDL_CreateGPUSampler(device, &sampler) : nullptr;
    if (!linear) {
        return SdlFailure(error, "Create volumetric fog samplers");
    }
    skyDepthPipeline = CreatePipeline(GpuShaderId::FogSkyVertex, GpuShaderId::FogSkyDepth, kSkyDepthFormat, true);
    lightPipeline = skyDepthPipeline ? CreatePipeline(GpuShaderId::FogVertex, GpuShaderId::FogLight, kLightFormat,
        false) : nullptr;
    blockPipeline = lightPipeline ? CreatePipeline(GpuShaderId::FogVertex, GpuShaderId::FogBlocks, kLightFormat,
        false) : nullptr;
    sumPipeline = blockPipeline ? CreatePipeline(GpuShaderId::FogVertex, GpuShaderId::FogSum, kLightFormat, false) :
        nullptr;
    if (!sumPipeline) {
        return SdlFailure(error, "Create volumetric fog pipelines");
    }
    return true;
}

bool VolumetricFogRenderer::Resources::PrepareView(std::size_t quality, std::string& error) {
    if (view.grid && viewQuality == quality) {
        return true;
    }
    ReleaseView();
    viewQuality = quality;
    const ViewSize& size = kViewSizes[quality];
    const Uint32 atlasWidth = size.columns * kTilesPerRow;
    const Uint32 atlasHeight = size.rows * kTileRows;
    view.skyDepth = CreateSkyDepth(device, size);
    view.layers = view.skyDepth ? CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, kLightFormat, kTargetUsage,
        atlasWidth, atlasHeight, 1) : nullptr;
    view.blocks = view.layers ? CreateTexture(device, SDL_GPU_TEXTURETYPE_2D, kLightFormat, kTargetUsage,
        atlasWidth, atlasHeight, 1) : nullptr;
    view.grid = view.blocks ? CreateTexture(device, SDL_GPU_TEXTURETYPE_3D, kLightFormat,
        SDL_GPU_TEXTUREUSAGE_SAMPLER, size.columns, size.rows, kLayers) : nullptr;
    if (!view.grid) {
        SdlFailure(error, "Create volumetric fog textures");
        ReleaseView();
        return false;
    }
    return true;
}

SDL_GPUTexture* VolumetricFogRenderer::Resources::UploadGrid(render::GpuSession& session, const Grid& grid,
    std::string& error) const {
    const auto width = static_cast<Uint32>(grid.size[0]);
    const auto height = static_cast<Uint32>(grid.size[1]);
    const auto layers = static_cast<Uint32>(grid.size[2]);
    const std::size_t layerBytes = static_cast<std::size_t>(width) * height;
    const auto layersPerPiece = static_cast<Uint32>(std::min<std::size_t>(
        std::max<std::size_t>(kPieceBytes / layerBytes, 1), layers));
    SDL_GPUTexture* texture = CreateTexture(device, SDL_GPU_TEXTURETYPE_3D, kMapFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER,
        width, height, layers);
    SDL_GPUTransferBuffer* buffer = nullptr;
    if (texture) {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = static_cast<Uint32>(std::max(layerBytes * layersPerPiece, kSmallestBuffer));
        buffer = SDL_CreateGPUTransferBuffer(device, &info);
    }
    bool complete = buffer || SdlFailure(error, "Create the light of the map");
    for (Uint32 layer = 0; complete && layer < layers; layer += layersPerPiece) {
        const Uint32 count = std::min(layersPerPiece, layers - layer);
        const std::size_t bytes = layerBytes * count;
        SDL_GPUCommandBuffer* command = session.UploadCommands(bytes, error);
        if (!command) {
            complete = false;
            break;
        }
        // The piece before may still wait for its copy, so take fresh memory.
        void* mapped = SDL_MapGPUTransferBuffer(device, buffer, true);
        SDL_GPUCopyPass* copy = nullptr;
        if (mapped) {
            std::memcpy(mapped, grid.values.data() + layerBytes * layer, bytes);
            SDL_UnmapGPUTransferBuffer(device, buffer);
            copy = SDL_BeginGPUCopyPass(command);
        }
        if (!copy) {
            complete = SdlFailure(error, "Upload the light of the map");
            break;
        }
        // The rows follow each other without a gap, because SDL's Metal driver ignores any other row length.
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = buffer;
        source.pixels_per_row = width;
        source.rows_per_layer = height;
        SDL_GPUTextureRegion target{};
        target.texture = texture;
        target.z = layer;
        target.w = width;
        target.h = height;
        target.d = count;
        SDL_UploadToGPUTexture(copy, &source, &target, false);
        SDL_EndGPUCopyPass(copy);
        session.CountCopyPass(bytes);
    }
    // The commands keep what they need of it.
    Release(SDL_ReleaseGPUTransferBuffer, buffer);
    if (!complete) {
        Release(SDL_ReleaseGPUTexture, texture);
    }
    return texture;
}

bool VolumetricFogRenderer::Resources::UploadMap(render::GpuSession& session, std::shared_ptr<const FogMap> wanted,
    std::string& error) {
    ReleaseMap();
    if (!ValidMap(*wanted, error)) {
        return false;
    }
    sunGrid = UploadGrid(session, wanted->sunGrid, error);
    skyGrid = sunGrid ? UploadGrid(session, wanted->skyGrid, error) : nullptr;
    bool complete = skyGrid != nullptr;
    if (complete && !wanted->skyTriangles.empty()) {
        skyTriangles = session.CreateEffectMesh(wanted->skyTriangles.data(),
            wanted->skyTriangles.size() * sizeof(float), error);
        complete = skyTriangles != nullptr;
    }
    if (!complete) {
        ReleaseMap();
        return false;
    }
    map = std::move(wanted);
    return true;
}

bool VolumetricFogRenderer::Resources::DrawSkyDepth(render::GpuSession& session, SDL_GPUCommandBuffer* command,
    const FogFillConstants& constants, std::string& error) const {
    SDL_GPUColorTargetInfo color{};
    color.texture = view.skyDepth;
    color.clear_color.r = kNoSky;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    GpuEffectPass pass;
    if (!pass.Begin(command, &color, 1, nullptr, error)) {
        return false;
    }
    session.CountRenderPass();
    if (skyTriangles) {
        const SDL_GPUBufferBinding vertices{skyTriangles, 0};
        SDL_BindGPUGraphicsPipeline(pass.Handle(), skyDepthPipeline);
        SDL_BindGPUVertexBuffers(pass.Handle(), 0, &vertices, 1);
        SDL_PushGPUVertexUniformData(command, 0, &constants, sizeof(constants));
        SDL_DrawGPUPrimitives(pass.Handle(), static_cast<Uint32>(map->skyTriangles.size() / kFloatsPerVertex), 1, 0,
            0);
    }
    return true;
}

bool VolumetricFogRenderer::Resources::DrawAtlas(render::GpuSession& session, SDL_GPUCommandBuffer* command,
    SDL_GPUGraphicsPipeline* pipeline, SDL_GPUTexture* target, const SDL_GPUTextureSamplerBinding* textures,
    Uint32 textureCount, const FogFillConstants& constants, std::string& error) const {
    SDL_GPUColorTargetInfo color{};
    color.texture = target;
    color.load_op = SDL_GPU_LOADOP_DONT_CARE;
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
    SDL_PushGPUFragmentUniformData(command, 0, &constants, sizeof(constants));
    SDL_DrawGPUPrimitives(pass.Handle(), kTriangleVertices, 1, 0, 0);
    return true;
}

bool VolumetricFogRenderer::Resources::CopyLayers(render::GpuSession& session, SDL_GPUCommandBuffer* command,
    const ViewSize& size, std::string& error) const {
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(command);
    if (!copy) {
        return SdlFailure(error, "Copy volumetric fog");
    }
    for (Uint32 layer = 0; layer < kLayers; ++layer) {
        SDL_GPUTextureLocation source{};
        source.texture = view.layers;
        source.x = layer % kTilesPerRow * size.columns;
        source.y = layer / kTilesPerRow * size.rows;
        SDL_GPUTextureLocation target{};
        target.texture = view.grid;
        target.z = layer;
        SDL_CopyGPUTextureToTexture(copy, &source, &target, size.columns, size.rows, 1, false);
    }
    SDL_EndGPUCopyPass(copy);
    session.CountCopyPass();
    return true;
}

bool VolumetricFogRenderer::Resources::FillView(render::GpuSession& session, const FogViewFrame& frame,
    std::string& error) {
    const std::size_t quality = frame.quality == FogQualityLow ? FogQualityLow : FogQualityHigh;
    if (!PrepareView(quality, error)) {
        return false;
    }
    SDL_GPUCommandBuffer* command = session.Commands(error);
    if (!command) {
        return false;
    }
    const std::uint64_t start = session.EffectClock();
    const ViewSize& size = kViewSizes[quality];
    const FogFillConstants constants = MakeFillConstants(frame, *map, size);
    const std::array<SDL_GPUTextureSamplerBinding, 3> lightInputs{{{sunGrid, linear}, {skyGrid, linear},
        {view.skyDepth, nearest}}};
    const SDL_GPUTextureSamplerBinding blockInput{view.layers, nearest};
    const std::array<SDL_GPUTextureSamplerBinding, 2> sumInputs{{{view.blocks, nearest}, {view.skyDepth, nearest}}};
    if (!DrawSkyDepth(session, command, constants, error) ||
        !DrawAtlas(session, command, lightPipeline, view.layers, lightInputs.data(),
            static_cast<Uint32>(lightInputs.size()), constants, error) ||
        !DrawAtlas(session, command, blockPipeline, view.blocks, &blockInput, 1, constants, error) ||
        !DrawAtlas(session, command, sumPipeline, view.layers, sumInputs.data(),
            static_cast<Uint32>(sumInputs.size()), constants, error) ||
        !CopyLayers(session, command, size, error)) {
        return false;
    }
    // The scene itself has not changed.
    session.CountEffectDraw(start, false);
    current.grid = view.grid;
    current.sunGrid = sunGrid;
    current.skyGrid = skyGrid;
    current.sampler = linear;
    current.constants = MakeSurfaceConstants(frame, session.Extent());
    current.fill = constants;
    return true;
}

VolumetricFogRenderer::VolumetricFogRenderer() = default;

VolumetricFogRenderer::~VolumetricFogRenderer() = default;

bool VolumetricFogRenderer::Prepare(render::GpuSession& session, std::string& error) {
    SDL_GPUDevice* device = session.EffectAccess().device;
    if (!device) {
        error = "volumetric fog needs a graphics device";
        return false;
    }
    if (resources_ && resources_->device != device) {
        error = "volumetric fog still belongs to another graphics device";
        return false;
    }
    if (Ready()) {
        return true;
    }
    resources_ = std::make_unique<Resources>(device);
    if (!session.PrepareSceneFog(error) || !resources_->CreateFixedParts(error)) {
        Release(session);
        return false;
    }
    resources_->ready = true;
    return true;
}

bool VolumetricFogRenderer::Ready() const {
    return resources_ && resources_->ready;
}

bool VolumetricFogRenderer::SetMap(render::GpuSession& session, std::shared_ptr<const FogMap> map,
    std::string& error) {
    if (map && !Ready()) {
        error = "volumetric fog is not prepared";
        return false;
    }
    if (!resources_ || resources_->map == map) {
        return true;
    }
    // The fog of the map before must not show on this one, whatever happens.
    session.SetSceneFog({});
    resources_->current = {};
    if (!map) {
        resources_->ReleaseMap();
        return true;
    }
    return resources_->UploadMap(session, std::move(map), error);
}

bool VolumetricFogRenderer::Fill(render::GpuSession& session, const FogViewFrame& frame, std::string& error) {
    // Until this view has its own fog there is none, so a failure leaves nothing of the view before.
    session.SetSceneFog({});
    if (resources_) {
        resources_->current = {};
    }
    if (!Ready() || !resources_->map) {
        error = "volumetric fog has no map";
        return false;
    }
    if (!ValidFrame(frame, session.Extent(), error) || !resources_->FillView(session, frame, error)) {
        return false;
    }
    session.SetSceneFog(resources_->current);
    return true;
}

render::SceneFog VolumetricFogRenderer::Current() const {
    return resources_ ? resources_->current : render::SceneFog{};
}

void VolumetricFogRenderer::Release(render::GpuSession& session) {
    session.SetSceneFog({});
    resources_.reset();
}

} // namespace volfog
} // namespace cse
