// The passes that fill the grid of volumetric fog, in the order in which volumetric_fog_renderer.cpp draws them.
// shared/volumetric_fog.h has the formulas, hlsl/volumetric_fog.hlsl the same passes for the other backends.
#include "../shared/volumetric_fog.h"

static_assert(sizeof(FogFillConstants) == 224, "Fog uniform layout");

// Depth of the sky ----------------------------------------------------------------------------------------------------

struct FogSkyInput {
    float3 position [[attribute(0)]];
};

struct FogSkyVarying {
    float4 position [[position]];
    float depth;
};

// The surfaces of the sky at their real places; the scene shows the sky as a box at a made-up distance.
vertex FogSkyVarying FogSkyVertex(FogSkyInput input [[stage_in]], constant FogFillConstants& view [[buffer(0)]]) {
    const float3 place = input.position - view.eye.xyz;
    const float depth = dot(place, view.forward.xyz);
    FogSkyVarying output;
    output.position = float4(dot(place, view.right.xyz) / dot(view.right.xyz, view.right.xyz),
        dot(place, view.up.xyz) / dot(view.up.xyz, view.up.xyz), depth - kFogNearestSky, depth);
    output.depth = depth;
    return output;
}

// Drawn with the smaller value winning over a target cleared to kFogNoSky.
fragment float4 FogSkyDepth(FogSkyVarying input [[stage_in]]) {
    return float4(input.depth, 0.0f, 0.0f, 0.0f);
}

// Light of each layer -------------------------------------------------------------------------------------------------

struct FogVarying {
    float4 position [[position]];
};

// One triangle that covers the target.
vertex FogVarying FogVertex(uint index [[vertex_id]]) {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return {float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f)};
}

static float SkyEnd(texture2d<float> depths, int2 cell, constant FogFillConstants& fill) {
    const int2 last = int2(fill.tiles.xy) - 1;
    float nearest = kFogGridDepth;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            nearest = min(nearest, depths.read(uint2(clamp(cell + int2(x, y), int2(0), last))).r);
        }
    }
    return FogSkyEnd(depths.read(uint2(cell)).r, nearest);
}

fragment float4 FogLight(FogVarying input [[stage_in]], constant FogFillConstants& fill [[buffer(0)]],
    texture3d<float> sunGrid [[texture(0)]], texture3d<float> skyGrid [[texture(1)]],
    texture2d<float> skyDepths [[texture(2)]], sampler sunState [[sampler(0)]], sampler skyState [[sampler(1)]]) {
    const uint2 texel = uint2(input.position.xy);
    const int layer = FogLayer(texel, fill);
    FogAmount amount = FogNone();
    if (layer <= kFogSkyLayer) {
        const int2 cell = FogCell(texel, fill);
        const float2 range = FogLayerRange(layer, SkyEnd(skyDepths, cell, fill));
        const float3 ray = FogRay(cell, fill);
        const float phase = FogPhase(ray, fill);
        const int steps = int(fill.tiles.w);
        const float thickness = (range.y - range.x) / float(steps);
        for (int index = 0; index < steps; ++index) {
            const float from = range.x + thickness * float(index);
            const float middle = from + 0.5f * thickness;
            const float sun = sunGrid.sample(sunState, FogSunPlace(ray, middle, fill), level(0)).r;
            const float sky = skyGrid.sample(skyState, FogOpenSkyPlace(ray, middle, fill), level(0)).r;
            const float3 light = FogLightAt(sun, sky, phase, fill);
            amount = FogBehind(amount, FogStep(ray, from, from + thickness, light, fill), fill);
        }
    }
    return float4(amount.light, amount.taken);
}

// Sum of all layers in front ------------------------------------------------------------------------------------------

static FogAmount LayerAmount(texture2d<float> layers, int2 cell, int layer, constant FogFillConstants& fill) {
    const float4 stored = layers.read(uint2(FogTexel(cell, layer, fill)));
    return {stored.rgb, stored.a};
}

// Only the fog in front of the sky is finished here. Readers at a depth add a rest first.
fragment float4 FogSum(FogVarying input [[stage_in]], constant FogFillConstants& fill [[buffer(0)]],
    texture2d<float> layers [[texture(0)]], texture2d<float> skyDepths [[texture(1)]]) {
    const uint2 texel = uint2(input.position.xy);
    const int layer = FogLayer(texel, fill);
    const bool sky = layer == kFogSkyLayer;
    FogAmount amount = FogNone();
    if (layer <= kFogSkyLayer) {
        const int2 cell = FogCell(texel, fill);
        const float skyDepth = SkyEnd(skyDepths, cell, fill);
        const int slices = sky ? FogSlicesBefore(skyDepth) : layer + 1;
        for (int slice = 0; slice < slices; ++slice) {
            amount = FogBehind(amount, LayerAmount(layers, cell, slice, fill), fill);
        }
        if (sky) {
            const float3 ray = FogRay(cell, fill);
            amount = FogBehind(amount, LayerAmount(layers, cell, kFogSkyLayer, fill), fill);
            if (fill.eye.w != 0.0f) {
                amount = FogWithClosedEnd(amount, ray, skyDepth, FogPhase(ray, fill), fill);
            }
        }
    }
    return sky ? FogStored(amount, fill) : float4(amount.light, amount.taken);
}
