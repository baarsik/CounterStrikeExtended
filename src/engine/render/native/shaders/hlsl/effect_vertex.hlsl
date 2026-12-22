// The vertex shader of every radar, blur and night vision pass.
#include "effect_types.hlsli"

EffectVarying RadarVertex(EffectInput input) {
    EffectVarying output;
    output.position = float4(input.position * vertexConstants.transform.xy + vertexConstants.transform.zw, 0.0f, 1.0f);
    if (vertexConstants.depth.z != 0.0f) {
        output.position.z = (vertexConstants.depth.y - input.triangleB.w) /
            (vertexConstants.depth.y - vertexConstants.depth.x);
    }
    output.screen = input.position;
    output.shape = input.shape;
    output.center = input.center;
    output.color = input.color;
    output.triangleA = input.triangleA;
    output.triangleB = input.triangleB;
    return output;
}
