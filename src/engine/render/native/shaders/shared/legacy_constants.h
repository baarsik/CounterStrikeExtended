// Uniform blocks of the legacy scene shaders. scene_draw.h writes the same layouts; every member is made of float4,
// so Metal, HLSL constant buffers and std140 agree on the offsets.
#ifndef CSE_SHADER_LEGACY_CONSTANTS_H
#define CSE_SHADER_LEGACY_CONSTANTS_H

#include "shader_language.h"

struct LegacyVertexConstants {
    CSE_MATRIX ModelView;
    CSE_MATRIX Projection;
    CSE_MATRIX TextureMatrix[3];
    float4 Color;
    float4 UvOffset[3];
};

struct LegacyFragmentConstants {
    float4 Unit[3]; // enabled, environment (0 modulate, 1 replace, 2 combine), RGB scale, water phase (unit 0)
    // color present, alpha present, 1 to read unit 1 smoothly, 1 for noise (unit 0)
    float4 Components[3];
    float4 FogColor;
    float4 Fog; // enabled, mode (0 exp, 1 exp2, 2 linear), density, start
    float4 FogAlpha; // fog end, alpha test enabled, alpha comparison, alpha reference
    float4 TextureInfo[3]; // width, height, rectangle, anisotropy
    float4 Sampling[3]; // wrap S, wrap T (0 repeat, 1 GL_CLAMP, 2 edge), minification, magnification
};

#endif
