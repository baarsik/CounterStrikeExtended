// Where the engine places surfaces in the light pages. It leaves out searches that cannot find room, which must not
// change a single place.

#include "check.h"
#include "engine_view.h"
#include "map_pages.h"
#include "random.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace view_test;
using light_test::StoredMap;
using light_test::StoredSurface;
using smoke_test::Checks;
using smoke_test::Random;

constexpr int PageCount = 64;
constexpr int LuxelSpacing = 16;
constexpr const char* FullPages = "the engine stopped: AllocBlock: full";

// Looks at every place in every page. A block goes into the first page with room, there as low as it can lie, and then
// as far left. It never touches the right side of the page.
class PlainPages {
public:
    std::optional<PagePlace> Add(int width, int height) {
        for (int page = 0; page < PageCount; ++page) {
            std::array<int, LuxelsPerPage>& used = usedRows[page];
            int left = 0;
            int top = LuxelsPerPage;
            for (int column = 0; column + width < LuxelsPerPage; ++column) {
                const int highest = *std::max_element(used.begin() + column, used.begin() + column + width);
                if (highest < top) {
                    left = column;
                    top = highest;
                }
            }
            if (top + height <= LuxelsPerPage) {
                std::fill_n(used.begin() + left, width, top + height);
                return PagePlace{page, left, top, width, height};
            }
        }
        return std::nullopt;
    }

private:
    std::array<std::array<int, LuxelsPerPage>, PageCount> usedRows = {};
};

std::optional<PagePlace> PlaceInEngine(int width, int height) {
    try {
        return PlaceBlock(width, height);
    } catch (const std::runtime_error& error) {
        if (std::strcmp(error.what(), FullPages) != 0) {
            throw;
        }
        return std::nullopt;
    }
}

// Goes on after the first block without room, as smaller ones can still have some.
template <class Size> void CompareBlocks(Checks& checks, const std::string& what, int count, Size size) {
    BuildWithoutMap();
    PlainPages pages;
    int different = 0;
    int refused = 0;
    int lastPage = 0;
    for (int block = 0; block < count; ++block) {
        const auto [width, height] = size();
        const std::optional<PagePlace> expected = pages.Add(width, height);
        different += PlaceInEngine(width, height) != expected;
        refused += !expected;
        lastPage = expected ? std::max(lastPage, expected->page) : lastPage;
    }
    checks.AtMost(what + ", blocks at another place", different, 0);
    checks.InRange(what + ", last page", lastPage, PageCount - 1, PageCount - 1);
    checks.InRange(what + ", blocks without room", refused, 1, count - 1);
}

void AnySize(Checks& checks) {
    constexpr int Rounds = 2;
    Random random(1);
    for (int round = 0; round < Rounds; ++round) {
        const std::string number = " " + std::to_string(round);
        const auto below = [&random](int most) { return 1 + random.Below(most); };
        CompareBlocks(checks, "small blocks" + number, 20000, [&] { return std::pair(below(18), below(18)); });
        CompareBlocks(checks, "tiny blocks" + number, 100000, [&] { return std::pair(below(6), below(6)); });
        CompareBlocks(checks, "long blocks" + number, 20000, [&] {
            const int length = below(100);
            const int depth = below(3);
            return random.Below(2) == 0 ? std::pair(length, depth) : std::pair(depth, length);
        });
        CompareBlocks(checks, "blocks up to a page" + number, 3000, [&] {
            return std::pair(below(LuxelsPerPage), below(LuxelsPerPage));
        });
        // The large ones leave room that only small ones find.
        CompareBlocks(checks, "small and large blocks" + number, 20000, [&] {
            const int most = random.Below(8) == 0 ? 64 : 6;
            return std::pair(below(most), below(most));
        });
    }
}

void LargestSizes(Checks& checks) {
    constexpr int Largest = 33; // Along each axis of a surface with light.
    CompareBlocks(checks, "largest surfaces", 700, [&] { return std::pair(Largest, Largest); });
    // A block as wide as a page has no room, but one as high has.
    for (const int width : {1, LuxelsPerPage - 1, LuxelsPerPage, LuxelsPerPage + 1, 2048}) {
        for (const int height : {1, LuxelsPerPage - 1, LuxelsPerPage, LuxelsPerPage + 1, 2048}) {
            BuildWithoutMap();
            PlainPages pages;
            int different = 0;
            for (int block = 0; block < 2 * PageCount; ++block) {
                different += PlaceInEngine(width, height) != pages.Add(width, height);
                different += PlaceInEngine(1, 1) != pages.Add(1, 1);
            }
            checks.AtMost(std::to_string(width) + " x " + std::to_string(height) + ", blocks at another place",
                different, 0);
        }
    }
}

// How many surfaces of the loaded map do not lie where they should. Only the engine starts again with empty pages.
int WrongPlaces() {
    PlainPages pages;
    int wrong = 0;
    for (const PagePlace& place : PagePlaces()) {
        wrong += pages.Add(place.width, place.height) != place;
    }
    return wrong;
}

void CompareMap(Checks& checks, const std::string& name, const StoredMap& map) {
    for (const float smoothLight : {0.0f, 1.0f}) {
        Settings settings;
        settings.smoothLight = smoothLight;
        Start(true, true, settings, map);
        const std::string what = name + (smoothLight != 0.0f ? ", setting on" : ", setting off");
        checks.AtMost(what + ", surfaces at another place", WrongPlaces(), 0);
        const std::vector<PagePlace> first = PagePlaces();
        // Builds the light of the same map again.
        settings.gamma = 3.0f;
        Change(settings);
        checks.True(what + ", the same places after a rebuild", !first.empty() && PagePlaces() == first);
    }
}

// Surfaces with the sizes of a list, in luxels. All share the first bytes of the light.
StoredMap MapOf(const std::vector<std::pair<int, int>>& sizes) {
    constexpr float WallPlane = 200.0f;
    constexpr int MostLight = cse::smoothlight::MostLuxels * cse::smoothlight::ColorChannels;
    StoredMap map;
    map.planes = {{{1.0f, 0.0f, 0.0f}, WallPlane}};
    map.models = {{0, static_cast<int>(sizes.size())}};
    map.light.assign(MostLight, 100);
    std::map<std::pair<int, int>, std::vector<int>> cornersOf;
    for (const auto& size : sizes) {
        std::vector<int>& corners = cornersOf[size];
        if (corners.empty()) {
            const float right = static_cast<float>((size.first - 1) * LuxelSpacing);
            const float bottom = static_cast<float>((size.second - 1) * LuxelSpacing);
            for (const light_test::Point& corner : {light_test::Point{WallPlane, 0.0f, 0.0f}, {WallPlane, right, 0.0f},
                     {WallPlane, right, bottom}, {WallPlane, 0.0f, bottom}}) {
                corners.push_back(static_cast<int>(map.corners.size()));
                map.corners.push_back(corner);
            }
        }
        StoredSurface surface;
        surface.back = true;
        surface.projection[0][1] = 1.0f;
        surface.projection[1][2] = 1.0f;
        surface.corners = corners;
        surface.styles[0] = 0;
        surface.firstLight = 0;
        map.surfaces.push_back(surface);
    }
    return map;
}

// The game stops at the first surface without room.
void TooManySurfaces(Checks& checks) {
    static constexpr int Longest = 18;
    Random random(2);
    const std::pair<std::string, int> kinds[] = {{"largest surfaces", Longest}, {"surfaces of any size", 1}};
    for (const auto& [name, least] : kinds) {
        const auto length = [&random, shortest = least] { return shortest + random.Below(Longest - shortest + 1); };
        PlainPages pages;
        std::vector<std::pair<int, int>> sizes;
        do {
            const int width = length();
            sizes.push_back({width, length()});
        } while (pages.Add(sizes.back().first, sizes.back().second));
        const StoredMap tooMany = MapOf(sizes);
        sizes.pop_back();
        const StoredMap most = MapOf(sizes);
        CompareMap(checks, name + ", as many as fit", most);
        for (const float smoothLight : {0.0f, 1.0f}) {
            Settings settings;
            settings.smoothLight = smoothLight;
            std::string error;
            try {
                Start(true, true, settings, tooMany);
            } catch (const std::runtime_error& stopped) {
                error = stopped.what();
            }
            checks.True(name + ", one more: " + error, error == FullPages);
        }
        CompareMap(checks, name + ", as many as fit after that", most);
    }
}

void StockMaps(Checks& checks) {
    const light_test::InstalledMaps maps = light_test::FindStockMaps();
    for (const std::string& name : maps.names) {
        CompareMap(checks, name, light_test::ReadMap(maps.folder / (name + ".bsp")));
    }
}

} // namespace

int main(int argumentCount, char** arguments) {
    if (argumentCount > 1 && std::strcmp(arguments[1], "stock-maps") == 0
        && light_test::FindStockMaps().names.empty()) {
        return light_test::Skipped;
    }
    return smoke_test::RunCase(argumentCount, arguments, {
        {"any-size", AnySize},
        {"largest-sizes", LargestSizes},
        {"too-many-surfaces", TooManySurfaces},
        {"stock-maps", StockMaps},
    });
}
