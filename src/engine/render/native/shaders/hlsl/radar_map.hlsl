// The radar's map: its textured mesh, and the tone pass over the rendered image.
#include "effect_types.hlsli"

CSE_TEXTURE(Base, 0, space2);
CSE_TEXTURE(Lightmap, 1, space2);

float4 RadarMesh(EffectVarying input) : SV_Target0 {
    float4 color = input.color;
    [branch]
    if (u.effects.x != 0.0f) {
        color *= Base.Sample(BaseSampler, input.triangleA.xy);
    }
    [branch]
    if (u.effects.y != 0.0f) {
        color *= Lightmap.Sample(LightmapSampler, input.triangleA.zw);
    }
    return color;
}

float4 RadarTone(EffectVarying input) : SV_Target0 {
    // The source is a render target with one level.
    float4 color = Base.SampleLevel(BaseSampler, input.triangleA.xy, 0.0f);
    // The original blend pass quantizes to RGBA8 before the optional lift.
    color.rgb = QuantizeByte(color.rgb * color.a);
    if (u.effects.x != 0.0f) {
        color.rgb = 0.17f * color.a + 0.83f * color.rgb;
    }
    return color;
}
