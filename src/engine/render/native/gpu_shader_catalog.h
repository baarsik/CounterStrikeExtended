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
    // The same with the grid of volumetric fog; see GpuSession::SetSceneFog.
    LegacyFragmentHardwareSamplingFog,
    LegacyFragmentAlphaTestHardwareSamplingFog,
    LegacyFragmentFog,
    LegacyFragmentAlphaTestFog,
    LegacyFragmentCoverageFog,
    LegacySingleTextureFragmentFog,
    LegacySingleTextureFragmentAlphaTestFog,
    LegacySingleTextureFragmentCoverageFog,
    LegacyWaterFragmentFog,
    LegacySkyFragmentFog,
    // For draws with noise or smooth light; see RasterState::smoothColor.
    LegacyFragmentHardwareSamplingSmooth,
    LegacyFragmentAlphaTestHardwareSamplingSmooth,
    LegacyFragmentCoverageSmooth,
    LegacySingleTextureFragmentSmooth,
    LegacySingleTextureFragmentAlphaTestSmooth,
    LegacySingleTextureFragmentCoverageSmooth,
    LegacyWaterFragmentSmooth,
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
    // The same for a view in fog.
    SmokeVolumeFog,
    SmokeCompositeSamplesFog,
    SmokeCompositeUsualSamplesFog,
    SmokeCompositeSingleFog,
    FogSkyVertex,
    FogSkyDepth,
    FogVertex,
    FogLight,
    FogBlocks,
    FogSum,
    OcclusionVertex,
    OcclusionDepthSamples,
    OcclusionDepthSingle,
    OcclusionSearchHigh,
    OcclusionSearchLow,
    OcclusionFilter,
    OcclusionCompositeUsualSamples,
    OcclusionCompositeFirstSample,
    OcclusionCompositeSingle,
    OcclusionCompositeUsualSamplesFog,
    OcclusionCompositeFirstSampleFog,
    OcclusionCompositeSingleFog,
    BloomVertex,
    BloomLampVertex,
    BloomFindLampsSamples,
    BloomFindLampsSingle,
    BloomShowLampsSamples,
    BloomShowLampsSingle,
    BloomReduce,
    BloomMix,
    BloomComposite,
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
