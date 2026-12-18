#include "RadarDraw.h"

#include <algorithm>

#include "main.h"
#include "NativeSdk.h"

#include "hud/radar/integration/Performance.h"

#include <glad/glad.h>
#include <ncl_gl/loader.h>
#include <ncl_math/aabb.h>
#include <ncl_math/vec3.h>

#include "hud/radar/render/RadarDrawInternal.h"

namespace {
constexpr float kMapEdgeFeatherPixels = 1.5f;
} // namespace

bool RadarDrawContext::CheckMaskAvailable() {
    if (NativeRadar_Renderer()) {
        return (NativeRadar_RendererState().capabilities & CSE_RADAR_CAP_MAP_TEXTURE) != 0;
    }
    EnsurePrograms();

    return GetMaskProgram().ok;
}

void RadarDrawContext::ClampBoundTexture() {
    if (!ncl_gl::EnsureLoaded() || GLAD_GL_VERSION_2_0 == 0) {
        return;
    }

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

bool RadarDrawContext::BeginMask(ncl_math::Vector2 center, float radius, float feather, float gamma, bool square) {
    if (!CheckMaskAvailable()) {
        return false;
    }

    ncl_gl::Program& mask = GetMaskProgram();
    UseProgram(mask.prog);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskMode], 0.0f);
    glUniform2f(mask.loc[RadarDrawUniform::kMaskCenter], center.x, center.y);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskRadius], radius);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskFeather], feather);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskGamma], gamma);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskPremultiplied], 0.0f);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskAlphaAa], 0.0f);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskSquare], square ? 1.0f : 0.0f);
    ApplyFade(mask.loc[RadarDrawUniform::kMaskFadeColor], mask.loc[RadarDrawUniform::kMaskFadeAmt]);

    return true;
}

bool RadarDrawContext::BeginMaskRing(ncl_math::Vector2 center, float outer, float inner, float feather,
                                     ncl_math::ColorF color, bool square) {
    if (!CheckMaskAvailable()) {
        return false;
    }

    ncl_gl::Program& mask = GetMaskProgram();
    UseProgram(mask.prog);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskMode], 1.0f);
    glUniform2f(mask.loc[RadarDrawUniform::kMaskCenter], center.x, center.y);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskRadius], outer);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskRingInner], inner);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskFeather], feather);
    glUniform1f(mask.loc[RadarDrawUniform::kMaskSquare], square ? 1.0f : 0.0f);
    glUniform4f(mask.loc[RadarDrawUniform::kMaskRingColor], color.r, color.g, color.b, color.a);
    ApplyFade(mask.loc[RadarDrawUniform::kMaskFadeColor], mask.loc[RadarDrawUniform::kMaskFadeAmt]);

    return true;
}

void RadarDrawContext::EndMask() {
    UseProgram(0);
}

void RadarDrawContext::DrawMapTexture(unsigned int tex, std::span<const float, 8> xy, std::span<const float, 8> uv,
                                      ncl_math::ColorF color, ncl_math::Vector2 center, float radius, bool square,
                                      bool smoothing) {
    if (!BeginMask(center, radius, kMapEdgeFeatherPixels, 0.0f, square)) {
        return;
    }

    GLint prev_unit = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_unit);
    glActiveTexture(GL_TEXTURE0);
    GLint prev_tex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glEnable(GL_TEXTURE_2D);
    glUniform1f(GetMaskProgram().loc[RadarDrawUniform::kMaskPremultiplied], 1.0f);
    glUniform1f(GetMaskProgram().loc[RadarDrawUniform::kMaskAlphaAa], smoothing ? 1.0f : 0.0f);
    SetBlend(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    glColor4f(color.r * color.a, color.g * color.a, color.b * color.a, color.a);
    glBegin(GL_QUADS);

    for (int i = 0; i < 4; i++) {
        glTexCoord2f(uv[i * 2], uv[i * 2 + 1]);
        glVertex2f(xy[i * 2], xy[i * 2 + 1]);
    }

    glEnd();
    SetBlend(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    EndMask();
    // See FlushBatch: restore rather than unbind, for the engine's bind cache.
    glBindTexture(GL_TEXTURE_2D, (GLuint)prev_tex);
    glActiveTexture((GLenum)prev_unit);
    glColor4ub(255, 255, 255, 255);
}

void RadarDrawContext::DrawOverviewTexture(CseRadarMapTextureDraw draw) {
    const auto* service = NativeRadar_Renderer();
    if (!service) {
        return;
    }
    FlushPrims();
    draw.size = sizeof(draw);
    draw.rendererEpoch = NativeRadar_RendererState().rendererEpoch;
    draw.hud = NativeRadar_HudSpace();
    if (draw.mode != CSE_RADAR_MAP_PLAIN_OVERVIEW) {
        draw.fade = {{fade_color_.r, fade_color_.g, fade_color_.b}, fade_amt_};
    }
    NativeRadar_ReportRenderResult("map texture", service->DrawMapTexture(&draw));
}

void RadarDrawContext::DrawMapTexture(CseRadarTexture texture, std::span<const float, 8> xy,
    std::span<const float, 8> uv, ncl_math::ColorF color, ncl_math::Vector2 center, float radius, bool square,
    bool smoothing) {
    CseRadarMapTextureDraw draw{};
    draw.mode = CSE_RADAR_MAP_PREMULTIPLIED_IMAGE;
    draw.texture = texture;
    draw.modulation[0] = color.r;
    draw.modulation[1] = color.g;
    draw.modulation[2] = color.b;
    draw.modulation[3] = color.a;
    draw.mask = {{center.x, center.y}, radius, kMapEdgeFeatherPixels,
        static_cast<std::uint32_t>(square ? CSE_RADAR_SHAPE_SQUARE : CSE_RADAR_SHAPE_CIRCLE), 0};
    draw.alphaAa = smoothing ? 1 : 0;
    draw.vertexCount = 4;
    for (unsigned index = 0; index < draw.vertexCount; ++index) {
        draw.vertices[index] = {{xy[index * 2], xy[index * 2 + 1]}, {uv[index * 2], uv[index * 2 + 1]}};
    }
    DrawOverviewTexture(draw);
}
