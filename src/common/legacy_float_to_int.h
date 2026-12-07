#ifndef CSE_LEGACY_FLOAT_TO_INT_H
#define CSE_LEGACY_FLOAT_TO_INT_H

#include <cstdint>
#include <cstring>
#include <limits>

#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

// CVTTSS2SI returns integer-indefinite for NaN, infinity and overflow when exceptions are masked.
// Decode binary32 before converting so the ARM path never performs an out-of-range C++ cast.
inline std::int32_t CseScalarTruncateFloatToInt(float value) {
    static_assert(sizeof(float) == sizeof(std::uint32_t) && std::numeric_limits<float>::is_iec559
        && std::numeric_limits<float>::digits == 24, "Legacy conversion requires IEEE binary32");
    constexpr unsigned int FractionBits = 23;
    constexpr unsigned int ExponentBias = 127;
    constexpr unsigned int SignShift = 31;
    constexpr std::uint32_t ExponentMask = 0xff;
    constexpr std::uint32_t FractionMask = (1u << FractionBits) - 1;
    constexpr std::int32_t IntegerIndefinite = std::numeric_limits<std::int32_t>::min();
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    const unsigned int exponent = (bits >> FractionBits) & ExponentMask;
    if (exponent < ExponentBias) {
        return 0;
    }
    const unsigned int integerBits = exponent - ExponentBias;
    if (integerBits >= SignShift) {
        return IntegerIndefinite;
    }
    const std::uint32_t significand = (bits & FractionMask) | (1u << FractionBits);
    const std::uint32_t magnitude = integerBits >= FractionBits
        ? significand << (integerBits - FractionBits) : significand >> (FractionBits - integerBits);
    const auto integer = static_cast<std::int32_t>(magnitude);
    return (bits >> SignShift) != 0 ? -integer : integer;
}

inline std::int32_t CseLegacyTruncateFloatToInt(float value) {
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
    return _mm_cvtt_ss2si(_mm_set_ss(value));
#else
    return CseScalarTruncateFloatToInt(value);
#endif
}

// A 64-bit truncation also yields integer-indefinite for NaN, infinity and overflow.
inline std::int64_t CseScalarTruncateFloatToInt64(float value) {
    constexpr unsigned int FractionBits = 23;
    constexpr unsigned int ExponentBias = 127;
    constexpr unsigned int SignShift = 31;
    constexpr unsigned int TargetMagnitudeBits = std::numeric_limits<std::int64_t>::digits;
    constexpr std::uint32_t ExponentMask = 0xff;
    constexpr std::uint32_t FractionMask = (1u << FractionBits) - 1;
    constexpr std::int64_t IntegerIndefinite = std::numeric_limits<std::int64_t>::min();
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    const unsigned int exponent = (bits >> FractionBits) & ExponentMask;
    if (exponent < ExponentBias) {
        return 0;
    }
    const unsigned int integerBits = exponent - ExponentBias;
    if (integerBits >= TargetMagnitudeBits) {
        return IntegerIndefinite;
    }
    const std::uint64_t significand = (bits & FractionMask) | (1u << FractionBits);
    const std::uint64_t magnitude = integerBits >= FractionBits
        ? significand << (integerBits - FractionBits) : significand >> (FractionBits - integerBits);
    const auto integer = static_cast<std::int64_t>(magnitude);
    return (bits >> SignShift) != 0 ? -integer : integer;
}

// Legacy code that truncates through long long keeps the low 32 bits of this result.
inline std::int64_t CseLegacyTruncateFloatToInt64(float value) {
#if defined(_M_X64) || defined(__x86_64__)
    return _mm_cvttss_si64(_mm_set_ss(value));
#elif defined(_M_IX86) || defined(__i386__)
    // The retained Win32 build is the reference; keep its compiler's 64-bit conversion.
    return static_cast<std::int64_t>(value);
#else
    return CseScalarTruncateFloatToInt64(value);
#endif
}

// Wrap a 64-bit truncation to 32 bits as the retained (int)(long long) conversions do.
inline std::int32_t CseLegacyTruncateFloatToInt64Low32(float value) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(CseLegacyTruncateFloatToInt64(value)));
}

// Retained (unsigned int)float conversions. x64 compiles them as a 64-bit CVTTSS2SI that keeps the
// low 32 bits; other 64-bit targets follow that instead of saturating.
inline std::uint32_t CseLegacyTruncateFloatToUnsigned(float value) {
#if defined(_M_IX86) || defined(__i386__)
    // The retained Win32 build is the reference; keep its compiler's unsigned conversion.
    return static_cast<std::uint32_t>(value);
#else
    return static_cast<std::uint32_t>(CseLegacyTruncateFloatToInt64(value));
#endif
}
#endif
