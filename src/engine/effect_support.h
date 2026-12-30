#pragma once

// What a renderer can tell about an effect that reads the depth of the scene.

namespace cse {

enum class EffectSupport {
    // The scene has no size yet. The game never sees this, because a renderer starts with a scene and keeps it while
    // the window has no pixels.
    Undecided,
    Yes,
    No,
    // The depth of the scene cannot be read with its number of samples, but with one it could.
    OnlyWithoutAntialiasing,
};

} // namespace cse
