#pragma once

#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>

namespace cse {
namespace render {

// Every production shader entry point. Metal, DXBC and SPIR-V builds share these names and bindings.
enum class GpuShaderId : std::uint8_t {
    LegacyVertex,
    LegacyWorldVertex,
    LegacySingleTextureVertex,
    LegacyCompactSingleTextureVertex,
    LegacyFragmentHardwareSampling,
    LegacyFragmentAlphaTestHardwareSampling,
    LegacyFragment,
    LegacyFragmentAlphaTest,
    LegacyFragmentCoverage,
    LegacySingleTextureFragment,
    LegacySingleTextureFragmentAlphaTest,
    LegacySingleTextureFragmentCoverage,
    LegacyWaterFragment,
    RadarVertex,
    RadarPrimitive,
    RadarMask,
    RadarMesh,
    RadarTone,
    RadarFilter,
    RadarBackdrop,
    NightVisionBright,
    NightVisionAdapt,
    NightVisionComposite,
    GlassVertex,
    GlassFragment,
    SmokeVertex,
    SmokeDepthRangeSamples,
    SmokeDepthRangeUsualSamples,
    SmokeDepthRangeSingle,
    SmokeDepthRangeReduce,
    SmokeVolume,
    SmokeCompositeSamples,
    SmokeCompositeUsualSamples,
    SmokeCompositeSingle,
    // Not built for Metal, which uses SDL's blit.
    BlitVertex,
    BlitFragment,
    Count
};

constexpr std::size_t kGpuShaderCount = static_cast<std::size_t>(GpuShaderId::Count);

struct GpuShaderInfo {
    const char* entrypoint;
    SDL_GPUShaderStage stage;
    std::uint8_t samplers;
    std::uint8_t uniformBuffers;
};

const GpuShaderInfo& ShaderInfo(GpuShaderId id);

// Returns null and sets SDL's error when the build has no code for the format or the driver rejects it.
SDL_GPUShader* CreateGpuShader(SDL_GPUDevice* device, SDL_GPUShaderFormat format, GpuShaderId id);

}
}
