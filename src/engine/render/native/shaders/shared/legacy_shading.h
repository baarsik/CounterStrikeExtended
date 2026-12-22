#ifndef CSE_SHADER_LEGACY_SHADING_H
#define CSE_SHADER_LEGACY_SHADING_H

#include "shader_language.h"

CSE_CONSTANT float kLegacyReplace = 1.0f;
CSE_CONSTANT float kLegacyCombine = 2.0f;
CSE_CONSTANT float kLegacyFogExp2 = 1.0f;
CSE_CONSTANT float kLegacyFogLinear = 2.0f;

// unit and components are the texture unit's entries of LegacyFragmentConstants.
float4 Environment(float4 previous, float4 texel, float4 unit, float4 components) {
    float4 result;
    if (unit.y == kLegacyReplace) {
        result = float4(components.x != 0.0f ? texel.rgb : previous.rgb,
            components.y != 0.0f ? texel.a : previous.a);
    } else {
        // ALPHA contributes RGB zero to COMBINE (ARB_texture_env_combine Table 3.23).
        // Plain MODULATE preserves the incoming RGB when that component is absent.
        const float absent = unit.y == kLegacyCombine ? 0.0f : 1.0f;
        const float4 modulation = float4(components.x != 0.0f ? texel.rgb : float3(absent, absent, absent),
            components.y != 0.0f ? texel.a : 1.0f);
        result = previous * modulation;
        if (unit.y == kLegacyCombine) {
            result.rgb *= unit.z;
        }
        result = saturate(result);
    }
    return result;
}

// fog and fogAlpha are the members of LegacyFragmentConstants.
float4 LegacyFog(float4 color, float eyeDepth, float4 fogColor, float4 fog, float4 fogAlpha) {
    float4 result = color;
    if (fog.x != 0.0f) {
        float factor;
        if (fog.y == kLegacyFogLinear) {
            factor = (fogAlpha.x - eyeDepth) / (fogAlpha.x - fog.w);
        } else if (fog.y == kLegacyFogExp2) {
            const float densityDepth = fog.z * eyeDepth;
            factor = exp(-densityDepth * densityDepth);
        } else {
            factor = exp(-fog.z * eyeDepth);
        }
        result.rgb = lerp(fogColor.rgb, result.rgb, saturate(factor));
    }
    return result;
}

// Alpha to coverage writes this instead of the alpha that the test compares. The edge stays where alpha equals the
// reference and becomes one pixel wide. width is the change of alpha across the pixel. Its limit keeps clear texels
// fully clear and solid texels fully solid, so distant fences neither fill in nor thin out.
float AlphaCoverage(float alpha, float width, float reference) {
    const float kSmallestWidth = 1.0f / 1024.0f;
    const float widest = 2.0f * min(reference, 1.0f - reference);
    return saturate((alpha - reference) / max(min(width, widest), kSmallestWidth) + 0.5f);
}

// The water ripple of the original software renderer: each texture axis swings by 8 texels along a 128-texel wave of
// the other axis. Water coordinates count tiles of 64 texels.
float2 WaterCoordinate(float2 uv, float phase) {
    const float kAmplitude = 8.0f / 64.0f;
    const float kRadiansPerTile = 3.14159265f; // Two tiles per wave.
    return uv + kAmplitude * sin(uv.yx * kRadiansPerTile + float2(phase, phase));
}

#endif
