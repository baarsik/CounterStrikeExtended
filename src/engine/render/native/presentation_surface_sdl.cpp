#include "presentation_surface.h"
#include <SDL3/SDL_video.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#ifdef __APPLE__
#include "metal_drawable.h"
#endif

namespace cse {
namespace render {
namespace {

// SDL's Direct3D 12 and Vulkan drivers own the swapchain. Waiting to acquire an image waits for the GPU to finish an
// older frame, not for the display, so it is right with and without VSync.
class SdlPresentationSurface final : public PresentationSurface {
public:
    explicit SdlPresentationSurface(SDL_Window* window) : window_(window) {}

    void Prepare(bool) override {}

    bool AcquireWaits() const override {
        return true;
    }

    SurfaceVisibility QueryVisibility() const override {
        SurfaceVisibility visibility;
#ifdef _WIN32
        const auto handle = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window_),
            SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        if (handle) {
            visibility.known = true;
            visibility.visible = IsWindowVisible(handle) != FALSE;
            visibility.minimized = IsIconic(handle) != FALSE;
            // Windows does not report a covered window, and presenting to one is harmless.
            visibility.unoccluded = visibility.visible && !visibility.minimized;
        }
#endif
        return visibility;
    }

    float RefreshRateLimit() const override {
        return 0.0f;
    }

    std::uint64_t ConsecutiveMisses() const override {
        return 0;
    }

    std::uint64_t HelperMisses() const override {
        return 0;
    }

private:
    [[maybe_unused]] SDL_Window* window_;
};

}

std::unique_ptr<PresentationSurface> CreatePresentationSurface(Backend backend, SDL_Window* window) {
#ifdef __APPLE__
    if (backend == Backend::Metal) {
        return CreateMetalPresentationSurface(window);
    }
#endif
    static_cast<void>(backend);
    return std::make_unique<SdlPresentationSurface>(window);
}

}
}
