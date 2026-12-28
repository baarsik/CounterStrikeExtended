#pragma once

#include "../../../public/radar_renderer_api.h"
#include "legacy_texture.h"
#include <cstddef>
#include <memory>

namespace cse {
namespace ui { struct BackdropRect; struct BackdropStyle; struct GlassMaterial; }
namespace nightvision { struct Frame; }
namespace render {
class GpuSession;
class RenderThread;

// Engine-private effect owner. Every call is made on the thread that records frames, after flushing the recorder. It
// checks the arguments, resolves the textures and copies what the GPU work needs; that work then runs on the render
// thread, in order with the flushed frames. Without a render thread it runs before the call returns.
//
// On a render thread, a call cannot report that its own GPU work failed. The next smoked panel or night vision call
// reports it instead, and for the radar the next draw of any kind.
class RadarRendererGpu {
public:
    RadarRendererGpu(GpuSession& session, std::uint64_t epoch, RenderThread* thread = nullptr);
    ~RadarRendererGpu();
    RadarRendererGpu(const RadarRendererGpu&) = delete;
    RadarRendererGpu& operator=(const RadarRendererGpu&) = delete;
    using PaletteProvider = std::shared_ptr<const SharedPalette> (*)(std::uint32_t);
    void SetTextureSource(const TextureStore* textures, const LegacyState* state, PaletteProvider palettes);
    enum class TextureRole { World, Sprite, Glyph };
    CseRadarTexture RegisterTexture(std::uint32_t identity, TextureRole role,
        std::shared_ptr<const TextureObject> object, std::shared_ptr<const SharedPalette> palette);
    CseRadarResult DrawRadarBackdrop(const CseRadarBackdropDraw& draw, const RasterState& raster);
    void BeginSmokedFrame();
    bool SmokedCaptureRequested() const;
    bool CaptureSmoked(int x, int y, int width, int height);
    // Replaces this frame's capture with what the scene shows by now, for panels drawn later in the frame. It runs only
    // if this frame's capture was requested, and otherwise changes nothing. Requests for the next frame stay.
    bool SmokedRecaptureRequested() const;
    bool RecaptureSmoked(int x, int y, int width, int height);
    // Puts what the scene shows by now within these surfaces into this frame's capture, for panels drawn later in the
    // frame. The rest of the capture stays as it was. The rectangles are HUD coordinates on a HUD of the given size, as
    // in DrawSmoked. Without a capture in this frame nothing happens.
    bool SmokedCaptured() const;
    bool CaptureSmokedSurfaces(const ui::BackdropRect* surfaces, std::size_t count, int width, int height);
    // A positive ceiling clamps each channel of the darkened backdrop before compositing. Without a material, or
    // with a flat one, the composite is the flat smoked backdrop with an anti-aliased outline.
    bool DrawSmoked(const ui::BackdropRect& panel, const ui::BackdropRect& clip, int width, int height,
        const ui::BackdropStyle& style, float radius, const RasterState& raster, float ceiling = 0.0f,
        const ui::GlassMaterial* material = nullptr);
    // Processes the scene rectangle (GL window coordinates, bottom-left origin, as CaptureSmoked) in place with the
    // phosphor night vision chain. Resolves the scene itself; the caller flushes recorded work first.
    bool DrawNightVision(const nightvision::Frame& frame, int x, int y, int width, int height);
    CseRadarResult DrawMaskRing(const CseRadarMaskRingDraw& draw, const RasterState& raster);
    CseRadarResult DrawMapTexture(const CseRadarMapTextureDraw& draw, const RasterState& raster);
    CseRadarResult BuildMapImage(const CseRadarMapImageBuild& build, CseRadarTexture& image);
    CseRadarResult ReleaseImage(CseRadarTexture image);
    CseRadarResult DrawPrimitiveQuads(const CseRadarPrimitiveBatch& batch, const RasterState& raster);
private:
    // The GPU half.
    struct Impl;
    // The recording thread's half: texture handles and what the next calls depend on.
    struct Front;
    std::unique_ptr<Impl> impl_;
    std::unique_ptr<Front> front_;
};
}
}
