// How shaders read the grid of volumetric fog at a depth. hlsl/fog_grid.hlsli has the same for the other backends.
#pragma once

#include "../shared/volumetric_fog.h"

static_assert(sizeof(FogFillConstants) == 224, "Fog uniform layout");

// The grid of the view and the light grids of the map, one behind the other from the slot First on. All of them come
// with the same sampler.
template<int First>
struct FogTextures {
    texture3d<float> grid [[texture(First)]];
    texture3d<float> sun [[texture(First + 1)]];
    texture3d<float> sky [[texture(First + 2)]];
    sampler state [[sampler(First)]];
};

// The finished fog in front of a depth, at a place of the view from FogViewPlace.
template<int First>
static float4 ReadFog(float2 place, float depth, FogTextures<First> textures, constant FogFillConstants& fill) {
    const FogRest rest = FogRestBefore(place, depth, fill);
    float2 sun;
    for (int index = 0; index < 2; ++index) {
        sun[index] = textures.sun.sample(textures.state,
            FogSunPlace(rest.ray, FogRestDepth(rest, kFogRestSun[index]), fill), level(0)).r;
    }
    const float sky = textures.sky.sample(textures.state,
        FogOpenSkyPlace(rest.ray, FogRestDepth(rest, kFogRestSky), fill), level(0)).r;
    const float4 sum = textures.grid.sample(textures.state, FogLayerPlace(place, rest.slice), level(0));
    return FogBeforeDepth(sum, sun, sky, rest, fill);
}
