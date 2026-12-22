// Phosphor night vision passes. shared/night_vision_curves.h describes the uniform packing. Every source is a render
// target with one level.
#include "effect_types.hlsli"
#include "../shared/night_vision_curves.h"

// The scene or its reduced copy, in all three passes.
CSE_TEXTURE(Scene, 0, space2);
// Bright: the adapted luminance. Adapt: the previous one. Composite: the halo.
CSE_TEXTURE(Second, 1, space2);
// Composite only.
CSE_TEXTURE(Adapted, 2, space2);

float SceneLuminance(float2 uv) {
    return NightVisionLuminance(Scene.SampleLevel(SceneSampler, uv, 0.0f).rgb);
}

// Halo source: the part of the toned quarter-resolution scene above the threshold, rescaled to [0, 1].
float4 NightVisionBright(EffectVarying input) : SV_Target0 {
    const float2 uv = input.triangleA.xy;
    const float gain = NightVisionGain(Second.SampleLevel(SecondSampler, uv, 0.0f).r, u.effects);
    const float toned = NightVisionToneCurve(gain * SceneLuminance(uv), u.effects);
    const float bright = max(toned - u.alpha.x, 0.0f) / (1.0f - u.alpha.x);
    return float4(bright, bright, bright, 1.0f);
}

// The adapted value is kept in the red channel of a 1x1 32-bit float target.
float4 NightVisionAdapt(EffectVarying input) : SV_Target0 {
    const float2 uv = input.triangleA.xy;
    const float previous = Second.SampleLevel(SecondSampler, uv, 0.0f).r;
    const float adapted = NightVisionAdaptation(SceneLuminance(uv), previous, u.effects, u.effectMode);
    return float4(adapted, adapted, adapted, 1.0f);
}

// Covers the rectangle; uv runs top-down over the rectangle-sized scene copy.
float4 NightVisionComposite(EffectVarying input) : SV_Target0 {
    const float2 uv = input.triangleA.xy;
    uint width;
    uint height;
    Scene.GetDimensions(width, height);
    const float2 size = float2(float(width), float(height));
    const float2 texel = 1.0f / size;
    const float diagonals = SceneLuminance(uv - texel) + SceneLuminance(uv + texel) +
        SceneLuminance(uv + float2(texel.x, -texel.y)) + SceneLuminance(uv + float2(-texel.x, texel.y));
    // Mirrors LitLuminance: a bright fade's light enters the tube with the scene.
    const float luminance = lerp(SceneLuminance(uv), diagonals / 4.0f, u.alpha.z) + u.effectMode.y;
    const float gain = NightVisionGain(Adapted.SampleLevel(AdaptedSampler, uv, 0.0f).r, u.effects);
    float toned = NightVisionToneCurve(gain * luminance, u.effects) +
        Second.SampleLevel(SecondSampler, uv, 0.0f).r * u.fade.w;
    // The grain is keyed on the pixel counted from the rectangle's bottom-left corner, as OpenGL's gl_FragCoord.
    float2 pixel = floor(uv * size);
    pixel.y = size.y - 1.0f - pixel.y;
    const float noise = (NightVisionHash(float3(pixel, u.alpha.y)) - kNightVisionCenter) * 2.0f;
    toned = clamp(toned + noise * NightVisionGrainShape(toned, gain, u.effects, u.alpha) * u.color.w, 0.0f, 1.0f);
    const float3 phosphor = NightVisionRamp(toned, u.color.rgb, u.fade.rgb, u.clip.rgb);
    return float4(phosphor * NightVisionVignette(uv, u.clip.w), 1.0f);
}
