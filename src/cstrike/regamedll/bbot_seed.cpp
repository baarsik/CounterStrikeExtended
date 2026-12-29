#include "bbot_seed.h"

#include <chrono>

namespace cse::bbot {

namespace {

constexpr int WordBits = 32;

// The finalizer of SplitMix64, by which numbers in a row give ones that have nothing in common.
std::uint64_t Mixed(std::uint64_t value) {
    value += 0x9E3779B97F4A7C15ull;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

} // namespace

std::uint32_t BrainSeed(std::uint32_t start, std::uint32_t botId) {
    const std::uint64_t both = (static_cast<std::uint64_t>(start) << WordBits) | botId;
    return static_cast<std::uint32_t>(Mixed(both) >> WordBits);
}

std::uint32_t StartNumber() {
    const auto ticks = std::chrono::system_clock::now().time_since_epoch().count();
    const auto number = static_cast<std::uint32_t>(Mixed(static_cast<std::uint64_t>(ticks)) >> WordBits);
    return number != 0 ? number : 1u;
}

} // namespace cse::bbot
