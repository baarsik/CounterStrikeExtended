#include "smooth_light.h"

#include "client.h"
#include "cse_feature_drawing.h"
#include "cvar.h"
#include "gl_model.h"
#include "glquake.h"
#include "sys.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"

#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

extern cvar_t gl_monolights;
extern qboolean envmap;

void GL_BuildLightmaps();

namespace {

using cse::render::SmoothColor;
using cse::smoothlight::PageFormat;
using cse::smoothlight::TexelsPerLuxel;

constexpr int kPageWidth = TexelsPerLuxel * BLOCK_WIDTH;
constexpr int kPageHeight = TexelsPerLuxel * BLOCK_HEIGHT;
constexpr std::size_t kPageTexels = std::size_t{kPageWidth} * kPageHeight;
constexpr int kLuxelUnitsShift = 4; // Luxels lie 16 units apart.

// cvar_t predates const strings; the engine never writes through the initial name or value pointers.
cvar_t gl_smooth_light = {const_cast<char*>("gl_smooth_light"), const_cast<char*>("1"),
    FCVAR_ARCHIVE | FCVAR_PRIVILEGED, 0.0f, nullptr};
// Whether gl_smooth_light has an effect. The engine sets this for the video options page.
cvar_t gl_smooth_light_supported = {const_cast<char*>("gl_smooth_light_supported"), const_cast<char*>("0"), 0, 0.0f,
    nullptr};

// A change is uploaded in whole rows, so the texels beside the changed surface are needed too.
std::array<std::unique_ptr<std::uint32_t[]>, MAX_LIGHTMAPS> pages;
PageFormat pageFormat = PageFormat::RGBA8;
bool hasPages = false;
bool viewMarked = false;

bool IsSupported() {
    return cse::render::UsingGpu() && !cse::render::BackendGpuSession()->SmoothColorFailure();
}

// gl_monolights stores the light in alpha, which the pages do not have.
bool IsSwitchedOn() {
    return cse::render::UsingGpu() && gl_smooth_light.value != 0.0f && gl_monolights.value == 0.0f;
}

GLenum TexelType() {
    return pageFormat == PageFormat::RGB10A2 ? GL_UNSIGNED_INT_2_10_10_10_REV : GL_UNSIGNED_BYTE;
}

} // namespace

void SmoothLight_Init() {
    Cvar_RegisterVariable(&gl_smooth_light);
    Cvar_RegisterVariable(&gl_smooth_light_supported);
    Cvar_DirectSet(&gl_smooth_light_supported, IsSupported() ? "1" : "0");
}

void SmoothLight_BeginView() {
    // An error can end the game in the middle of a view.
    SmoothLight_EndView();
    const bool supported = IsSupported();
    if (!supported && gl_smooth_light_supported.value != 0.0f) {
        Cvar_DirectSet(&gl_smooth_light_supported, "0");
    }
    const bool switchedOn = IsSwitchedOn();
    if ((switchedOn && supported) != hasPages) {
        GL_BuildLightmaps();
    }
    // The pictures for an environment map and the developer's overview are drawn as they always were.
    if (switchedOn && !envmap && !CL_IsDevOverviewMode()) {
        // After a failure this only tells the player.
        cse::render::SetBackendSmoothColor(CL_HighEffectQuality() ? SmoothColor::NoiseAndLight : SmoothColor::Noise);
        viewMarked = true;
    }
}

void SmoothLight_EndView() {
    if (viewMarked) {
        cse::render::SetBackendSmoothColor(SmoothColor::Off);
        viewMarked = false;
    }
}

void SmoothLight_BeginPages() {
    pages = {};
    hasPages = IsSwitchedOn() && IsSupported();
    if (hasPages) {
        pageFormat = cse::render::BackendGpuSession()->SamplesRgb10A2() ? PageFormat::RGB10A2 : PageFormat::RGBA8;
    }
}

bool SmoothLight_HasPages() {
    return hasPages;
}

void SmoothLight_Store(const msurface_t& surface, const cse::smoothlight::Luxel* luxels) {
    const int width = (surface.extents[0] >> kLuxelUnitsShift) + 1;
    const int height = (surface.extents[1] >> kLuxelUnitsShift) + 1;
    if (surface.light_s + width > BLOCK_WIDTH || surface.light_t + height > BLOCK_HEIGHT) {
        // Only a surface without light of its own, which has no place in a page.
        return;
    }
    std::unique_ptr<std::uint32_t[]>& page = pages[surface.lightmaptexturenum];
    if (!page) {
        page.reset(new (std::nothrow) std::uint32_t[kPageTexels]());
        if (!page) {
            Sys_Error("Not enough memory for the light of the map");
        }
    }
    const std::ptrdiff_t firstTexel = TexelsPerLuxel * (surface.light_t * kPageWidth + surface.light_s);
    cse::smoothlight::WriteBlock(luxels, width, height, pageFormat, page.get() + firstTexel, kPageWidth);
}

bool SmoothLight_CreateTexture(int page) {
    if (!hasPages) {
        return false;
    }
    const GLint format = pageFormat == PageFormat::RGB10A2 ? GL_RGB10_A2 : GL_RGBA8;
    qglTexImage2D(GL_TEXTURE_2D, 0, format, kPageWidth, kPageHeight, 0, GL_RGBA, TexelType(), pages[page].get());
    return true;
}

bool SmoothLight_UpdateTexture(int page, int firstRow, int rowCount) {
    if (!hasPages) {
        return false;
    }
    const int rows = (std::min)(rowCount, BLOCK_HEIGHT - firstRow);
    if (pages[page] && rows > 0) {
        const int firstTexelRow = TexelsPerLuxel * firstRow;
        qglTexSubImage2D(GL_TEXTURE_2D, 0, 0, firstTexelRow, kPageWidth, TexelsPerLuxel * rows, GL_RGBA, TexelType(),
            pages[page].get() + static_cast<std::ptrdiff_t>(firstTexelRow) * kPageWidth);
    }
    return true;
}
