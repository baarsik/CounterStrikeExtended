#pragma once

#include <cstdint>

namespace cse {
namespace render {

// How the following draws hide the steps between two levels of the 8-bit scene.
enum class SmoothColor : std::uint8_t {
    Off,
    Noise,        // Opaque 3D surfaces get noise of less than half a level.
    NoiseAndLight // Every surface also reads the light in texture unit 1 smoothly.
};

}
}
