// How shaders read the grid of volumetric fog at a depth. metal/fog_grid.h has the same for Metal.
#ifndef CSE_SHADER_FOG_GRID_HLSLI
#define CSE_SHADER_FOG_GRID_HLSLI

#include "bindings.hlsli"
#include "../shared/volumetric_fog.h"

// The grid of the view and the light grids of the map, one behind the other.
#define CSE_FOG_TEXTURES(name, gridIndex, sunIndex, skyIndex) \
    CSE_TEXTURE_TYPED(Texture3D<float4>, name, gridIndex, space2); \
    CSE_TEXTURE_TYPED(Texture3D<float4>, name##Sun, sunIndex, space2); \
    CSE_TEXTURE_TYPED(Texture3D<float4>, name##Sky, skyIndex, space2)

// What the functions below take for them.
#define CSE_FOG_TEXTURE_ARGUMENTS(name) name, name##Sampler, name##Sun, name##SunSampler, name##Sky, name##SkySampler

// The finished fog in front of a depth, at a place of the view from FogViewPlace.
float4 ReadFog(float2 place, float depth, Texture3D<float4> grid, SamplerState gridState, Texture3D<float4> sunGrid,
    SamplerState sunState, Texture3D<float4> skyGrid, SamplerState skyState, FogFillConstants constants) {
    const FogRest rest = FogRestBefore(place, depth, constants);
    const float2 sun = float2(
        sunGrid.SampleLevel(sunState, FogSunPlace(rest.ray, FogRestDepth(rest, kFogRestSun.x), constants), 0.0f).r,
        sunGrid.SampleLevel(sunState, FogSunPlace(rest.ray, FogRestDepth(rest, kFogRestSun.y), constants), 0.0f).r);
    const float sky = skyGrid.SampleLevel(skyState,
        FogOpenSkyPlace(rest.ray, FogRestDepth(rest, kFogRestSky), constants), 0.0f).r;
    const float4 sum = grid.SampleLevel(gridState, FogLayerPlace(place, rest.slice), 0.0f);
    return FogBeforeDepth(sum, sun, sky, rest, constants);
}

#endif
