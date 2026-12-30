#pragma once

// Which lamps of the map the view shows that is being drawn.

#include "bloom_world.h"
#include "render/native/bloom_lamps.h"

namespace cse {
namespace bloom {

// More than any view of a stock map has. The work of the renderer grows with the square of the corners of a lamp.
constexpr std::size_t kMostLampsInView = 2048;
constexpr std::size_t kMostCornersInView = 16384;

// Call it after the world has been drawn, which marks its visible surfaces and completes the list of the visible
// entities. A lamp whose entity is broken or hidden is not on that list. One that shows the texture of a lamp that is
// off is left out here, and one that is only dark is dark in the scene.
void AddVisibleLamps(const WorldLamps& world, BloomLamps& lamps);

} // namespace bloom
} // namespace cse
