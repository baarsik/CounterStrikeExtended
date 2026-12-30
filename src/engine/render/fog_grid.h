#pragma once

#include <cstdint>

namespace cse {
namespace render {

// How the following draws use the grid of volumetric fog. Nothing does while the renderer has no grid.
enum class FogGrid : std::uint8_t {
    None,
    Surface, // Takes its fog from the grid where it has squared exponential fog today.
    Sky      // Takes the layer of the sky, whatever the fog switch says.
};

}
}
