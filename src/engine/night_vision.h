#pragma once

// Engine side of the optional CSENightVision001 service: holds the client's per-frame request and applies the
// phosphor pass chain to the main view, before screen fades.

#include "night_vision_policy.h"

namespace cse {
namespace nightvision {

// Marks whether R_RenderView is drawing the first (main) view of the frame.
void SetMainView(bool mainView);
// Applies the current request to the rectangle (GL window coordinates, bottom-left origin) of the main view.
void ApplyToView(int x, int y, int width, int height);
// Releases OpenGL resources and forgets the request, adaptation and unavailable mark.
void Shutdown();

#if defined(CSE_ENABLE_METAL)
// Metal bridge (night_vision_metal.cpp). Metal resources retire with their session.
enum class MetalPass {
    Applied,
    Skipped, // No session or scene texture yet, or the rectangle lies outside the current scene: try next frame.
    Failed,  // Pipeline, device or allocation failure.
};

bool MetalNightVisionAvailable();
MetalPass ApplyMetalNightVision(const Frame& frame, int x, int y, int width, int height);
#endif

} // namespace nightvision
} // namespace cse
