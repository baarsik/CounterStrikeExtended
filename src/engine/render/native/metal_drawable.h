#pragma once

#include "presentation_surface.h"
#include <cstdint>
#include <memory>

namespace cse {
namespace render {
// AppKit's current view of a window, read when asked instead of from cached window events.
struct MetalWindowVisibility {
    bool visible = false;
    bool miniaturized = false;
    bool occlusionVisible = false;
};

int MetalDrawableCount(SDL_Window* window);
bool SetMetalDrawableCount(SDL_Window* window, int count);
bool QueryMetalWindowVisibility(SDL_Window* window, MetalWindowVisibility& visibility);

// Supplies a window's drawables to SDL's Metal swapchain. While prefetching, a helper thread waits
// in CAMetalLayer nextDrawable and keeps one drawable ready, so the render thread takes a drawable
// only when one is available instead of waiting for the compositor. Otherwise SDL waits for the
// layer's next drawable as usual. Every call except the constructor and destructor is made on the
// thread that acquires swapchain textures.
class MetalDrawableSource {
public:
    explicit MetalDrawableSource(SDL_Window* window);
    ~MetalDrawableSource();
    MetalDrawableSource(const MetalDrawableSource&) = delete;
    MetalDrawableSource& operator=(const MetalDrawableSource&) = delete;

    void SetPrefetching(bool prefetching);
    // False when the window has no single CAMetalLayer to supply; SDL then acquires drawables itself.
    bool Prefetching() const;
    // Consecutive requests for which the layer supplied no drawable, on either thread.
    std::uint64_t ConsecutiveMisses() const;
    // Requests the helper thread has made since construction for which the layer supplied no drawable.
    std::uint64_t HelperMisses() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

// Create after SDL's Metal driver has claimed the window and added its layer.
std::unique_ptr<PresentationSurface> CreateMetalPresentationSurface(SDL_Window* window);
}
}
