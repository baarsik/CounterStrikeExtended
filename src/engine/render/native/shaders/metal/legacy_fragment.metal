// Fragment shaders of the legacy scene. Shaders without an alpha test cannot discard, which keeps early depth
// testing. Only the variants with software borders pay for GL_CLAMP. The coverage variants replace the alpha test of
// opaque surfaces in multisampled scenes. The entries ending in Fog take their fog from the grid of volumetric fog.
// Those ending in Smooth can add noise and read the light in unit 1 smoothly, and so can the ones ending in Fog.
#include "fog_grid.h"
#include "legacy_border.h"
#include "legacy_types.h"
#include "../shared/compare.h"
#include "../shared/legacy_shading.h"
#include "../shared/smooth_light.h"

static_assert(sizeof(FogSurfaceConstants) == 64, "Fog uniform layout");

template<bool SoftwareBorder>
float4 Sample(texture2d<float> image, sampler state, float4 coordinate, float4 dimensions, float4 sampling) {
    float2 uv = coordinate.xy / coordinate.w;
    if (dimensions.z != 0) {
        uv /= max(dimensions.xy, float2(1));
    }
    if (!SoftwareBorder || (sampling.x != 1 && sampling.y != 1)) {
        return image.sample(state, uv);
    }
    return SampleBorder(image, state, uv, dimensions, sampling);
}

float4 SampleSmooth(texture2d<float> image, sampler state, float2 uv, float2 size) {
    const float2 offset = SmoothLightOffset(uv, size);
    return 0.25f * (image.sample(state, uv - offset) + image.sample(state, uv + float2(offset.x, -offset.y)) +
        image.sample(state, uv + float2(-offset.x, offset.y)) + image.sample(state, uv + offset));
}

template<bool SoftwareBorder, bool Smooth = false>
float4 ApplyTexture(float4 previous, texture2d<float> image, sampler state, float4 coordinate,
    constant LegacyFragmentConstants& constants, uint unit) {
    // The same enable bit applies to every fragment of the draw, including derivative-based sampling.
    if (constants.Unit[unit].x == 0.0f) {
        return previous;
    }
    const float4 texel = Smooth && constants.Components[unit].z != 0.0f ?
        SampleSmooth(image, state, coordinate.xy / coordinate.w, constants.TextureInfo[unit].xy) :
        Sample<SoftwareBorder>(image, state, coordinate, constants.TextureInfo[unit], constants.Sampling[unit]);
    return Environment(previous, texel, constants.Unit[unit], constants.Components[unit]);
}

float4 ApplyFog(float4 color, float eyeDepth, constant LegacyFragmentConstants& constants) {
    return LegacyFog(color, eyeDepth, constants.FogColor, constants.Fog, constants.FogAlpha);
}

float4 AddNoise(float4 color, LegacyVarying input, constant LegacyFragmentConstants& constants) {
    return float4(color.rgb + constants.Components[0].w * kColorNoise * ColorNoise(input.position.xy), color.a);
}

bool AlphaTest(float alpha, constant LegacyFragmentConstants& constants) {
    return AlphaPass(alpha, uint(constants.FogAlpha.z), constants.FogAlpha.w);
}

template<bool SoftwareBorder, bool Smooth = false>
float4 ApplyTextures(LegacyVarying input, constant LegacyFragmentConstants& constants,
    texture2d<float> texture0, texture2d<float> texture1, texture2d<float> texture2,
    sampler sampler0, sampler sampler1, sampler sampler2) {
    float4 result = ApplyTexture<SoftwareBorder>(input.color, texture0, sampler0, input.uv0, constants, 0);
    result = ApplyTexture<SoftwareBorder, Smooth>(result, texture1, sampler1, input.uv1, constants, 1);
    return ApplyTexture<SoftwareBorder>(result, texture2, sampler2, input.uv2, constants, 2);
}

template<bool SoftwareBorder>
float4 LegacyColor(LegacyVarying input, constant LegacyFragmentConstants& constants,
    texture2d<float> texture0, texture2d<float> texture1, texture2d<float> texture2,
    sampler sampler0, sampler sampler1, sampler sampler2) {
    return ApplyFog(ApplyTextures<SoftwareBorder>(input, constants, texture0, texture1, texture2, sampler0, sampler1,
        sampler2), input.eyeDepth, constants);
}

fragment float4 LegacyFragment(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    return LegacyColor<true>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1, Sampler2);
}

fragment float4 LegacyFragmentAlphaTest(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    const float4 result = LegacyColor<true>(input, constants, Texture0, Texture1, Texture2,
        Sampler0, Sampler1, Sampler2);
    if (!AlphaTest(result.a, constants)) {
        discard_fragment();
    }
    return result;
}

fragment float4 LegacyFragmentHardwareSampling(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    return LegacyColor<false>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1, Sampler2);
}

fragment float4 LegacyFragmentAlphaTestHardwareSampling(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    const float4 result = LegacyColor<false>(input, constants, Texture0, Texture1, Texture2,
        Sampler0, Sampler1, Sampler2);
    if (!AlphaTest(result.a, constants)) {
        discard_fragment();
    }
    return result;
}

float4 CoverageResult(float4 color, constant LegacyFragmentConstants& constants) {
    const float coverage = AlphaCoverage(color.a, fwidth(color.a), constants.FogAlpha.w);
    if (coverage <= 0.0f) {
        discard_fragment();
    }
    return float4(color.rgb, coverage);
}

fragment float4 LegacyFragmentCoverage(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    return CoverageResult(LegacyColor<false>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1,
        Sampler2), constants);
}

fragment float4 LegacySingleTextureFragment(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    return ApplyFog(ApplyTexture<false>(input.color, image, state, input.uv0, constants, 0), input.eyeDepth,
        constants);
}

fragment float4 LegacySingleTextureFragmentAlphaTest(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    const float4 result = ApplyFog(ApplyTexture<false>(input.color, image, state, input.uv0, constants, 0),
        input.eyeDepth, constants);
    if (!AlphaTest(result.a, constants)) {
        discard_fragment();
    }
    return result;
}

fragment float4 LegacySingleTextureFragmentCoverage(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    return CoverageResult(ApplyFog(ApplyTexture<false>(input.color, image, state, input.uv0, constants, 0),
        input.eyeDepth, constants), constants);
}

fragment float4 LegacyWaterFragment(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    const float2 uv = WaterCoordinate(input.uv0.xy / input.uv0.w, constants.Unit[0].w);
    const float4 result = ApplyFog(ApplyTexture<false>(input.color, image, state, float4(uv, 0, 1), constants, 0),
        input.eyeDepth, constants);
    if (constants.FogAlpha.y != 0.0f && !AlphaTest(result.a, constants)) {
        discard_fragment();
    }
    return result;
}

// Fog from the grid ---------------------------------------------------------------------------------------------------

template<int First>
float4 ApplyFogGrid(float4 color, LegacyVarying input, constant LegacyFragmentConstants& constants,
    constant FogSurfaceConstants& fog, constant FogFillConstants& fill, FogTextures<First> textures) {
    const float2 place = FogViewPlace(input.position.xy, fog.viewport);
    const float4 haze = ReadFog(place, input.eyeDepth, textures, fill);
    return AddNoise(FogOverSurface(color, input.eyeDepth, haze, constants.FogColor, constants.Fog, constants.FogAlpha,
        fog), input, constants);
}

float4 AlphaTestResult(float4 color, constant LegacyFragmentConstants& constants) {
    if (!AlphaTest(color.a, constants)) {
        discard_fragment();
    }
    return color;
}

fragment float4 LegacyFragmentFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> Texture0 [[texture(0)]],
    texture2d<float> Texture1 [[texture(1)]], texture2d<float> Texture2 [[texture(2)]],
    sampler Sampler0 [[sampler(0)]], sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]],
    FogTextures<3> fogTextures) {
    const float4 color = ApplyTextures<true>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1,
        Sampler2);
    return ApplyFogGrid(color, input, constants, fog, fill, fogTextures);
}

fragment float4 LegacyFragmentAlphaTestFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> Texture0 [[texture(0)]],
    texture2d<float> Texture1 [[texture(1)]], texture2d<float> Texture2 [[texture(2)]],
    sampler Sampler0 [[sampler(0)]], sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]],
    FogTextures<3> fogTextures) {
    const float4 color = ApplyTextures<true>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1,
        Sampler2);
    return AlphaTestResult(ApplyFogGrid(color, input, constants, fog, fill, fogTextures), constants);
}

fragment float4 LegacyFragmentHardwareSamplingFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> Texture0 [[texture(0)]],
    texture2d<float> Texture1 [[texture(1)]], texture2d<float> Texture2 [[texture(2)]],
    sampler Sampler0 [[sampler(0)]], sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]],
    FogTextures<3> fogTextures) {
    const float4 color = ApplyTextures<false, true>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1,
        Sampler2);
    return ApplyFogGrid(color, input, constants, fog, fill, fogTextures);
}

fragment float4 LegacyFragmentAlphaTestHardwareSamplingFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> Texture0 [[texture(0)]],
    texture2d<float> Texture1 [[texture(1)]], texture2d<float> Texture2 [[texture(2)]],
    sampler Sampler0 [[sampler(0)]], sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]],
    FogTextures<3> fogTextures) {
    const float4 color = ApplyTextures<false, true>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1,
        Sampler2);
    return AlphaTestResult(ApplyFogGrid(color, input, constants, fog, fill, fogTextures), constants);
}

fragment float4 LegacyFragmentCoverageFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> Texture0 [[texture(0)]],
    texture2d<float> Texture1 [[texture(1)]], texture2d<float> Texture2 [[texture(2)]],
    sampler Sampler0 [[sampler(0)]], sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]],
    FogTextures<3> fogTextures) {
    const float4 color = ApplyTextures<false, true>(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1,
        Sampler2);
    return CoverageResult(ApplyFogGrid(color, input, constants, fog, fill, fogTextures), constants);
}

fragment float4 LegacySingleTextureFragmentFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> image [[texture(0)]],
    sampler state [[sampler(0)]], FogTextures<1> fogTextures) {
    const float4 color = ApplyTexture<false>(input.color, image, state, input.uv0, constants, 0);
    return ApplyFogGrid(color, input, constants, fog, fill, fogTextures);
}

fragment float4 LegacySingleTextureFragmentAlphaTestFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> image [[texture(0)]],
    sampler state [[sampler(0)]], FogTextures<1> fogTextures) {
    const float4 color = ApplyTexture<false>(input.color, image, state, input.uv0, constants, 0);
    return AlphaTestResult(ApplyFogGrid(color, input, constants, fog, fill, fogTextures), constants);
}

fragment float4 LegacySingleTextureFragmentCoverageFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> image [[texture(0)]],
    sampler state [[sampler(0)]], FogTextures<1> fogTextures) {
    const float4 color = ApplyTexture<false>(input.color, image, state, input.uv0, constants, 0);
    return CoverageResult(ApplyFogGrid(color, input, constants, fog, fill, fogTextures), constants);
}

fragment float4 LegacyWaterFragmentFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    constant FogFillConstants& fill [[buffer(2)]], texture2d<float> image [[texture(0)]],
    sampler state [[sampler(0)]], FogTextures<1> fogTextures) {
    const float2 uv = WaterCoordinate(input.uv0.xy / input.uv0.w, constants.Unit[0].w);
    const float4 color = ApplyTexture<false>(input.color, image, state, float4(uv, 0, 1), constants, 0);
    const float4 result = ApplyFogGrid(color, input, constants, fog, fill, fogTextures);
    if (constants.FogAlpha.y != 0.0f && !AlphaTest(result.a, constants)) {
        discard_fragment();
    }
    return result;
}

// The box of the sky stands at a made-up distance, so it takes the layer of the sky instead of a depth.
fragment float4 LegacySkyFragmentFog(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]], constant FogSurfaceConstants& fog [[buffer(1)]],
    texture2d<float> image [[texture(0)]], texture3d<float> grid [[texture(1)]], sampler state [[sampler(0)]],
    sampler gridState [[sampler(1)]]) {
    const float4 color = ApplyTexture<false>(input.color, image, state, input.uv0, constants, 0);
    const float4 haze = grid.sample(gridState, FogSkyPlace(input.position.xy, fog), level(0));
    return AddNoise(FogOverSky(color, haze, FogRise(input.position.xy, fog), fog), input, constants);
}

// Noise and smooth light ----------------------------------------------------------------------------------------------

float4 SmoothColor(LegacyVarying input, constant LegacyFragmentConstants& constants,
    texture2d<float> texture0, texture2d<float> texture1, texture2d<float> texture2,
    sampler sampler0, sampler sampler1, sampler sampler2) {
    const float4 color = ApplyTextures<false, true>(input, constants, texture0, texture1, texture2, sampler0,
        sampler1, sampler2);
    return AddNoise(ApplyFog(color, input.eyeDepth, constants), input, constants);
}

float4 SmoothSingleTextureColor(LegacyVarying input, float4 coordinate, constant LegacyFragmentConstants& constants,
    texture2d<float> image, sampler state) {
    const float4 color = ApplyTexture<false>(input.color, image, state, coordinate, constants, 0);
    return AddNoise(ApplyFog(color, input.eyeDepth, constants), input, constants);
}

fragment float4 LegacyFragmentHardwareSamplingSmooth(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    return SmoothColor(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1, Sampler2);
}

fragment float4 LegacyFragmentAlphaTestHardwareSamplingSmooth(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    const float4 color = SmoothColor(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1, Sampler2);
    return AlphaTestResult(color, constants);
}

fragment float4 LegacyFragmentCoverageSmooth(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> Texture0 [[texture(0)]], texture2d<float> Texture1 [[texture(1)]],
    texture2d<float> Texture2 [[texture(2)]], sampler Sampler0 [[sampler(0)]],
    sampler Sampler1 [[sampler(1)]], sampler Sampler2 [[sampler(2)]]) {
    const float4 color = SmoothColor(input, constants, Texture0, Texture1, Texture2, Sampler0, Sampler1, Sampler2);
    return CoverageResult(color, constants);
}

fragment float4 LegacySingleTextureFragmentSmooth(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    return SmoothSingleTextureColor(input, input.uv0, constants, image, state);
}

fragment float4 LegacySingleTextureFragmentAlphaTestSmooth(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    const float4 color = SmoothSingleTextureColor(input, input.uv0, constants, image, state);
    return AlphaTestResult(color, constants);
}

fragment float4 LegacySingleTextureFragmentCoverageSmooth(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    const float4 color = SmoothSingleTextureColor(input, input.uv0, constants, image, state);
    return CoverageResult(color, constants);
}

fragment float4 LegacyWaterFragmentSmooth(LegacyVarying input [[stage_in]],
    constant LegacyFragmentConstants& constants [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler state [[sampler(0)]]) {
    const float2 uv = WaterCoordinate(input.uv0.xy / input.uv0.w, constants.Unit[0].w);
    const float4 color = SmoothSingleTextureColor(input, float4(uv, 0, 1), constants, image, state);
    return constants.FogAlpha.y != 0.0f ? AlphaTestResult(color, constants) : color;
}
