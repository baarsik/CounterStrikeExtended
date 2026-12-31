// The passes that fill the grid of volumetric fog, in the order in which volumetric_fog_renderer.cpp draws them.
// shared/volumetric_fog.h has the formulas.
#include "bindings.hlsli"
#include "../shared/volumetric_fog.h"

// Depth of the sky ----------------------------------------------------------------------------------------------------

cbuffer FogVertexConstants : register(b0, space1) {
    FogFillConstants view;
};

struct FogSkyVarying {
    float4 position : SV_Position;
    CSE_LOCATION(0) float depth : TEXCOORD0;
};

// The surfaces of the sky at their real places; the scene shows the sky as a box at a made-up distance.
FogSkyVarying FogSkyVertex(CSE_LOCATION(0) float3 position : TEXCOORD0) {
    const float3 place = position - view.eye.xyz;
    const float depth = dot(place, view.forward.xyz);
    FogSkyVarying output;
    output.position = float4(dot(place, view.right.xyz) / dot(view.right.xyz, view.right.xyz),
        dot(place, view.up.xyz) / dot(view.up.xyz, view.up.xyz), depth - kFogNearestSky, depth);
    output.depth = depth;
    return output;
}

// Drawn with the smaller value winning over a target cleared to kFogNoSky.
float4 FogSkyDepth(FogSkyVarying input) : SV_Target0 {
    return float4(input.depth, 0.0f, 0.0f, 0.0f);
}

// Light of each layer -------------------------------------------------------------------------------------------------

cbuffer FogFragmentConstants : register(b0, space3) {
    FogFillConstants fill;
};

CSE_TEXTURE_TYPED(Texture3D<float4>, SunGrid, 0, space2);
CSE_TEXTURE_TYPED(Texture3D<float4>, SkyGrid, 1, space2);
CSE_TEXTURE_TYPED(Texture2D<float4>, LightSkyDepth, 2, space2);

// One triangle that covers the target.
float4 FogVertex(uint index : SV_VertexID) : SV_Position {
    const float2 corner = float2(float((index << 1) & 2u), float(index & 2u));
    return float4(corner.x * 2.0f - 1.0f, 1.0f - corner.y * 2.0f, 0.0f, 1.0f);
}

float SkyEnd(Texture2D<float4> depths, int2 cell) {
    const int2 last = int2(fill.tiles.xy) - 1;
    float nearest = kFogGridDepth;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            nearest = min(nearest, depths.Load(int3(clamp(cell + int2(x, y), int2(0, 0), last), 0)).r);
        }
    }
    return FogSkyEnd(depths.Load(int3(cell, 0)).r, nearest);
}

float4 FogLight(float4 position : SV_Position) : SV_Target0 {
    const uint2 texel = uint2(position.xy);
    const int layer = FogLayer(texel, fill);
    FogAmount amount = FogNone();
    [branch]
    if (layer <= kFogSkyLayer) {
        const int2 cell = FogCell(texel, fill);
        const float2 range = FogLayerRange(layer, SkyEnd(LightSkyDepth, cell));
        const float3 ray = FogRay(cell, fill);
        const float phase = FogPhase(ray, fill);
        const int steps = int(fill.tiles.w);
        const float thickness = (range.y - range.x) / float(steps);
        [loop] for (int index = 0; index < steps; ++index) {
            const float from = range.x + thickness * float(index);
            const float middle = from + 0.5f * thickness;
            const float sun = SunGrid.SampleLevel(SunGridSampler, FogSunPlace(ray, middle, fill), 0.0f).r;
            const float sky = SkyGrid.SampleLevel(SkyGridSampler, FogOpenSkyPlace(ray, middle, fill), 0.0f).r;
            const float3 light = FogLightAt(sun, sky, phase, fill);
            amount = FogBehind(amount, FogStep(ray, from, from + thickness, light, fill), fill);
        }
    }
    return float4(amount.light, amount.taken);
}

// Sum of all layers in front ------------------------------------------------------------------------------------------

CSE_TEXTURE_TYPED(Texture2D<float4>, LayerLight, 0, space2);
CSE_TEXTURE_TYPED(Texture2D<float4>, SumSkyDepth, 1, space2);

FogAmount LayerAmount(int2 cell, int layer) {
    const float4 stored = LayerLight.Load(int3(FogTexel(cell, layer, fill), 0));
    FogAmount amount;
    amount.light = stored.rgb;
    amount.taken = stored.a;
    return amount;
}

// Only the fog in front of the sky is finished here. Readers at a depth add a rest first.
float4 FogSum(float4 position : SV_Position) : SV_Target0 {
    const uint2 texel = uint2(position.xy);
    const int layer = FogLayer(texel, fill);
    const bool sky = layer == kFogSkyLayer;
    FogAmount amount = FogNone();
    [branch]
    if (layer <= kFogSkyLayer) {
        const int2 cell = FogCell(texel, fill);
        const float skyDepth = SkyEnd(SumSkyDepth, cell);
        const int slices = sky ? FogSlicesBefore(skyDepth) : layer + 1;
        [loop] for (int slice = 0; slice < slices; ++slice) {
            amount = FogBehind(amount, LayerAmount(cell, slice), fill);
        }
        if (sky) {
            const float3 ray = FogRay(cell, fill);
            amount = FogBehind(amount, LayerAmount(cell, kFogSkyLayer), fill);
            if (fill.eye.w != 0.0f) {
                amount = FogWithClosedEnd(amount, ray, skyDepth, FogPhase(ray, fill), fill);
            }
        }
    }
    const float4 finished = FogStored(amount, fill);
    return sky ? finished : float4(amount.light, amount.taken);
}
