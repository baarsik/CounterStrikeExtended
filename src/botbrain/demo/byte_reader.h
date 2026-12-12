#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace cse::botbrain::demo {

// Bounds-checked little-endian reader over a byte range. A failed read marks
// the reader as overflowed and returns zero; later reads keep failing.
class ByteReader {
public:
    ByteReader(const std::uint8_t *data, std::size_t size) : m_data(data), m_size(size) {
    }

    std::size_t Position() const {
        return m_position;
    }

    std::size_t Remaining() const {
        return m_overflowed ? 0 : m_size - m_position;
    }

    bool Overflowed() const {
        return m_overflowed;
    }

    bool Skip(std::size_t count) {
        if (!Require(count)) {
            return false;
        }

        m_position += count;
        return true;
    }

    bool ReadBytes(void *destination, std::size_t count) {
        if (!Require(count)) {
            return false;
        }

        std::memcpy(destination, m_data + m_position, count);
        m_position += count;
        return true;
    }

    // Returns a pointer to count bytes inside the range and advances past them.
    const std::uint8_t *Take(std::size_t count) {
        if (!Require(count)) {
            return nullptr;
        }

        const std::uint8_t *bytes = m_data + m_position;
        m_position += count;
        return bytes;
    }

    std::uint8_t ReadU8() {
        std::uint8_t value = 0;
        ReadBytes(&value, sizeof(value));
        return value;
    }

    // Returns the next byte without consuming it, or zero at the end of the range.
    std::uint8_t PeekU8() const {
        return Remaining() > 0 ? m_data[m_position] : 0;
    }

    std::int8_t ReadS8() {
        return static_cast<std::int8_t>(ReadU8());
    }

    std::uint16_t ReadU16() {
        std::uint8_t bytes[sizeof(std::uint16_t)] {};
        ReadBytes(bytes, sizeof(bytes));
        return static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
    }

    std::int16_t ReadS16() {
        return static_cast<std::int16_t>(ReadU16());
    }

    std::uint32_t ReadU32() {
        std::uint8_t bytes[sizeof(std::uint32_t)] {};
        ReadBytes(bytes, sizeof(bytes));
        return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8)
            | (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
    }

    std::int32_t ReadS32() {
        return static_cast<std::int32_t>(ReadU32());
    }

    float ReadF32() {
        const std::uint32_t bits = ReadU32();
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    // Reads a string ended by a zero byte or, as in the engine, a 0xFF byte;
    // the terminator is consumed.
    std::string ReadString() {
        constexpr std::uint8_t AlternateTerminator = 0xFF;
        std::string value;
        while (!m_overflowed) {
            const std::uint8_t character = ReadU8();
            if (character == 0 || character == AlternateTerminator) {
                break;
            }

            value.push_back(static_cast<char>(character));
        }

        return value;
    }

private:
    bool Require(std::size_t count) {
        if (m_overflowed || count > m_size - m_position) {
            m_overflowed = true;
            return false;
        }

        return true;
    }

    const std::uint8_t *m_data;
    std::size_t m_size;
    std::size_t m_position = 0;
    bool m_overflowed = false;
};

} // namespace cse::botbrain::demo
