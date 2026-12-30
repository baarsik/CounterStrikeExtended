// How much smooth light changes the walls of the stock maps. The limits keep the game fair: do not widen them to make a
// change pass.

#include "check.h"
#include "map_pages.h"
#include "random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <string>
#include <vector>

namespace {

using namespace light_test;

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

void MeasureWholeSurface(const SurfaceLight& surface, const ColorPages& pages, MapResult& result) {
    constexpr int PlacesPerLuxel = 3; // Along each axis.
    for (int row = 0; row < (surface.grid.size[1] - 1) * PlacesPerLuxel; ++row) {
        for (int column = 0; column < (surface.grid.size[0] - 1) * PlacesPerLuxel; ++column) {
            const Place place = {(column + 0.5) / PlacesPerLuxel, (row + 0.5) / PlacesPerLuxel};
            if (Contains(surface.corners, place)) {
                result.today += pages.Off(place.s, place.t);
                for (int quality = 0; quality < Qualities; ++quality) {
                    result.now[quality] += pages.On(quality, place.s, place.t);
                }
                ++result.places;
            }
        }
    }
}

void MeasureBehindPlayer(const ColorPages& pages, Place start, Place size, MapResult& result) {
    double today = 0.0;
    std::array<double, Qualities> now = {};
    for (int row = 0; row < PlayerSamples; ++row) {
        for (int column = 0; column < PlayerSamples; ++column) {
            const double s = start.s + size.s * column / (PlayerSamples - 1);
            const double t = start.t + size.t * row / (PlayerSamples - 1);
            today += pages.Off(s, t);
            for (int quality = 0; quality < Qualities; ++quality) {
                now[quality] += pages.On(quality, s, t);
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

MapResult MeasureMap(const MapLight& light) {
    constexpr int SmallestWall = 6; // Luxels along each axis.
    constexpr int LuxelsPerPlayer = 12;
    MapResult result;
    smoke_test::Random random(1);
    const StoredModel& world = light.map.models.front();
    for (int number = world.firstSurface; number < world.firstSurface + world.surfaceCount; ++number) {
        const SurfaceLight& surface = light.surfaces[number];
        if (surface.page.empty()) {
            continue;
        }
        const int width = surface.grid.size[0];
        const int height = surface.grid.size[1];
        for (const ColorPages& pages : PagesOf(surface)) {
            MeasureWholeSurface(surface, pages, result);
            if (width < SmallestWall || height < SmallestWall) {
                continue;
            }
            for (int player = 0; player < width * height / LuxelsPerPlayer; ++player) {
                for (const Place size : PlayerSizes) {
                    const Place start = {random.Between(0.0, width - 1 - size.s),
                        random.Between(0.0, height - 1 - size.t)};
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

} // namespace

int main() {
    constexpr double Common = 0.99;
    const InstalledMaps maps = FindStockMaps();
    if (maps.names.empty()) {
        return Skipped;
    }
    std::vector<MapResult> results(maps.names.size());
    std::vector<MapLight> lights(maps.names.size());
    for (std::size_t index = 0; index < maps.names.size(); ++index) {
        try {
            lights[index] = LightMap(maps, maps.names[index]);
        } catch (const std::exception& error) {
            results[index].error = error.what();
        }
    }
    smoke_test::InParallel(static_cast<int>(maps.names.size()), [&](int index) {
        if (results[index].error.empty()) {
            results[index] = MeasureMap(lights[index]);
        }
    });

    smoke_test::Checks checks;
    for (std::size_t index = 0; index < maps.names.size(); ++index) {
        const MapResult& result = results[index];
        checks.True(maps.names[index] + " " + result.error, result.error.empty() && result.places > 0);
        for (int quality = 0; quality < Qualities; ++quality) {
            const std::string name = maps.names[index] + ", " + QualityNames[quality];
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
