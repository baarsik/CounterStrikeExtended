// Shading of the masked radar image and its ring, after the texture reads.
// Ported from the canonical radar GLSL shaders; keep their numeric constants.
#ifndef CSE_SHADER_RADAR_MASK_SHADING_H
#define CSE_SHADER_RADAR_MASK_SHADING_H

#include "shader_language.h"

// Values of effectMode.x in RadarMask.
CSE_CONSTANT float kMaskPlain = 0.0f;
CSE_CONSTANT float kMaskPremultiplied = 2.0f;
CSE_CONSTANT float kMaskRing = 3.0f;

// The parameters below named after a uniform are that member of EffectConstants.
float4 RingShade(float fromCenter, float4 clip, float4 effects, float4 color, float4 fade) {
    const float coverage = EdgeStep(effects.z - effects.x, effects.z + effects.x, fromCenter) *
        (1.0f - EdgeStep(clip.z - effects.x, clip.z + effects.x, fromCenter));
    return float4(lerp(color.rgb, fade.rgb, fade.a), color.a * coverage);
}

// Combines the center read with four rotated reads. A transparent center takes the color of the most opaque one.
float4 SmoothAlpha(float4 center, float4 s0, float4 s1, float4 s2, float4 s3) {
    const float alpha = 0.25f * (s0.a + s1.a + s2.a + s3.a);
    float4 result = center;
    if (result.a == 0.0f) {
        result = s0;
        if (s1.a > result.a) {
            result = s1;
        }
        if (s2.a > result.a) {
            result = s2;
        }
        if (s3.a > result.a) {
            result = s3;
        }
    }
    return result.a > 0.0f ? float4(result.rgb * (alpha / result.a), alpha) : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// Darkens the map towards its edge, then applies the edge fade, gamma and panel color.
float4 MapShade(float4 color, float fromCenter, float mode, float4 clip, float4 effects, float4 fade) {
    float4 result = color;
    result.rgb *= lerp(1.15f, 0.575f, clamp(fromCenter / clip.z, 0.0f, 1.0f));
    const float coverage = 1.0f - EdgeStep(clip.z - effects.x, clip.z, fromCenter);
    result.a *= coverage;
    if (mode == kMaskPremultiplied) {
        result.rgb *= coverage;
    }
    if (effects.y > 0.0f) {
        result.rgb = PositivePow(result.rgb, effects.y);
    }
    result.rgb = lerp(result.rgb, fade.rgb * (mode == kMaskPremultiplied ? result.a : 1.0f), fade.a);
    return result;
}

#endif
