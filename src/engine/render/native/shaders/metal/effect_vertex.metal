// The vertex shader of every radar, blur and night vision pass.
#include "effect_types.h"

vertex EffectVarying RadarVertex(EffectInput input [[stage_in]], constant EffectConstants& u [[buffer(0)]]) {
    EffectVarying output;
    output.position = float4(input.position * u.transform.xy + u.transform.zw, 0, 1);
    if (u.depth.z != 0) {
        output.position.z = (u.depth.y - input.triangleB.w) / (u.depth.y - u.depth.x);
    }
    output.screen = input.position;
    output.shape = input.shape;
    output.center = input.center;
    output.color = input.color;
    output.triangleA = input.triangleA;
    output.triangleB = input.triangleB;
    return output;
}
