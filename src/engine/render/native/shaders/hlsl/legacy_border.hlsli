// SDL_GPU exposes edge clamp only. GL_CLAMP needs transparent-black border taps, so this path reads the selected
// mip levels texel by texel and keeps edge or repeat wrapping per axis.
#ifndef CSE_SHADER_LEGACY_BORDER_HLSLI
#define CSE_SHADER_LEGACY_BORDER_HLSLI

#include "../shared/legacy_sampling.h"

// Unsigned arithmetic, because SPIR-V leaves a remainder with negative operands undefined.
int RepeatCoordinate(int value, int size) {
    const uint extent = uint(size);
    const uint magnitude = value >= 0 ? uint(value) : uint(~value);
    const uint remainder = magnitude % extent;
    return int(value >= 0 ? remainder : extent - 1u - remainder);
}

int Wrapped(int value, int size, uint wrap) {
    return wrap == kWrapRepeat ? RepeatCoordinate(value, size) : clamp(value, 0, size - 1);
}

bool ReadsBorder(int2 pixel, int2 size, uint2 wrap) {
    const bool horizontal = wrap.x == kWrapBorder && (pixel.x < 0 || pixel.x >= size.x);
    const bool vertical = wrap.y == kWrapBorder && (pixel.y < 0 || pixel.y >= size.y);
    return horizontal || vertical;
}

float4 Tap(Texture2D<float4> image, int2 pixel, int2 size, uint level, uint2 wrap) {
    const int2 wrapped = int2(Wrapped(pixel.x, size.x, wrap.x), Wrapped(pixel.y, size.y, wrap.y));
    const float4 texel = image.Load(int3(wrapped, int(level)));
    return ReadsBorder(pixel, size, wrap) ? float4(0.0f, 0.0f, 0.0f, 0.0f) : texel;
}

float4 BorderLevel(Texture2D<float4> image, float2 uv, uint level, uint2 wrap, bool linearFilter) {
    uint width;
    uint height;
    uint levels;
    image.GetDimensions(level, width, height, levels);
    const int2 size = int2(int(width), int(height));
    const float2 extent = float2(float(width), float(height));
    float4 result;
    if (linearFilter) {
        const float2 pixel = uv * extent - 0.5f;
        const int2 base = int2(floor(pixel));
        const float2 weight = frac(pixel);
        result = lerp(
            lerp(Tap(image, base, size, level, wrap), Tap(image, base + int2(1, 0), size, level, wrap), weight.x),
            lerp(Tap(image, base + int2(0, 1), size, level, wrap), Tap(image, base + int2(1, 1), size, level, wrap),
                weight.x),
            weight.y);
    } else {
        int2 pixel = int2(floor(uv * extent));
        // GL nearest clamp never selects border texels, including the normalized upper endpoint.
        if (wrap.x == kWrapBorder) {
            pixel.x = clamp(pixel.x, 0, size.x - 1);
        }
        if (wrap.y == kWrapBorder) {
            pixel.y = clamp(pixel.y, 0, size.y - 1);
        }
        result = Tap(image, pixel, size, level, wrap);
    }
    return result;
}

float4 BorderSample(Texture2D<float4> image, float2 coordinate, float lod, float mipLod, uint levels,
    float4 dimensions, float4 sampling) {
    const uint2 wrap = uint2(sampling.xy);
    float2 uv = coordinate;
    if (wrap.x == kWrapBorder) {
        uv.x = clamp(uv.x, 0.0f, 1.0f);
    }
    if (wrap.y == kWrapBorder) {
        uv.y = clamp(uv.y, 0.0f, 1.0f);
    }
    const uint minification = uint(sampling.z);
    const bool linearFilter = BorderFilterIsLinear(lod, sampling);
    const float level = BorderMipLevel(minification, dimensions.z, mipLod, levels);
    float4 result;
    if (BlendsMipLevels(minification)) {
        const uint low = uint(floor(level));
        const uint high = min(low + 1u, levels - 1u);
        result = lerp(BorderLevel(image, uv, low, wrap, linearFilter),
            BorderLevel(image, uv, high, wrap, linearFilter), frac(level));
    } else {
        result = BorderLevel(image, uv, uint(floor(level + 0.5f)), wrap, linearFilter);
    }
    return result;
}

float4 SampleBorder(Texture2D<float4> image, SamplerState state, float2 uv, float4 dimensions, float4 sampling) {
    const float kSmallestLength = 0.000001f;
    uint width;
    uint height;
    uint levels;
    image.GetDimensions(0, width, height, levels);
    const float2 extent = float2(float(width), float(height));
    const float2 dx = ddx(uv);
    const float2 dy = ddy(uv);
    // Read before the tap count selects between them: that choice varies per pixel, and implicit derivatives
    // inside such a branch are undefined.
    const float hardwareLod = image.CalculateLevelOfDetailUnclamped(state, uv);
    const float hardwareMipLod = image.CalculateLevelOfDetail(state, uv);
    const float xLength = length(dx * extent);
    const float yLength = length(dy * extent);
    const float major = max(xLength, yLength);
    const float minor = max(min(xLength, yLength), kSmallestLength);
    // Bounded anisotropic reconstruction for the border path. Ordinary repeat/edge uses hardware anisotropy.
    const uint taps = BorderTapCount(major, minor, dimensions.w);
    // Unclamped LOD selects min/mag; clamped LOD also applies the device's nearest-mip selection.
    // An analytic log2 plus rounding disagrees with hardware near half-level boundaries.
    // The explicit multi-tap path still reconstructs its own reduced anisotropic footprint.
    const float footprintLod = log2(max(major / float(taps), kSmallestLength));
    const float lod = taps == 1u ? hardwareLod : footprintLod;
    const float mipLod = taps == 1u ? hardwareMipLod : footprintLod;
    const float2 axis = xLength > yLength ? dx : dy;
    float4 result = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [loop]
    for (uint tap = 0; tap < taps; ++tap) {
        const float offset = (float(tap) + 0.5f) / float(taps) - 0.5f;
        result += BorderSample(image, uv + axis * offset, lod, mipLod, levels, dimensions, sampling);
    }
    return result / float(taps);
}

#endif
