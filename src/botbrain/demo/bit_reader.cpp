#include "bit_reader.h"

namespace cse::botbrain::demo {

namespace {

constexpr int MaxBitsPerRead = 32;
constexpr int CoordIntegerBits = 12;
constexpr int CoordFractionBits = 3;
constexpr float CoordFractionScale = 1.0f / (1 << CoordFractionBits);
constexpr float FullCircleDegrees = 360.0f;

} // namespace

std::uint32_t BitReader::ReadBits(int count) {
    if (count == 0) {
        return 0;
    }

    if (count < 0 || count > MaxBitsPerRead) {
        m_overflowed = true;
        return 0;
    }

    if (m_overflowed || static_cast<std::size_t>(count) > m_size * BitsPerByte - m_bit) {
        m_overflowed = true;
        return 0;
    }

    std::uint32_t value = 0;
    for (int index = 0; index < count; index++) {
        const std::uint8_t byte = m_data[m_bit / BitsPerByte];
        const std::uint32_t bit = (byte >> (m_bit % BitsPerByte)) & 1u;
        value |= bit << index;
        m_bit++;
    }

    return value;
}

std::uint32_t BitReader::PeekBits(int count) {
    const std::size_t bit = m_bit;
    const bool overflowed = m_overflowed;
    const std::uint32_t value = ReadBits(count);
    m_bit = bit;
    m_overflowed = overflowed;
    return value;
}

bool BitReader::ReadBit() {
    return ReadBits(1) != 0;
}

std::int32_t BitReader::ReadSignedBits(int count) {
    const bool negative = ReadBit();
    const std::int32_t magnitude = static_cast<std::int32_t>(ReadBits(count - 1));
    return negative ? -magnitude : magnitude;
}

float BitReader::ReadCoord() {
    const bool hasInteger = ReadBit();
    const bool hasFraction = ReadBit();
    if (!hasInteger && !hasFraction) {
        return 0.0f;
    }

    const bool negative = ReadBit();
    const std::uint32_t integer = hasInteger ? ReadBits(CoordIntegerBits) : 0;
    const std::uint32_t fraction = hasFraction ? ReadBits(CoordFractionBits) : 0;
    const float value = static_cast<float>(integer) + static_cast<float>(fraction) * CoordFractionScale;
    return negative ? -value : value;
}

float BitReader::ReadAngle(int count) {
    if (count <= 0 || count > MaxBitsPerRead) {
        m_overflowed = true;
        return 0.0f;
    }

    const double scale = FullCircleDegrees / static_cast<double>(1ull << count);
    return static_cast<float>(static_cast<double>(ReadBits(count)) * scale);
}

std::string BitReader::ReadString() {
    constexpr int CharacterBits = 8;
    std::string value;
    while (!m_overflowed) {
        const char character = static_cast<char>(ReadBits(CharacterBits));
        if (character == '\0') {
            break;
        }

        value.push_back(character);
    }

    return value;
}

bool BitReader::SkipBits(std::size_t count) {
    if (m_overflowed || count > m_size * BitsPerByte - m_bit) {
        m_overflowed = true;
        return false;
    }

    m_bit += count;
    return true;
}

} // namespace cse::botbrain::demo
