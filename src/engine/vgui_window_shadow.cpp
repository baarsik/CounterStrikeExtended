#include "vgui_window_shadow.h"
#include "../public/vgui_smoked_glass.h"
#include "glquake.h"
#include "render/backend.h"
#include "vgui2/BaseUISurface.h"
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

extern BaseUISurface g_BaseUISurface;

namespace cse {
namespace radar {
std::uint64_t GraphicsGeneration();
}

namespace ui {
namespace {
// At least as many texels as the largest corner slice has pixels, and a power of two for renderers that need one.
constexpr int TextureSide = 64;
static_assert(TextureSide >= ShadowSpread + SurfaceRadius, "The shadow's corner is never magnified");

// The image of the shadow's corner. It is drawn once for each graphics device or context; textures of a retired one
// are gone with it, and their names may already belong to something else.
class CornerTexture {
public:
    // Leaves the texture bound. Returns false when the renderer has no texture to give.
    bool Bind() {
        const std::uint64_t current = radar::GraphicsGeneration();
        if (name_ != 0 && generation_ == current) {
            qglBindTexture(GL_TEXTURE_2D, name_);
            return true;
        }
        name_ = 0;
        qglGenTextures(1, &name_);
        if (name_ == 0) {
            return false;
        }
        generation_ = current;
        qglBindTexture(GL_TEXTURE_2D, name_);
        Upload();
        return true;
    }

private:
    static void Upload() {
        constexpr std::size_t PixelBytes = 4;
        constexpr std::size_t AlphaByte = 3;
        constexpr float TexelCenter = 0.5f;
        std::array<std::uint8_t, TextureSide * TextureSide * PixelBytes> pixels{};
        for (int row = 0; row < TextureSide; ++row) {
            for (int column = 0; column < TextureSide; ++column) {
                const float coverage = ShadowCornerCoverage((column + TexelCenter) / TextureSide,
                    (row + TexelCenter) / TextureSide);
                const std::size_t texel = static_cast<std::size_t>(row * TextureSide + column) * PixelBytes;
                pixels[texel + AlphaByte] = static_cast<std::uint8_t>(std::lround(coverage * MaximumColor));
            }
        }
        qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, static_cast<GLfloat>(GL_LINEAR));
        qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, static_cast<GLfloat>(GL_LINEAR));
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, TextureSide, TextureSide, 0, GL_RGBA, GL_UNSIGNED_BYTE,
            pixels.data());
    }

    GLuint name_ = 0;
    std::uint64_t generation_ = 0;
};

CornerTexture cornerTexture;

void SetCapability(GLenum capability, GLboolean enabled) {
    if (enabled) {
        qglEnable(capability);
    } else {
        qglDisable(capability);
    }
}

// Draws in screen pixels instead of the panel's own, and puts back what the panel's painting relies on. The surface
// keeps its colour, its texture and its clip rectangle in variables of its own, which nothing here changes. The blend
// function and the texture environment stay at the values that every VGUI painter uses.
class ScreenDrawing {
public:
    ScreenDrawing()
        : texture_(qglIsEnabled(GL_TEXTURE_2D)), blend_(qglIsEnabled(GL_BLEND)),
          alphaTest_(qglIsEnabled(GL_ALPHA_TEST)) {
        qglGetIntegerv(GL_TEXTURE_BINDING_2D, &binding_);
        qglGetFloatv(GL_CURRENT_COLOR, color_.data());
        // The surface leaves the model view matrix selected while a panel paints.
        qglPushMatrix();
        qglLoadIdentity();
        qglEnable(GL_TEXTURE_2D);
        qglEnable(GL_BLEND);
        qglDisable(GL_ALPHA_TEST);
        qglBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        qglTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, static_cast<GLfloat>(GL_MODULATE));
    }

    ~ScreenDrawing() {
        qglPopMatrix();
        qglBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(binding_));
        qglColor4f(color_[0], color_[1], color_[2], color_[3]);
        SetCapability(GL_ALPHA_TEST, alphaTest_);
        SetCapability(GL_BLEND, blend_);
        SetCapability(GL_TEXTURE_2D, texture_);
    }

    ScreenDrawing(const ScreenDrawing&) = delete;
    ScreenDrawing& operator=(const ScreenDrawing&) = delete;

private:
    GLboolean texture_;
    GLboolean blend_;
    GLboolean alphaTest_;
    GLint binding_ = 0;
    std::array<GLfloat, 4> color_{};
};

void DrawSlice(const ShadowSlice& slice) {
    const float left = static_cast<float>(slice.rect.x);
    const float top = static_cast<float>(slice.rect.y);
    const float right = static_cast<float>(slice.rect.x + slice.rect.width);
    const float bottom = static_cast<float>(slice.rect.y + slice.rect.height);
    if (render::SubmitBackendQuad({{left, top, right, bottom}}, {{slice.s0, slice.t0, slice.s1, slice.t1}})) {
        return;
    }
    qglBegin(GL_QUADS);
    qglTexCoord2f(slice.s0, slice.t0);
    qglVertex2f(left, top);
    qglTexCoord2f(slice.s1, slice.t0);
    qglVertex2f(right, top);
    qglTexCoord2f(slice.s1, slice.t1);
    qglVertex2f(right, bottom);
    qglTexCoord2f(slice.s0, slice.t1);
    qglVertex2f(left, bottom);
    qglEnd();
}
} // namespace

void DrawWindowShadow(const BackdropRect& bounds, float radius) {
    if (bounds.width <= 0 || bounds.height <= 0) {
        return;
    }
    int screenWidth = 0;
    int screenHeight = 0;
    g_BaseUISurface.GetScreenSize(screenWidth, screenHeight);
    // Text of the panels below is still queued and must not land on top of the shadow.
    g_BaseUISurface.DrawFlushText();
    const ScreenDrawing drawing;
    if (!cornerTexture.Bind()) {
        return;
    }
    qglColor4f(0.0f, 0.0f, 0.0f, ShadowOpacity);
    VisitWindowShadow(bounds, radius, ShadowMetricsFor(screenHeight), DrawSlice);
}

} // namespace ui
} // namespace cse
