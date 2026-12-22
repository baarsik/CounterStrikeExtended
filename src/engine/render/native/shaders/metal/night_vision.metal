// Phosphor night vision passes. shared/night_vision_curves.h describes the uniform packing.
#include "effect_types.h"
#include "../shared/night_vision_curves.h"

// Halo source: the part of the toned quarter-resolution scene above the threshold, rescaled to [0, 1].
fragment float4 NightVisionBright(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> quarter [[texture(0)]], sampler quarterSampling [[sampler(0)]],
    texture2d<float> adapted [[texture(1)]], sampler adaptedSampling [[sampler(1)]]) {
    const float2 uv = input.triangleA.xy;
    const float gain = NightVisionGain(adapted.sample(adaptedSampling, uv).r, u.effects);
    const float luminance = NightVisionLuminance(quarter.sample(quarterSampling, uv).rgb);
    const float toned = NightVisionToneCurve(gain * luminance, u.effects);
    const float bright = max(toned - u.alpha.x, 0.0f) / (1.0f - u.alpha.x);
    return float4(bright, bright, bright, 1);
}

// The adapted value is kept in the red channel of a 1x1 32-bit float target.
fragment float4 NightVisionAdapt(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> measure [[texture(0)]], sampler measureSampling [[sampler(0)]],
    texture2d<float> previousTexture [[texture(1)]], sampler previousSampling [[sampler(1)]]) {
    const float2 uv = input.triangleA.xy;
    const float scene = NightVisionLuminance(measure.sample(measureSampling, uv).rgb);
    const float previous = previousTexture.sample(previousSampling, uv).r;
    const float adapted = NightVisionAdaptation(scene, previous, u.effects, u.effectMode);
    return float4(adapted, adapted, adapted, 1);
}

float NightVisionSceneLuminance(texture2d<float> scene, sampler sampling, float2 uv) {
    return NightVisionLuminance(scene.sample(sampling, uv).rgb);
}

// Covers the rectangle; uv runs top-down over the rectangle-sized scene copy.
fragment float4 NightVisionComposite(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> scene [[texture(0)]], sampler sceneSampling [[sampler(0)]],
    texture2d<float> halo [[texture(1)]], sampler haloSampling [[sampler(1)]],
    texture2d<float> adapted [[texture(2)]], sampler adaptedSampling [[sampler(2)]]) {
    const float2 uv = input.triangleA.xy;
    const float2 size = float2(scene.get_width(), scene.get_height());
    const float2 texel = 1.0f / size;
    const float diagonals = NightVisionSceneLuminance(scene, sceneSampling, uv - texel) +
        NightVisionSceneLuminance(scene, sceneSampling, uv + texel) +
        NightVisionSceneLuminance(scene, sceneSampling, uv + float2(texel.x, -texel.y)) +
        NightVisionSceneLuminance(scene, sceneSampling, uv + float2(-texel.x, texel.y));
    // Mirrors LitLuminance: a bright fade's light enters the tube with the scene.
    const float luminance = mix(NightVisionSceneLuminance(scene, sceneSampling, uv), diagonals / 4.0f, u.alpha.z) +
        u.effectMode.y;
    const float gain = NightVisionGain(adapted.sample(adaptedSampling, uv).r, u.effects);
    float toned = NightVisionToneCurve(gain * luminance, u.effects) + halo.sample(haloSampling, uv).r * u.fade.w;
    // The grain is keyed on the pixel counted from the rectangle's bottom-left corner, as OpenGL's gl_FragCoord.
    float2 pixel = floor(uv * size);
    pixel.y = size.y - 1.0f - pixel.y;
    const float noise = (NightVisionHash(float3(pixel, u.alpha.y)) - kNightVisionCenter) * 2.0f;
    toned = clamp(toned + noise * NightVisionGrainShape(toned, gain, u.effects, u.alpha) * u.color.w, 0.0f, 1.0f);
    const float3 phosphor = NightVisionRamp(toned, u.color.rgb, u.fade.rgb, u.clip.rgb);
    return float4(phosphor * NightVisionVignette(uv, u.clip.w), 1);
}
