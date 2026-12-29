// The seeds of bots that keep a person's habits for a life.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <set>

#include "cstrike/regamedll/bbot_seed.h"

namespace {

using cse::bbot::BrainSeed;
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
    // Two asked for at different times differ. The clock may stand still for a while.
    constexpr int MostTries = 100000000;
    const std::uint32_t first = StartNumber();
    CHECK(first != 0);
    bool differs = false;
    for (int attempt = 0; attempt < MostTries && !differs; attempt++) {
        differs = StartNumber() != first;
    }

    CHECK(differs);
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
