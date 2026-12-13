#pragma once

#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

namespace cse {
namespace render {
namespace gl_effect {
struct Functions {
    PFNGLACTIVETEXTUREPROC activeTexture = nullptr;
    PFNGLUSEPROGRAMPROC useProgram = nullptr;
    PFNGLBINDBUFFERPROC bindBuffer = nullptr;
    PFNGLBLENDEQUATIONPROC blendEquation = nullptr;
    PFNGLGENFRAMEBUFFERSPROC genFramebuffers = nullptr;
    PFNGLDELETEFRAMEBUFFERSPROC deleteFramebuffers = nullptr;
    PFNGLBINDFRAMEBUFFERPROC bindFramebuffer = nullptr;
    PFNGLFRAMEBUFFERTEXTURE2DPROC framebufferTexture = nullptr;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC checkFramebuffer = nullptr;
    PFNGLBLITFRAMEBUFFERPROC blitFramebuffer = nullptr;
    bool rectangleTextures = false;
};

// Returns false when the context lacks the framebuffer object support the scene effects need.
bool LoadFunctions(Functions& functions);

// Saves the driver state a scene effect touches, resets it to a known baseline and restores it on destruction.
class StateGuard {
public:
    explicit StateGuard(const Functions& functions);
    ~StateGuard();

private:
    const Functions& gl_;
    GLint matrixMode_ = GL_MODELVIEW;
    GLint program_ = 0;
    GLint readFramebuffer_ = 0;
    GLint drawFramebuffer_ = 0;
    GLint unpackBuffer_ = 0;
};

void Quad(float left, float top, float right, float bottom, float s0, float t0, float s1, float t1);
} // namespace gl_effect
} // namespace render
} // namespace cse
