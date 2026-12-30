#pragma once

// The luxels just outside a surface, taken from the surfaces beside it. The map compiler cuts large faces into pieces
// on one grid of luxels, so a luxel beyond the edge of one piece usually exists in the next one.

#include <cstdint>
#include <vector>

struct model_s;

namespace cse {
namespace smoothlight {

// A part of the border of a surface that another surface has. Luxels are counted from the first one of the lit surface,
// so its border lies at -1 and at its width or height. The bounds are included and can reach into the lit surface.
struct BorderSource {
    int surface; // In the map.
    // Luxel (x, y) of the lit surface is luxel firstLuxel + x * columnStep + y * rowStep of the other one.
    int firstLuxel;
    short columnStep;
    short rowStep;
    short left;
    short right;
    short top;
    short bottom;
};

// A light style that reaches the border of a surface, but not the surface itself.
struct BorderStyle {
    int surface;
    std::uint8_t style;
};

struct Borders {
    std::vector<int> firstSource; // For each surface of the map, and one more for the end.
    std::vector<BorderSource> sources; // The first one that has a luxel counts.
    std::vector<BorderStyle> styles;
};

// For a map with its brush models. Needs at most about 2 MB: in a map with far more surfaces beside each other than the
// game's own maps have, the last ones get no sources.
Borders FindBorders(const model_s& map);

} // namespace smoothlight
} // namespace cse
