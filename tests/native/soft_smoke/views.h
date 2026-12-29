#pragma once

// The 293 fixed views of the investigation: smokes in a few simple places, and a player who is looked at from many
// spots around and inside them.

#include "todays_smoke.h"
#include "vectors.h"

#include <array>
#include <string>
#include <vector>

namespace smoke_test {

struct Grenade {
    double time;
    Vec origin;
};

struct Place {
    std::string name;
    World world;
    std::vector<Grenade> grenades;
};

struct Sight {
    std::string name;
    std::size_t place; // Index into Scenes::places.
    Vec eye;
    Vec foot; // Where the player who is looked at stands.
    double height;
    double offCentre; // Degrees between the crosshair and the player.
};

struct Scenes {
    std::vector<Place> places;
    std::vector<Sight> sights;
};

Scenes MakeScenes();

struct Ray {
    Vec direction; // Length 1.
    double distance; // To the player.
};

constexpr int RaysPerPlayer = 24;
std::array<Ray, RaysPerPlayer> RaysToPlayer(const Sight& sight);

// The crosshair of the sight, offCentre included.
Axes ViewOf(const Sight& sight);

// True if the smoke is between the eye and the player and neither of them is in it.
bool IsBehindSmoke(const Sight& sight, const Place& place);

// Building blocks for other places.
Plane MakePlane(Vec normal, double distance);
Brush MakeBox(Vec low, Vec high);

} // namespace smoke_test
