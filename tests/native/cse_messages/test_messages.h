// Messages and a receiver for the tests of extension messages.
#pragma once

#include "cse_messages.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace test {
using namespace cse::messages;
using Bytes = std::vector<std::uint8_t>;

// The receiver uses feature 1 in version 1 and feature 3 in version 2.
inline const cse::features::Policy kUsed{1, {{1, false}, {0, false}, {2, false}}};

// Bytes that differ from part to part.
inline Bytes Pattern(std::size_t size, unsigned seed = 0) {
    Bytes bytes(size);
    for (std::size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<std::uint8_t>((i * 31 + i / 187 + seed) & 0xff);
    }
    return bytes;
}

inline Message Ordinary(Bytes data, std::uint8_t feature = 1, std::uint8_t version = 1) {
    return {feature, version, 0, false, std::move(data)};
}

inline Message Kept(std::uint8_t slot, Bytes data, std::uint8_t feature = 1, std::uint8_t version = 1) {
    return {feature, version, slot, true, std::move(data)};
}

inline bool Same(const Message& left, const Message& right) {
    return left.feature == right.feature && left.version == right.version && left.slot == right.slot &&
           left.kept == right.kept && left.data == right.data;
}

inline Bytes ToBytes(const Part& part) {
    return Bytes(part.bytes.begin(), part.bytes.begin() + static_cast<std::ptrdiff_t>(part.size));
}

inline std::vector<Bytes> PartsOf(const Message& message, std::uint8_t number) {
    std::vector<Bytes> parts;
    PartWriter writer(Share(message), number);
    while (!writer.Done()) {
        parts.push_back(ToBytes(writer.Next()));
    }
    return parts;
}
} // namespace test
