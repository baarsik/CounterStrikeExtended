// Noise that hides the steps between two levels of an 8-bit target, and the places where light is read smoothly.
#ifndef CSE_SHADER_SMOOTH_LIGHT_H
#define CSE_SHADER_SMOOTH_LIGHT_H

#include "shader_language.h"

// Less than half a level, so every color that the target holds exactly stays as it is.
CSE_CONSTANT float kColorNoise = 0.48f / 255.0f;

// Interleaved gradient noise, from -1 to 1. It belongs to the pixel, so it neither flickers nor differs between the
// samples of a pixel.
float ColorNoise(float2 pixel) {
    return 2.0f * frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f)))) - 1.0f;
}

// The mean of four bilinear reads at uv + (+-offset.x, +-offset.y) is a quadratic B-spline over the texels. size is
// the size of the texture in texels.
float2 SmoothLightOffset(float2 uv, float2 size) {
    const float2 place = frac(uv * size);
    return (place * (place - 1.0f) + 0.5f) / size;
}

#endif
