#include "smooth_light.h"

#include "client.h"
#include "cse_feature_drawing.h"
#include "cvar.h"
#include "gl_model.h"
#include "glquake.h"
#include "smooth_light_border.h"
#include "smooth_light_page.h"
#include "sys.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/render_thread.h"

#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <unordered_set>

extern cvar_t gl_monolights;
extern cvar_t r_dynamic;
extern cl_entity_t* currententity;
extern vec3_t modelorg;
extern qboolean envmap;
extern qboolean filterMode;
extern int d_lightstylevalue[256];
extern int lightmap_textures[MAX_LIGHTMAPS];
extern qboolean lightmap_modified[MAX_LIGHTMAPS];
extern int r_dlightactive;
extern int r_framecount;
extern int r_visframecount;

void GL_Bind(int texture);
void GL_BuildLightmaps();
int LightTableValue(unsigned int color, unsigned int scale);
void R_AddDynamicLights(msurface_t* surface, colorVec* light, int border);
qboolean R_CullBox(vec_t* mins, vec_t* maxs);
bool R_LightHasChanged(const msurface_t& surface);
void R_PushDlights();
void R_ReUploadLightmap(msurface_t* surface);
void R_UploadLightmap(int page);

namespace {

using cse::render::SmoothColor;
using cse::smoothlight::BorderSource;
using cse::smoothlight::BorderStyle;
using cse::smoothlight::Luxel;
using cse::smoothlight::MostBorderedLuxels;
using cse::smoothlight::PageFormat;
using cse::smoothlight::TexelsPerLuxel;

constexpr int kPageWidth = TexelsPerLuxel * BLOCK_WIDTH;
constexpr int kPageHeight = TexelsPerLuxel * BLOCK_HEIGHT;
constexpr std::size_t kPageTexels = std::size_t{kPageWidth} * kPageHeight;
constexpr int kLuxelUnitsShift = 4; // Luxels lie 16 units apart.
constexpr int kNoStyle = 255;
constexpr int kOutdatedLight = -1; // In cached_light. No light style has this brightness.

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
cse::smoothlight::Borders borders; // Of the world and its brush models. Empty without pages.
bool viewMarked = false;

std::unordered_set<const msurface_t*> updatedSurfaces;
// While the world is drawn, until its visible surfaces have been updated for the view.
bool worldCanBeOutdated = false;
std::array<int, MAX_LIGHTSTYLES> lastStyles = {};
bool hadMovingLight = false;

bool IsSupported() {
    return cse::render::UsingGpu() && !cse::render::BackendGpuSession()->SmoothColorFailure();
}

// gl_monolights stores the light in alpha, which the pages do not have.
bool IsSwitchedOn() {
    return cse::render::UsingGpu() && gl_smooth_light.value != 0.0f && gl_monolights.value == 0.0f;
}

// The session belongs to the render thread. Does nothing if the shaders are there or have failed.
void PrepareShaders() {
    cse::render::BackendRenderThread()->Run([session = cse::render::BackendGpuSession()]() {
        std::string ignored; // SmoothColorFailure keeps the reason.
        session->PrepareSmoothColor(ignored);
    });
}

GLenum TexelType() {
    return pageFormat == PageFormat::RGB10A2 ? GL_UNSIGNED_INT_2_10_10_10_REV : GL_UNSIGNED_BYTE;
}

// Without these, drawing does not change the light either.
bool CanUpdate() {
    return hasPages && !filterMode && r_dynamic.value != 0.0f;
}

int LuxelsAlong(const msurface_t& surface, int axis) {
    return (surface.extents[axis] >> kLuxelUnitsShift) + 1;
}

// Adds the stored light of the luxels just outside a surface, as far as the surfaces beside it have them, and sets
// their alpha to 1. The light starts at luxel (-1, -1).
void AddBorder(const msurface_t& surface, colorVec* light) {
    const msurface_t* const surfaces = cl.worldmodel->surfaces;
    if (borders.firstSource.empty() || &surface < surfaces || &surface >= surfaces + cl.worldmodel->numsurfaces) {
        return; // A model from a file of its own.
    }
    const int width = LuxelsAlong(surface, 0);
    const std::ptrdiff_t number = &surface - surfaces;
    for (int index = borders.firstSource[number]; index < borders.firstSource[number + 1]; ++index) {
        const BorderSource& source = borders.sources[index];
        const msurface_t& other = surfaces[source.surface];
        const int otherSize = LuxelsAlong(other, 0) * LuxelsAlong(other, 1);
        for (int y = source.top; y <= source.bottom; ++y) {
            for (int x = source.left; x <= source.right; ++x) {
                colorVec& sum = light[(y + 1) * (width + 2) + x + 1];
                if (sum.a != 0) {
                    continue; // A luxel of the surface itself or of an earlier source.
                }
                sum.a = 1;
                const color24* stored = other.samples + source.firstLuxel + x * source.columnStep + y * source.rowStep;
                for (int map = 0; map < MAXLIGHTMAPS && other.styles[map] != kNoStyle; ++map, stored += otherSize) {
                    const int brightness = d_lightstylevalue[other.styles[map]];
                    sum.r += brightness * stored->r;
                    sum.g += brightness * stored->g;
                    sum.b += brightness * stored->b;
                }
            }
        }
    }
}

// A surface does not know the light styles that reach only its border.
void MarkOutdatedBorders() {
    for (const BorderStyle& border : borders.styles) {
        if (border.style < lastStyles.size() && d_lightstylevalue[border.style] != lastStyles[border.style]) {
            cl.worldmodel->surfaces[border.surface].cached_light[0] = kOutdatedLight;
        }
    }
}

void UpdateSurface(msurface_t& surface) {
    if ((surface.flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_UNDERWATER)) || !R_LightHasChanged(surface)) {
        return;
    }
    const bool behindPlane = DotProduct(modelorg, surface.plane->normal) < surface.plane->dist;
    const bool facesBack = (surface.flags & SURF_PLANEBACK) != 0;
    if (behindPlane == facesBack && updatedSurfaces.insert(&surface).second) {
        R_ReUploadLightmap(&surface);
    }
}

// Goes where R_RecursiveWorldNode goes, but leaves the marks and entities for drawing alone.
void UpdateNode(mnode_t* node) {
    while (node->contents != CONTENTS_SOLID && node->visframe == r_visframecount
        && !R_CullBox(node->minmaxs, node->minmaxs + 3)) {
        if (node->contents < 0) {
            const mleaf_t* leaf = reinterpret_cast<const mleaf_t*>(node);
            for (int index = 0; index < leaf->nummarksurfaces; ++index) {
                UpdateSurface(*leaf->firstmarksurface[index]);
            }
            return;
        }
        UpdateNode(node->children[0]);
        node = node->children[1];
    }
}

void UploadChangedPages() {
    for (int page = 0; page < MAX_LIGHTMAPS; ++page) {
        if (lightmap_modified[page]) {
            GL_Bind(lightmap_textures[page]);
            R_UploadLightmap(page);
        }
    }
}

void UpdateVisibleWorld() {
    worldCanBeOutdated = false;
    UpdateNode(cl.worldmodel->nodes);
    UploadChangedPages();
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
    const bool switchedOn = IsSwitchedOn();
    if ((switchedOn && IsSupported()) != hasPages) {
        GL_BuildLightmaps();
        // That starts the count of the views again, so the lights are no longer marked for this one.
        R_PushDlights();
    }
    if (!IsSupported() && gl_smooth_light_supported.value != 0.0f) {
        Cvar_DirectSet(&gl_smooth_light_supported, "0");
    }
    // The pictures for an environment map and the developer's overview are drawn without marks.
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
    updatedSurfaces.clear();
    // The light is built with these.
    std::copy_n(d_lightstylevalue, lastStyles.size(), lastStyles.begin());
    const bool switchedOn = IsSwitchedOn();
    // Before the pages, which are of no use without the shaders. Without a world there is no light to build.
    if (switchedOn && cl.worldmodel) {
        PrepareShaders();
    }
    hasPages = switchedOn && IsSupported();
    borders = {};
    if (hasPages && cl.worldmodel) {
        borders = cse::smoothlight::FindBorders(*cl.worldmodel);
    }
    if (hasPages) {
        pageFormat = cse::render::BackendGpuSession()->SamplesRgb10A2() ? PageFormat::RGB10A2 : PageFormat::RGBA8;
    }
}

bool SmoothLight_HasPages() {
    return hasPages;
}

void SmoothLight_Store(msurface_t& surface, const colorVec* light, int scale, bool fromMap) {
    const int width = LuxelsAlong(surface, 0);
    const int height = LuxelsAlong(surface, 1);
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

    // The surface with one more luxel on each side. Alpha is 1 where the light is known.
    const int stride = width + 2;
    const int count = stride * (height + 2);
    colorVec bordered[MostBorderedLuxels];
    std::fill_n(bordered, count, colorVec{});
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const colorVec& own = light[y * width + x];
            bordered[(y + 1) * stride + x + 1] = {own.r, own.g, own.b, 1};
        }
    }
    if (fromMap) {
        AddBorder(surface, bordered);
        if (surface.dlightframe == r_framecount) {
            R_AddDynamicLights(&surface, bordered, 1);
        }
    }
    Luxel luxels[MostBorderedLuxels];
    for (int index = 0; index < count; ++index) {
        const colorVec& sum = bordered[index];
        luxels[index] = cse::smoothlight::UnknownLuxel;
        if (sum.a != 0) {
            luxels[index].color[0] = static_cast<std::uint16_t>(LightTableValue(sum.r, scale));
            luxels[index].color[1] = static_cast<std::uint16_t>(LightTableValue(sum.g, scale));
            luxels[index].color[2] = static_cast<std::uint16_t>(LightTableValue(sum.b, scale));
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

void SmoothLight_UpdateWorld() {
    updatedSurfaces.clear();
    worldCanBeOutdated = CanUpdate();
    if (!worldCanBeOutdated) {
        return;
    }
    const bool hasMovingLight = r_dlightactive != 0;
    const bool sameStyles = std::equal(lastStyles.begin(), lastStyles.end(), d_lightstylevalue);
    if (!sameStyles) {
        MarkOutdatedBorders();
    }
    // The light of the last view has to go again.
    if (hasMovingLight || hadMovingLight || !sameStyles) {
        UpdateVisibleWorld();
    }
    hadMovingLight = hasMovingLight;
    std::copy_n(d_lightstylevalue, lastStyles.size(), lastStyles.begin());
}

void SmoothLight_UpdateModel(const model_t& model) {
    updatedSurfaces.clear();
    worldCanBeOutdated = false;
    const int renderMode = currententity->curstate.rendermode;
    // Other modes are drawn without the light of the map.
    if (!CanUpdate() || (renderMode != kRenderNormal && renderMode != kRenderTransAlpha)) {
        return;
    }
    for (int index = 0; index < model.nummodelsurfaces; ++index) {
        UpdateSurface(model.surfaces[model.firstmodelsurface + index]);
    }
    if (!updatedSurfaces.empty()) {
        UploadChangedPages();
    }
}

bool SmoothLight_BringUpToDate(const msurface_t& surface) {
    if (worldCanBeOutdated) {
        UpdateVisibleWorld();
    }
    return updatedSurfaces.count(&surface) != 0;
}
