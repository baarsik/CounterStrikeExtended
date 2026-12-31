// Fragment shaders of the legacy scene. Shaders without an alpha test cannot discard, which keeps early depth
// testing. Only the variants with software borders pay for GL_CLAMP. The coverage variants replace the alpha test of
// opaque surfaces in multisampled scenes. The entries ending in Fog take their fog from the grid of volumetric fog.
// Those ending in Smooth can add noise and read the light in unit 1 smoothly, and so can the ones ending in Fog.
#include "legacy_types.hlsli"
#include "legacy_border.hlsli"
#include "fog_grid.hlsli"
#include "../shared/compare.h"
#include "../shared/legacy_shading.h"
#include "../shared/smooth_light.h"

CSE_TEXTURE(Texture0, 0, space2);
CSE_TEXTURE(Texture1, 1, space2);
CSE_TEXTURE(Texture2, 2, space2);
// Behind the textures of the surface, of which there are three or one.
CSE_FOG_TEXTURES(FogGrid, 3, 4, 5);
CSE_FOG_TEXTURES(SingleTextureFogGrid, 1, 2, 3);

cbuffer FragmentConstants : register(b0, space3) {
    LegacyFragmentConstants constants;
};

cbuffer FogConstants : register(b1, space3) {
    FogSurfaceConstants fogSurface;
};

cbuffer FogRestConstants : register(b2, space3) {
    FogFillConstants fogFill;
};

float4 SampleUnit(Texture2D<float4> image, SamplerState state, float4 coordinate, float4 dimensions, float4 sampling,
    const bool softwareBorder) {
    float2 uv = coordinate.xy / coordinate.w;
    if (dimensions.z != 0.0f) {
        uv /= max(dimensions.xy, float2(1.0f, 1.0f));
    }
    float4 result;
    // The wrap modes come from the uniform block, so every pixel of the draw takes the same side.
    [branch]
    if (softwareBorder && (sampling.x == 1.0f || sampling.y == 1.0f)) {
        result = SampleBorder(image, state, uv, dimensions, sampling);
    } else {
        result = image.Sample(state, uv);
    }
    return result;
}

float4 SampleSmooth(Texture2D<float4> image, SamplerState state, float2 uv, float2 size) {
    const float2 offset = SmoothLightOffset(uv, size);
    return 0.25f * (image.Sample(state, uv - offset) + image.Sample(state, uv + float2(offset.x, -offset.y)) +
        image.Sample(state, uv + float2(-offset.x, offset.y)) + image.Sample(state, uv + offset));
}

float4 ApplyTexture(float4 previous, Texture2D<float4> image, SamplerState state, float4 coordinate, const uint unit,
    const bool softwareBorder, const bool smoothLight) {
    float4 result = previous;
    // The same enable bit applies to every fragment of the draw, including derivative-based sampling.
    [branch]
    if (constants.Unit[unit].x != 0.0f) {
        float4 texel;
        [branch]
        if (smoothLight && constants.Components[unit].z != 0.0f) {
            texel = SampleSmooth(image, state, coordinate.xy / coordinate.w, constants.TextureInfo[unit].xy);
        } else {
            texel = SampleUnit(image, state, coordinate, constants.TextureInfo[unit], constants.Sampling[unit],
                softwareBorder);
        }
        result = Environment(previous, texel, constants.Unit[unit], constants.Components[unit]);
    }
    return result;
}

float4 ApplyFog(float4 color, float eyeDepth) {
    return LegacyFog(color, eyeDepth, constants.FogColor, constants.Fog, constants.FogAlpha);
}

float4 AddNoise(float4 color, LegacyVarying input) {
    return float4(color.rgb + constants.Components[0].w * kColorNoise * ColorNoise(input.position.xy), color.a);
}

// haze comes from ReadFog.
float4 ApplyFogGrid(float4 color, LegacyVarying input, float4 haze) {
    return AddNoise(FogOverSurface(color, input.eyeDepth, haze, constants.FogColor, constants.Fog, constants.FogAlpha,
        fogSurface), input);
}

float4 ApplyTextures(LegacyVarying input, const bool softwareBorder, const bool smoothLight) {
    float4 result = ApplyTexture(input.color, Texture0, Texture0Sampler, input.uv0, 0, softwareBorder, false);
    result = ApplyTexture(result, Texture1, Texture1Sampler, input.uv1, 1, softwareBorder, smoothLight);
    return ApplyTexture(result, Texture2, Texture2Sampler, input.uv2, 2, softwareBorder, false);
}

float4 ApplySingleTexture(LegacyVarying input) {
    return ApplyTexture(input.color, Texture0, Texture0Sampler, input.uv0, 0, false, false);
}

float4 LegacyColor(LegacyVarying input, const bool softwareBorder) {
    return ApplyFog(ApplyTextures(input, softwareBorder, false), input.eyeDepth);
}

float4 SingleTextureColor(LegacyVarying input) {
    return ApplyFog(ApplySingleTexture(input), input.eyeDepth);
}

float4 LegacyColorFog(LegacyVarying input, const bool softwareBorder) {
    const float4 haze = ReadFog(FogViewPlace(input.position.xy, fogSurface.viewport), input.eyeDepth,
        CSE_FOG_TEXTURE_ARGUMENTS(FogGrid), fogFill);
    return ApplyFogGrid(ApplyTextures(input, softwareBorder, !softwareBorder), input, haze);
}

float4 SingleTextureColorFog(LegacyVarying input) {
    const float4 haze = ReadFog(FogViewPlace(input.position.xy, fogSurface.viewport), input.eyeDepth,
        CSE_FOG_TEXTURE_ARGUMENTS(SingleTextureFogGrid), fogFill);
    return ApplyFogGrid(ApplySingleTexture(input), input, haze);
}

void DiscardFailedAlpha(float alpha) {
    if (!AlphaPass(alpha, uint(constants.FogAlpha.z), constants.FogAlpha.w)) {
        discard;
    }
}

float4 CoverageResult(float4 color) {
    const float coverage = AlphaCoverage(color.a, fwidth(color.a), constants.FogAlpha.w);
    if (coverage <= 0.0f) {
        discard;
    }
    return float4(color.rgb, coverage);
}

float4 LegacyFragment(LegacyVarying input) : SV_Target0 {
    return LegacyColor(input, true);
}

float4 LegacyFragmentAlphaTest(LegacyVarying input) : SV_Target0 {
    const float4 result = LegacyColor(input, true);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacyFragmentHardwareSampling(LegacyVarying input) : SV_Target0 {
    return LegacyColor(input, false);
}

float4 LegacyFragmentAlphaTestHardwareSampling(LegacyVarying input) : SV_Target0 {
    const float4 result = LegacyColor(input, false);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacyFragmentCoverage(LegacyVarying input) : SV_Target0 {
    return CoverageResult(LegacyColor(input, false));
}

float4 LegacySingleTextureFragment(LegacyVarying input) : SV_Target0 {
    return SingleTextureColor(input);
}

float4 LegacySingleTextureFragmentAlphaTest(LegacyVarying input) : SV_Target0 {
    const float4 result = SingleTextureColor(input);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacySingleTextureFragmentCoverage(LegacyVarying input) : SV_Target0 {
    return CoverageResult(SingleTextureColor(input));
}

float4 LegacyWaterFragment(LegacyVarying input) : SV_Target0 {
    input.uv0 = float4(WaterCoordinate(input.uv0.xy / input.uv0.w, constants.Unit[0].w), 0.0f, 1.0f);
    const float4 result = SingleTextureColor(input);
    if (constants.FogAlpha.y != 0.0f) {
        DiscardFailedAlpha(result.a);
    }
    return result;
}

// Fog from the grid ---------------------------------------------------------------------------------------------------

float4 LegacyFragmentFog(LegacyVarying input) : SV_Target0 {
    return LegacyColorFog(input, true);
}

float4 LegacyFragmentAlphaTestFog(LegacyVarying input) : SV_Target0 {
    const float4 result = LegacyColorFog(input, true);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacyFragmentHardwareSamplingFog(LegacyVarying input) : SV_Target0 {
    return LegacyColorFog(input, false);
}

float4 LegacyFragmentAlphaTestHardwareSamplingFog(LegacyVarying input) : SV_Target0 {
    const float4 result = LegacyColorFog(input, false);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacyFragmentCoverageFog(LegacyVarying input) : SV_Target0 {
    return CoverageResult(LegacyColorFog(input, false));
}

float4 LegacySingleTextureFragmentFog(LegacyVarying input) : SV_Target0 {
    return SingleTextureColorFog(input);
}

float4 LegacySingleTextureFragmentAlphaTestFog(LegacyVarying input) : SV_Target0 {
    const float4 result = SingleTextureColorFog(input);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacySingleTextureFragmentCoverageFog(LegacyVarying input) : SV_Target0 {
    return CoverageResult(SingleTextureColorFog(input));
}

float4 LegacyWaterFragmentFog(LegacyVarying input) : SV_Target0 {
    input.uv0 = float4(WaterCoordinate(input.uv0.xy / input.uv0.w, constants.Unit[0].w), 0.0f, 1.0f);
    const float4 result = SingleTextureColorFog(input);
    if (constants.FogAlpha.y != 0.0f) {
        DiscardFailedAlpha(result.a);
    }
    return result;
}

// The box of the sky stands at a made-up distance, so it takes the layer of the sky instead of a depth.
float4 LegacySkyFragmentFog(LegacyVarying input) : SV_Target0 {
    const float4 color = ApplySingleTexture(input);
    const float4 haze = SingleTextureFogGrid.SampleLevel(SingleTextureFogGridSampler,
        FogSkyPlace(input.position.xy, fogSurface), 0.0f);
    return AddNoise(FogOverSky(color, haze, FogRise(input.position.xy, fogSurface), fogSurface), input);
}

// Noise and smooth light ----------------------------------------------------------------------------------------------

float4 SmoothColor(LegacyVarying input) {
    return AddNoise(ApplyFog(ApplyTextures(input, false, true), input.eyeDepth), input);
}

float4 SmoothSingleTextureColor(LegacyVarying input) {
    return AddNoise(SingleTextureColor(input), input);
}

float4 LegacyFragmentHardwareSamplingSmooth(LegacyVarying input) : SV_Target0 {
    return SmoothColor(input);
}

float4 LegacyFragmentAlphaTestHardwareSamplingSmooth(LegacyVarying input) : SV_Target0 {
    const float4 result = SmoothColor(input);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacyFragmentCoverageSmooth(LegacyVarying input) : SV_Target0 {
    return CoverageResult(SmoothColor(input));
}

float4 LegacySingleTextureFragmentSmooth(LegacyVarying input) : SV_Target0 {
    return SmoothSingleTextureColor(input);
}

float4 LegacySingleTextureFragmentAlphaTestSmooth(LegacyVarying input) : SV_Target0 {
    const float4 result = SmoothSingleTextureColor(input);
    DiscardFailedAlpha(result.a);
    return result;
}

float4 LegacySingleTextureFragmentCoverageSmooth(LegacyVarying input) : SV_Target0 {
    return CoverageResult(SmoothSingleTextureColor(input));
}

float4 LegacyWaterFragmentSmooth(LegacyVarying input) : SV_Target0 {
    input.uv0 = float4(WaterCoordinate(input.uv0.xy / input.uv0.w, constants.Unit[0].w), 0.0f, 1.0f);
    const float4 result = SmoothSingleTextureColor(input);
    if (constants.FogAlpha.y != 0.0f) {
        DiscardFailedAlpha(result.a);
    }
    return result;
}
