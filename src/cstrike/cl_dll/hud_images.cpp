#include "hud_images.h"

#include "hud.h"
#include "cl_util.h"
#include "triangleapi.h"
#include "vgui/ISurface.h"
#include "../../public/cse_server_hud.h"
#include "../../vgui2/controls/controls.h"

#include <cmath>
#include <string>
#include <unordered_map>

namespace cse::hudimages {
namespace {

constexpr char kBuiltinFolder[] = "gfx/cse_hud/";
constexpr char kDoubleFolder[] = "2x/";
// Built-in icons are drawn at 16 HUD pixels; above that the double-size copy is sharper.
constexpr int kBuiltinNaturalSize = 16;
// More distinct server images than this in one session stop loading, to bound texture memory.
constexpr std::size_t kMaxTextures = 256;

struct Entry {
    Texture texture;
    bool loaded{};
};

std::unordered_map<std::string, Entry>& Cache() {
    static std::unordered_map<std::string, Entry> cache;
    return cache;
}

Texture Load(const std::string& file) {
    auto& cache = Cache();
    auto found = cache.find(file);
    if (found != cache.end()) {
        return found->second.texture;
    }
    if (cache.size() >= kMaxTextures) {
        return {};
    }
    Entry entry;
    entry.texture.id = vgui2::surface()->CreateNewTextureID(false);
    if (entry.texture.id) {
        // The surface loads <file>.webp, then .tga, then .bmp; a missing file leaves the texture without a size.
        vgui2::surface()->DrawSetTextureFile(entry.texture.id, file.c_str(), true, false);
        vgui2::surface()->DrawGetTextureSize(entry.texture.id, entry.texture.wide, entry.texture.tall);
    }
    if (entry.texture.wide <= 0 || entry.texture.tall <= 0) {
        // The failure is cached, so give the unused texture id back now.
        if (entry.texture.id) {
            vgui2::surface()->DeleteTextureByID(entry.texture.id);
        }
        entry.texture = {};
    }
    entry.loaded = true;
    cache.emplace(file, entry);
    return entry.texture;
}

std::string Stem(std::string_view path) {
    const auto dot = path.rfind('.');
    const auto slash = path.rfind('/');
    if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) {
        path = path.substr(0, dot);
    }
    return std::string(path);
}

} // namespace

Texture Find(std::string_view path, int drawnTall) {
    if (!cse::hud::IsImagePath(path)) {
        return {};
    }
    if (cse::hud::IsBuiltinImage(path)) {
        const std::string name(path.substr(std::string_view(cse::hud::kBuiltinPrefix).size()));
        if (drawnTall > kBuiltinNaturalSize) {
            const Texture sharp = Load(std::string(kBuiltinFolder) + kDoubleFolder + name);
            if (sharp.id) {
                return sharp;
            }
        }
        return Load(std::string(kBuiltinFolder) + name);
    }
    return Load(Stem(path));
}

void Draw(const Texture& texture, int x, int y, int wide, int tall, int r, int g, int b, int a, bool additive) {
    if (!texture.id || wide <= 0 || tall <= 0 || ScreenWidth <= 0 || ScreenHeight <= 0) {
        return;
    }
    // Surface draws during the HUD redraw land on the current canvas, so canvas units convert to the
    // canvas-sized surface.
    int surfaceWide = 0;
    int surfaceTall = 0;
    vgui2::surface()->GetScreenSize(surfaceWide, surfaceTall);
    const int canvasWide = surfaceWide / gHUD.m_iCanvasScale;
    const int canvasTall = surfaceTall / gHUD.m_iCanvasScale;
    if (canvasWide <= 0 || canvasTall <= 0) {
        return;
    }
    const auto toSurfaceX = [canvasWide](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * canvasWide / ScreenWidth));
    };
    const auto toSurfaceY = [canvasTall](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * canvasTall / ScreenHeight));
    };
    // The surface skips binding the texture it bound last, but HUD text and engine drawing bind their own textures
    // without telling it, so binding no texture first makes it bind this one.
    vgui2::surface()->DrawSetTexture(0);
    vgui2::surface()->DrawSetTexture(texture.id);
    vgui2::surface()->DrawSetColor(r, g, b, a);
    if (additive) {
        vgui2::surface()->DrawTexturedRectAdd(toSurfaceX(x), toSurfaceY(y), toSurfaceX(x + wide),
            toSurfaceY(y + tall));
    } else {
        // The engine's textured rectangle keeps whatever blending was left on, and HUD fills and sprites turn it
        // off, so without this an icon's transparent corners draw as a solid square.
        gEngfuncs.pTriAPI->RenderMode(kRenderTransAlpha);
        vgui2::surface()->DrawTexturedRect(toSurfaceX(x), toSurfaceY(y), toSurfaceX(x + wide), toSurfaceY(y + tall));
        gEngfuncs.pTriAPI->RenderMode(kRenderNormal);
    }
}

void Reset() {
    for (auto& [file, entry] : Cache()) {
        if (entry.texture.id) {
            vgui2::surface()->DeleteTextureByID(entry.texture.id);
        }
    }
    Cache().clear();
}

} // namespace cse::hudimages
