#pragma once

#include "../backend_selection.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <memory>

namespace cse {
namespace render {

// The window system's current view of a window, read when asked instead of from SDL's cached events.
struct SurfaceVisibility {
    bool known = false;
    bool visible = false;
    bool minimized = false;
    bool unoccluded = false;
};

// Platform behavior around acquiring a window's swapchain images. Create it, destroy it and query the visibility and
// the refresh rate on the window's thread. The other calls belong to the thread that acquires.
class PresentationSurface {
public:
    virtual ~PresentationSurface() = default;
    // Called before each acquisition with the pacing in effect.
    virtual void Prepare(bool vsync) = 0;
    // False when a helper supplies images, so an image that is not ready is skipped instead of waited for.
    virtual bool AcquireWaits() const = 0;
    virtual SurfaceVisibility QueryVisibility() const = 0;
    // The refresh rate of the window's display if showing more frames than that does harm. Zero without such a limit
    // or when the rate is unknown.
    virtual float RefreshRateLimit() const = 0;
    // Consecutive and total images the helper asked for and did not get. Zero without a helper.
    virtual std::uint64_t ConsecutiveMisses() const = 0;
    virtual std::uint64_t HelperMisses() const = 0;
};

// Create after the device has claimed the window.
std::unique_ptr<PresentationSurface> CreatePresentationSurface(Backend backend, SDL_Window* window);

}
}
