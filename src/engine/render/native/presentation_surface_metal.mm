#include "metal_drawable.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_video.h>

namespace cse {
namespace render {
namespace {

constexpr int kDoubleBufferedDrawables = 2;

class MetalPresentationSurface final : public PresentationSurface {
public:
    explicit MetalPresentationSurface(SDL_Window* window) : window_(window),
        defaultDrawableCount_(MetalDrawableCount(window)), drawableCount_(defaultDrawableCount_), source_(window) {}

    void Prepare(SDL_GPUDevice* device, bool vsync) override {
        // Without VSync, presentation takes a drawable only when the helper thread has one ready, as an
        // OpenGL swap without VSync does not wait. With VSync, waiting for the drawable paces frames.
        source_.SetPrefetching(!vsync);
        if (defaultDrawableCount_ <= kDoubleBufferedDrawables) {
            return;
        }
        constexpr auto kUntitled = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS;
        const bool titledImmediate = !vsync && (SDL_GetWindowFlags(window_) & kUntitled) == 0;
        // A two-drawable pool substantially reduces waits on titled immediate-mode Cocoa windows.
        // A prefetching source does not wait on the render thread and keeps the default pool.
        const bool doubleBuffered = titledImmediate && !source_.Prefetching();
        const int requested = doubleBuffered ? kDoubleBufferedDrawables : defaultDrawableCount_;
        if (drawableCount_ != requested && SDL_WaitForGPUIdle(device) && SetMetalDrawableCount(window_, requested)) {
            drawableCount_ = requested;
        }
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

    std::uint64_t ConsecutiveMisses() const override {
        return source_.ConsecutiveMisses();
    }

    std::uint64_t HelperMisses() const override {
        return source_.HelperMisses();
    }

private:
    SDL_Window* window_;
    int defaultDrawableCount_;
    int drawableCount_;
    MetalDrawableSource source_;
};

}

std::unique_ptr<PresentationSurface> CreateMetalPresentationSurface(SDL_Window* window) {
    return std::make_unique<MetalPresentationSurface>(window);
}

}
}
