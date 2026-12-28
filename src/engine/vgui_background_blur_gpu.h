#pragma once
#include "vgui_backdrop_regions.h"
namespace cse::ui {
struct GlassMaterial;
void BeginGpuBackgroundFrame();
void CaptureGpuBackground(int x, int y, int width, int height);
void RecaptureGpuBackground(int x, int y, int width, int height);
void CaptureGpuSurfaces(const UncapturedSurfaces::List& surfaces, int width, int height);
bool DrawGpuBackground(const BackdropRect& panel, const BackdropRect& clip, int width, int height,
    const BackdropStyle& style, float radius = 0, float ceiling = 0, const GlassMaterial* material = nullptr);
}
