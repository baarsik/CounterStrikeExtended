#include "metal_drawable.h"
#include <SDL3/SDL_video.h>

namespace cse {
namespace render {
namespace {

class MetalPresentationSurface final : public PresentationSurface {
public:
    explicit MetalPresentationSurface(SDL_Window* window) : window_(window), source_(window) {}

    void Prepare(bool vsync) override {
        // Without VSync, presentation takes a drawable only when the helper thread has one ready, as an
        // OpenGL swap without VSync does not wait. With VSync, waiting for the drawable paces frames.
        source_.SetPrefetching(!vsync);
    }

    bool AcquireWaits() const override {
        return !source_.Prefetching();
    }

    SurfaceVisibility QueryVisibility() const override {
        MetalWindowVisibility window;
        SurfaceVisibility visibility;
        visibility.known = QueryMetalWindowVisibility(window_, window);
        visibility.visible = window.visible;
        visibility.minimized = window.miniaturized;
        visibility.unoccluded = window.occlusionVisible;
        return visibility;
    }

    float RefreshRateLimit() const override {
        // When a window presents far more frames than its display shows, macOS delivers input to the application late.
        // Wheel events took 10 to 60 ms and at worst more than 150 ms, instead of about 3 ms.
        const auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
        return mode ? mode->refresh_rate : 0.0f;
    }

    std::uint64_t ConsecutiveMisses() const override {
        return source_.ConsecutiveMisses();
    }

    std::uint64_t HelperMisses() const override {
        return source_.HelperMisses();
    }

private:
    SDL_Window* window_;
    MetalDrawableSource source_;
};

}

std::unique_ptr<PresentationSurface> CreateMetalPresentationSurface(SDL_Window* window) {
    return std::make_unique<MetalPresentationSurface>(window);
}

}
}
