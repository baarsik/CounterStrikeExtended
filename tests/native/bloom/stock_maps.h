#pragma once

// The maps of the installed game, for the tests that go through all of them.

#include "map_file.h"

#include <cstddef>
#include <functional>
#include <vector>

namespace bloom_test {

constexpr int kSkipped = 77; // CTest reports this exit code as a skipped test.

struct StockMap {
    const char* name;
    // Between what the rules find today and what would be a new mistake.
    std::size_t fewest;
    std::size_t most;
    std::vector<const char*> neverLamps = {};
};

// Calls back for each map that is there, says so if there is none, and returns how many there are.
std::size_t ForEachStockMap(const std::function<void(const StockMap& stock, const MapFile& file)>& use);

} // namespace bloom_test
