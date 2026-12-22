#pragma once

#include "../shared/legacy_constants.h"

static_assert(sizeof(LegacyVertexConstants) == 384, "Captured vertex uniform layout");
static_assert(sizeof(LegacyFragmentConstants) == 240, "Captured fragment uniform layout");

struct LegacyVarying {
    float4 position [[position]];
    float4 color;
    float4 uv0;
    float4 uv1;
    float4 uv2;
    float eyeDepth;
};
