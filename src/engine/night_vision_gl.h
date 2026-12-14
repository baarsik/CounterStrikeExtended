#pragma once

#include "night_vision_policy.h"
#include <memory>
#include <string>

namespace cse {
namespace render {

// OpenGL phosphor night vision pass chain. Owns its programs and render targets; uses no engine symbols.
class NightVisionGl {
public:
    NightVisionGl();
    ~NightVisionGl();
    NightVisionGl(const NightVisionGl&) = delete;
    NightVisionGl& operator=(const NightVisionGl&) = delete;

    // The owning context must be current. Loads entry points and compiles programs once; false is sticky
    // (except for a missing context, which is reported but not remembered).
    bool Supported();
    // Processes the rectangle (GL window coordinates, bottom-left origin) of the current draw framebuffer in place.
    bool Apply(const nightvision::Frame& frame, int x, int y, int width, int height);
    // Why Supported() or Apply() last failed (missing extension, shader info log, incomplete framebuffer).
    const std::string& LastError() const;
    void Shutdown(); // The owning context must be current.

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace render
} // namespace cse
