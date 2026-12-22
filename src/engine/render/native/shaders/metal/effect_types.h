#pragma once

#include "../shared/compare.h"
#include "../shared/effect_constants.h"

static_assert(sizeof(EffectConstants) == 208, "Effect uniform layout");

struct EffectInput {
    float2 position [[attribute(0)]];
    float4 shape [[attribute(1)]];
    float4 center [[attribute(2)]];
    float4 color [[attribute(3)]];
    float4 triangleA [[attribute(4)]];
    float4 triangleB [[attribute(5)]];
};

struct EffectVarying {
    float4 position [[position]];
    float2 screen;
    float4 shape;
    float4 center;
    float4 color;
    float4 triangleA;
    float4 triangleB;
};

inline bool AlphaTest(float alpha, constant EffectConstants& u) {
    return u.alpha.x == 0.0f || AlphaPass(alpha, uint(u.alpha.y), u.alpha.z);
}
