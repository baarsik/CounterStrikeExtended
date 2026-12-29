// The seeds of bots that keep a person's habits for a life.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <set>

#include "cstrike/regamedll/bbot_seed.h"

namespace {

using cse::bbot::BrainSeed;
using cse::bbot::LargestStart;
using cse::bbot::StartNumber;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "bot_seed_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

struct SeedRow {
    std::uint32_t start;
    std::uint32_t botId;
    std::uint32_t seed;
};

// Worked out with another program, for every platform must give them.
constexpr SeedRow Seeds[] = {
    { 1u, 1u, 0x204391A6u },
    { 1u, 2u, 0xB3703AD8u },
    { 2u, 1u, 0xC4858308u },
    { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xE4D97177u },
};

void TestSeeds() {
    for (const SeedRow &row : Seeds) {
        CHECK(BrainSeed(row.start, row.botId) == row.seed);
    }

    // The bots of many starts, also of starts that lie one beside the other, are all others.
    constexpr std::uint32_t Starts = 100;
    constexpr std::uint32_t Bots = 32;
    std::set<std::uint32_t> seeds;
    for (std::uint32_t start = 1; start <= Starts; start++) {
        for (std::uint32_t botId = 1; botId <= Bots; botId++) {
            seeds.insert(BrainSeed(start, botId));
        }
    }

    CHECK(seeds.size() == static_cast<std::size_t>(Starts) * Bots);
}

void TestStartNumber() {
    // Those asked for at different times differ. The clock may stand still for a while.
    constexpr int MostTries = 100000000;
    constexpr std::size_t Wanted = 1000;
    std::set<std::uint32_t> numbers;
    for (int attempt = 0; attempt < MostTries && numbers.size() < Wanted; attempt++) {
        numbers.insert(StartNumber());
    }

    CHECK(numbers.size() == Wanted);
    // Each can be given to bot_brain_seed, whose value is a float.
    for (const std::uint32_t number : numbers) {
        CHECK(number >= 1 && number <= LargestStart);
        CHECK(static_cast<std::uint32_t>(static_cast<float>(number)) == number);
    }
}

} // namespace

int main() {
    TestSeeds();
    TestStartNumber();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    return 0;
}
