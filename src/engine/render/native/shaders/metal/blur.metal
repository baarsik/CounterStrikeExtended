// The separable blur behind panels, and the pass that draws a blurred image as a backdrop.
#include "effect_types.h"
#include "../shared/blur_kernel.h"
#include "../shared/radar_shapes.h"

fragment float4 RadarFilter(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> source [[texture(0)]], sampler sampling [[sampler(0)]]) {
    const float2 uv = input.triangleA.xy;
    float3 result(0);
    if (u.effects.z != 0) {
        for (int tap = 0; tap < kSmokedTapCount; ++tap) {
            const float2 offset = u.effects.xy * (kSmokedOffsets[tap] * kSmokedSpread);
            result += source.sample(sampling, uv + offset).rgb * kSmokedWeights[tap];
            // Legacy Smoked accumulates each additive tap into an RGBA8 target.
            result = QuantizeByte(result);
        }
    } else {
        float sum = 0;
        for (int offset = -kGaussianRadius; offset <= kGaussianRadius; ++offset) {
            const float weight = GaussianWeight(offset);
            result += source.sample(sampling, uv + u.effects.xy * float(offset)).rgb * weight;
            sum += weight;
        }
        result /= sum;
    }
    return float4(result, 1);
}

fragment float4 RadarBackdrop(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> source [[texture(0)]], sampler sampling [[sampler(0)]]) {
    constexpr float kPanelMode = 5.0f;
    float3 rgb = source.sample(sampling, input.triangleA.xy).rgb;
    float alpha;
    if (u.effectMode.x == kPanelMode) {
        rgb *= input.color.rgb;
        if (u.effects.w > 0) {
            rgb = min(rgb, float3(u.effects.w));
        }
        alpha = input.color.a;
    } else {
        const float fromCenter = RegionDistance(input.screen, u.clip.xy, u.clip.w > 0);
        alpha = (1.0f - EdgeStep(u.clip.z - 1.5f, u.clip.z, fromCenter)) * u.color.a;
        rgb *= u.color.r;
        rgb = mix(rgb, u.fade.rgb, u.fade.a);
    }
    if (!AlphaTest(alpha, u)) {
        discard_fragment();
    }
    return float4(rgb, alpha);
}
