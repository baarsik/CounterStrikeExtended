#pragma once

#include <cstdint>

namespace cse {
namespace render {

// What the following draws do to the alpha of the 8-bit scene. Their colors stay the same.
enum class SceneAlpha : std::uint8_t {
    Usual, // As on OpenGL. The scene shows no alpha, so it can be anything.
    Kept,  // Nothing writes it.
    Smoke  // What is blended over the scene takes the share of the light behind it that it hides.
};

}
}
