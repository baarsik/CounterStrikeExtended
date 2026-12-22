// Phosphor night vision. Mirrors night_vision_policy.h and the OpenGL chain in night_vision_gl.cpp.
// Uniform packing (radar_renderer_gpu_nightvision.cpp writes the same table; depth stays zero for RadarVertex):
//   effects    = {kTargetBrightness * 2^EV, kMinimumGain, kMaximumGain, kToneShoulder} (bright, composite)
//              = {fadeLuminance, fadeOpacity, reset, holdFade} (adapt)
//   effectMode = {effect, brightenWeight, darkenWeight, style} (adapt)
//              = {effect, fadeGlow, darkenWeight, style} (composite)
//   color      = {shadow.rgb, kGrainStrength * grainScale}
//   fade       = {mid.rgb, kHaloStrength}
//   clip       = {high.rgb, kVignetteStrength}
//   alpha      = {kHaloThreshold, grainSeed, kSoftness, kGrainFloor}
#ifndef CSE_SHADER_NIGHT_VISION_CURVES_H
#define CSE_SHADER_NIGHT_VISION_CURVES_H

#include "shader_language.h"

// Policy constants that have no uniform slot; each names the C++ constant it mirrors.
CSE_CONSTANT float3 kNightVisionLuminance = float3(0.2126f, 0.7152f, 0.0722f); // kRedWeight, kGreenWeight, kBlueWeight
CSE_CONSTANT float kNightVisionMinimumMeasure = 1.0e-4f; // kMinimumMeasure
CSE_CONSTANT float kNightVisionRampMidpoint = 0.6f; // kRampMidpoint
CSE_CONSTANT float kNightVisionVignetteStart = 0.5f; // kVignetteStart
CSE_CONSTANT float kNightVisionCenter = 0.5f; // kCenter
CSE_CONSTANT float kNightVisionGrainGainShare = 0.5f; // kGrainGainShare
CSE_CONSTANT float kNightVisionGrainHalf = 0.5f; // kHalf
CSE_CONSTANT float kNightVisionGrainHashScale = 0.1031f; // kGrainHashScale
CSE_CONSTANT float kNightVisionGrainHashOffset = 31.32f; // kGrainHashOffset

// The parameters below named after a uniform are that member of EffectConstants.
float NightVisionLuminance(float3 color) {
    return dot(color, kNightVisionLuminance);
}

float NightVisionToneCurve(float exposed, float4 effects) {
    return 1.0f - exp(-effects.w * max(exposed, 0.0f));
}

float NightVisionGain(float adapted, float4 effects) {
    return clamp(effects.x / max(adapted, kNightVisionMinimumMeasure), effects.y, effects.z);
}

// Mirrors Adapt and MeasuredWithFade.
float NightVisionAdaptation(float scene, float previous, float4 effects, float4 effectMode) {
    const float measured = max(scene, scene + (effects.x - scene) * effects.y);
    const float weight = measured > previous ? effectMode.y :
        (effects.w != 0.0f && measured > scene ? 0.0f : effectMode.z);
    return effects.z != 0.0f ? measured : previous + (measured - previous) * weight;
}

// The noise is sensitive to the last bit. precise stops fusing and reordering around the dot, but each driver chooses
// how dot itself rounds, so a few pixels per frame may differ between drivers.
float NightVisionHash(float3 position) {
    CSE_PRECISE float3 folded = frac(position * kNightVisionGrainHashScale);
    folded += dot(folded, folded.zyx + kNightVisionGrainHashOffset);
    CSE_PRECISE float mixed = (folded.x + folded.y) * folded.z;
    return frac(mixed);
}

// Mirrors GrainAmplitude without kGrainStrength, which color.w carries together with the grain scale.
float NightVisionGrainShape(float toned, float gain, float4 effects, float4 alpha) {
    return (alpha.w + (1.0f - alpha.w) * (1.0f - toned)) *
        (kNightVisionGrainGainShare + kNightVisionGrainHalf * gain / effects.z);
}

float3 NightVisionRamp(float toned, float3 shadow, float3 mid, float3 high) {
    const float t = clamp(toned, 0.0f, 1.0f);
    float3 result;
    if (t <= kNightVisionRampMidpoint) {
        result = lerp(shadow, mid, t / kNightVisionRampMidpoint);
    } else {
        result = lerp(mid, high, (t - kNightVisionRampMidpoint) / (1.0f - kNightVisionRampMidpoint));
    }
    return result;
}

float NightVisionVignette(float2 uv, float strength) {
    const float radius = length((uv - kNightVisionCenter) * 2.0f) / sqrt(2.0f);
    return 1.0f - strength * EdgeStep(kNightVisionVignetteStart, 1.0f, radius);
}

#endif
