#pragma once

// The luxels just outside a surface, taken from the surfaces beside it. The map compiler cuts large faces into pieces
// on one grid of luxels, so a luxel beyond the edge of one piece usually exists in the next one. It is taken from there
// only where both pieces have nearly the same light at their edge. A neighbor without the luxel passes on the one that
// it takes itself, so a third piece that agrees with both can still bring the light of a piece that differs more.

#include <cstdint>
#include <vector>

struct model_s;

namespace cse {
namespace smoothlight {

// Luxels in a row or column of the border of a surface that another surface has.
struct BorderRun {
    int surface;    // The other one, in the map.
    int firstLuxel; // Of the other one.
    // Places in the lit surface with one more luxel on each side, row by row.
    std::uint16_t firstPlace;
    std::uint16_t count;
    short placeStep;
    short luxelStep;
};

// A light style that reaches the border of a surface, but not the surface itself.
struct BorderStyle {
    int surface;
    std::uint8_t style;
};

struct Borders {
    // For each surface of the map, and one more for the end. A damaged map can have more surfaces than this knows.
    std::vector<int> firstRun;
    std::vector<BorderRun> runs; // No two of a surface share a place.
    std::vector<BorderStyle> styles;
};

// For a map with its brush models, as its loader has accepted it. The result takes at most 2 MB, and the search 16 MB:
// in a map with far more surfaces beside each other than the game's own maps have, the last ones get no light from
// their neighbors.
Borders FindBorders(const model_s& map);

} // namespace smoothlight
} // namespace cse
