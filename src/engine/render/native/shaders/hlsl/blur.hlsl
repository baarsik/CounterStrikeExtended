// The separable blur behind panels, and the pass that draws a blurred image as a backdrop. Every source is a render
// target with one level.
#include "effect_types.hlsli"
#include "../shared/blur_kernel.h"
#include "../shared/radar_shapes.h"

CSE_TEXTURE(Source, 0, space2);

float3 SmokedBlur(float2 uv) {
    float3 result = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (int tap = 0; tap < kSmokedTapCount; ++tap) {
        const float2 offset = u.effects.xy * (kSmokedOffsets[tap] * kSmokedSpread);
        result += Source.SampleLevel(SourceSampler, uv + offset, 0.0f).rgb * kSmokedWeights[tap];
        // Legacy Smoked accumulates each additive tap into an RGBA8 target.
        result = QuantizeByte(result);
    }
    return result;
}

float3 GaussianBlur(float2 uv) {
    float3 result = float3(0.0f, 0.0f, 0.0f);
    float sum = 0.0f;
    [unroll]
    for (int offset = -kGaussianRadius; offset <= kGaussianRadius; ++offset) {
        const float weight = GaussianWeight(offset);
        result += Source.SampleLevel(SourceSampler, uv + u.effects.xy * float(offset), 0.0f).rgb * weight;
        sum += weight;
    }
    return result / sum;
}

float4 RadarFilter(EffectVarying input) : SV_Target0 {
    float3 result;
    [branch]
    if (u.effects.z != 0.0f) {
        result = SmokedBlur(input.triangleA.xy);
    } else {
        result = GaussianBlur(input.triangleA.xy);
    }
    return float4(result, 1.0f);
}

float4 RadarBackdrop(EffectVarying input) : SV_Target0 {
    const float kPanelMode = 5.0f;
    float3 rgb = Source.SampleLevel(SourceSampler, input.triangleA.xy, 0.0f).rgb;
    float alpha;
    if (u.effectMode.x == kPanelMode) {
        rgb *= input.color.rgb;
        if (u.effects.w > 0.0f) {
            rgb = min(rgb, u.effects.www);
        }
        alpha = input.color.a;
    } else {
        const float fromCenter = RegionDistance(input.screen, u.clip.xy, u.clip.w > 0.0f);
        alpha = (1.0f - EdgeStep(u.clip.z - 1.5f, u.clip.z, fromCenter)) * u.color.a;
        rgb *= u.color.r;
        rgb = lerp(rgb, u.fade.rgb, u.fade.a);
    }
    DiscardFailedAlpha(alpha);
    return float4(rgb, alpha);
}
