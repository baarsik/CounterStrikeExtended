// What the lamps of the installed stock maps cost in many views, as a table. No view of a stock map may be so expensive
// that a lamp gives less light because of it.

#include "bloom_lamps.h"
#include "check.h"
#include "map_entities.h"
#include "stock_maps.h"
#include "walk_scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <mutex>
#include <string>
#include <vector>

namespace {

using cse::bloom::BloomLamps;
using cse::bloom::MapLamps;
using cse::bloom::Place;
using bloom_test::MapFile;

constexpr double kDegree = 3.14159265358979323846 / 180.0;
// Every place of a leaf would take minutes. These are spread over the whole map.
constexpr std::size_t kMostLeaves = 400;
constexpr std::size_t kMostLampsLookedAt = 200;

struct Shape {
    int width;
    int height;
};
constexpr std::array<Shape, 3> kShapes{{{1920, 1080}, {5120, 1440}, {1280, 1024}}};

struct Lamp {
    std::size_t surface = 0;
    bool isWorld = true;
    std::vector<Place> corners;
    Place middle{};
    Place normal{};
};

struct Worst {
    double work = 0.0;
    std::size_t lamps = 0;
    std::size_t dimmedViews = 0;
    std::size_t views = 0;
    Place eye{};
    double yaw = 0.0;
    double pitch = 0.0;
};

std::vector<Place> OriginsOfModels(const MapFile& map) {
    std::vector<Place> origins;
    cse::mapentities::EntityReader reader(map.entities);
    cse::mapentities::Entity entity;
    while (reader.Next(entity)) {
        const std::string model = cse::mapentities::ValueOf(entity, "model");
        if (model.size() < 2 || model[0] != '*') {
            continue;
        }
        const auto number = static_cast<std::size_t>(cse::mapentities::ReadNumber(model.substr(1)));
        double origin[3] = {};
        cse::mapentities::ReadNumbers(cse::mapentities::ValueOf(entity, "origin"), origin);
        origins.resize(std::max(origins.size(), number + 1));
        origins[number] = {static_cast<float>(origin[0]), static_cast<float>(origin[1]),
            static_cast<float>(origin[2])};
    }
    return origins;
}

std::vector<Lamp> LampsOf(const MapFile& map, const MapLamps& found) {
    const std::vector<Place> origins = OriginsOfModels(map);
    std::vector<Lamp> lamps;
    for (const cse::bloom::SurfaceLamp& surfaceLamp : found.surfaces) {
        const cse::bloom::MapSurface& surface = map.copy.surfaces[surfaceLamp.surface];
        const auto model = static_cast<std::size_t>(surface.model);
        const Place origin = model < origins.size() ? origins[model] : Place{};
        Lamp lamp;
        lamp.surface = surfaceLamp.surface;
        lamp.isWorld = surface.model == 0;
        lamp.normal = surface.normal;
        for (const std::size_t corner : surfaceLamp.corners) {
            Place place = map.copy.corners[surface.firstCorner + corner];
            for (std::size_t axis = 0; axis < place.size(); ++axis) {
                place[axis] += origin[axis];
                lamp.middle[axis] += place[axis] / static_cast<float>(surfaceLamp.corners.size());
            }
            lamp.corners.push_back(place);
        }
        lamps.push_back(lamp);
    }
    return lamps;
}

class Walk {
public:
    explicit Walk(const MapFile& file) : map(file), found(cse::bloom::FindLamps(file.copy)),
        lamps(LampsOf(file, found)) {
    }

    Worst Look() const {
        std::vector<Place> eyes;
        std::vector<Place> targets; // As many as eyes, for those that look at a lamp.
        const auto step = [](std::size_t count, std::size_t most) {
            return std::max<std::size_t>((count + most - 1) / most, 1);
        };
        const std::vector<bloom_test::MapSpace::Leaf>& leaves = map.space.leaves;
        for (std::size_t index = 0; index < lamps.size(); index += step(lamps.size(), kMostLampsLookedAt)) {
            for (const float away : {8.0f, 24.0f, 64.0f, 160.0f, 400.0f}) {
                Place eye = lamps[index].middle;
                for (std::size_t axis = 0; axis < eye.size(); ++axis) {
                    eye[axis] += lamps[index].normal[axis] * away;
                }
                if (leaves[map.space.LeafAt(eye)].isOpen) {
                    eyes.push_back(eye);
                    targets.push_back(lamps[index].middle);
                }
            }
        }
        for (std::size_t index = 0; index < leaves.size(); index += step(leaves.size(), kMostLeaves)) {
            if (leaves[index].isOpen) {
                eyes.push_back(leaves[index].middle);
            }
        }
        Worst worst;
        std::mutex guard;
        smoke_test::InParallel(static_cast<int>(eyes.size()), [&](int number) {
            const auto index = static_cast<std::size_t>(number);
            const Worst here = LookFrom(eyes[index], index < targets.size() ? &targets[index] : nullptr);
            const std::lock_guard<std::mutex> lock(guard);
            const std::size_t views = worst.views + here.views;
            const std::size_t dimmedViews = worst.dimmedViews + here.dimmedViews;
            worst = here.work > worst.work ? here : worst;
            worst.views = views;
            worst.dimmedViews = dimmedViews;
        });
        return worst;
    }

private:
    // Every lamp that the engine would list: those of the world that the compiler of the map takes for visible, hidden
    // ones among them, and all of entities.
    BloomLamps VisibleFrom(const Place& eye) const {
        std::vector<bool> isSeen(map.copy.surfaces.size());
        for (const std::size_t leaf : map.space.seenLeaves[map.space.LeafAt(eye)]) {
            for (const std::size_t surface : map.space.leaves[leaf].surfaces) {
                isSeen[surface] = true;
            }
        }
        BloomLamps list;
        for (const Lamp& lamp : lamps) {
            if (!lamp.isWorld || isSeen[lamp.surface]) {
                list.AddPolygon(lamp.corners.data(), lamp.corners.size());
            }
        }
        for (const cse::bloom::SpriteLamp& sprite : found.sprites) {
            list.AddDisc(sprite.place, cse::bloom::kSpriteLampRadius, {1.0f, 1.0f, 1.0f});
        }
        return list;
    }

    Worst LookFrom(const Place& eye, const Place* target) const {
        const BloomLamps list = VisibleFrom(eye);
        Worst worst;
        const auto look = [&](double yaw, double pitch, double tangent) {
            for (const Shape& shape : kShapes) {
                cse::render::EffectView view = bloom_test::LookFrom(eye, yaw, pitch, shape.width, shape.height);
                view.nearPlane = 4.0f;
                view.tanHalfHeight = static_cast<float>(tangent);
                view.tanHalfWidth = view.tanHalfHeight * static_cast<float>(shape.width) /
                    static_cast<float>(shape.height);
                cse::bloom::LampLights lights;
                const cse::bloom::LampTriangles triangles = cse::bloom::MakeLampTriangles(list, view,
                    cse::bloom::GridOf(view.viewport), lights);
                ++worst.views;
                worst.dimmedViews += triangles.areAllLit ? 0 : 1;
                if (triangles.work > worst.work) {
                    worst.work = triangles.work;
                    worst.lamps = list.lamps.size();
                    worst.eye = eye;
                    worst.yaw = yaw;
                    worst.pitch = pitch;
                }
            }
        };
        constexpr double kUsualTangent = 0.75;
        constexpr double kZoomedTangent = 0.27; // The first step of a sniper rifle.
        constexpr double kFarTangent = 0.066;   // The last one.
        if (target) {
            double way[3];
            for (std::size_t axis = 0; axis < eye.size(); ++axis) {
                way[axis] = static_cast<double>((*target)[axis]) - eye[axis];
            }
            const double yaw = std::atan2(way[1], way[0]) / kDegree;
            const double pitch = std::atan2(way[2], std::hypot(way[0], way[1])) / kDegree;
            for (const double tangent : {kUsualTangent, kZoomedTangent, kFarTangent}) {
                look(yaw, pitch, tangent);
            }
            return worst;
        }
        for (double yaw = 0.0; yaw < 360.0; yaw += 30.0) {
            for (const double pitch : {-45.0, 0.0, 45.0}) {
                look(yaw, pitch, kUsualTangent);
            }
            look(yaw, 0.0, kZoomedTangent);
        }
        return worst;
    }

    const MapFile& map;
    const MapLamps found;
    const std::vector<Lamp> lamps;
};

int Report() {
    smoke_test::Checks checks;
    std::vector<std::string> problems;
    std::size_t views = 0;
    std::printf("%-12s %7s %6s %6s  %s\n", "map", "views", "lamps", "work", "where the work is the largest");
    const std::size_t maps = bloom_test::ForEachStockMap([&](const bloom_test::StockMap& stock, const MapFile& file) {
        const Worst worst = Walk(file).Look();
        views += worst.views;
        std::printf("%-12s %7zu %6zu %6.3f  %.0f %.0f %.0f, yaw %.0f, pitch %.0f\n", stock.name, worst.views,
            worst.lamps, worst.work, worst.eye[0], worst.eye[1], worst.eye[2], worst.yaw, worst.pitch);
        std::fflush(stdout);
        if (worst.dimmedViews > 0 || worst.views == 0) {
            problems.push_back(std::string(stock.name) + " has " + std::to_string(worst.dimmedViews) +
                " views where a lamp gives less light");
        }
    });
    if (maps == 0) {
        return bloom_test::kSkipped;
    }
    for (const std::string& problem : problems) {
        checks.True(problem, false);
    }
    checks.True("every lamp in " + std::to_string(views) + " views of " + std::to_string(maps) + " maps",
        problems.empty());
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
