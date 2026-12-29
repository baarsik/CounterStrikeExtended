#include "views.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace smoke_test {
namespace {

constexpr double Standing = 72.0;
constexpr double Crouching = 48.0;
constexpr double EyeHeight = 53.0;
// The grenade lies this far above the floor.
constexpr double Lift = 0.03125;

Vec Turned(double degrees, double x, double y, double z) {
    const double angle = degrees * DegreesToRadians;
    return {x * std::cos(angle) - y * std::sin(angle), x * std::sin(angle) + y * std::cos(angle), z};
}

class Builder {
public:
    std::size_t AddPlace(const std::string& name, std::vector<Brush> brushes, std::vector<Grenade> grenades) {
        scenes.places.push_back({name, {std::move(brushes)}, std::move(grenades)});
        return scenes.places.size() - 1;
    }

    void Add(const std::string& name, std::size_t place, Vec eye, Vec foot, double height = Standing,
        double offCentre = 0.0) {
        scenes.sights.push_back({name, place, eye, foot, height, offCentre});
    }

    Scenes scenes;
};

const Brush Floor{MakePlane({0.0, 0.0, 1.0}, 0.0)};
const Vec Middle{0.0, 0.0, Lift};

void AddOpenPlace(Builder& build) {
    const std::size_t open = build.AddPlace("open", {Floor}, {{0.0, Middle}});
    for (const double yaw : {0.0, 20.0, 45.0}) {
        for (int beside = 0; beside <= 300; beside += 50) {
            build.Add("outside", open, Turned(yaw, -600, beside, EyeHeight), Turned(yaw, 400, beside, 0));
        }
    }
    for (int beside = 0; beside <= 200; beside += 100) {
        build.Add("crouching", open, Turned(10, -600, beside, EyeHeight), Turned(10, 400, beside, 0), Crouching);
    }
    for (const double yaw : {0.0, 20.0}) {
        for (int x = -300; x <= 300; x += 25) {
            build.Add("player in smoke", open, Turned(yaw, -600, 0, EyeHeight), Turned(yaw, x, 0, 0));
        }
    }
    for (const int beside : {60, 120}) {
        for (int x = -200; x <= 200; x += 50) {
            build.Add("player in smoke", open, Turned(10, -600, beside, EyeHeight), Turned(10, x, beside, 0));
        }
    }
    for (const int x : {0, 60, 100, 150, 200}) {
        for (const int distance : {40, 60, 80, 100, 150, 200, 300, 500}) {
            build.Add("eye in smoke, looking in", open, {double(x), 8, EyeHeight}, {double(x - distance), 8, 0});
        }
    }
    for (const int x : {60, 100, 150, 200}) {
        for (const int distance : {40, 80, 120, 200, 400}) {
            build.Add("eye in smoke, looking out", open, {double(x), 8, EyeHeight}, {double(x + distance), 8, 0});
        }
    }
    for (const double z : {200.0, 350.0}) {
        for (const int x : {-150, -75, 0, 75, 150, 300}) {
            build.Add("eye above", open, {-400, 0, z}, {double(x), 0, 0});
        }
    }
    for (const double degrees : {0.0, 3.0, 6.0}) {
        for (const int x : {-100, 0, 100, 600}) {
            build.Add("sniper", open, {-2000, 30, EyeHeight}, {double(x), 30, 0}, Standing, degrees);
        }
    }
    for (const double degrees : {30.0, 45.0, 53.0}) {
        for (const int x : {-100, 0, 100, 400}) {
            build.Add("edge of the screen", open, {-600, 0, EyeHeight}, {double(x), 0, 0}, Standing, degrees);
        }
        build.Add("edge of the screen", open, {-600, 150, EyeHeight}, {400, 150, 0}, Standing, degrees);
        build.Add("edge of the screen", open, {0, 8, EyeHeight}, {100, 8, 0}, Standing, degrees);
    }
}

void AddWalls(Builder& build) {
    const std::size_t ledge = build.AddPlace("ledge",
        {{MakePlane({0, 0, 1}, -128)}, MakeBox({-120, -4000, -400}, {4000, 4000, 0})}, {{0.0, Middle}});
    for (const int x : {-100, -50, 0, 50}) {
        build.Add("eye below", ledge, {-450, 0, -75}, {double(x), 0, 0});
    }
    for (const int distance : {17, 40, 80, 120, 200, 260}) {
        const std::size_t wall = build.AddPlace("wall " + std::to_string(distance),
            {Floor, {MakePlane({-1, 0, 0}, -distance)}}, {{0.0, Middle}});
        const double x = distance - 16.0;
        for (const int beside : {0, 60, 120}) {
            build.Add("back to the wall", wall, {-600, double(beside), EyeHeight}, {x, double(beside), 0});
        }
        build.Add("back to the wall, eye in smoke", wall, {x - 90, 20, EyeHeight}, {x, 20, 0});
    }
    const std::size_t corridor = build.AddPlace("corridor",
        {Floor, {MakePlane({0, -1, 0}, -100)}, {MakePlane({0, 1, 0}, -100)}, {MakePlane({0, 0, -1}, -160)}},
        {{0.0, Middle}});
    for (const int x : {-300, -200, -150, -100, -50, 0, 50, 100, 200, 400}) {
        build.Add("corridor", corridor, {-700, 0, EyeHeight}, {double(x), 0, 0});
    }
    for (const int x : {60, 100, 200, 400}) {
        build.Add("corridor, eye in smoke", corridor, {0, 0, EyeHeight}, {double(x), 0, 0});
    }
    const std::size_t low = build.AddPlace("low ceiling", {Floor, {MakePlane({0, 0, -1}, -112)}}, {{0.0, Middle}});
    for (const int x : {-200, -100, 0, 100, 200, 400}) {
        build.Add("low ceiling", low, {-600, 0, EyeHeight}, {double(x), 0, 0});
    }
    const std::size_t corner = build.AddPlace("corner",
        {Floor, {MakePlane({-1, 0, 0}, -60)}, {MakePlane({0, -1, 0}, -60)}}, {{0.0, Middle}});
    build.Add("in the corner", corner, {-500, -500, EyeHeight}, {40, 40, 0});
    build.Add("along the wall", corner, {40, -600, EyeHeight}, {40, 40, 0});
    build.Add("before the corner", corner, {-500, -500, EyeHeight}, {-60, -60, 0});
    build.Add("at the wall", corner, {-500, -300, EyeHeight}, {40, -100, 0});
}

void AddDoorwaysAndSlope(Builder& build) {
    const std::vector<Brush> door{Floor, MakeBox({80, 32, 0}, {96, 4000, 400}), MakeBox({80, -4000, 0}, {96, -32, 400}),
        MakeBox({80, -32, 112}, {96, 32, 400})};
    const std::size_t before = build.AddPlace("smoke before a door", door, {{0.0, Middle}});
    for (const int x : {60, 88, 120, 200, 400}) {
        build.Add("smoke before the door", before, {-500, 0, EyeHeight}, {double(x), 0, 0});
    }
    build.Add("from behind the door", before, {400, 0, EyeHeight}, {0, 0, 0});
    build.Add("from behind the door", before, {400, 0, EyeHeight}, {-100, 0, 0});
    const std::size_t inside = build.AddPlace("smoke in a door", door, {{0.0, {88, 0, Lift}}});
    for (const int x : {0, 60, 88, 120, 200, 400}) {
        build.Add("smoke in the door", inside, {-500, 0, EyeHeight}, {double(x), 0, 0});
    }
    const double rise = std::tan(20.0 * DegreesToRadians);
    const std::size_t slope = build.AddPlace("slope", {{MakePlane({-rise, 0, 1}, 0)}}, {{0.0, {0, 0, 0.05}}});
    for (const int x : {-200, -100, 0, 100, 200, 400}) {
        build.Add("up the slope", slope, {-500, 0, -500 * rise + EyeHeight}, {double(x), 0, x * rise});
        build.Add("down the slope", slope, {600, 0, 600 * rise + EyeHeight}, {double(x), 0, x * rise});
    }
}

void AddSeveralSmokes(Builder& build) {
    const std::size_t pair = build.AddPlace("two smokes", {Floor}, {{0.0, Middle}, {0.0, {150, 0, Lift}}});
    const std::size_t later = build.AddPlace("two smokes, 5 s apart", {Floor}, {{0.0, Middle}, {5.0, {0, 200, Lift}}});
    const std::size_t three = build.AddPlace("three smokes", {Floor},
        {{0.0, Middle}, {1.0, {150, 60, Lift}}, {3.0, {60, -150, Lift}}});
    for (const std::size_t place : {pair, later, three}) {
        for (const int x : {-150, -75, 0, 75, 150, 225, 400}) {
            build.Add(build.scenes.places[place].name, place, {-600, 0, EyeHeight}, {double(x), 0, 0});
        }
    }
    build.Add("between two smokes", later, {-600, 100, EyeHeight}, {400, 100, 0});
}

} // namespace

Plane MakePlane(Vec normal, double distance) {
    const double scale = 1.0 / Length(normal);
    return {normal * scale, distance * scale};
}

Brush MakeBox(Vec low, Vec high) {
    return {MakePlane({1, 0, 0}, high.x), MakePlane({-1, 0, 0}, -low.x), MakePlane({0, 1, 0}, high.y),
        MakePlane({0, -1, 0}, -low.y), MakePlane({0, 0, 1}, high.z), MakePlane({0, 0, -1}, -low.z)};
}

Scenes MakeScenes() {
    Builder build;
    AddOpenPlace(build);
    AddWalls(build);
    AddDoorwaysAndSlope(build);
    AddSeveralSmokes(build);
    return std::move(build.scenes);
}

std::array<Ray, RaysPerPlayer> RaysToPlayer(const Sight& sight) {
    // Six heights in four columns on the near half of a player, a slightly flattened cylinder 32 units wide.
    constexpr double Depth = 12.0;
    constexpr double HalfWidth = 16.0;
    constexpr int Heights = 6;
    Vec toEye = sight.eye - sight.foot;
    toEye.z = 0.0;
    toEye = Normalized(toEye);
    const Vec beside{-toEye.y, toEye.x, 0.0};
    std::array<Ray, RaysPerPlayer> rays;
    std::size_t next = 0;
    for (const double across : {-12.0, -4.0, 4.0, 12.0}) {
        const double depth = Depth * std::sqrt(1.0 - across * across / (HalfWidth * HalfWidth));
        for (int i = 0; i < Heights; ++i) {
            Vec point = sight.foot + beside * across + toEye * depth;
            point.z += sight.height * (i + 0.5) / Heights;
            const Vec line = point - sight.eye;
            rays[next] = {Normalized(line), Length(line)};
            ++next;
        }
    }
    return rays;
}

Axes ViewOf(const Sight& sight) {
    ViewAngles angles = AnglesTo(sight.eye, sight.foot + Vec{0.0, 0.0, sight.height * 0.5});
    angles.yaw += sight.offCentre;
    return AxesOf(angles);
}

bool IsBehindSmoke(const Sight& sight, const Place& place) {
    constexpr double SmokeRadius = 175.0;
    constexpr double HighEye = 200.0; // Such an eye is above the smoke, not in it.
    const Vec line = sight.foot - sight.eye;
    const double lengthSquared = line.x * line.x + line.y * line.y;
    bool crosses = false;
    for (const Grenade& grenade : place.grenades) {
        const Vec fromEye = grenade.origin - sight.eye;
        const Vec fromFoot = grenade.origin - sight.foot;
        if (std::hypot(fromFoot.x, fromFoot.y) < SmokeRadius
            || (sight.eye.z <= HighEye && std::hypot(fromEye.x, fromEye.y) < SmokeRadius)) {
            return false;
        }
        const double along = (fromEye.x * line.x + fromEye.y * line.y) / lengthSquared;
        const double nearest = std::min(std::max(along, 0.0), 1.0);
        crosses |= std::hypot(fromEye.x - line.x * nearest, fromEye.y - line.y * nearest) < SmokeRadius;
    }
    return crosses;
}

} // namespace smoke_test
