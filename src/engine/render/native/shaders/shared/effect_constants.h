// Uniform block of the radar, blur, night vision and glass shaders, bound to both stages.
// radar_renderer_gpu_internal.h writes the same layout.
#ifndef CSE_SHADER_EFFECT_CONSTANTS_H
#define CSE_SHADER_EFFECT_CONSTANTS_H

#include "shader_language.h"

struct EffectConstants {
    float4 transform; // HUD -> scene clip, including viewport
    float4 clip; // center, radius, square
    float4 fade;
    float4 effects;
    float4 effectMode;
    float4 color;
    float4 alpha;
    float4 depth;
    // Smoked glass composite only (GlassVertex and GlassFragment).
    float4 glassRect; // surface x, y, width, height
    float4 glassShape; // corner radius, corner exponent, surface width, surface height
    float4 glassOptics; // bevel, refraction, dispersion, rim
    float4 glassTone; // tint, ceiling (0 for none), frost, liquid (0 or 1)
    float4 glassFade; // opacity at the top, opacity at the bottom, rim width, unused
};

#endif
