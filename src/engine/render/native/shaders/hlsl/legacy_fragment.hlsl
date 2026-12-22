// Fragment shaders of the legacy scene. Shaders without an alpha test cannot discard, which keeps early depth
// testing. Only the variants with software borders pay for GL_CLAMP. The coverage variants replace the alpha test of
// opaque surfaces in multisampled scenes.
#include "legacy_types.hlsli"
#include "legacy_border.hlsli"
#include "../shared/compare.h"
#include "../shared/legacy_shading.h"

CSE_TEXTURE(Texture0, 0, space2);
CSE_TEXTURE(Texture1, 1, space2);
CSE_TEXTURE(Texture2, 2, space2);

cbuffer FragmentConstants : register(b0, space3) {
    LegacyFragmentConstants constants;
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

float4 ApplyTexture(float4 previous, Texture2D<float4> image, SamplerState state, float4 coordinate, const uint unit,
    const bool softwareBorder) {
    float4 result = previous;
    // The same enable bit applies to every fragment of the draw, including derivative-based sampling.
    [branch]
    if (constants.Unit[unit].x != 0.0f) {
        const float4 texel = SampleUnit(image, state, coordinate, constants.TextureInfo[unit],
            constants.Sampling[unit], softwareBorder);
        result = Environment(previous, texel, constants.Unit[unit], constants.Components[unit]);
    }
    return result;
}

float4 ApplyFog(float4 color, float eyeDepth) {
    return LegacyFog(color, eyeDepth, constants.FogColor, constants.Fog, constants.FogAlpha);
}

float4 LegacyColor(LegacyVarying input, const bool softwareBorder) {
    float4 result = ApplyTexture(input.color, Texture0, Texture0Sampler, input.uv0, 0, softwareBorder);
    result = ApplyTexture(result, Texture1, Texture1Sampler, input.uv1, 1, softwareBorder);
    result = ApplyTexture(result, Texture2, Texture2Sampler, input.uv2, 2, softwareBorder);
    return ApplyFog(result, input.eyeDepth);
}

float4 SingleTextureColor(LegacyVarying input) {
    return ApplyFog(ApplyTexture(input.color, Texture0, Texture0Sampler, input.uv0, 0, false), input.eyeDepth);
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
