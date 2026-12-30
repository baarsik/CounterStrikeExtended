#pragma once

// Rooms made up from a number, with niches, crates and stairs, and places in them where one player looks at another.

#include "random.h"
#include "scene.h"

#include <vector>

namespace occlusion_test {

struct Material {
    Color texture{}; // From 0 to 1, before the brightness that a test gives to all walls.
    double grain = 0.0; // How much the tiles of the texture differ.
    int pattern = 0;
};

struct Lamp {
    Vec place;
    double strength = 0.0;
};

struct Room {
    Solids solids;
    std::vector<Material> materials; // One for each brush.
    std::vector<Lamp> lamps;
    double ambient = 0.0;
    Vec size;

    // The light that a map file would hold for a place on a surface, from 0 to 255.
    double Light(Vec place, Vec normal) const;
    // The texture of a brush at a place, from 0 to 1.
    Color Texture(int brush, Vec place) const;
};

// Rooms with the same number for the map have a similar size, height, light and number of things.
Room MakeRoom(int map, int number);

struct Sighting {
    double nearest;    // Units between the two players.
    double farthest;
    bool inCorner;     // Walls close to the figure on two sides.
    double height;     // Of the figure, as a share of a standing one.
    double fieldOfView;
};

struct Place {
    Vec eye;
    Vec feet;
};

// Places where both players fit and the eye sees the middle and the head of the other one. Fewer if the room has none.
std::vector<Place> FindPlaces(const Room& room, const Sighting& sighting, int count, smoke_test::Random& random);

} // namespace occlusion_test
