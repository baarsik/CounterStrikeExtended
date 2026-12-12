#pragma once

struct SDL_Window;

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
}
}
