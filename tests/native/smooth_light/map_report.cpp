// How much smooth light changes the walls of the stock maps. The limits keep the game fair: do not widen them to make a
// change pass.

#include "check.h"
#include "map_light.h"
#include "random.h"
#include "reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

namespace {

using namespace light_test;
using cse::smoothlight::ColorChannels;
using cse::smoothlight::Luxel;
using cse::smoothlight::PageFormat;
using cse::smoothlight::TexelsPerLuxel;

constexpr int Skipped = 77; // CTest reports this exit code as a skipped test.
constexpr double Levels = 255.0;
constexpr const char* StockMaps[] = {"as_oilrig", "cs_747", "cs_assault", "cs_backalley", "cs_estate", "cs_havana",
    "cs_italy", "cs_militia", "cs_office", "cs_siege", "de_airstrip", "de_aztec", "de_cbble", "de_chateau", "de_dust",
    "de_dust2", "de_inferno", "de_nuke", "de_piranesi", "de_prodigy", "de_storm", "de_survivor", "de_torn",
    "de_train", "de_vertigo"};

// The part of a wall that a standing player covers, 32 x 72 units. A texture can lie on the wall either way.
constexpr Place PlayerSizes[] = {{2.0, 4.5}, {4.5, 2.0}};
constexpr int PlayerSamples = 7; // Along each axis.
constexpr double DarkLevel = 32.0;

// Limits in levels.
constexpr double MapAverage = 0.25;
constexpr double PlayerCommon = 5.0; // For 99 % of the places.
constexpr double PlayerWorst = 18.0;
constexpr double DarkAverage = 0.6;
// Only brighter: a player stands out more there.
constexpr double DarkCommon = 4.0;
constexpr double DarkWorst = 12.0;

enum Quality { Low, High, Qualities };
constexpr const char* QualityNames[] = {"Low", "High"};

struct MapResult {
    std::string error;
    double today = 0.0; // Sum of the light at all places on the map's walls.
    std::array<double, Qualities> now = {};
    std::size_t places = 0;
    // Behind a player, now less today.
    std::array<std::vector<double>, Qualities> player;
    std::array<std::vector<double>, Qualities> dark;
};

// The corners of a surface go around it in one direction and it has no dents.
bool Contains(const std::vector<Place>& corners, Place place) {
    bool left = false;
    bool right = false;
    for (std::size_t index = 0; index < corners.size(); ++index) {
        const Place& start = corners[index];
        const Place& end = corners[(index + 1) % corners.size()];
        const double side = (end.s - start.s) * (place.t - start.t) - (end.t - start.t) * (place.s - start.s);
        left |= side > 0.0;
        right |= side < 0.0;
    }
    return !(left && right);
}

struct Pages {
    Image today;
    Image smooth;

    double Now(int quality, double s, double t) const {
        return Levels * (quality == High ? ReadHigh(smooth, s, t) : ReadLow(smooth, s, t));
    }
};

std::array<Pages, ColorChannels> MakePages(const LitSurface& surface) {
    std::vector<Luxel> luxels;
    for (const Color& color : surface.light) {
        const auto value = [](int stored) { return static_cast<std::uint16_t>(LightValue(stored)); };
        luxels.push_back({{value(color.red), value(color.green), value(color.blue)}});
    }
    const int stride = surface.width * TexelsPerLuxel;
    std::vector<std::uint32_t> texels(static_cast<std::size_t>(stride) * surface.height * TexelsPerLuxel);
    cse::smoothlight::WriteBlock(luxels.data(), surface.width, surface.height, PageFormat::RGB10A2, texels.data(),
        stride);
    std::array<Pages, ColorChannels> pages;
    for (int channel = 0; channel < ColorChannels; ++channel) {
        pages[channel].today = {surface.width, surface.height, {}};
        for (const Luxel& luxel : luxels) {
            pages[channel].today.values.push_back(luxel.color[channel] >> 2);
        }
        pages[channel].smooth = ReadPage(texels.data(), stride, stride, surface.height * TexelsPerLuxel,
            PageFormat::RGB10A2, channel);
    }
    return pages;
}

void MeasureWholeSurface(const LitSurface& surface, const Pages& pages, MapResult& result) {
    constexpr int PlacesPerLuxel = 3; // Along each axis.
    for (int row = 0; row < (surface.height - 1) * PlacesPerLuxel; ++row) {
        for (int column = 0; column < (surface.width - 1) * PlacesPerLuxel; ++column) {
            const Place place = {(column + 0.5) / PlacesPerLuxel, (row + 0.5) / PlacesPerLuxel};
            if (Contains(surface.corners, place)) {
                result.today += ReadStraight(pages.today, place.s, place.t);
                for (int quality = 0; quality < Qualities; ++quality) {
                    result.now[quality] += pages.Now(quality, place.s, place.t);
                }
                ++result.places;
            }
        }
    }
}

void MeasureBehindPlayer(const Pages& pages, Place start, Place size, MapResult& result) {
    double today = 0.0;
    std::array<double, Qualities> now = {};
    for (int row = 0; row < PlayerSamples; ++row) {
        for (int column = 0; column < PlayerSamples; ++column) {
            const double s = start.s + size.s * column / (PlayerSamples - 1);
            const double t = start.t + size.t * row / (PlayerSamples - 1);
            today += ReadStraight(pages.today, s, t);
            for (int quality = 0; quality < Qualities; ++quality) {
                now[quality] += pages.Now(quality, s, t);
            }
        }
    }
    constexpr int Samples = PlayerSamples * PlayerSamples;
    for (int quality = 0; quality < Qualities; ++quality) {
        const double change = (now[quality] - today) / Samples;
        result.player[quality].push_back(change);
        if (today / Samples < DarkLevel) {
            result.dark[quality].push_back(change);
        }
    }
}

MapResult MeasureMap(const std::filesystem::path& path) {
    constexpr int SmallestWall = 6; // Luxels along each axis.
    constexpr int LuxelsPerPlayer = 12;
    MapResult result;
    smoke_test::Random random(1);
    for (const LitSurface& surface : ReadLitSurfaces(path)) {
        for (const Pages& pages : MakePages(surface)) {
            MeasureWholeSurface(surface, pages, result);
            if (surface.width < SmallestWall || surface.height < SmallestWall) {
                continue;
            }
            for (int player = 0; player < surface.width * surface.height / LuxelsPerPlayer; ++player) {
                for (const Place size : PlayerSizes) {
                    const Place start = {random.Between(0.0, surface.width - 1 - size.s),
                        random.Between(0.0, surface.height - 1 - size.t)};
                    MeasureBehindPlayer(pages, start, size, result);
                }
            }
        }
    }
    return result;
}

// The value that the given share of all values does not exceed.
double Share(std::vector<double> values, double share) {
    if (values.empty()) {
        return 0.0;
    }
    const auto place = values.begin() + static_cast<std::ptrdiff_t>(share * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), place, values.end());
    return *place;
}

double Average(const std::vector<double>& values) {
    double sum = 0.0;
    for (const double value : values) {
        sum += value;
    }
    return values.empty() ? 0.0 : sum / static_cast<double>(values.size());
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

} // namespace

int main() {
    constexpr double Common = 0.99;
    const std::filesystem::path folder = MapFolder();
    std::vector<std::string> maps;
    for (const char* name : StockMaps) {
        std::error_code error;
        if (std::filesystem::is_regular_file(folder / (std::string(name) + ".bsp"), error)) {
            maps.push_back(name);
        }
    }
    if (maps.empty()) {
        std::printf("Skipped: no stock maps in %s. Set CSE_LIGHT_MAPS to the folder that has them.\n",
            folder.string().c_str());
        return Skipped;
    }
    std::printf("%zu of %zu stock maps in %s\n", maps.size(), std::size(StockMaps), folder.string().c_str());

    SetGamma(NormalGamma);
    std::vector<MapResult> results(maps.size());
    smoke_test::InParallel(static_cast<int>(maps.size()), [&](int index) {
        try {
            results[index] = MeasureMap(folder / (maps[index] + ".bsp"));
        } catch (const std::exception& error) {
            results[index].error = error.what();
        }
    });

    smoke_test::Checks checks;
    for (std::size_t index = 0; index < maps.size(); ++index) {
        const MapResult& result = results[index];
        checks.True(maps[index] + " " + result.error, result.error.empty() && result.places > 0);
        for (int quality = 0; quality < Qualities; ++quality) {
            const std::string name = maps[index] + ", " + QualityNames[quality];
            const double places = static_cast<double>(std::max<std::size_t>(result.places, 1));
            const double change = (result.now[quality] - result.today) / places;
            checks.InRange(name + ", average of the map", change, -MapAverage, MapAverage);
            std::vector<double> changes = result.player[quality];
            for (double& value : changes) {
                value = std::abs(value);
            }
            checks.AtMost(name + ", behind a player, 99 %", Share(changes, Common), PlayerCommon);
            checks.AtMost(name + ", behind a player, worst", Share(changes, 1.0), PlayerWorst);
            const std::vector<double>& dark = result.dark[quality];
            checks.InRange(name + ", dark wall behind a player, average", Average(dark), -DarkAverage, DarkAverage);
            checks.AtMost(name + ", dark wall behind a player, 99 %", Share(dark, Common), DarkCommon);
            checks.AtMost(name + ", dark wall behind a player, worst", Share(dark, 1.0), DarkWorst);
        }
    }
    return checks.Failed() ? 1 : 0;
}
