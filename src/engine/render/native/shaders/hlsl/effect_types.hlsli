#ifndef CSE_SHADER_EFFECT_TYPES_HLSLI
#define CSE_SHADER_EFFECT_TYPES_HLSLI

#include "bindings.hlsli"
#include "../shared/compare.h"
#include "../shared/effect_constants.h"

// Each stage binds its own copy of the same block. A shader keeps only the one it reads.
cbuffer EffectVertexConstants : register(b0, space1) {
    EffectConstants vertexConstants;
};

cbuffer EffectFragmentConstants : register(b0, space3) {
    EffectConstants u;
};

struct EffectInput {
    CSE_LOCATION(0) float2 position : TEXCOORD0;
    CSE_LOCATION(1) float4 shape : TEXCOORD1;
    CSE_LOCATION(2) float4 center : TEXCOORD2;
    CSE_LOCATION(3) float4 color : TEXCOORD3;
    CSE_LOCATION(4) float4 triangleA : TEXCOORD4;
    CSE_LOCATION(5) float4 triangleB : TEXCOORD5;
};

struct EffectVarying {
    float4 position : SV_Position;
    CSE_LOCATION(0) float2 screen : TEXCOORD0;
    CSE_LOCATION(1) float4 shape : TEXCOORD1;
    CSE_LOCATION(2) float4 center : TEXCOORD2;
    CSE_LOCATION(3) float4 color : TEXCOORD3;
    CSE_LOCATION(4) float4 triangleA : TEXCOORD4;
    CSE_LOCATION(5) float4 triangleB : TEXCOORD5;
};

void DiscardFailedAlpha(float alpha) {
    if (u.alpha.x != 0.0f && !AlphaPass(alpha, uint(u.alpha.y), u.alpha.z)) {
        discard;
    }
}

#endif
