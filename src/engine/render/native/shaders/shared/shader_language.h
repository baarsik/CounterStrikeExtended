// The small differences between Metal and HLSL that the shared headers need. Shared code takes and returns plain
// values: no textures, samplers, uniform references or stage inputs. HLSL also reserves the words out, pass, sample,
// linear, triangle and point, and fxc wants a single return per function.
#ifndef CSE_SHADER_LANGUAGE_H
#define CSE_SHADER_LANGUAGE_H

#ifdef __METAL_VERSION__

#include <metal_stdlib>
using namespace metal;

#define CSE_CONSTANT constant
#define CSE_MATRIX float4x4
#define CSE_PRECISE
#define CSE_UNROLL
#define frac fract
#define lerp mix

// Metal returns 0 or 1 for equal edges, so the built-in is safe here.
#define EdgeStep smoothstep

float PositivePow(float base, float exponent) {
    return pow(base, exponent);
}

float3 PositivePow(float3 base, float exponent) {
    return pow(base, float3(exponent));
}

float3 QuantizeByte(float3 value) {
    return round(value * 255.0f) / 255.0f;
}

#else

#define CSE_CONSTANT static const
#define CSE_MATRIX column_major float4x4
#define CSE_PRECISE precise
#define CSE_UNROLL [unroll]

// smoothstep whose edges may be equal, which SPIR-V leaves undefined. An unclipped radar batch passes a radius of
// 1e9, where subtracting the one-pixel feather changes nothing.
float EdgeStep(float edge0, float edge1, float value) {
    const float kSmallestWidth = 1.0e-6f;
    const float t = saturate((value - edge0) / max(edge1 - edge0, kSmallestWidth));
    return t * t * (3.0f - 2.0f * t);
}

// The callers' bases are never negative, which the compiler cannot see.
float PositivePow(float base, float exponent) {
    return pow(abs(base), exponent);
}

float3 PositivePow(float3 base, float exponent) {
    return pow(abs(base), float3(exponent, exponent, exponent));
}

// Rounds halves up as Metal does for these nonnegative values; HLSL's round takes them to the even byte.
// Adding a half before floor would also lift the largest value below a half.
float3 QuantizeByte(float3 value) {
    const float3 scaled = value * 255.0f;
    return (floor(scaled) + step(0.5f, frac(scaled))) / 255.0f;
}

#endif

#endif
