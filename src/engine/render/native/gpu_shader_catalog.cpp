#include "gpu_shader_catalog.h"
#include "shaders/shader_code.h"

#ifdef CSE_GPU_SHADERS_METAL
#include "metal_ambient_occlusion.h"
#include "metal_bloom.h"
#include "metal_blur.h"
#include "metal_effect_vertex.h"
#include "metal_glass.h"
#include "metal_legacy_fragment.h"
#include "metal_legacy_vertex.h"
#include "metal_night_vision.h"
#include "metal_radar_map.h"
#include "metal_radar_mask.h"
#include "metal_radar_primitive.h"
#include "metal_soft_smoke.h"
#include "metal_volumetric_fog.h"
#endif

#ifdef CSE_GPU_SHADERS_DXBC
#include "dxbc_ambient_occlusion.h"
#include "dxbc_blit.h"
#include "dxbc_bloom.h"
#include "dxbc_blur.h"
#include "dxbc_effect_vertex.h"
#include "dxbc_glass.h"
#include "dxbc_legacy_fragment.h"
#include "dxbc_legacy_vertex.h"
#include "dxbc_night_vision.h"
#include "dxbc_radar_map.h"
#include "dxbc_radar_mask.h"
#include "dxbc_radar_primitive.h"
#include "dxbc_soft_smoke.h"
#include "dxbc_volumetric_fog.h"
#endif

#ifdef CSE_GPU_SHADERS_SPIRV
#include "spirv_ambient_occlusion.h"
#include "spirv_blit.h"
#include "spirv_bloom.h"
#include "spirv_blur.h"
#include "spirv_effect_vertex.h"
#include "spirv_glass.h"
#include "spirv_legacy_fragment.h"
#include "spirv_legacy_vertex.h"
#include "spirv_night_vision.h"
#include "spirv_radar_map.h"
#include "spirv_radar_mask.h"
#include "spirv_radar_primitive.h"
#include "spirv_soft_smoke.h"
#include "spirv_volumetric_fog.h"
#endif

// Entries every format provides: name, Metal library that holds it, stage, samplers, uniform buffers.
#define CSE_RENDERER_SHADERS(SHADER) \
    SHADER(LegacyVertex, LegacyVertex, VERTEX, 0, 1) \
    SHADER(LegacyWorldVertex, LegacyVertex, VERTEX, 0, 1) \
    SHADER(LegacySingleTextureVertex, LegacyVertex, VERTEX, 0, 1) \
    SHADER(LegacyCompactSingleTextureVertex, LegacyVertex, VERTEX, 0, 1) \
    SHADER(LegacyFragmentHardwareSampling, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacyFragmentAlphaTestHardwareSampling, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacyFragment, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacyFragmentAlphaTest, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacyFragmentCoverage, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacySingleTextureFragment, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(LegacySingleTextureFragmentAlphaTest, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(LegacySingleTextureFragmentCoverage, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(LegacyWaterFragment, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(LegacyFragmentHardwareSamplingFog, LegacyFragment, FRAGMENT, 6, 3) \
    SHADER(LegacyFragmentAlphaTestHardwareSamplingFog, LegacyFragment, FRAGMENT, 6, 3) \
    SHADER(LegacyFragmentFog, LegacyFragment, FRAGMENT, 6, 3) \
    SHADER(LegacyFragmentAlphaTestFog, LegacyFragment, FRAGMENT, 6, 3) \
    SHADER(LegacyFragmentCoverageFog, LegacyFragment, FRAGMENT, 6, 3) \
    SHADER(LegacySingleTextureFragmentFog, LegacyFragment, FRAGMENT, 4, 3) \
    SHADER(LegacySingleTextureFragmentAlphaTestFog, LegacyFragment, FRAGMENT, 4, 3) \
    SHADER(LegacySingleTextureFragmentCoverageFog, LegacyFragment, FRAGMENT, 4, 3) \
    SHADER(LegacyWaterFragmentFog, LegacyFragment, FRAGMENT, 4, 3) \
    SHADER(LegacySkyFragmentFog, LegacyFragment, FRAGMENT, 2, 2) \
    SHADER(LegacyFragmentHardwareSamplingSmooth, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacyFragmentAlphaTestHardwareSamplingSmooth, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacyFragmentCoverageSmooth, LegacyFragment, FRAGMENT, 3, 1) \
    SHADER(LegacySingleTextureFragmentSmooth, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(LegacySingleTextureFragmentAlphaTestSmooth, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(LegacySingleTextureFragmentCoverageSmooth, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(LegacyWaterFragmentSmooth, LegacyFragment, FRAGMENT, 1, 1) \
    SHADER(RadarVertex, EffectVertex, VERTEX, 0, 1) \
    SHADER(RadarPrimitive, RadarPrimitive, FRAGMENT, 1, 1) \
    SHADER(RadarMask, RadarMask, FRAGMENT, 1, 1) \
    SHADER(RadarMesh, RadarMap, FRAGMENT, 2, 1) \
    SHADER(RadarTone, RadarMap, FRAGMENT, 1, 1) \
    SHADER(RadarFilter, Blur, FRAGMENT, 1, 1) \
    SHADER(RadarBackdrop, Blur, FRAGMENT, 1, 1) \
    SHADER(NightVisionBright, NightVision, FRAGMENT, 2, 1) \
    SHADER(NightVisionAdapt, NightVision, FRAGMENT, 2, 1) \
    SHADER(NightVisionComposite, NightVision, FRAGMENT, 3, 1) \
    SHADER(GlassVertex, Glass, VERTEX, 1, 1) \
    SHADER(GlassFragment, Glass, FRAGMENT, 2, 1) \
    SHADER(SmokeVertex, SoftSmoke, VERTEX, 0, 0) \
    SHADER(SmokeDepthRangeSamples, SoftSmoke, FRAGMENT, 1, 1) \
    SHADER(SmokeDepthRangeUsualSamples, SoftSmoke, FRAGMENT, 1, 1) \
    SHADER(SmokeDepthRangeSingle, SoftSmoke, FRAGMENT, 1, 1) \
    SHADER(SmokeDepthRangeReduce, SoftSmoke, FRAGMENT, 1, 1) \
    SHADER(SmokeVolume, SoftSmoke, FRAGMENT, 5, 1) \
    SHADER(SmokeCompositeSamples, SoftSmoke, FRAGMENT, 7, 1) \
    SHADER(SmokeCompositeUsualSamples, SoftSmoke, FRAGMENT, 7, 1) \
    SHADER(SmokeCompositeSingle, SoftSmoke, FRAGMENT, 7, 1) \
    SHADER(SmokeVolumeFog, SoftSmoke, FRAGMENT, 5, 1) \
    SHADER(SmokeCompositeSamplesFog, SoftSmoke, FRAGMENT, 11, 3) \
    SHADER(SmokeCompositeUsualSamplesFog, SoftSmoke, FRAGMENT, 11, 3) \
    SHADER(SmokeCompositeSingleFog, SoftSmoke, FRAGMENT, 11, 3) \
    SHADER(FogSkyVertex, VolumetricFog, VERTEX, 0, 1) \
    SHADER(FogSkyDepth, VolumetricFog, FRAGMENT, 0, 0) \
    SHADER(FogVertex, VolumetricFog, VERTEX, 0, 0) \
    SHADER(FogLight, VolumetricFog, FRAGMENT, 3, 1) \
    SHADER(FogBlocks, VolumetricFog, FRAGMENT, 1, 1) \
    SHADER(FogSum, VolumetricFog, FRAGMENT, 2, 1) \
    SHADER(OcclusionVertex, AmbientOcclusion, VERTEX, 0, 0) \
    SHADER(OcclusionDepthSamples, AmbientOcclusion, FRAGMENT, 1, 1) \
    SHADER(OcclusionDepthSingle, AmbientOcclusion, FRAGMENT, 1, 1) \
    SHADER(OcclusionSearchHigh, AmbientOcclusion, FRAGMENT, 1, 1) \
    SHADER(OcclusionSearchLow, AmbientOcclusion, FRAGMENT, 1, 1) \
    SHADER(OcclusionFilter, AmbientOcclusion, FRAGMENT, 2, 1) \
    SHADER(OcclusionCompositeUsualSamples, AmbientOcclusion, FRAGMENT, 4, 1) \
    SHADER(OcclusionCompositeFirstSample, AmbientOcclusion, FRAGMENT, 4, 1) \
    SHADER(OcclusionCompositeSingle, AmbientOcclusion, FRAGMENT, 4, 1) \
    SHADER(OcclusionCompositeUsualSamplesFog, AmbientOcclusion, FRAGMENT, 7, 3) \
    SHADER(OcclusionCompositeFirstSampleFog, AmbientOcclusion, FRAGMENT, 7, 3) \
    SHADER(OcclusionCompositeSingleFog, AmbientOcclusion, FRAGMENT, 7, 3) \
    SHADER(BloomVertex, Bloom, VERTEX, 0, 0) \
    SHADER(BloomLampVertex, Bloom, VERTEX, 0, 0) \
    SHADER(BloomFindLampsSamples, Bloom, FRAGMENT, 2, 1) \
    SHADER(BloomFindLampsSingle, Bloom, FRAGMENT, 2, 1) \
    SHADER(BloomShowLampsSamples, Bloom, FRAGMENT, 6, 3) \
    SHADER(BloomShowLampsSingle, Bloom, FRAGMENT, 6, 3) \
    SHADER(BloomReduce, Bloom, FRAGMENT, 1, 1) \
    SHADER(BloomMix, Bloom, FRAGMENT, 2, 1) \
    SHADER(BloomComposite, Bloom, FRAGMENT, 1, 1)

// Metal has no code for these because it uses SDL's blit.
#define CSE_BLIT_SHADERS(SHADER) \
    SHADER(BlitVertex, None, VERTEX, 0, 0) \
    SHADER(BlitFragment, None, FRAGMENT, 1, 1)

namespace cse {
namespace render {
namespace {

struct CatalogEntry {
    GpuShaderId id;
    GpuShaderInfo info;
};

#define CSE_CATALOG_ENTRY(name, library, stage, samplers, uniformBuffers) \
    {GpuShaderId::name, {#name, SDL_GPU_SHADERSTAGE_##stage, samplers, uniformBuffers}},

constexpr CatalogEntry kCatalog[] = {
    CSE_RENDERER_SHADERS(CSE_CATALOG_ENTRY)
    CSE_BLIT_SHADERS(CSE_CATALOG_ENTRY)
};

#undef CSE_CATALOG_ENTRY

constexpr bool FollowsIdOrder() {
    for (std::size_t index = 0; index < kGpuShaderCount; ++index) {
        if (static_cast<std::size_t>(kCatalog[index].id) != index) {
            return false;
        }
    }
    return true;
}

static_assert(sizeof(kCatalog) / sizeof(kCatalog[0]) == kGpuShaderCount, "Every shader needs a catalog entry");
static_assert(FollowsIdOrder(), "ShaderInfo indexes the catalog by GpuShaderId");

template<std::size_t Size>
GpuShaderCode Code(const unsigned char (&data)[Size]) {
    GpuShaderCode code;
    code.data = data;
    code.size = Size;
    return code;
}

#ifdef CSE_GPU_SHADERS_METAL
#define CSE_METAL_CASE(name, library, stage, samplers, uniformBuffers) \
    case GpuShaderId::name: \
        return Code(kMetal##library);

GpuShaderCode MetalCode(GpuShaderId id) {
    switch (id) {
    CSE_RENDERER_SHADERS(CSE_METAL_CASE)
    default:
        return {};
    }
}

#undef CSE_METAL_CASE
#endif

#ifdef CSE_GPU_SHADERS_DXBC
#define CSE_DXBC_CASE(name, library, stage, samplers, uniformBuffers) \
    case GpuShaderId::name: \
        return Code(kDxbc##name);

GpuShaderCode DxbcCode(GpuShaderId id) {
    switch (id) {
    CSE_RENDERER_SHADERS(CSE_DXBC_CASE)
    CSE_BLIT_SHADERS(CSE_DXBC_CASE)
    default:
        return {};
    }
}

#undef CSE_DXBC_CASE
#endif

#ifdef CSE_GPU_SHADERS_SPIRV
#define CSE_SPIRV_CASE(name, library, stage, samplers, uniformBuffers) \
    case GpuShaderId::name: \
        return Code(kSpirv##name);

GpuShaderCode SpirvCode(GpuShaderId id) {
    switch (id) {
    CSE_RENDERER_SHADERS(CSE_SPIRV_CASE)
    CSE_BLIT_SHADERS(CSE_SPIRV_CASE)
    default:
        return {};
    }
}

#undef CSE_SPIRV_CASE
#endif

}

const GpuShaderInfo& ShaderInfo(GpuShaderId id) {
    return kCatalog[static_cast<std::size_t>(id)].info;
}

GpuShaderCode ShaderCode(SDL_GPUShaderFormat format, GpuShaderId id) {
    GpuShaderCode code;
    switch (format) {
#ifdef CSE_GPU_SHADERS_METAL
    case SDL_GPU_SHADERFORMAT_METALLIB:
        code = MetalCode(id);
        break;
#endif
#ifdef CSE_GPU_SHADERS_DXBC
    case SDL_GPU_SHADERFORMAT_DXBC:
        code = DxbcCode(id);
        break;
#endif
#ifdef CSE_GPU_SHADERS_SPIRV
    case SDL_GPU_SHADERFORMAT_SPIRV:
        code = SpirvCode(id);
        break;
#endif
    default:
        static_cast<void>(id);
        break;
    }
    return code;
}

SDL_GPUShader* CreateGpuShader(SDL_GPUDevice* device, SDL_GPUShaderFormat format, GpuShaderId id) {
    const GpuShaderInfo& shader = ShaderInfo(id);
    const GpuShaderCode code = ShaderCode(format, id);
    if (!code.data) {
        SDL_SetError("This build has no %s shader for GPU format 0x%x", shader.entrypoint,
            static_cast<unsigned>(format));
        return nullptr;
    }
    SDL_GPUShaderCreateInfo info{};
    info.code = code.data;
    info.code_size = code.size;
    info.entrypoint = shader.entrypoint;
    info.format = format;
    info.stage = shader.stage;
    info.num_samplers = shader.samplers;
    info.num_uniform_buffers = shader.uniformBuffers;
    return SDL_CreateGPUShader(device, &info);
}

}
}
