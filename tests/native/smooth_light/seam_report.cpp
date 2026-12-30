// The light where two surfaces of a stock map meet in one plane. Their light can differ there already with smooth light
// off. This looks for places where smooth light makes the step larger, which shows as a thin line.

#include "check.h"
#include "engine_view.h"
#include "map_pages.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <exception>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace light_test;
using cse::smoothlight::ColorChannels;
using cse::smoothlight::Luxel;

using Vector = std::array<double, 3>;

constexpr double SampleSpacing = 2.0;  // Units along an edge.
constexpr double LargestGrowth = 2.0;  // Levels.
constexpr double SamePlace = 0.1;      // Units.

// Why a step can grow all the same.
enum Cause {
    // Both know the same light around the place. Then no step can grow.
    None,
    // The luxels of the two surfaces lie at different places, mostly because their textures differ.
    OtherGrid,
    // The map file holds different light for one place, because the place lies outside one of the surfaces and the map
    // compiler moved it.
    OtherLight,
    // One of the two continues its light in a straight line, because no surface has the next luxel, or only one whose
    // light is another at the edge, such as a lamp.
    UnknownLuxel,
    Causes
};
constexpr const char* CauseNames[] = {"for no reason", "between different grids", "with different stored light",
    "where a luxel is unknown"};

// Units of edge at which a step grows too much, in the worse of the two qualities, for each cause in the order above.
// The measured values are rounded up to tens and have ten more for the rounding of other processors. Do not raise them
// to make a change pass.
struct MapLimits {
    const char* map;
    int units[Causes];
};
constexpr MapLimits Limits[] = {
    {"as_oilrig", {0, 610, 680, 0}},
    {"cs_747", {0, 1700, 1560, 0}},
    {"cs_assault", {0, 120, 220, 30}},
    {"cs_backalley", {0, 200, 470, 20}},
    {"cs_estate", {0, 280, 380, 50}},
    {"cs_havana", {0, 2340, 2810, 80}},
    {"cs_italy", {0, 550, 1760, 0}},
    {"cs_militia", {0, 1020, 4190, 30}},
    {"cs_office", {0, 110, 560, 0}},
    {"cs_siege", {0, 80, 1030, 0}},
    {"de_airstrip", {0, 2370, 4760, 20}},
    {"de_aztec", {0, 3780, 960, 30}},
    {"de_cbble", {0, 1170, 1960, 30}},
    {"de_chateau", {0, 3030, 3480, 0}},
    {"de_dust", {0, 140, 630, 170}},
    {"de_dust2", {0, 40, 800, 120}},
    {"de_inferno", {0, 3690, 2470, 0}},
    {"de_nuke", {0, 400, 2290, 30}},
    {"de_piranesi", {0, 360, 1690, 20}},
    {"de_prodigy", {0, 340, 730, 0}},
    {"de_storm", {0, 540, 650, 0}},
    {"de_survivor", {0, 310, 2260, 0}},
    {"de_torn", {0, 2060, 2030, 40}},
    {"de_train", {0, 5140, 850, 30}},
    {"de_vertigo", {0, 190, 1110, 80}},
};

// For finding the surfaces beside each other, on one processor. Many times what it takes on a busy one, so that only a
// search that compares far too many surfaces takes longer.
constexpr double MostMilliseconds = 100.0;
constexpr std::size_t MostBytes = 2 * 1024 * 1024;

double Dot(const Vector& first, const Vector& second) {
    return first[0] * second[0] + first[1] * second[1] + first[2] * second[2];
}

Vector Along(const Vector& start, const Vector& direction, double distance) {
    return {start[0] + direction[0] * distance, start[1] + direction[1] * distance,
        start[2] + direction[2] * distance};
}

Vector Between(const Vector& start, const Vector& end) {
    return Along(end, start, -1.0);
}

Vector Cross(const Vector& first, const Vector& second) {
    return {first[1] * second[2] - first[2] * second[1], first[2] * second[0] - first[0] * second[2],
        first[0] * second[1] - first[1] * second[0]};
}

// A part of an edge that two surfaces share.
struct Seam {
    int first;
    int second;
    Vector start;
    Vector direction;
    double length;
};

std::vector<Vector> CornersOf(const StoredMap& map, int surface) {
    std::vector<Vector> corners;
    for (const int corner : map.surfaces[surface].corners) {
        const Point& point = map.corners[corner];
        corners.push_back({point[0], point[1], point[2]});
    }
    return corners;
}

struct Box {
    explicit Box(const std::vector<Vector>& corners) : least(corners.front()), most(corners.front()) {
        for (const Vector& corner : corners) {
            for (int axis = 0; axis < 3; ++axis) {
                least[axis] = std::min(least[axis], corner[axis]);
                most[axis] = std::max(most[axis], corner[axis]);
            }
        }
    }

    bool Touches(const Box& other) const {
        for (int axis = 0; axis < 3; ++axis) {
            if (least[axis] > other.most[axis] + SamePlace || other.least[axis] > most[axis] + SamePlace) {
                return false;
            }
        }
        return true;
    }

    Vector least;
    Vector most;
};

// Two surfaces that meet go along their shared edge in opposite directions.
void AddSeams(const StoredMap& map, int first, int second, std::vector<Seam>& seams) {
    const std::vector<Vector> corners = CornersOf(map, first);
    const std::vector<Vector> others = CornersOf(map, second);
    for (std::size_t side = 0; side < corners.size(); ++side) {
        const Vector& start = corners[side];
        const Vector whole = Between(start, corners[(side + 1) % corners.size()]);
        const double length = std::sqrt(Dot(whole, whole));
        if (length < SamePlace) {
            continue;
        }
        const Vector direction = {whole[0] / length, whole[1] / length, whole[2] / length};
        const auto isOnLine = [&](const Vector& corner) {
            const Vector away = Cross(Between(start, corner), direction);
            return Dot(away, away) < SamePlace * SamePlace;
        };
        for (std::size_t otherSide = 0; otherSide < others.size(); ++otherSide) {
            const Vector& otherStart = others[otherSide];
            const Vector& otherEnd = others[(otherSide + 1) % others.size()];
            if (!isOnLine(otherStart) || !isOnLine(otherEnd)) {
                continue;
            }
            const double from = std::max(0.0, Dot(Between(start, otherEnd), direction));
            const double to = std::min(length, Dot(Between(start, otherStart), direction));
            if (to - from > SamePlace) {
                seams.push_back({first, second, Along(start, direction, from), direction, to - from});
            }
        }
    }
}

std::vector<Seam> FindSeams(const MapLight& light) {
    constexpr double NormalSteps = 2000.0; // For each unit.
    constexpr double DistanceSteps = 8.0;
    // Surfaces of one model that lie in one plane and show the same side.
    std::map<std::array<long, 5>, std::vector<int>> planes;
    for (std::size_t model = 0; model < light.map.models.size(); ++model) {
        const StoredModel& range = light.map.models[model];
        for (int number = range.firstSurface; number < range.firstSurface + range.surfaceCount; ++number) {
            if (light.surfaces[number].page.empty()) {
                continue;
            }
            const StoredSurface& surface = light.map.surfaces[number];
            const StoredPlane& plane = light.map.planes[surface.plane];
            const double side = surface.back ? -1.0 : 1.0;
            const auto rounded = [side](double value, double steps) { return std::lround(side * value * steps); };
            planes[{static_cast<long>(model), rounded(plane.normal[0], NormalSteps),
                       rounded(plane.normal[1], NormalSteps), rounded(plane.normal[2], NormalSteps),
                       rounded(plane.distance, DistanceSteps)}].push_back(number);
        }
    }
    std::vector<Seam> seams;
    for (const auto& [plane, surfaces] : planes) {
        std::vector<Box> boxes;
        for (const int surface : surfaces) {
            boxes.emplace_back(CornersOf(light.map, surface));
        }
        for (std::size_t first = 0; first < surfaces.size(); ++first) {
            for (std::size_t second = first + 1; second < surfaces.size(); ++second) {
                if (boxes[first].Touches(boxes[second])) {
                    AddSeams(light.map, surfaces[first], surfaces[second], seams);
                }
            }
        }
    }
    return seams;
}

// Where the luxels of one surface lie on the grid of another one in the same plane.
class GridChange {
public:
    GridChange(const MapLight& light, int from, int to) {
        constexpr double LuxelSpacing = 16.0;
        const StoredSurface& surface = light.map.surfaces[from];
        const StoredSurface& other = light.map.surfaces[to];
        const StoredPlane& plane = light.map.planes[surface.plane];
        const LuxelGrid& grid = light.surfaces[from].grid;
        const auto rowOf = [&](int axis) {
            const float* values = surface.projection[axis];
            return Vector{values[0] / LuxelSpacing, values[1] / LuxelSpacing, values[2] / LuxelSpacing};
        };
        const Vector rows[] = {rowOf(0), rowOf(1), {plane.normal[0], plane.normal[1], plane.normal[2]}};
        const Vector columns[] = {Cross(rows[1], rows[2]), Cross(rows[2], rows[0]), Cross(rows[0], rows[1])};
        const double scale = 1.0 / Dot(rows[0], columns[0]);
        const auto placeOf = [&](int x, int y) {
            const double values[] = {x + grid.first[0] - surface.projection[0][3] / LuxelSpacing,
                y + grid.first[1] - surface.projection[1][3] / LuxelSpacing, plane.distance};
            Vector point = {};
            for (int axis = 0; axis < 3; ++axis) {
                point = Along(point, columns[axis], values[axis] * scale);
            }
            return PlaceOf(other, light.surfaces[to].grid, point);
        };
        origin = placeOf(0, 0);
        const Place right = placeOf(1, 0);
        const Place down = placeOf(0, 1);
        column = {right.s - origin.s, right.t - origin.t};
        row = {down.s - origin.s, down.t - origin.t};
        const auto isWhole = [](double value) {
            constexpr double Room = 0.05; // Luxels.
            return std::abs(value - std::round(value)) < Room;
        };
        const Place farthest = Map(grid.size[0], grid.size[1]);
        const bool turnsByQuarters = std::abs(std::abs(column.s) + std::abs(column.t) - 1.0) < 0.01
            && std::abs(std::abs(row.s) + std::abs(row.t) - 1.0) < 0.01;
        isSame = turnsByQuarters && isWhole(column.s) && isWhole(row.s) && isWhole(origin.s)
            && isWhole(origin.t) && isWhole(farthest.s) && isWhole(farthest.t);
    }

    bool IsSame() const {
        return isSame;
    }

    Place Map(int x, int y) const {
        return {origin.s + x * column.s + y * row.s, origin.t + x * column.t + y * row.t};
    }

private:
    Place origin;
    Place column;
    Place row;
    bool isSame;
};

const Luxel& LightAt(const SurfaceLight& surface, int x, int y) {
    return surface.around[static_cast<std::size_t>(y + 1) * (surface.grid.size[0] + 2) + x + 1];
}

// Compares the luxels that a smooth picture reads at a place.
Cause FindCause(const SurfaceLight& surface, const SurfaceLight& other, const GridChange& change, Place place) {
    if (!change.IsSame()) {
        return OtherGrid;
    }
    constexpr double Reach = 1.5 - 1e-3; // Luxels. Farther ones have no part in the light.
    bool isUnknown = false;
    for (int y = static_cast<int>(std::ceil(place.t - Reach)); y <= place.t + Reach; ++y) {
        for (int x = static_cast<int>(std::ceil(place.s - Reach)); x <= place.s + Reach; ++x) {
            const Place there = change.Map(x, y);
            const int otherX = static_cast<int>(std::lround(there.s));
            const int otherY = static_cast<int>(std::lround(there.t));
            const auto has = [](const SurfaceLight& owner, int column, int row) {
                return column >= -1 && column <= owner.grid.size[0] && row >= -1 && row <= owner.grid.size[1]
                    && LightAt(owner, column, row).color[0] != cse::smoothlight::UnknownLight;
            };
            if (!has(surface, x, y) || !has(other, otherX, otherY)) {
                isUnknown = true;
                continue;
            }
            const Luxel& first = LightAt(surface, x, y);
            const Luxel& second = LightAt(other, otherX, otherY);
            if (!std::equal(std::begin(first.color), std::end(first.color), std::begin(second.color))) {
                return OtherLight;
            }
        }
    }
    return isUnknown ? UnknownLuxel : None;
}

struct SeamResult {
    std::string error;
    double units = 0.0; // Of edge.
    double off = 0.0;   // Sum of the steps with the setting off.
    std::array<double, Qualities> on = {};
    double grown[Qualities][Causes] = {};
    double worst[Causes] = {}; // Growth in levels.
    Vector worstPlace[Causes] = {};
};

void MeasureSeam(const MapLight& light, const Seam& seam, SeamResult& result) {
    const SurfaceLight& first = light.surfaces[seam.first];
    const SurfaceLight& second = light.surfaces[seam.second];
    const auto firstPages = PagesOf(first);
    const auto secondPages = PagesOf(second);
    const GridChange change(light, seam.first, seam.second);
    const auto placeOn = [&](int number, const Vector& point) {
        const LuxelGrid& grid = light.surfaces[number].grid;
        const Place place = PlaceOf(light.map.surfaces[number], grid, point);
        return Place{std::clamp(place.s, 0.0, grid.size[0] - 1.0), std::clamp(place.t, 0.0, grid.size[1] - 1.0)};
    };
    const int samples = std::max(1, static_cast<int>(std::ceil(seam.length / SampleSpacing)));
    const double units = seam.length / samples;
    for (int sample = 0; sample < samples; ++sample) {
        const Vector point = Along(seam.start, seam.direction, (sample + 0.5) * units);
        const Place here = placeOn(seam.first, point);
        const Place there = placeOn(seam.second, point);
        double off = 0.0;
        std::array<double, Qualities> on = {};
        for (int channel = 0; channel < ColorChannels; ++channel) {
            off = std::max(off, std::abs(firstPages[channel].Off(here.s, here.t)
                - secondPages[channel].Off(there.s, there.t)));
            for (int quality = 0; quality < Qualities; ++quality) {
                on[quality] = std::max(on[quality], std::abs(firstPages[channel].On(quality, here.s, here.t)
                    - secondPages[channel].On(quality, there.s, there.t)));
            }
        }
        result.units += units;
        result.off += off * units;
        for (int quality = 0; quality < Qualities; ++quality) {
            result.on[quality] += on[quality] * units;
            const double growth = on[quality] - off;
            if (growth > LargestGrowth) {
                const Cause cause = FindCause(first, second, change, here);
                result.grown[quality][cause] += units;
                if (growth > result.worst[cause]) {
                    result.worst[cause] = growth;
                    result.worstPlace[cause] = point;
                }
            }
        }
    }
}

// The page writer gets exactly the luxels that the tests find for a surface.
int DifferentPages(const MapLight& light) {
    using cse::smoothlight::TexelsPerLuxel;
    int different = 0;
    for (const SurfaceLight& surface : light.surfaces) {
        if (surface.page.empty()) {
            continue;
        }
        std::vector<std::uint32_t> expected(surface.page.size());
        cse::smoothlight::WriteBlock(surface.around.data(), surface.grid.size[0], surface.grid.size[1],
            cse::smoothlight::PageFormat::RGB10A2, expected.data(), surface.grid.size[0] * TexelsPerLuxel);
        different += expected != surface.page;
    }
    return different;
}

void CheckSeams(smoke_test::Checks& checks, const std::string& map, const SeamResult& result) {
    checks.True(map + " " + result.error, result.error.empty() && result.units > 0.0);
    std::printf("     %s: %.0f units of edge, average step %.3f levels off, %.3f Low, %.3f High\n", map.c_str(),
        result.units, result.off / result.units, result.on[Low] / result.units, result.on[High] / result.units);
    const auto limits = std::find_if(std::begin(Limits), std::end(Limits),
        [&](const MapLimits& candidate) { return map == candidate.map; });
    for (int cause = 0; cause < Causes; ++cause) {
        const double units = std::max(result.grown[Low][cause], result.grown[High][cause]);
        const Vector& place = result.worstPlace[cause];
        if (units > 0.0) {
            std::printf("     worst growth %.1f levels at %.0f %.0f %.0f\n", result.worst[cause], place[0], place[1],
                place[2]);
        }
        checks.AtMost(map + ", units of edge with a larger step " + CauseNames[cause], units, limits->units[cause]);
    }
}

void CheckCost(smoke_test::Checks& checks, const std::string& map, const view_test::BorderCost& cost) {
#if defined(__SANITIZE_ADDRESS__)
    constexpr bool IsTimed = false;
#elif defined(__has_feature)
    constexpr bool IsTimed = !__has_feature(address_sanitizer);
#else
    constexpr bool IsTimed = true;
#endif
    checks.InRange(map + ", bytes for the surfaces beside each other", static_cast<double>(cost.bytes), 1,
        static_cast<double>(MostBytes));
    if (IsTimed) {
        checks.AtMost(map + ", milliseconds for finding them", cost.milliseconds, MostMilliseconds);
    }
}

} // namespace

int main() {
    const InstalledMaps maps = FindStockMaps();
    if (maps.names.empty()) {
        return Skipped;
    }
    smoke_test::Checks checks;
    std::vector<MapLight> lights(maps.names.size());
    std::vector<SeamResult> results(maps.names.size());
    for (std::size_t index = 0; index < maps.names.size(); ++index) {
        try {
            lights[index] = LightMap(maps, maps.names[index]);
            CheckCost(checks, maps.names[index], view_test::MeasureBorders());
            checks.AtMost(maps.names[index] + ", surfaces with another page than expected",
                DifferentPages(lights[index]), 0);
        } catch (const std::exception& error) {
            results[index].error = error.what();
        }
    }
    smoke_test::InParallel(static_cast<int>(maps.names.size()), [&](int index) {
        for (const Seam& seam : FindSeams(lights[index])) {
            MeasureSeam(lights[index], seam, results[index]);
        }
    });
    double total[Qualities][Causes] = {};
    double units = 0.0;
    double off = 0.0;
    std::array<double, Qualities> on = {};
    for (std::size_t index = 0; index < maps.names.size(); ++index) {
        CheckSeams(checks, maps.names[index], results[index]);
        units += results[index].units;
        off += results[index].off;
        for (int quality = 0; quality < Qualities; ++quality) {
            on[quality] += results[index].on[quality];
            for (int cause = 0; cause < Causes; ++cause) {
                total[quality][cause] += results[index].grown[quality][cause];
            }
        }
    }
    for (int quality = 0; quality < Qualities; ++quality) {
        for (int cause = 0; cause < Causes; ++cause) {
            std::printf("All maps, %s, units of edge with a larger step %s: %.0f\n", QualityNames[quality],
                CauseNames[cause], total[quality][cause]);
        }
        // Most steps become smaller. Only de_train alone has larger ones on average.
        checks.AtMost(std::string("All maps, average step with ") + QualityNames[quality], on[quality] / units,
            off / units);
    }
    return checks.Failed() ? 1 : 0;
}
