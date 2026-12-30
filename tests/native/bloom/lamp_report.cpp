// The lamps of the installed stock maps, as a table. The checks keep the surfaces that only look like lamps out.

#include "check.h"
#include "map_file.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using cse::bloom::MapLamps;
using cse::bloom::SurfaceLamp;

constexpr int kSkipped = 77; // CTest reports this exit code as a skipped test.
constexpr std::array<const char*, 5> kSigns = {"marked", "full bright", "named", "beside a glow", "see-through"};

struct StockMap {
    const char* name;
    // Between what the rules find today and what would be a new mistake.
    std::size_t fewest;
    std::size_t most;
    std::vector<const char*> neverLamps = {};
};

// The textures at the end are walls, floors, crates and posters that a bright light makes as white as a lamp.
const std::vector<StockMap>& StockMaps() {
    static const std::vector<StockMap> maps = {
        {"as_oilrig", 180, 220}, {"cs_747", 120, 150}, {"cs_assault", 28, 40}, {"cs_backalley", 180, 225},
        {"cs_estate", 35, 50, {"planewhite", "museumwall2"}}, {"cs_havana", 235, 280}, {"cs_italy", 180, 220},
        {"cs_militia", 25, 40}, {"cs_office", 110, 135}, {"cs_siege", 320, 380}, {"de_airstrip", 70, 90},
        {"de_aztec", 15, 25}, {"de_cbble", 55, 70}, {"de_chateau", 190, 230, {"i_trim3"}},
        {"de_dust", 30, 40, {"SandTrim", "cxgroundf"}}, {"de_dust2", 40, 50, {"SandTrim", "sphinx_snowrock"}},
        {"de_inferno", 290, 345}, {"de_nuke", 285, 340}, {"de_piranesi", 280, 335}, {"de_prodigy", 125, 150},
        {"de_storm", 25, 35}, {"de_survivor", 1, 5, {"3dmglet02"}}, {"de_torn", 55, 70}, {"de_train", 190, 225},
        {"de_vertigo", 45, 55},
    };
    return maps;
}

std::filesystem::path MapFolder() {
    if (const char* folder = std::getenv("CSE_LIGHT_MAPS")) {
        return folder;
    }
#if defined(_WIN32)
    return "C:/Program Files (x86)/Steam/steamapps/common/Half-Life/cstrike/maps";
#else
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home ? home : "")
        / "Library/Application Support/Steam/steamapps/common/Half-Life/cstrike/maps";
#endif
}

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
    const std::filesystem::path folder = MapFolder();
    // The textures of the game that the maps belong to and those of the game below it.
    const std::vector<std::filesystem::path> textures = {folder / "..", folder / ".." / ".." / "valve"};
    smoke_test::Checks checks;
    std::vector<std::string> problems;
    std::size_t found = 0;
    std::printf("%-12s %8s %7s  %s\n", "map", "surfaces", "sprites", "textures");
    for (const StockMap& stock : StockMaps()) {
        const std::filesystem::path path = folder / (std::string(stock.name) + ".bsp");
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) {
            continue;
        }
        ++found;
        bloom_test::MapFile file;
        bloom_test::ReadMap(path, textures, file);
        const MapLamps lamps = cse::bloom::FindLamps(file.copy);
        std::printf("%-12s %8zu %7zu  %s\n", stock.name, lamps.surfaces.size(), lamps.sprites.size(),
            DescribeTextures(file, lamps).c_str());
        const std::size_t count = lamps.surfaces.size() + lamps.sprites.size();
        if (count < stock.fewest || count > stock.most) {
            problems.push_back(std::string(stock.name) + " has another number of lamps");
        }
        for (const SurfaceLamp& lamp : lamps.surfaces) {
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
    }
    if (found == 0) {
        std::printf("Skipped: no stock maps in %s. Set CSE_LIGHT_MAPS to the folder that has them.\n",
            folder.string().c_str());
        return kSkipped;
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
