// The lamps of the installed stock maps, as a table. The checks keep the surfaces that only look like lamps out.

#include "check.h"
#include "stock_maps.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using cse::bloom::MapLamps;
using cse::bloom::SurfaceLamp;

constexpr std::array<const char*, 5> kSigns = {"marked", "full bright", "named", "beside a glow", "see-through"};

std::string DescribeTextures(const bloom_test::MapFile& file, const MapLamps& lamps) {
    std::map<std::pair<std::string, std::string>, std::size_t> uses;
    for (const SurfaceLamp& lamp : lamps.surfaces) {
        const auto texture = static_cast<std::size_t>(file.copy.surfaces[lamp.surface].texture);
        ++uses[{file.copy.textures[texture].name, kSigns[static_cast<std::size_t>(lamp.sign)]}];
    }
    std::vector<std::pair<std::size_t, std::string>> order;
    for (const auto& [use, count] : uses) {
        order.push_back({count, use.first + " (" + use.second + ")"});
    }
    std::sort(order.rbegin(), order.rend());
    std::string text;
    for (const auto& [count, name] : order) {
        text += (text.empty() ? "" : ", ") + std::to_string(count) + " " + name;
    }
    return text;
}

// The renderer draws a lamp only for who sees its corners in clockwise order, so that must be the bright side.
bool IsClockwise(const cse::bloom::MapCopy& map, const cse::bloom::MapSurface& surface) {
    double toNormal = 0.0;
    for (std::size_t corner = 0; corner < surface.corners; ++corner) {
        const cse::bloom::Place& here = map.corners[surface.firstCorner + corner];
        const cse::bloom::Place& next = map.corners[surface.firstCorner + (corner + 1) % surface.corners];
        const cse::bloom::Place& first = map.corners[surface.firstCorner];
        for (std::size_t axis = 0; axis < here.size(); ++axis) {
            const std::size_t second = (axis + 1) % here.size();
            const std::size_t third = (axis + 2) % here.size();
            const double area = static_cast<double>(here[second] - first[second]) * (next[third] - first[third]) -
                static_cast<double>(here[third] - first[third]) * (next[second] - first[second]);
            toNormal += area * surface.normal[axis];
        }
    }
    return toNormal < 0.0;
}

int Report() {
    smoke_test::Checks checks;
    std::vector<std::string> problems;
    std::printf("%-12s %8s %7s  %s\n", "map", "surfaces", "sprites", "textures");
    const std::size_t found = bloom_test::ForEachStockMap([&](const bloom_test::StockMap& stock,
        const bloom_test::MapFile& file) {
        const MapLamps lamps = cse::bloom::FindLamps(file.copy);
        std::printf("%-12s %8zu %7zu  %s\n", stock.name, lamps.surfaces.size(), lamps.sprites.size(),
            DescribeTextures(file, lamps).c_str());
        const std::size_t count = lamps.surfaces.size() + lamps.sprites.size();
        if (count < stock.fewest || count > stock.most) {
            problems.push_back(std::string(stock.name) + " has another number of lamps");
        }
        for (const SurfaceLamp& lamp : lamps.surfaces) {
            if (lamp.corners.size() != file.copy.surfaces[lamp.surface].corners) {
                problems.push_back(std::string(stock.name) + " has a lamp that is not drawn with all of its corners");
            }
            if (!IsClockwise(file.copy, file.copy.surfaces[lamp.surface])) {
                problems.push_back(std::string(stock.name) + " has a lamp that shines away from its bright side");
            }
            const auto texture = static_cast<std::size_t>(file.copy.surfaces[lamp.surface].texture);
            for (const char* wrong : stock.neverLamps) {
                if (file.copy.textures[texture].name == wrong) {
                    problems.push_back(std::string(stock.name) + " has a lamp of " + wrong);
                }
            }
        }
    });
    if (found == 0) {
        return bloom_test::kSkipped;
    }
    for (const std::string& problem : problems) {
        checks.True(problem, false);
    }
    checks.True("the lamps of " + std::to_string(found) + " maps", problems.empty());
    return checks.Failed() ? 1 : 0;
}

} // namespace

int main() {
    try {
        return Report();
    } catch (const std::exception& error) {
        std::printf("FAIL %s\n", error.what());
        return 1;
    }
}
