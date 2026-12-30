#include "rooms.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace occlusion_test {
namespace {

using smoke_test::Dot;
using smoke_test::Length;
using smoke_test::Random;

constexpr double WallThickness = 16.0;
constexpr double PlayerHeight = 72.0;
constexpr double PlayerHalfWidth = 16.0;
constexpr double EyeHeight = 53.0;

std::uint64_t Mixed(std::uint64_t a, std::uint64_t b) {
    return Random(a * 0x9e3779b97f4a7c15u + b).Next();
}

class Builder {
public:
    Builder(int map, int number) : style(Mixed(1, map)), random(Mixed(Mixed(2, map), number)) {
        const double length = style.Between(900.0, 2000.0) * random.Between(0.8, 1.2);
        const double width = style.Between(500.0, 1200.0) * random.Between(0.8, 1.2);
        const double height = std::round(style.Between(144.0, 288.0));
        room.size = {std::round(length), std::round(width), height};
        crates = 6 + style.Below(9);
        room.ambient = style.Between(22.0, 64.0);
        lampStrength = style.Between(235.0, 490.0);
    }

    Room Build() {
        AddShell();
        const int niches = 2 + random.Below(4);
        for (int i = 0; i < niches; ++i) {
            AddNiche();
        }
        const int walls = random.Below(3);
        for (int i = 0; i < walls; ++i) {
            AddWall();
        }
        for (int i = 0; i < crates; ++i) {
            AddCrate();
        }
        const int flights = 1 + random.Below(2);
        for (int i = 0; i < flights; ++i) {
            AddStairs();
        }
        AddLamps();
        return room;
    }

private:
    Material Make(double darkest, double brightest) {
        constexpr double Tint = 0.12;
        const double grey = random.Between(darkest, brightest);
        Material material;
        for (double& channel : material.texture) {
            channel = grey * random.Between(1.0 - Tint, 1.0 + Tint);
        }
        material.grain = random.Between(0.05, 0.35);
        material.pattern = random.Below(1 << 20);
        return material;
    }

    void Add(Vec low, Vec high, const Material& material) {
        room.solids.Add(MakeBox(low, high));
        room.materials.push_back(material);
    }

    void AddShell() {
        const Vec size = room.size;
        const double t = WallThickness;
        wall = Make(0.8, 1.2);
        Add({-t, -t, -t}, {size.x + t, size.y + t, 0.0}, Make(0.7, 1.2));
        Add({-t, -t, size.z}, {size.x + t, size.y + t, size.z + t}, Make(0.8, 1.2));
        Add({-t, -t, 0.0}, {0.0, size.y + t, size.z}, wall);
        Add({size.x, -t, 0.0}, {size.x + t, size.y + t, size.z}, wall);
        Add({-t, -t, 0.0}, {size.x + t, 0.0, size.z}, wall);
        Add({-t, size.y, 0.0}, {size.x + t, size.y + t, size.z}, wall);
    }

    // Adds a box that stands at one of the four walls. along counts from the wall's start, depth into the room.
    void AddAtWall(int side, double along, double width, double depth, double bottom, double top,
        const Material& material) {
        const Vec size = room.size;
        switch (side) {
        case 0:
            Add({along, 0.0, bottom}, {along + width, depth, top}, material);
            break;
        case 1:
            Add({along, size.y - depth, bottom}, {along + width, size.y, top}, material);
            break;
        case 2:
            Add({0.0, along, bottom}, {depth, along + width, top}, material);
            break;
        default:
            Add({size.x - depth, along, bottom}, {size.x, along + width, top}, material);
            break;
        }
    }

    double WallLength(int side) const {
        return side < 2 ? room.size.x : room.size.y;
    }

    // A gap between two thick pieces of wall.
    void AddNiche() {
        const int side = random.Below(4);
        const double depth = std::round(random.Between(24.0, 72.0));
        const double before = std::round(random.Between(48.0, 160.0));
        const double gap = std::round(random.Between(48.0, 112.0));
        const double after = std::round(random.Between(48.0, 160.0));
        const double along = std::round(random.Between(0.0, WallLength(side) - before - gap - after));
        AddAtWall(side, along, before, depth, 0.0, room.size.z, wall);
        AddAtWall(side, along + before + gap, after, depth, 0.0, room.size.z, wall);
    }

    void AddWall() {
        const double thickness = std::round(random.Between(8.0, 32.0));
        const double length = std::round(random.Between(96.0, 320.0));
        const bool alongX = random.Below(2) == 0;
        const Vec extent = alongX ? Vec{length, thickness, room.size.z} : Vec{thickness, length, room.size.z};
        const Vec low = {std::round(random.Between(64.0, room.size.x - extent.x - 64.0)),
            std::round(random.Between(64.0, room.size.y - extent.y - 64.0)), 0.0};
        Add(low, low + extent, wall);
    }

    void AddCrate() {
        constexpr double Sides[] = {32.0, 48.0, 64.0, 64.0, 96.0};
        const double side = Sides[random.Below(5)];
        const Material material = Make(0.6, 1.3);
        Vec low = {std::round(random.Between(0.0, room.size.x - side)),
            std::round(random.Between(0.0, room.size.y - side)), 0.0};
        // Half of them stand at a wall, some in a corner of the room.
        const int kind = random.Below(10);
        if (kind < 7) {
            low.y = random.Below(2) == 0 ? 0.0 : room.size.y - side;
        }
        if (kind < 2) {
            low.x = random.Below(2) == 0 ? 0.0 : room.size.x - side;
        }
        Add(low, low + Vec{side, side, side}, material);
        if (random.Below(10) < 3 && 2.0 * side < room.size.z) {
            const double upper = std::min(side, 48.0);
            const Vec onTop = {low.x + std::round(random.Between(0.0, side - upper)),
                low.y + std::round(random.Between(0.0, side - upper)), side};
            Add(onTop, onTop + Vec{upper, upper, upper}, Make(0.6, 1.3));
        }
    }

    // Steps along a wall that end in a platform.
    void AddStairs() {
        constexpr double Tread = 16.0;
        const int side = random.Below(4);
        const double rise = 8.0 + 4.0 * random.Below(2);
        const int steps = 4 + random.Below(5);
        const double depth = std::round(random.Between(64.0, 128.0));
        const double platform = 96.0;
        const Material material = Make(0.7, 1.2);
        const double start = std::round(random.Between(0.0, WallLength(side) - steps * Tread - platform));
        for (int step = 0; step < steps; ++step) {
            AddAtWall(side, start + step * Tread, Tread, depth, 0.0, (step + 1) * rise, material);
        }
        AddAtWall(side, start + steps * Tread, platform, depth, 0.0, steps * rise, material);
    }

    void AddLamps() {
        constexpr double Spacing = 420.0;
        constexpr double BelowCeiling = 12.0;
        const int columns = std::max(1, static_cast<int>(room.size.x / Spacing));
        const int rows = std::max(1, static_cast<int>(room.size.y / Spacing));
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                Lamp lamp;
                lamp.place = {(column + random.Between(0.2, 0.8)) * room.size.x / columns,
                    (row + random.Between(0.2, 0.8)) * room.size.y / rows, room.size.z - BelowCeiling};
                lamp.strength = lampStrength * random.Between(0.3, 1.4);
                room.lamps.push_back(lamp);
            }
        }
    }

    Random style; // The same numbers for all rooms of a map.
    Random random;
    Room room;
    Material wall;
    int crates;
    double lampStrength;
};

// How much of the half sphere over a place is open nearby, from a few rays.
double OpenShare(const Solids& solids, Vec place, Vec normal) {
    constexpr double Reach = 40.0;
    constexpr double Lift = 0.05;
    constexpr double Steep = 0.5;       // Sine of the angle between a ray and the normal. Half of the light that
    constexpr double Flat = 0.8660254;  // reaches a surface comes from below 45 degrees; these are the middles.
    constexpr int RaysPerRing = 4;
    const Vec side = std::abs(normal.z) > 0.5 ? Vec{1.0, 0.0, 0.0} : Vec{0.0, 0.0, 1.0};
    const Vec other = smoke_test::Cross(normal, side);
    double open = 0.0;
    for (int ray = 0; ray < 2 * RaysPerRing; ++ray) {
        const double sine = ray < RaysPerRing ? Steep : Flat;
        const double angle = (ray + 0.25) * 2.0 * smoke_test::Pi / RaysPerRing;
        const Vec direction = normal * std::sqrt(1.0 - sine * sine) + side * (sine * std::cos(angle))
            + other * (sine * std::sin(angle));
        const double distance = solids.Trace(place + normal * Lift, direction).distance;
        open += 1.0 - std::clamp(2.0 * (1.0 - distance / Reach), 0.0, 1.0);
    }
    return open / (2 * RaysPerRing);
}

// Compiled maps are darker near corners. The mean of four stock maps, as a share of the light where a surface is open.
double CornerLight(double openShare) {
    constexpr double First = 0.55;
    constexpr double Step = 0.1;
    constexpr std::array<double, 5> Shares = {0.736, 0.752, 0.775, 0.809, 1.0};
    const double place = std::clamp((openShare - First) / Step, 0.0, static_cast<double>(Shares.size() - 1));
    const std::size_t index = std::min(static_cast<std::size_t>(place), Shares.size() - 2);
    const double part = place - static_cast<double>(index);
    return Shares[index] * (1.0 - part) + Shares[index + 1] * part;
}

} // namespace

double Room::Light(Vec place, Vec normal) const {
    constexpr double Reach = 160.0; // Units at which a lamp has half its strength.
    constexpr double Around = 0.35; // Light that reaches a surface which looks away from the lamp.
    double sum = ambient;
    for (const Lamp& lamp : lamps) {
        const Vec line = lamp.place - place;
        const double distance = std::max(Length(line), 1.0);
        const double facing = std::max(Dot(line, normal) / distance, 0.0);
        const double share = distance / Reach;
        sum += lamp.strength * (Around + (1.0 - Around) * facing) / (1.0 + share * share);
    }
    return std::min(sum, 255.0) * CornerLight(OpenShare(solids, place, normal));
}

Color Room::Texture(int brush, Vec place) const {
    const Material& material = materials[static_cast<std::size_t>(brush)];
    // Tiles of two sizes, such as slabs and the marks on them.
    constexpr double Tiles[] = {48.0, 12.0};
    double scale = 1.0;
    for (const double side : Tiles) {
        // A little inside the surface, so that a place on it always falls into the same tile.
        const auto tile = [side](double value) {
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor((value + 0.25) / side)) + 1024);
        };
        const std::uint64_t key = Mixed(Mixed(tile(place.x) * 4096 + tile(place.y), tile(place.z)),
            static_cast<std::uint64_t>(material.pattern) + static_cast<std::uint64_t>(side));
        scale *= Random(key).Between(1.0 - material.grain, 1.0 + material.grain);
    }
    Color texture = material.texture;
    for (double& channel : texture) {
        channel *= scale;
    }
    return texture;
}

Room MakeRoom(int map, int number) {
    return Builder(map, number).Build();
}

std::vector<Place> FindPlaces(const Room& room, const Sighting& sighting, int count, Random& random) {
    constexpr int MostTries = 400000;
    constexpr double CornerDistance = 12.0; // Between a player and a wall that is close.
    const auto isFree = [&room](Vec feet) {
        return room.solids.IsFree(feet + Vec{-PlayerHalfWidth, -PlayerHalfWidth, 0.0},
            feet + Vec{PlayerHalfWidth, PlayerHalfWidth, PlayerHeight});
    };
    // Somewhere on the floor or on top of what stands there.
    const auto stand = [&] {
        Vec feet = {random.Between(0.0, room.size.x), random.Between(0.0, room.size.y), 0.0};
        std::vector<double> heights = {0.0};
        for (const Brush& brush : room.solids.Brushes()) {
            const bool isBelow = feet.x > brush.low.x && feet.x < brush.high.x && feet.y > brush.low.y &&
                feet.y < brush.high.y && brush.high.z + PlayerHeight < room.size.z;
            if (isBelow) {
                heights.push_back(brush.high.z);
            }
        }
        feet.z = heights[static_cast<std::size_t>(random.Below(static_cast<int>(heights.size())))];
        return feet;
    };
    const auto isInCorner = [&](Vec feet) {
        const Vec alongX = {CornerDistance, 0.0, 0.0};
        const Vec alongY = {0.0, CornerDistance, 0.0};
        return (!isFree(feet + alongX) || !isFree(feet - alongX)) && (!isFree(feet + alongY) || !isFree(feet - alongY));
    };
    std::vector<Place> places;
    for (int attempt = 0; attempt < MostTries && static_cast<int>(places.size()) < count; ++attempt) {
        const Vec feet = stand();
        if (!isFree(feet) || (sighting.inCorner && !isInCorner(feet))) {
            continue;
        }
        const Vec other = stand();
        const double distance = Length(other - feet);
        if (distance < sighting.nearest || distance > sighting.farthest || !isFree(other)) {
            continue;
        }
        const Vec eye = other + Vec{0.0, 0.0, EyeHeight};
        const Vec middle = feet + Vec{0.0, 0.0, PlayerHeight / 2.0 * sighting.height};
        const Vec head = middle + Vec{0.0, 0.0, 25.0 * sighting.height};
        if (room.solids.Sees(eye, middle) && room.solids.Sees(eye, head)) {
            places.push_back({eye, feet});
        }
    }
    return places;
}

} // namespace occlusion_test
