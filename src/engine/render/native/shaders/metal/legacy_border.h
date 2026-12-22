// SDL_GPU exposes edge clamp only. GL_CLAMP needs transparent-black border taps, so this path reads the selected
// mip levels texel by texel and keeps edge or repeat wrapping per axis.
#pragma once

#include "../shared/legacy_sampling.h"

int Wrapped(int value, int size, uint wrap, thread bool& border) {
    if (wrap == kWrapRepeat) {
        return (value % size + size) % size;
    }
    if (wrap == kWrapBorder && (value < 0 || value >= size)) {
        border = true;
    }
    return clamp(value, 0, size - 1);
}

float4 Tap(texture2d<float> image, int2 pixel, uint level, uint2 wrap) {
    bool border = false;
    pixel.x = Wrapped(pixel.x, int(image.get_width(level)), wrap.x, border);
    pixel.y = Wrapped(pixel.y, int(image.get_height(level)), wrap.y, border);
    return border ? float4(0) : image.read(uint2(pixel), level);
}

float4 BorderLevel(texture2d<float> image, float2 uv, uint level, uint2 wrap, bool linear) {
    float2 size = float2(image.get_width(level), image.get_height(level));
    if (!linear) {
        int2 pixel = int2(floor(uv * size));
        // GL nearest clamp never selects border texels, including the normalized upper endpoint.
        if (wrap.x == kWrapBorder) {
            pixel.x = clamp(pixel.x, 0, int(size.x) - 1);
        }
        if (wrap.y == kWrapBorder) {
            pixel.y = clamp(pixel.y, 0, int(size.y) - 1);
        }
        return Tap(image, pixel, level, wrap);
    }
    float2 pixel = uv * size - 0.5f;
    int2 base = int2(floor(pixel));
    float2 weight = fract(pixel);
    return mix(mix(Tap(image, base, level, wrap), Tap(image, base + int2(1, 0), level, wrap), weight.x),
        mix(Tap(image, base + int2(0, 1), level, wrap), Tap(image, base + int2(1), level, wrap), weight.x), weight.y);
}

float4 BorderSample(texture2d<float> image, float2 uv, float lod, float mipLod, float4 dimensions, float4 sampling) {
    uint2 wrap = uint2(sampling.xy);
    if (wrap.x == kWrapBorder) {
        uv.x = clamp(uv.x, 0.0f, 1.0f);
    }
    if (wrap.y == kWrapBorder) {
        uv.y = clamp(uv.y, 0.0f, 1.0f);
    }
    const uint minification = uint(sampling.z);
    const uint levels = image.get_num_mip_levels();
    const bool linear = BorderFilterIsLinear(lod, sampling);
    const float level = BorderMipLevel(minification, dimensions.z, mipLod, levels);
    if (BlendsMipLevels(minification)) {
        const uint low = uint(floor(level));
        const uint high = min(low + 1, levels - 1);
        return mix(BorderLevel(image, uv, low, wrap, linear), BorderLevel(image, uv, high, wrap, linear),
            fract(level));
    }
    return BorderLevel(image, uv, uint(floor(level + 0.5f)), wrap, linear);
}

float4 SampleBorder(texture2d<float> image, sampler state, float2 uv, float4 dimensions, float4 sampling) {
    float2 size = float2(image.get_width(), image.get_height());
    float2 dx = dfdx(uv);
    float2 dy = dfdy(uv);
    float xLength = length(dx * size);
    float yLength = length(dy * size);
    float major = max(xLength, yLength);
    float minor = max(min(xLength, yLength), 0.000001f);
    // Bounded anisotropic reconstruction for the border path. Ordinary repeat/edge uses hardware anisotropy.
    uint taps = BorderTapCount(major, minor, dimensions.w);
    // Unclamped LOD selects min/mag; clamped LOD also applies the device's nearest-mip selection.
    // An analytic log2 plus rounding disagrees with hardware near half-level boundaries.
    // The explicit multi-tap path still reconstructs its own reduced anisotropic footprint.
    float lod = taps == 1 ? image.calculate_unclamped_lod(state, uv) :
        log2(max(major / float(taps), 0.000001f));
    float mipLod = taps == 1 ? image.calculate_clamped_lod(state, uv) : lod;
    float2 axis = xLength > yLength ? dx : dy;
    float4 result = float4(0);
    for (uint tap = 0; tap < taps; ++tap) {
        float offset = (float(tap) + 0.5f) / float(taps) - 0.5f;
        result += BorderSample(image, uv + axis * offset, lod, mipLod, dimensions, sampling);
    }
    return result / float(taps);
}
