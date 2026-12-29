#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "features.h"
#include "scaled_network.h"
#include "vec3.h"

namespace cse::botbrain {

// Where people look from a place, and where enemies come into sight there, as numbers around the
// crosshair: what a network of version 2 that knows places is told besides the features. Everything
// they go by is in the features, so that recordings and play are read alike.
constexpr int PlaceSectors = 13;
// How it is known, a number for each sector of the looks and of the sights, the share of each within
// 30 degrees of the crosshair, and how much of the looks goes where people look less than there.
constexpr int PlaceInputs = 1 + 2 * PlaceSectors + 3;
// The first of them: by a map's table, by the shape of the place, or, all being 0, not at all.
constexpr float PlaceByTable = 1.0f;
constexpr float PlaceByShape = 0.5f;

// What recordings of one map say, by cells of it: files ".bbplaces" ("BBPLACES", version 2), which
// tools/botbrain_places.py writes; docs/bot-brain.md describes the layout. Version 1 is the trainers'
// own file, of several maps.
constexpr std::uint32_t PlaceFileVersion = 2;
constexpr std::size_t PlaceHeaderBytes = 64;
constexpr int PlaceCellUnits = 100;
constexpr int PlaceCellHeight = 90;
// Directions of the world, anticlockwise from 0 degrees.
constexpr int PlaceBins = 36;
// Standing, then running each of eight ways of the world.
constexpr int PlaceGaits = 9;
constexpr int PlaceTeams = 2;
// The looks of each gait, then the sights.
constexpr int PlaceRows = PlaceGaits + 1;
constexpr int PlaceCellBytes = PlaceTeams * PlaceRows * PlaceBins;
// More than the largest map there can be has either way.
constexpr std::uint32_t MaxPlaceGrid = 1024;

class PlaceTable {
public:
    // Reads a file from memory for a map with this CRC and this box; on failure the table stays empty.
    bool Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, const Vec3 &mapMins,
        const Vec3 &mapMaxs, std::string &error);

    bool Loaded() const {
        return !m_cells.empty();
    }

    void Clear() {
        m_cells.clear();
        m_shares.clear();
    }

    // Writes PlaceInputs numbers, all 0 where nobody of the recordings was.
    void Put(const Features &features, float *inputs) const;

private:
    // The cell at these steps from the grid's first, or -1.
    int CellAt(int x, int y, int z) const;

    Vec3 m_center;
    Vec3 m_half;
    std::array<int, 3> m_low {};
    std::array<int, 3> m_size {};
    // Where in the grid each cell lies, rising: x first, then y and z.
    std::vector<std::uint32_t> m_cells;
    // The shares of each cell's rows, each row's adding up to 1.
    std::vector<float> m_shares;
};

// The same numbers for a map without a table: two small networks, for the looks and the sights, that
// score 16 directions around the view by the free way there, the bot's own way and its route's.
class PlaceShape {
public:
    // Reads both; returns null, or what is wrong, and then they are not to be used.
    const char *Read(ValueReader &reader);

    // Writes PlaceInputs numbers.
    void Put(const Features &features, float *inputs) const;

private:
    static constexpr int Kinds = 2;
    static constexpr int Layers = 3;

    std::array<std::array<DenseLayer, Layers>, Kinds> m_layers;
};

} // namespace cse::botbrain
