#ifndef CSE_SHADER_LEGACY_TYPES_HLSLI
#define CSE_SHADER_LEGACY_TYPES_HLSLI

#include "bindings.hlsli"
#include "../shared/legacy_constants.h"

struct LegacyVarying {
    float4 position : SV_Position;
    CSE_LOCATION(0) float4 color : TEXCOORD0;
    CSE_LOCATION(1) float4 uv0 : TEXCOORD1;
    CSE_LOCATION(2) float4 uv1 : TEXCOORD2;
    CSE_LOCATION(3) float4 uv2 : TEXCOORD3;
    CSE_LOCATION(4) float eyeDepth : TEXCOORD4;
};

#endif
