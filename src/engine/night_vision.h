#pragma once

// Engine side of the optional CSENightVision001 service: holds the client's per-frame request and applies the
// phosphor pass chain to the main view, before screen fades.

#include "night_vision_policy.h"

namespace cse {
namespace nightvision {

// Applies the current request to the rectangle (GL window coordinates, bottom-left origin) of the main view.
void ApplyToView(int x, int y, int width, int height);
// Whether the view that is being drawn is seen through night vision of any style. Changes nothing.
bool IsOn();
// Releases OpenGL resources and forgets the request, adaptation and unavailable mark.
void Shutdown();

#if defined(CSE_ENABLE_GPU_RENDERER)
// SDL_GPU bridge (night_vision_gpu.cpp). GPU resources retire with their session.
enum class GpuPass {
    Applied,
    Skipped, // No session or scene texture yet, or the rectangle lies outside the current scene: try next frame.
    Failed,  // Pipeline, device or allocation failure.
};

bool GpuNightVisionAvailable();
GpuPass ApplyGpuNightVision(const Frame& frame, int x, int y, int width, int height);
#endif

} // namespace nightvision
} // namespace cse
