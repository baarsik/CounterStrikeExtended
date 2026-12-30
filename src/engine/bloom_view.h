#pragma once

// Which lamps of the map the view shows that is being drawn.

#include "bloom_world.h"
#include "render/native/bloom_lamps.h"

namespace cse {
namespace bloom {

// All lamps that a map can have. Only a server that shows the same part of a map as several entities can ask for more.
constexpr std::size_t kMostLampsInView = kMostSurfaceLamps + kMostSpriteLamps;
constexpr std::size_t kMostCornersInView = kMostSurfaceLampCorners + kMostSpriteLamps;

// Call it after the world has been drawn, which marks its visible surfaces and completes the list of the visible
// entities. A lamp whose entity is broken or hidden is not on that list. One that shows the texture of a lamp that is
// off is left out here, and one that is only dark is dark in the scene.
void AddVisibleLamps(const WorldLamps& world, BloomLamps& lamps);

} // namespace bloom
} // namespace cse
