#pragma once

#include "../public/vgui_backdrop.h"
#include <cstddef>
#include <memory>

namespace cse {
namespace ui {
struct GlassMaterial;

// Context-owned, shared scene blur. Capture is called before HUD/VGUI foreground painting.
// Draw requests capture for the next frame; the first visible frame uses the caller's fallback.
class BackgroundBlur {
public:
    BackgroundBlur();
    ~BackgroundBlur();
    BackgroundBlur(const BackgroundBlur&) = delete;
    BackgroundBlur& operator=(const BackgroundBlur&) = delete;

    void BeginFrame();
    bool Capture(int x, int y, int width, int height);
    // Replaces this frame's capture with what the framebuffer shows by now, for panels drawn later in the frame. It
    // runs only if this frame's capture was requested, and otherwise changes nothing. Requests for the next frame stay.
    bool Recapture(int x, int y, int width, int height);
    // Puts what the framebuffer shows by now within these surfaces into this frame's capture, for panels drawn later in
    // the frame. The rest of the capture stays as it was. The rectangles are screen pixels, as in Draw. Without a
    // capture in this frame nothing happens.
    bool CaptureSurfaces(const BackdropRect* surfaces, std::size_t count, int screenWidth, int screenHeight);
    // A positive ceiling clamps each channel of the darkened backdrop before compositing. A material selects the
    // shader composite (anti-aliased outline, and the liquid optics when it is liquid); contexts without GLSL keep
    // the fixed-function flat composite.
    bool Draw(const BackdropRect& panel, const BackdropRect& clip, int screenWidth, int screenHeight,
        const BackdropStyle& style, float radius = 0.0f, float ceiling = 0.0f,
        const GlassMaterial* material = nullptr);
    void Shutdown(); // Must run while the owning context is current.

private:
    struct Impl;

    bool CaptureScene(int x, int y, int width, int height);

    std::unique_ptr<Impl> impl_;
};

} // namespace ui
} // namespace cse
