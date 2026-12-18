#pragma once
#include "../public/vgui_backdrop.h"
namespace cse::ui {
struct GlassMaterial;
void BeginMetalBackgroundFrame();
void CaptureMetalBackground(int x, int y, int width, int height);
bool DrawMetalBackground(const BackdropRect& panel, const BackdropRect& clip, int width, int height,
    const BackdropStyle& style, float radius = 0, float ceiling = 0, const GlassMaterial* material = nullptr);
}
