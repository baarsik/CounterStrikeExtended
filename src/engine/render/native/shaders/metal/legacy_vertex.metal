// Vertex shaders of the legacy scene, one per vertex layout in gpu_session.cpp.
#include "legacy_types.h"

struct Input {
    float4 position [[attribute(0)]];
    float4 color [[attribute(1)]];
    float4 uv0 [[attribute(2)]];
    float4 uv1 [[attribute(3)]];
    float4 uv2 [[attribute(4)]];
};

struct SingleTextureInput {
    float4 position [[attribute(0)]];
    float4 color [[attribute(1)]];
    float4 uv [[attribute(2)]];
};

struct CompactSingleTextureInput {
    float3 position [[attribute(0)]];
    float4 color [[attribute(1)]];
    float2 uv [[attribute(2)]];
};

struct WorldInput {
    float3 position [[attribute(0)]];
    float2 uv0 [[attribute(1)]];
    float2 uv1 [[attribute(2)]];
};

template<bool AdditionalTextureCoordinates = true>
LegacyVarying TransformLegacyVertex(float4 position, float4 color, float4 uv0, float4 uv1, float4 uv2,
    constant LegacyVertexConstants& constants) {
    LegacyVarying output;
    float4 eye = constants.ModelView * position;
    output.position = constants.Projection * eye;
    // GL clip depth [-w,w] becomes SDL GPU [0,w], as in the HLSL counterpart.
    output.position.z = (output.position.z + output.position.w) * 0.5f;
    output.color = color * constants.Color;
    output.uv0 = constants.TextureMatrix[0] * (uv0 + constants.UvOffset[0]);
    if (AdditionalTextureCoordinates) {
        output.uv1 = constants.TextureMatrix[1] * (uv1 + constants.UvOffset[1]);
        output.uv2 = constants.TextureMatrix[2] * (uv2 + constants.UvOffset[2]);
    } else {
        output.uv1 = uv1;
        output.uv2 = uv2;
    }
    // Negative behind the eye. The depth in between is right only with the sign, and a polygon under or beside the
    // player has such corners.
    output.eyeDepth = -eye.z / eye.w;
    return output;
}

vertex LegacyVarying LegacyVertex(Input input [[stage_in]],
    constant LegacyVertexConstants& constants [[buffer(0)]]) {
    return TransformLegacyVertex(input.position, input.color, input.uv0, input.uv1, input.uv2, constants);
}

vertex LegacyVarying LegacySingleTextureVertex(SingleTextureInput input [[stage_in]],
    constant LegacyVertexConstants& constants [[buffer(0)]]) {
    const float4 unusedUv = float4(0, 0, 0, 1);
    return TransformLegacyVertex<false>(input.position, input.color, input.uv, unusedUv, unusedUv, constants);
}

vertex LegacyVarying LegacyCompactSingleTextureVertex(CompactSingleTextureInput input [[stage_in]],
    constant LegacyVertexConstants& constants [[buffer(0)]]) {
    const float4 unusedUv = float4(0, 0, 0, 1);
    return TransformLegacyVertex<false>(float4(input.position, 1), input.color,
        float4(input.uv, 0, 1), unusedUv, unusedUv, constants);
}

vertex LegacyVarying LegacyWorldVertex(WorldInput input [[stage_in]],
    constant LegacyVertexConstants& constants [[buffer(0)]]) {
    const float4 uv0 = float4(input.uv0, 0, 1);
    return TransformLegacyVertex(float4(input.position, 1), float4(1), uv0, float4(input.uv1, 0, 1), uv0, constants);
}
