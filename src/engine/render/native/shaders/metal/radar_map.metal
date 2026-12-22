// The radar's map: its textured mesh, and the tone pass over the rendered image.
#include "effect_types.h"

fragment float4 RadarMesh(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> base [[texture(0)]], sampler baseSampling [[sampler(0)]],
    texture2d<float> lightmap [[texture(1)]], sampler lightSampling [[sampler(1)]]) {
    float4 color = input.color;
    if (u.effects.x != 0) {
        color *= base.sample(baseSampling, input.triangleA.xy);
    }
    if (u.effects.y != 0) {
        color *= lightmap.sample(lightSampling, input.triangleA.zw);
    }
    return color;
}

fragment float4 RadarTone(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> source [[texture(0)]], sampler sampling [[sampler(0)]]) {
    float4 color = source.sample(sampling, input.triangleA.xy);
    // The original blend pass quantizes to RGBA8 before the optional lift.
    color.rgb = QuantizeByte(color.rgb * color.a);
    if (u.effects.x != 0) {
        color.rgb = 0.17f * color.a + 0.83f * color.rgb;
    }
    return color;
}
