#include "gl_effect_state.h"
#include <SDL3/SDL.h>

namespace cse {
namespace render {
namespace gl_effect {

namespace {
template<typename Function>
Function Load(const char* name, const char* alternate = nullptr) {
    SDL_FunctionPointer function = SDL_GL_GetProcAddress(name);
    if (!function && alternate) {
        function = SDL_GL_GetProcAddress(alternate);
    }
    return reinterpret_cast<Function>(function);
}
} // namespace

bool LoadFunctions(Functions& functions) {
    if (!SDL_GL_ExtensionSupported("GL_ARB_framebuffer_object") &&
        !(SDL_GL_ExtensionSupported("GL_EXT_framebuffer_object") &&
          SDL_GL_ExtensionSupported("GL_EXT_framebuffer_blit"))) {
        return false;
    }
    functions.activeTexture = Load<PFNGLACTIVETEXTUREPROC>("glActiveTexture", "glActiveTextureARB");
    functions.useProgram = Load<PFNGLUSEPROGRAMPROC>("glUseProgram");
    functions.bindBuffer = Load<PFNGLBINDBUFFERPROC>("glBindBuffer", "glBindBufferARB");
    functions.blendEquation = Load<PFNGLBLENDEQUATIONPROC>("glBlendEquation", "glBlendEquationEXT");
    functions.genFramebuffers = Load<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffers", "glGenFramebuffersEXT");
    functions.deleteFramebuffers = Load<PFNGLDELETEFRAMEBUFFERSPROC>("glDeleteFramebuffers", "glDeleteFramebuffersEXT");
    functions.bindFramebuffer = Load<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer", "glBindFramebufferEXT");
    functions.framebufferTexture = Load<PFNGLFRAMEBUFFERTEXTURE2DPROC>(
        "glFramebufferTexture2D", "glFramebufferTexture2DEXT");
    functions.checkFramebuffer = Load<PFNGLCHECKFRAMEBUFFERSTATUSPROC>(
        "glCheckFramebufferStatus", "glCheckFramebufferStatusEXT");
    functions.blitFramebuffer = Load<PFNGLBLITFRAMEBUFFERPROC>("glBlitFramebuffer", "glBlitFramebufferEXT");
    functions.rectangleTextures = SDL_GL_ExtensionSupported("GL_ARB_texture_rectangle") ||
        SDL_GL_ExtensionSupported("GL_EXT_texture_rectangle");
    return functions.activeTexture && functions.useProgram && functions.bindBuffer && functions.blendEquation &&
        functions.genFramebuffers &&
        functions.deleteFramebuffers && functions.bindFramebuffer && functions.framebufferTexture &&
        functions.checkFramebuffer && functions.blitFramebuffer;
}

// Preserve actual driver state so engine texture caches remain valid as well.
StateGuard::StateGuard(const Functions& functions) : gl_(functions) {
    glGetIntegerv(GL_MATRIX_MODE, &matrixMode_);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program_);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer_);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer_);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer_);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    gl_.useProgram(0);
    gl_.blendEquation(GL_FUNC_ADD);
    gl_.bindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    GLint textureUnits = 0;
    glGetIntegerv(GL_MAX_TEXTURE_UNITS, &textureUnits);
    for (GLint unit = 0; unit < textureUnits; ++unit) {
        gl_.activeTexture(GL_TEXTURE0 + unit);
        glDisable(GL_TEXTURE_1D);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_TEXTURE_3D);
        glDisable(GL_TEXTURE_CUBE_MAP);
        if (gl_.rectangleTextures) {
            glDisable(GL_TEXTURE_RECTANGLE);
        }
    }
    gl_.activeTexture(GL_TEXTURE0);
    glMatrixMode(GL_TEXTURE);
    glPushMatrix();
    glLoadIdentity();
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_COLOR_SUM);
    glDisable(GL_POLYGON_STIPPLE);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glDisable(GL_SAMPLE_ALPHA_TO_ONE);
    glDisable(GL_SAMPLE_COVERAGE);
    GLint clipPlanes = 0;
    glGetIntegerv(GL_MAX_CLIP_PLANES, &clipPlanes);
    for (GLint plane = 0; plane < clipPlanes; ++plane) {
        glDisable(GL_CLIP_PLANE0 + plane);
    }
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_GEN_R);
    glDisable(GL_TEXTURE_GEN_Q);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glShadeModel(GL_SMOOTH);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
}

StateGuard::~StateGuard() {
    // The constructor pushed the texture matrix of unit 0; glPopAttrib restores the caller's active unit afterwards.
    gl_.activeTexture(GL_TEXTURE0);
    glMatrixMode(GL_TEXTURE);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(matrixMode_);
    gl_.bindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer_);
    gl_.bindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFramebuffer_);
    gl_.bindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer_);
    gl_.useProgram(program_);
    glPopAttrib();
}

void Quad(float left, float top, float right, float bottom, float s0, float t0, float s1, float t1) {
    glBegin(GL_QUADS);
    glTexCoord2f(s0, t0);
    glVertex2f(left, top);
    glTexCoord2f(s1, t0);
    glVertex2f(right, top);
    glTexCoord2f(s1, t1);
    glVertex2f(right, bottom);
    glTexCoord2f(s0, t1);
    glVertex2f(left, bottom);
    glEnd();
}
} // namespace gl_effect
} // namespace render
} // namespace cse
