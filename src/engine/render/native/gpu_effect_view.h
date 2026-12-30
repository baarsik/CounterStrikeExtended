#pragma once

// A view of the game as the effects that are laid over the scene need it. The engine describes it on its own thread
// (../../effect_view.h) and hands it to the rendering thread by value.

namespace cse {
namespace render {

// Pixels of the scene target, counted from its upper left corner. glViewport counts y from the bottom.
struct EffectViewport {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// Flat fog has one color, the others read the grid of the view. The shaders repeat the numbers.
enum class EffectFogKind : int { None = 0, Flat = 1, Matched = 2, Free = 3 };

// The fog in which the view shows the world.
struct EffectFog {
    EffectFogKind kind = EffectFogKind::None;
    // Of the flat fog that takes the place of a grid that is missing, too. 0 to 255.
    float color[3] = {};
    float density = 0.0f;
};

// R_SetupGL gives every view of the world this one.
constexpr float kViewNearPlane = 4.0f;

struct EffectView {
    float eye[3] = {};
    // Unit vectors, as AngleVectors gives them.
    float forward[3] = {};
    float right[3] = {};
    float up[3] = {};
    float tanHalfWidth = 0.0f;
    float tanHalfHeight = 0.0f;
    float nearPlane = kViewNearPlane;
    float farPlane = 0.0f;
    // As given to glDepthRange. The first can be the larger one.
    float depthRange[2] = {0.0f, 1.0f};
    EffectViewport viewport;
    EffectFog fog;
};

} // namespace render
} // namespace cse
