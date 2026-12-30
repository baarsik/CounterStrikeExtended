#pragma once

// Writes the light of a surface into a light page with twice the size of a lightmap. Each luxel becomes 2 x 2 texels
// that lie a quarter of a luxel beside it, so a surface needs no border in the page and its texture coordinates stay as
// they are. The outer texels also hold a part of the light just outside the surface. Two pieces of one wall that know
// the same light around their shared edge get the same light on it. It knows nothing about the engine or a graphics
// API.

#include <cstdint>

namespace cse {
namespace smoothlight {

constexpr int ColorChannels = 3;
constexpr int TexelsPerLuxel = 2; // Along each axis.
constexpr int MostLuxels = 18 * 18; // Of one surface. A long, narrow surface can have more than 18 along one axis.
// With one more luxel on each side. A single row or column needs the most room.
constexpr int MostBorderedLuxels = (MostLuxels + 2) * (1 + 2);

// Red, green and blue from the engine's light table, 0 to 1023.
struct Luxel {
    std::uint16_t color[ColorChannels];
};

// Just outside a surface, where nothing gives the light. The writer continues the light of the surface instead.
constexpr std::uint16_t UnknownLight = 0xffff;
constexpr Luxel UnknownLuxel = {{UnknownLight, UnknownLight, UnknownLight}};

// Four bytes for each texel, red in the lowest bits, and always opaque.
enum class PageFormat {
    RGBA8,
    RGB10A2,
};

// Fills 2 * width x 2 * height texels for a surface with width x height luxels, at most MostLuxels. The luxels come row
// by row with one more on each side, so (width + 2) x (height + 2). Only those can be UnknownLuxel. The stride is in
// texels.
void WriteBlock(const Luxel* luxels, int width, int height, PageFormat format, std::uint32_t* texels, int stride);

} // namespace smoothlight
} // namespace cse
