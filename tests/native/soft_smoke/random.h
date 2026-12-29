#pragma once

#include <cstdint>

namespace smoke_test {

// SplitMix64. The generators and distributions of the C++ library give other numbers on other systems.
class Random {
public:
    explicit Random(std::uint64_t seed) : state(seed) {
    }

    std::uint64_t Next() {
        state += 0x9e3779b97f4a7c15u;
        std::uint64_t bits = state;
        bits = (bits ^ (bits >> 30)) * 0xbf58476d1ce4e5b9u;
        bits = (bits ^ (bits >> 27)) * 0x94d049bb133111ebu;
        return bits ^ (bits >> 31);
    }

    double Between(double low, double high) {
        constexpr double Range = 9007199254740992.0; // 2^53, all bits that a double can hold.
        return low + (high - low) * static_cast<double>(Next() >> 11) / Range;
    }

    int Below(int count) {
        return static_cast<int>(Next() % static_cast<std::uint64_t>(count));
    }

private:
    std::uint64_t state;
};

} // namespace smoke_test
