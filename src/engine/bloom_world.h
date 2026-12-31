#pragma once

// The lamps of the loaded map for bloom: copies what bloom_map.h asks for from the engine's own map, and says which
// surfaces and sprites it found.

#include "bloom_map.h"

#include <cstddef>
#include <cstdint>
#include <vector>

struct model_s;
struct msurface_s;
struct texture_s;

namespace cse {
namespace bloom {

// The texels of a texture are in memory only while its map is loaded, so their look is remembered from then on. A new
// map of the client forgets those of the last one.
void ForgetTextures();
// texels and palette as in the map file.
void RememberTexture(const texture_s& texture, const std::uint8_t* texels, const std::uint8_t* palette);
// Dark for a texture that nobody has remembered.
TextureLook LookOf(const texture_s& texture);

struct WorldLamp {
    const msurface_s* surface = nullptr;
    std::vector<std::size_t> corners; // Those of its polygon to draw, at most kMostLampCorners.
};

struct WorldLamps {
    // Of the world and of the brush models inside the map, in the order of the map.
    std::vector<WorldLamp> surfaces;
    std::vector<SpriteLamp> sprites;

    bool Empty() const {
        return surfaces.empty() && sprites.empty();
    }
};

// Call it when the polygons of the surfaces exist.
WorldLamps FindWorldLamps(const model_s& world);

} // namespace bloom
} // namespace cse
