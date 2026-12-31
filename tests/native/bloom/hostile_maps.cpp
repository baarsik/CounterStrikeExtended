#include "hostile_maps.h"
#include "bloom_map.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <utility>

namespace bloom_test {
namespace {

using Vector = std::array<double, 3>;

constexpr double kPi = 3.14159265358979323846;
constexpr double kClosest = 16.0; // Units from the eye of a player to what he touches with his side.

Vector operator+(const Vector& a, const Vector& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

Vector operator-(const Vector& a, const Vector& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Vector operator*(const Vector& a, double scale) {
    return {a[0] * scale, a[1] * scale, a[2] * scale};
}

double Dot(const Vector& a, const Vector& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vector Cross(const Vector& a, const Vector& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vector UnitOf(const Vector& a) {
    return a * (1.0 / std::sqrt(Dot(a, a)));
}

Vector VectorOf(const Place& place) {
    return {place[0], place[1], place[2]};
}

Vector VectorOf(const float* place) {
    return {place[0], place[1], place[2]};
}

Place PlaceOf(const Vector& vector) {
    return {static_cast<float>(vector[0]), static_cast<float>(vector[1]), static_cast<float>(vector[2])};
}

std::vector<Place> RoundPolygon(const Vector& middle, const Vector& direction, double across, double along,
    std::size_t corners, double turn) {
    const Vector normal = UnitOf(direction);
    const Vector right = UnitOf(Cross(std::fabs(normal[2]) > 0.9 ? Vector{1, 0, 0} : Vector{0, 0, 1}, normal));
    const Vector up = Cross(normal, right);
    std::vector<Place> places;
    for (std::size_t corner = 0; corner < corners; ++corner) {
        const double angle = turn + 2 * kPi * (static_cast<double>(corner) + 0.5) / static_cast<double>(corners);
        places.push_back(PlaceOf(middle + right * (across * std::sin(angle)) + up * (along * std::cos(angle))));
    }
    return places;
}

// Of a polygon with its bright side to the front, not of length 1.
Vector NormalOf(const std::vector<Place>& corners) {
    Vector normal{};
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        normal = normal + Cross(VectorOf(corners[(corner + 1) % corners.size()]), VectorOf(corners[corner]));
    }
    return normal;
}

// How far along the way from the eye the polygon is hit, or infinity.
double HitAlong(const std::vector<Place>& corners, const Vector& eye, const Vector& way) {
    const Vector normal = NormalOf(corners);
    const double facing = Dot(normal, way);
    const double share = facing != 0 ? Dot(normal, VectorOf(corners[0]) - eye) / facing : -1;
    if (share <= 0) {
        return std::numeric_limits<double>::infinity();
    }
    const Vector hit = eye + way * share;
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const Vector here = VectorOf(corners[corner]);
        const Vector next = VectorOf(corners[(corner + 1) % corners.size()]);
        if (Dot(Cross(next - here, hit - here), normal) > 0) {
            return std::numeric_limits<double>::infinity();
        }
    }
    return share;
}

double DistanceBetween(const std::vector<Place>& corners, const Vector& eye) {
    const Vector normal = UnitOf(NormalOf(corners));
    const double away = Dot(normal, eye - VectorOf(corners[0]));
    // Straight to the polygon, if that meets it.
    if (std::isfinite(HitAlong(corners, eye, normal * -away))) {
        return std::fabs(away);
    }
    double nearest = std::numeric_limits<double>::infinity();
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const Vector here = VectorOf(corners[corner]);
        const Vector edge = VectorOf(corners[(corner + 1) % corners.size()]) - here;
        const double share = std::clamp(Dot(eye - here, edge) / Dot(edge, edge), 0.0, 1.0);
        const Vector way = here + edge * share - eye;
        nearest = std::min(nearest, std::sqrt(Dot(way, way)));
    }
    return nearest;
}

// The same numbers with every compiler.
class Random {
public:
    explicit Random(unsigned seed) : numbers_(seed) {
    }

    double Between(double least, double most) {
        constexpr double kNumbers = 4294967296.0;
        return least + (most - least) * (static_cast<double>(numbers_()) / kNumbers);
    }
    // As many small ones as large ones.
    double Scale(double least, double most) {
        return least * std::pow(most / least, Between(0, 1));
    }

private:
    std::mt19937 numbers_;
};

// The map file that the engine would read.
class MapWithLamps {
public:
    MapWithLamps() {
        cse::bloom::MapTexture texture;
        texture.name = "~lamp";
        texture.look = {255.0f, {255.0f, 255.0f, 255.0f}, 255.0f};
        map_.textures.push_back(texture);
    }

    void Add(const std::vector<Place>& corners) {
        cse::bloom::MapSurface surface;
        surface.texture = 0;
        surface.firstCorner = map_.corners.size();
        surface.corners = corners.size();
        surface.normal = PlaceOf(UnitOf(NormalOf(corners)));
        surface.light = {true, 255.0f, 255.0f};
        map_.corners.insert(map_.corners.end(), corners.begin(), corners.end());
        map_.surfaces.push_back(surface);
    }

    LampSet Load() const {
        LampSet lamps;
        for (const cse::bloom::SurfaceLamp& lamp : cse::bloom::FindLamps(map_).surfaces) {
            std::vector<Place> corners;
            for (const std::size_t corner : lamp.corners) {
                corners.push_back(map_.corners[map_.surfaces[lamp.surface].firstCorner + corner]);
            }
            lamps.Add(corners);
        }
        return lamps;
    }

private:
    cse::bloom::MapCopy map_;
};

double AreaOf(const std::vector<std::array<double, 3>>& polygon) {
    double sum = 0;
    for (std::size_t corner = 0; corner < polygon.size(); ++corner) {
        const auto& a = polygon[corner];
        const auto& b = polygon[(corner + 1) % polygon.size()];
        sum += a[0] * b[1] - a[1] * b[0];
    }
    return std::fabs(sum) / 2;
}

} // namespace

void LampSet::Add(const std::vector<Place>& corners) {
    all_.AddLatePolygon(corners.data(), corners.size(), {static_cast<float>(all_.lamps.size()), 0, 0});
}

void LampSet::AddRound(const Place& middle, const Place& direction, float radius, std::size_t corners) {
    Add(RoundPolygon(VectorOf(middle), VectorOf(direction), radius, radius, corners, 0));
}

std::vector<Place> LampSet::CornersOf(std::size_t lamp) const {
    const auto first = all_.corners.begin() + static_cast<std::ptrdiff_t>(all_.lamps[lamp].firstCorner);
    return {first, first + static_cast<std::ptrdiff_t>(all_.lamps[lamp].corners)};
}

double LampSet::LightAlone(std::size_t lamp, const EffectView& view) const {
    LampSet alone;
    alone.Add(CornersOf(lamp));
    LampLights lights;
    return DrawLamps(alone, view, lights).lights[0];
}

bool LampSet::IsHidden(std::size_t lamp, const EffectView& view) const {
    constexpr double kBefore = 0.9999;
    const std::vector<Place> corners = CornersOf(lamp);
    const Vector eye = VectorOf(view.eye);
    Vector middle{};
    for (const Place& corner : corners) {
        middle = middle + VectorOf(corner) * (1.0 / static_cast<double>(corners.size()));
    }
    for (const Place& corner : corners) {
        for (const double share : {0.05, 0.35, 0.65, 0.95}) {
            const Vector way = middle + (VectorOf(corner) - middle) * share - eye;
            const double depth = Dot(way, VectorOf(view.forward));
            if (depth < view.nearPlane || std::fabs(Dot(way, VectorOf(view.right))) > depth * view.tanHalfWidth ||
                std::fabs(Dot(way, VectorOf(view.up))) > depth * view.tanHalfHeight) {
                continue;
            }
            bool isFree = true;
            for (std::size_t other = 0; other < Count() && isFree; ++other) {
                isFree = other == lamp || HitAlong(CornersOf(other), eye, way) >= kBefore;
            }
            if (isFree) {
                return false;
            }
        }
    }
    return true;
}

double LampSet::DistanceFrom(const Place& eye) const {
    double nearest = std::numeric_limits<double>::infinity();
    for (std::size_t lamp = 0; lamp < Count(); ++lamp) {
        nearest = std::min(nearest, DistanceBetween(CornersOf(lamp), VectorOf(eye)));
    }
    return nearest;
}

LampSet MakeHostileMap(HostileKind kind, unsigned seed) {
    constexpr std::array<std::size_t, 8> kCorners{{3, 4, 4, 4, 4, 6, 8, 24}};
    constexpr std::size_t kPanels = 30; // In a row of the ceiling.
    Random random(seed);
    MapWithLamps map;
    const auto add = [&map](const Vector& middle, const Vector& direction, double across, double along,
        std::size_t corners, double turn = 0) {
        map.Add(RoundPolygon(middle, direction, across, along, corners, turn));
    };
    add({3000, 0, 0}, {-1, 0, 0}, 280, 280, 4);
    add({900, 200, 50}, {-1, 0, 0}, 28, 28, 4);

    const auto count = static_cast<std::size_t>(random.Scale(10, 1000));
    const double choice = random.Between(0, static_cast<double>(kCorners.size()));
    const std::size_t corners = kCorners[static_cast<std::size_t>(choice)];
    const double size = random.Scale(3, 420);
    const double start = random.Scale(60, 900);
    const double width = random.Scale(8, 200);
    const double gap = random.Scale(1, 40);
    for (std::size_t index = 0; index < count; ++index) {
        const double number = static_cast<double>(index);
        const double radius = size * random.Scale(0.7, 1.4);
        const double side = index % 2 ? 1 : -1;
        // Compilers calculate the arguments of a call in different orders, so only one of them may use random.
        switch (kind) {
        case HostileKind::Room: {
            const Vector middle{random.Between(-1500, 2500), random.Between(-1500, 1500), random.Between(-300, 300)};
            const Vector direction{random.Between(-1, 1), random.Between(-1, 1), random.Between(-0.3, 0.3)};
            add(middle, direction, radius, radius, corners, random.Between(0, 2 * kPi));
            break;
        }
        case HostileKind::Stack:
            add({200 + gap * number, 0, 0}, {-1, 0, 0}, 2 * radius, 2 * radius, corners);
            break;
        case HostileKind::FarFirst:
            add({200 + gap * static_cast<double>(count - index), random.Between(-size, size), 0}, {-1, 0, 0}, radius,
                radius, corners);
            break;
        case HostileKind::Row:
            add({200 + 600 * number / static_cast<double>(count), side * 150, 0}, {-1, 0, 0}, radius, radius, corners);
            break;
        case HostileKind::Corridor:
            add({random.Between(0, 2500), side * 120, random.Between(-40, 60)}, {0, -side, 0}, radius, radius / 2,
                corners);
            break;
        case HostileKind::Closet: {
            const Vector middle{random.Between(500, 600), random.Between(250, 350), random.Between(-50, 50)};
            add(middle, {-1, random.Between(-0.5, 0.5), random.Between(-0.2, 0.2)}, radius / 3, radius / 3, corners);
            break;
        }
        case HostileKind::NearCloset: {
            const Vector middle{start + random.Between(0, width), random.Between(-width, width),
                random.Between(-width, width)};
            add(middle, {-1, random.Between(-0.3, 0.3), random.Between(-0.2, 0.2)}, radius / 3, radius / 3, corners);
            break;
        }
        case HostileKind::BehindWall:
            add({random.Between(-300, 1200), -40 - random.Between(0, 60), random.Between(-60, 60)}, {0, 1, 0},
                radius / 2, radius / 2, corners);
            break;
        case HostileKind::EnterAsOne: {
            const double away = 300 + gap * number;
            add({away, -1.5 * away - radius, 0}, {-1, 0, 0}, radius, 3 * radius, corners);
            break;
        }
        case HostileKind::Ring: {
            const double angle = random.Between(0, 2 * kPi);
            const double away = random.Scale(100, 1500);
            add({400 + away * std::cos(angle), away * std::sin(angle), random.Between(-100, 100)},
                {-std::cos(angle), -std::sin(angle), 0}, radius, radius, corners);
            break;
        }
        case HostileKind::Slabs:
            add({100 + gap * number, random.Between(-2, 2) * size, random.Between(-1, 1) * size}, {-1, 0, 0},
                2 * radius, radius * 0.4, corners);
            break;
        case HostileKind::Ceiling:
            add({200 + static_cast<double>(index / kPanels) * 60, static_cast<double>(index % kPanels) * 40 - 600,
                    150}, {0, 0, -1}, 20, 20, corners);
            break;
        }
    }
    return map.Load();
}

Drawn DrawLamps(const LampSet& lamps, const EffectView& view, LampLights& lights) {
    constexpr double kDeepTexels = 4;
    constexpr double kDeepWork = 0.25;
    const cse::bloom::LampGrid grid = cse::bloom::GridOf(view.viewport);
    Drawn drawn;
    drawn.triangles = MakeLampTriangles(lamps.All(), view, grid, lights);
    drawn.lights.resize(lamps.Count());
    const std::vector<cse::bloom::LampVertex>& vertices = drawn.triangles.vertices;
    for (std::size_t first = 0; first + 2 < vertices.size(); first += 3) {
        // In shares of the picture, and texels from the edge of the lamp.
        std::vector<Vector> triangle;
        for (std::size_t corner = first; corner < first + 3; ++corner) {
            triangle.push_back({vertices[corner].position[0] / 2.0, vertices[corner].position[1] / 2.0,
                vertices[corner].edge[0] / grid.pixels});
        }
        std::vector<Vector> deep;
        for (std::size_t corner = 0; corner < triangle.size(); ++corner) {
            const Vector& here = triangle[corner];
            const Vector& next = triangle[(corner + 1) % triangle.size()];
            if (here[2] >= kDeepTexels) {
                deep.push_back(here);
            }
            if ((here[2] >= kDeepTexels) != (next[2] >= kDeepTexels)) {
                deep.push_back(here + (next - here) * ((kDeepTexels - here[2]) / (next[2] - here[2])));
            }
        }
        const double area = AreaOf(triangle);
        drawn.pictures += area;
        drawn.work += area - (1 - kDeepWork) * AreaOf(deep);
        drawn.lights[static_cast<std::size_t>(vertices[first].most[0])] = vertices[first].plane[3];
    }
    return drawn;
}

double LevelsBetween(double firstShare, double secondShare) {
    // The glow beside a lamp gets at most about half of the light on it.
    constexpr double kMostLight = 0.5;
    constexpr int kSteps = 25;
    constexpr double kWhite = 255;
    const auto glow = [](double light) {
        constexpr double kGain = 5.0;
        constexpr double kMost = 0.8;
        return kGain * light / (1 + kGain * light / kMost);
    };
    double most = 0;
    for (int step = 1; step <= kSteps; ++step) {
        const double light = kMostLight * step / kSteps;
        most = std::max(most, std::fabs(glow(light * firstShare) - glow(light * secondShare)) * kWhite);
    }
    return most;
}

Change LargestChange(const LampSet& lamps, int pictures, const std::function<EffectView(int)>& viewOf) {
    Change worst;
    LampLights lights;
    Drawn before;
    EffectView viewBefore;
    for (int picture = 0; picture < pictures; ++picture) {
        const EffectView view = viewOf(picture);
        if (lamps.DistanceFrom({view.eye[0], view.eye[1], view.eye[2]}) < kClosest) {
            break;
        }
        Drawn now = DrawLamps(lamps, view, lights);
        worst.mostWork = std::max(worst.mostWork, now.work);
        worst.hasFaded = worst.hasFaded || !now.triangles.areAllLit;
        for (std::size_t lamp = 0; picture > 0 && lamp < lamps.Count(); ++lamp) {
            if (LevelsBetween(before.lights[lamp], now.lights[lamp]) <= worst.levels) {
                continue;
            }
            // A narrow lamp has less light without any other one, too.
            const double aloneBefore = lamps.LightAlone(lamp, viewBefore);
            const double alone = lamps.LightAlone(lamp, view);
            if (aloneBefore <= 0 || alone <= 0) {
                continue;
            }
            const double shareBefore = before.lights[lamp] / aloneBefore;
            const double share = now.lights[lamp] / alone;
            const double levels = LevelsBetween(shareBefore, share);
            if (levels > worst.levels && !lamps.IsHidden(lamp, view)) {
                worst.levels = levels;
                worst.lamp = lamp;
                worst.picture = picture;
                worst.before = shareBefore;
                worst.after = share;
            }
        }
        before = std::move(now);
        viewBefore = view;
    }
    return worst;
}

} // namespace bloom_test
