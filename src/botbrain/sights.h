#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "map/bsp.h"
#include "scaled_network.h"
#include "vec3.h"

namespace cse::botbrain {

// Where enemies come into sight on a map, learned from recordings of people and
// of bots' games: from around each place in which direction they first showed, and
// the points where they stood then. A bot knows of it what a player knows who has
// played the map often; it tells nothing of where any enemy is now. The tool
// botbrain_sights.py makes these and must do the same with them; a file of looks holds them.

// Directions in the world, in bins of SightBinDegrees to the left from -180.
constexpr int SightBinCount = 72;
constexpr float SightBinDegrees = 360.0f / static_cast<float>(SightBinCount);

// What a bot knows of each direction from where it is.
enum SightRing : int {
    SightPeople = 0,        // how often enemies came into sight there in people's games
    SightBots = 1,          // and in bots' games
    SightOpensSoon = 2,     // points where enemies stood that SightSoonSeconds of the present movement bring into sight
    SightOpensLater = 3,    // those that SightLaterSeconds do and not the shorter time
    SightOpen = 4,          // those in sight now
    SightRingCount = 5,
};
constexpr int SightSources = SightOpensSoon;
constexpr float SightSoonSeconds = 0.2f;
constexpr float SightLaterSeconds = 0.5f;

// What the network that says where an enemy will come into sight is told besides the features: every
// ring, turned with the view, and after each how much there is in it.
constexpr int SightRingInputs = SightBinCount + 1;
constexpr int SightInputCount = SightRingCount * SightRingInputs;

struct Sights {
    // As the network's inputs, but by directions in the world.
    std::array<float, SightInputCount> rings {};
    // How much the points that are or come into sight in each direction weigh, and their
    // weight times the pitch a view needs to be at their height.
    std::array<float, SightBinCount> weight {};
    std::array<float, SightBinCount> pitch {};

    // The rings as seen from a view with this yaw.
    void Turned(float yaw, float *inputs) const;

    // The height at which enemies show up around a direction in the world; false where none do.
    bool PitchAt(float yaw, float &degrees) const;
};

class SightMap {
public:
    static constexpr int MaxPoints = 256;

    // Reads one map's part of a file; null or what is wrong.
    const char *Read(ValueReader &reader);

    // The map these belong to.
    std::uint32_t MapCrc() const {
        return m_mapCrc;
    }

    // What a player of a team (0 terrorists, 1 counter-terrorists) knows at origin, with its eye
    // there and moving so. What can be seen from where is remembered, so one map serves one thread.
    Sights Look(const Bsp &bsp, int team, const Vec3 &origin, const Vec3 &eye, const Vec3 &velocity) const;

private:
    static constexpr int WordBits = 64;
    using Visible = std::array<std::uint64_t, MaxPoints / WordBits>;

    struct Point {
        Vec3 place;
        float weight = 0.0f;
    };

    // How often enemies came into sight in each direction from a cell, by SightSources.
    struct Cell {
        std::array<std::array<std::uint8_t, SightBinCount>, SightSources> counts {};
    };

    struct Team {
        std::vector<Point> points;
        std::unordered_map<std::uint64_t, Cell> cells;
        mutable std::unordered_map<std::uint64_t, Visible> visible;
    };

    static const Visible &VisibleFrom(const Bsp &bsp, const Team &team, const Vec3 &eye);
    static void AddDirections(const Team &team, const Vec3 &origin, Sights &sights);
    static void AddPoints(const Bsp &bsp, const Team &team, const Vec3 &eye, const Vec3 &velocity, Sights &sights);

    std::uint32_t m_mapCrc = 0;
    std::array<Team, 2> m_teams;
};

} // namespace cse::botbrain
