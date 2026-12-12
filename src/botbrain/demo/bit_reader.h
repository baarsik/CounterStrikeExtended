#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace cse::botbrain::demo {

// Reads the engine's bit-packed message fields: least significant bit first
// within each byte, bytes in order. Reading past the end marks the reader as
// overflowed and returns zeros.
class BitReader {
public:
    BitReader(const std::uint8_t *data, std::size_t size) : m_data(data), m_size(size) {
    }

    bool Overflowed() const {
        return m_overflowed;
    }

    // Bytes a bit-packed section occupies once reading ends: every started
    // byte, and at least one byte even when no bit was read, as in the engine.
    // Byte-aligned reading continues after them.
    std::size_t BytesConsumed() const {
        const std::size_t started = (m_bit + BitsPerByte - 1) / BitsPerByte;
        return started == 0 ? 1 : started;
    }

    // Reading zero bits returns zero.
    std::uint32_t ReadBits(int count);

    // Returns the next count bits without consuming them.
    std::uint32_t PeekBits(int count);
    bool ReadBit();

    // Sign bit followed by count - 1 magnitude bits.
    std::int32_t ReadSignedBits(int count);

    // Optional 12-bit integer and 3-bit fraction parts, preceded by presence
    // flags and a sign bit.
    float ReadCoord();

    // count bits scaled to the 0-360 degree range.
    float ReadAngle(int count);

    // Zero-terminated eight-bit characters.
    std::string ReadString();

    bool SkipBits(std::size_t count);

private:
    static constexpr std::size_t BitsPerByte = 8;

    const std::uint8_t *m_data;
    std::size_t m_size;
    std::size_t m_bit = 0;
    bool m_overflowed = false;
};

} // namespace cse::botbrain::demo
