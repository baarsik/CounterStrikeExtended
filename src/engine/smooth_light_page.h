#pragma once

// Writes the light of a surface into a light page with twice the size of the old one. Each luxel becomes 2 x 2 texels
// that lie a quarter of a luxel beside it, so a surface needs no border and its texture coordinates stay as they are.
// It knows nothing about the engine or a graphics API.

#include <cstdint>

namespace cse {
namespace smoothlight {

constexpr int ColorChannels = 3;
constexpr int TexelsPerLuxel = 2; // Along each axis.
constexpr int MostLuxels = 18 * 18; // Of one surface. A long, narrow surface can have more than 18 along one axis.

// Red, green and blue from the engine's light table, 0 to 1023.
struct Luxel {
    std::uint16_t color[ColorChannels];
};

// Four bytes for each texel, red in the lowest bits, and always opaque.
enum class PageFormat {
    RGBA8,
    RGB10A2,
};

// Fills 2 * width x 2 * height texels from width x height luxels, at most MostLuxels. The stride is in texels.
void WriteBlock(const Luxel* luxels, int width, int height, PageFormat format, std::uint32_t* texels, int stride);

} // namespace smoothlight
} // namespace cse
