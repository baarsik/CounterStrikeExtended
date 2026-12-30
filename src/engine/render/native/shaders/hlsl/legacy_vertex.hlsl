// Vertex shaders of the legacy scene, one per vertex layout in gpu_session.cpp.
#include "legacy_types.hlsli"

cbuffer VertexConstants : register(b0, space1) {
    LegacyVertexConstants constants;
};

struct Input {
    CSE_LOCATION(0) float4 position : TEXCOORD0;
    CSE_LOCATION(1) float4 color : TEXCOORD1;
    CSE_LOCATION(2) float4 uv0 : TEXCOORD2;
    CSE_LOCATION(3) float4 uv1 : TEXCOORD3;
    CSE_LOCATION(4) float4 uv2 : TEXCOORD4;
};

struct SingleTextureInput {
    CSE_LOCATION(0) float4 position : TEXCOORD0;
    CSE_LOCATION(1) float4 color : TEXCOORD1;
    CSE_LOCATION(2) float4 uv : TEXCOORD2;
};

struct CompactSingleTextureInput {
    CSE_LOCATION(0) float3 position : TEXCOORD0;
    CSE_LOCATION(1) float4 color : TEXCOORD1;
    CSE_LOCATION(2) float2 uv : TEXCOORD2;
};

struct WorldInput {
    CSE_LOCATION(0) float3 position : TEXCOORD0;
    CSE_LOCATION(1) float2 uv0 : TEXCOORD1;
    CSE_LOCATION(2) float2 uv1 : TEXCOORD2;
};

LegacyVarying TransformLegacyVertex(float4 position, float4 color, float4 uv0, float4 uv1, float4 uv2,
    const bool additionalTextureCoordinates) {
    LegacyVarying output;
    // Surfaces drawn again with another vertex layout must land on the same depth, so the compiler may not
    // rearrange this arithmetic per entry.
    precise float4 eye = mul(constants.ModelView, position);
    precise float4 clipPosition = mul(constants.Projection, eye);
    // GL clip depth [-w,w] becomes SDL GPU [0,w]. SDL already gives every driver the same upward Y axis.
    clipPosition.z = (clipPosition.z + clipPosition.w) * 0.5f;
    output.position = clipPosition;
    output.color = color * constants.Color;
    output.uv0 = mul(constants.TextureMatrix[0], uv0 + constants.UvOffset[0]);
    if (additionalTextureCoordinates) {
        output.uv1 = mul(constants.TextureMatrix[1], uv1 + constants.UvOffset[1]);
        output.uv2 = mul(constants.TextureMatrix[2], uv2 + constants.UvOffset[2]);
    } else {
        output.uv1 = uv1;
        output.uv2 = uv2;
    }
    // Negative behind the eye. The depth in between is right only with the sign, and a polygon under or beside the
    // player has such corners.
    output.eyeDepth = -eye.z / eye.w;
    return output;
}

LegacyVarying LegacyVertex(Input input) {
    return TransformLegacyVertex(input.position, input.color, input.uv0, input.uv1, input.uv2, true);
}

LegacyVarying LegacySingleTextureVertex(SingleTextureInput input) {
    const float4 unusedUv = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return TransformLegacyVertex(input.position, input.color, input.uv, unusedUv, unusedUv, false);
}

LegacyVarying LegacyCompactSingleTextureVertex(CompactSingleTextureInput input) {
    const float4 unusedUv = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return TransformLegacyVertex(float4(input.position, 1.0f), input.color, float4(input.uv, 0.0f, 1.0f),
        unusedUv, unusedUv, false);
}

LegacyVarying LegacyWorldVertex(WorldInput input) {
    const float4 white = float4(1.0f, 1.0f, 1.0f, 1.0f);
    const float4 uv0 = float4(input.uv0, 0.0f, 1.0f);
    return TransformLegacyVertex(float4(input.position, 1.0f), white, uv0, float4(input.uv1, 0.0f, 1.0f), uv0, true);
}
