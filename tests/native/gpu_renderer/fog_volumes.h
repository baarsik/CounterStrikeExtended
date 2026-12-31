#pragma once

// The 3D textures and the uniform block that a reader of volumetric fog needs, with any content. The values come from
// the formulas of ../volumetric_fog.

#include "fog_reference.h"
#include "session_fixture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace cse::render::fixture {

struct TextureSize {
    Uint32 width = 0;
    Uint32 height = 0;
    Uint32 layers = 1;
};

inline void RequireMade(bool made, const char* what) {
    if (!made) {
        Fail(std::string(what) + ": " + SDL_GetError());
    }
}

inline SDL_GPUTexture* MakeVolume(SDL_GPUDevice* device, SDL_GPUTextureFormat format, const TextureSize& size,
    const void* data, std::size_t bytes) {
    constexpr std::size_t kSmallestTransfer = 4;
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_3D;
    info.format = format;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = size.width;
    info.height = size.height;
    info.layer_count_or_depth = size.layers;
    info.num_levels = 1;
    auto* texture = SDL_CreateGPUTexture(device, &info);
    RequireMade(texture, "No volume");
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = static_cast<Uint32>(std::max(bytes, kSmallestTransfer));
    auto* transfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);
    RequireMade(transfer, "No memory for a volume");
    void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
    RequireMade(mapped, "A volume was not mapped");
    std::memcpy(mapped, data, bytes);
    SDL_UnmapGPUTransferBuffer(device, transfer);
    auto* command = SDL_AcquireGPUCommandBuffer(device);
    RequireMade(command, "No commands for a volume");
    auto* copy = SDL_BeginGPUCopyPass(command);
    SDL_GPUTextureTransferInfo source{};
    source.transfer_buffer = transfer;
    source.pixels_per_row = size.width;
    source.rows_per_layer = size.height;
    SDL_GPUTextureRegion region{};
    region.texture = texture;
    region.w = size.width;
    region.h = size.height;
    region.d = size.layers;
    SDL_UploadToGPUTexture(copy, &source, &region, false);
    SDL_EndGPUCopyPass(copy);
    RequireMade(SDL_SubmitGPUCommandBuffer(command), "A volume was not uploaded");
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return texture;
}

// A light grid of a map.
inline SDL_GPUTexture* MakeVolume(SDL_GPUDevice* device, const cse::volfog::Grid& grid) {
    const TextureSize size{static_cast<Uint32>(grid.size[0]), static_cast<Uint32>(grid.size[1]),
        static_cast<Uint32>(grid.size[2])};
    return MakeVolume(device, SDL_GPU_TEXTUREFORMAT_R8_UNORM, size, grid.values.data(), grid.values.size());
}

// The same light everywhere.
inline cse::volfog::Grid EvenLight(std::uint8_t light) {
    cse::volfog::Grid grid;
    std::fill(std::begin(grid.size), std::end(grid.size), 1);
    grid.cell = 1.0f;
    grid.values = {light};
    return grid;
}

// Two cubes one behind the other along x, for a grid that is dark in front of a place and lit behind it.
inline cse::volfog::Grid LitBehind(double place, bool lit) {
    cse::volfog::Grid grid;
    grid.cell = 1.0f;
    grid.size[0] = 2;
    grid.size[1] = 1;
    grid.size[2] = 1;
    // Linear between the middles of the cubes, so the light starts exactly at the place.
    grid.origin[0] = static_cast<float>(place) - 0.5f * grid.cell;
    grid.values = {0, static_cast<std::uint8_t>(lit ? 255 : 0)};
    return grid;
}

// A map with such light of the sun and of the sky, or with none at all.
inline std::shared_ptr<cse::volfog::FogMap> MapLitBehind(double place, bool lit) {
    const fog_test::Vec toSun = smoke_test::Normalized({0.8, 0.3, 0.5});
    auto map = std::make_shared<cse::volfog::FogMap>();
    map->sunGrid = LitBehind(place, lit);
    map->skyGrid = LitBehind(place, lit);
    map->sun.usable = true;
    map->sun.direction[0] = static_cast<float>(toSun.x);
    map->sun.direction[1] = static_cast<float>(toSun.y);
    map->sun.direction[2] = static_cast<float>(toSun.z);
    map->sun.warmth = 0.6f;
    return map;
}

// Where a thing stands between two slices of the grid, and from where on the air is lit. All are depths.
struct LitAir {
    const char* name;
    double thing;
    double light;
    bool shows; // The light in front of the thing.
};

// Two places that show how the fog in front of a thing is read, which reaches from behind the slice to its depth. Light
// behind it must not show, although the next slice holds it. Light that begins at the slice has to show, although that
// slice does not hold it yet.
inline std::array<LitAir, 2> LightBetweenSlices(int slice, double thickness) {
    constexpr double kApart = 1.0;
    const double start = fog_test::SliceDepth(slice);
    const double end = fog_test::SliceDepth(slice + 1);
    const double front = start + thickness + kApart;
    return {{{"light behind it", front, front, false}, {"light in front of it", end - kApart, start, true}}};
}

// Free fog in strong sun, where the light between two slices shows best.
inline cse::fog::Fog SunnyFog() {
    cse::fog::Fog fog;
    fog.kind = cse::fog::Kind::Free;
    fog.color = {{255, 220, 100}};
    fog.density = 900;
    fog.sun = cse::fog::kSunRange.highest;
    return fog;
}

inline SDL_GPUSampler* MakeLinearSampler(SDL_GPUDevice* device) {
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = SDL_GPU_FILTER_LINEAR;
    info.mag_filter = SDL_GPU_FILTER_LINEAR;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    auto* sampler = SDL_CreateGPUSampler(device, &info);
    RequireMade(sampler, "No sampler for volumes");
    return sampler;
}

struct FillView {
    fog_test::Vec eye;
    fog_test::Vec forward;
    fog_test::Vec right; // As long as the tangent of half the width.
    fog_test::Vec up;    // And of half the height.
    int columns = 1;
    int rows = 1;
    int tilesAcross = 1;
    int steps = 1;
};

inline FogFillConstants MakeFillConstants(const cse::fog::Fog& fog, const cse::volfog::FogMap& map,
    const FillView& view) {
    using fog_test::Color;
    using fog_test::Vec;
    constexpr double kPercent = 0.01;
    const auto row = [](Vec value, double last) {
        return std::array<float, 4>{{static_cast<float>(value.x), static_cast<float>(value.y),
            static_cast<float>(value.z), static_cast<float>(last)}};
    };
    const auto colorRow = [&row](Color value, double last) {
        return row({value.r, value.g, value.b}, last);
    };
    const auto place = [](const cse::volfog::Grid& grid) {
        return Vec{grid.origin[0], grid.origin[1], grid.origin[2]};
    };
    const auto scale = [](const cse::volfog::Grid& grid) {
        return Vec{1.0 / (grid.cell * grid.size[0]), 1.0 / (grid.cell * grid.size[1]),
            1.0 / (grid.cell * grid.size[2])};
    };
    const Color base{static_cast<double>(fog.color[0]), static_cast<double>(fog.color[1]),
        static_cast<double>(fog.color[2])};
    const auto colors = fog_test::ColorsOf(base, map.sun.warmth);
    const float* toSun = map.sun.direction;
    const double falloff = fog.falloff;
    FogFillConstants constants;
    constants.eye = row(view.eye, fog.kind == cse::fog::Kind::Free ? 1.0 : 0.0);
    constants.forward = row(view.forward, fog_test::LightRange(fog));
    constants.right = row(view.right, fog.tint * kPercent);
    constants.up = row(view.up, fog_test::SoftLimit(fog));
    constants.toSun = row({toSun[0], toSun[1], toSun[2]}, fog.sun * kPercent);
    constants.color = colorRow(base, static_cast<double>(fog.density) / cse::fog::kDensityScale);
    constants.warm = colorRow(colors.warm, 0.0);
    constants.cool = colorRow(colors.cool, 0.0);
    constants.height = row({static_cast<double>(fog.base), falloff, falloff > 0.0 ? 1.0 / falloff : 0.0}, 0.0);
    constants.sunOrigin = row(place(map.sunGrid), 0.0);
    constants.sunScale = row(scale(map.sunGrid), 0.0);
    constants.skyOrigin = row(place(map.skyGrid), 0.0);
    constants.skyScale = row(scale(map.skyGrid), 0.0);
    constants.tiles = row({static_cast<double>(view.columns), static_cast<double>(view.rows),
        static_cast<double>(view.tilesAcross)}, view.steps);
    return constants;
}

// How far a texel of a filled grid is from what it has to hold.
struct LayerMiss {
    double light = 0.0; // Levels
    double share = 0.0;
};

inline LayerMiss CompareTexels(const fog_test::Haze& actual, const fog_test::Haze& expected) {
    return {std::max({std::fabs(actual.light.r - expected.light.r), std::fabs(actual.light.g - expected.light.g),
        std::fabs(actual.light.b - expected.light.b)}), std::fabs(actual.share - expected.share)};
}

// The slices hold sums, which count the share that is taken. In free fog the sun can add up to more light than a
// picture has. The soft limit then evens out how coarse the numbers in the texture become.
inline LayerMiss CompareSlice(const cse::fog::Fog& fog, fog_test::Haze actual,
    const fog_test::FogReference::Sum& expected) {
    fog_test::Haze wanted{expected.light, 1.0 - expected.share};
    if (fog.kind == cse::fog::Kind::Free) {
        wanted.light = fog_test::LimitLight(fog, wanted.light);
        actual.light = fog_test::LimitLight(fog, actual.light);
    }
    return CompareTexels(actual, wanted);
}

// In front of the sky the fog is finished: that of free fog has the share that is left, that of matched fog always 1.
// The color of matched fog only counts as far as there is fog in front of the sky.
inline LayerMiss CompareSkyLayer(const cse::fog::Fog& fog, const fog_test::Haze& actual, fog_test::Haze expected) {
    double weight = 1.0;
    if (fog.kind != cse::fog::Kind::Free) {
        weight = 1.0 - expected.share;
        expected.share = 1.0;
    }
    LayerMiss miss = CompareTexels(actual, expected);
    miss.light *= weight;
    return miss;
}

} // namespace cse::render::fixture
