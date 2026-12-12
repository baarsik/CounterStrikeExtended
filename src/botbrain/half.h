#pragma once

#include <cstdint>
#include <cstring>

namespace cse::botbrain {

// IEEE 754 half precision, used to store features compactly. Features are
// rounded to half precision before every use, so stored training data and live
// inputs hold the same values for the same snapshot. Builds keep floating-point
// contraction off for this; math libraries on different platforms can still
// differ in the last bit, which rounding hides unless a value sits on a
// half-precision boundary.

// Rounds to the nearest half-precision value, ties to even, like numpy's
// float16 conversion; overflow becomes infinity and NaN stays NaN. This is
// Fabian Giesen's float_to_half_fast3_rtne.
inline std::uint16_t FloatToHalf(float value) {
    constexpr std::uint32_t SignMask = 0x80000000u;
    constexpr std::uint32_t FloatInfinity = 0xFFu << 23;
    constexpr std::uint32_t HalfOverflow = (127u + 16u) << 23;    // 65536.0f: rounds to infinity
    constexpr std::uint32_t HalfMinNormal = 113u << 23;           // 2^-14
    constexpr std::uint32_t DenormalMagic = 126u << 23;           // 0.5f: aligns denormals to the last bit
    constexpr std::uint32_t ExponentRebias = 112u << 23;          // (127 - 15) in the exponent field
    constexpr std::uint32_t RoundingBias = 0xFFFu;
    constexpr int MantissaShift = 13;                             // 23 float mantissa bits - 10 half bits
    constexpr std::uint16_t HalfInfinity = 0x7C00u;
    constexpr std::uint16_t HalfNaN = 0x7E00u;

    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign = bits & SignMask;
    bits ^= sign;

    std::uint16_t half = 0;
    if (bits >= HalfOverflow) {
        half = bits > FloatInfinity ? HalfNaN : HalfInfinity;
    } else if (bits < HalfMinNormal) {
        // Float addition rounds the mantissa into place, to nearest even.
        float magnitude = 0.0f;
        float magic = 0.0f;
        std::memcpy(&magnitude, &bits, sizeof(magnitude));
        std::memcpy(&magic, &DenormalMagic, sizeof(magic));
        magnitude += magic;
        std::uint32_t rounded = 0;
        std::memcpy(&rounded, &magnitude, sizeof(rounded));
        half = static_cast<std::uint16_t>(rounded - DenormalMagic);
    } else {
        const std::uint32_t oddMantissa = (bits >> MantissaShift) & 1u;
        bits = bits - ExponentRebias + RoundingBias + oddMantissa;
        half = static_cast<std::uint16_t>(bits >> MantissaShift);
    }

    return static_cast<std::uint16_t>(half | (sign >> 16));
}

inline float HalfToFloat(std::uint16_t half) {
    constexpr std::uint32_t HalfExponentMask = 0x7C00u;
    constexpr std::uint32_t HalfMantissaMask = 0x03FFu;
    constexpr int MantissaShift = 13;
    constexpr std::uint32_t ExponentRebias = 112u << 23;
    constexpr std::uint32_t FloatInfinity = 0x7F800000u;

    const std::uint32_t sign = static_cast<std::uint32_t>(half & 0x8000u) << 16;
    const std::uint32_t exponent = half & HalfExponentMask;
    const std::uint32_t mantissa = half & HalfMantissaMask;
    std::uint32_t bits = 0;
    if (exponent == HalfExponentMask) {
        bits = sign | FloatInfinity | (mantissa << MantissaShift);
    } else if (exponent != 0) {
        bits = sign | (((exponent | mantissa) << MantissaShift) + ExponentRebias);
    } else if (mantissa != 0) {
        // Denormal half: value = mantissa * 2^-24.
        constexpr float DenormalScale = 1.0f / 16777216.0f;
        const float value = static_cast<float>(mantissa) * DenormalScale;
        std::memcpy(&bits, &value, sizeof(bits));
        bits |= sign;
    } else {
        bits = sign;
    }

    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline float RoundToHalf(float value) {
    return HalfToFloat(FloatToHalf(value));
}

} // namespace cse::botbrain
