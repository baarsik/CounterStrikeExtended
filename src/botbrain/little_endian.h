#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace cse::botbrain {

// Values of the library's little-endian files. The caller checks the bounds.
inline std::uint32_t ReadU32(const std::uint8_t *data) {
    std::uint32_t value = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        value |= static_cast<std::uint32_t>(*data++) << shift;
    }

    return value;
}

inline float ReadF32(const std::uint8_t *data) {
    const std::uint32_t bits = ReadU32(data);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline void PutU32(std::vector<std::uint8_t> &bytes, std::size_t offset, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        bytes[offset++] = static_cast<std::uint8_t>(value >> shift);
    }
}

inline void PutF32(std::vector<std::uint8_t> &bytes, std::size_t offset, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutU32(bytes, offset, bits);
}

} // namespace cse::botbrain
