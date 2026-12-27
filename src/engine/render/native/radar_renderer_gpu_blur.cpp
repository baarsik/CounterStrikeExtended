#include "../../../public/vgui_glass_optics.h"
#include "../../../public/vgui_smoked_glass.h"
#include "radar_renderer_gpu_internal.h"
namespace cse {
namespace render {
namespace {
// The sharp blur levels are this many times smaller than the captured scene on each axis.
constexpr unsigned kSmokedDownsample = 4;
constexpr unsigned kRadarDownsample = 2;

unsigned ReducedSize(unsigned size, unsigned factor) {
    return std::max(1u, (size + factor - 1) / factor);
}
} // namespace

// Separable Gaussian of one blur level: horizontally into scratch, then vertically back into the level.
bool RadarRendererGpu::Impl::FilterLevel(Texture& level, Texture& scratch, unsigned width, unsigned height,
    bool smoked) {
    std::string error;
    // Never destroyed: a fatal error can end the process while the render thread draws.
    static const auto& quad = *new auto(Quad(0, 0, 1, 1));
    if (!filterVertices) {
        // Both passes use the same normalized geometry. Draw can still stream it
        // if allocating the small retained buffer fails.
        filterVertices = session.CreateEffectMesh(quad.data(), quad.size() * sizeof(quad[0]), error);
    }
    GpuEffectAccess target{device, scratch.gpu, nullptr, width, height, SDL_GPU_SAMPLECOUNT_1};
    RasterState raster;
    raster.viewport = {{0, 0, static_cast<int>(width), static_cast<int>(height)}};
    Uniforms uniforms;
    uniforms.transform = {{2, -2, -1, 1}};
    uniforms.effects = {{1.0f / width, 0, smoked ? 1.0f : 0.0f, 0}};
    if (Draw(quad, {1, 1}, uniforms, 0, raster, &level, kFilterEffect, &target, nullptr,
        nullptr, true, false, false, filterVertices) != CSE_RADAR_OK) {
        return false;
    }
    target.color = level.gpu;
    uniforms.effects[0] = 0;
    uniforms.effects[1] = 1.0f / height;
    return Draw(quad, {1, 1}, uniforms, 0, raster, &scratch, kFilterEffect, &target, nullptr,
        nullptr, true, false, false, filterVertices) == CSE_RADAR_OK;
}

bool RadarRendererGpu::Impl::AllocateLevel(Texture& texture, unsigned width, unsigned height) {
    texture.gpu = Target(width, height);
    texture.sampler = LinearSampler();
    return texture.gpu && texture.sampler;
}

void RadarRendererGpu::Impl::ReleaseBlur(Blur& blur) {
    Release(blur.filtered);
    Release(blur.scratch);
    Release(blur.coarse);
    Release(blur.coarseScratch);
}

bool RadarRendererGpu::Impl::CaptureBlur(Blur& blur, int x, int y, unsigned width, unsigned height, bool smoked) {
    const auto scene = session.EffectAccess();
    if (!scene.color || x < 0 || y < 0 || !width || !height || std::uint64_t(x) + width > scene.width ||
        std::uint64_t(y) + height > scene.height) {
        return false;
    }
    // Smoked levels round up so the last partial block keeps its texels; the radar keeps its truncating size.
    const unsigned downsample = smoked ? kSmokedDownsample : kRadarDownsample;
    const unsigned smallWidth = smoked ? ReducedSize(width, downsample) : std::max(1u, width / downsample);
    const unsigned smallHeight = smoked ? ReducedSize(height, downsample) : std::max(1u, height / downsample);
    if (blur.width != width || blur.height != height) {
        ReleaseBlur(blur);
        blur = {};
        if (!AllocateLevel(blur.filtered, smallWidth, smallHeight) ||
            !AllocateLevel(blur.scratch, smallWidth, smallHeight)) {
            return false;
        }
        if (smoked) {
            const unsigned scale = static_cast<unsigned>(ui::GlassCoarseScale);
            blur.coarseWidth = ReducedSize(smallWidth, scale);
            blur.coarseHeight = ReducedSize(smallHeight, scale);
            if (!AllocateLevel(blur.coarse, blur.coarseWidth, blur.coarseHeight) ||
                !AllocateLevel(blur.coarseScratch, blur.coarseWidth, blur.coarseHeight)) {
                return false;
            }
        }
        blur.width = width;
        blur.height = height;
    }
    blur.originX = x;
    blur.originY = y;
    std::string error;
    if (!session.ResolveScene(error)) {
        return false;
    }
    SDL_GPUBlitInfo capture{};
    // ResolveScene may select a different texture to preserve the previous presentation.
    capture.source.texture = session.EffectAccess().color;
    capture.source.x = static_cast<Uint32>(x);
    capture.source.y = scene.height - static_cast<Uint32>(y) - height;
    capture.source.w = width;
    capture.source.h = height;
    capture.destination.texture = blur.filtered.gpu;
    capture.destination.w = smallWidth;
    capture.destination.h = smallHeight;
    capture.load_op = SDL_GPU_LOADOP_DONT_CARE;
    // The destination is no larger than the source rectangle. Each linear sample
    // remains within its texel centers, including the two edges.
    capture.filter = SDL_GPU_FILTER_LINEAR;
    if (!session.Blit(capture, scene.width, scene.height, kEffectColorFormat, error) ||
        !FilterLevel(blur.filtered, blur.scratch, smallWidth, smallHeight, smoked)) {
        return false;
    }
    return !smoked || CaptureCoarse(blur);
}

// The coarse level continues from the filtered sharp level, so it is blurred twice over a larger footprint.
bool RadarRendererGpu::Impl::CaptureCoarse(Blur& blur) {
    std::string error;
    if (!blur.coarse.gpu) {
        return false;
    }
    SDL_GPUBlitInfo reduce{};
    reduce.source.texture = blur.filtered.gpu;
    reduce.source.w = ReducedSize(blur.width, kSmokedDownsample);
    reduce.source.h = ReducedSize(blur.height, kSmokedDownsample);
    reduce.destination.texture = blur.coarse.gpu;
    reduce.destination.w = blur.coarseWidth;
    reduce.destination.h = blur.coarseHeight;
    reduce.load_op = SDL_GPU_LOADOP_DONT_CARE;
    reduce.filter = SDL_GPU_FILTER_LINEAR;
    return session.Blit(reduce, reduce.source.w, reduce.source.h, kEffectColorFormat, error) &&
        FilterLevel(blur.coarse, blur.coarseScratch, blur.coarseWidth, blur.coarseHeight, true);
}

CseRadarResult RadarRendererGpu::DrawRadarBackdrop(const CseRadarBackdropDraw& draw, const RasterState& raster) {
    const float values[] = {draw.x, draw.y, draw.extent, draw.darken, draw.opacity};
    if (draw.size < sizeof(draw) || draw.reserved || !ValidHud(draw.hud) || !ValidFade(draw.fade) ||
        !Finite(values, 5) || draw.extent <= 0 || draw.darken < 0 || draw.darken > 1 ||
        draw.opacity < 0 || draw.opacity > 1 ||
        (draw.shape != CSE_RADAR_SHAPE_CIRCLE && draw.shape != CSE_RADAR_SHAPE_SQUARE)) {
        return CSE_RADAR_INVALID_ARGUMENT;
    }
    if (draw.rendererEpoch != front_->epoch) {
        return CSE_RADAR_STALE_EPOCH;
    }
    if (!front_->session.Extent().width) {
        return CSE_RADAR_NO_DRAW_TARGET;
    }
    constexpr int kMinimumCapture = 4;
    if (draw.extent < kMinimumCapture) {
        return CSE_RADAR_UNAVAILABLE;
    }
    const auto& viewport = raster.viewport;
    const double scaleX = viewport[2] / double(draw.hud.width);
    const double scaleY = viewport[3] / double(draw.hud.height);
    const auto boundedInteger = [](double value) {
        constexpr double kCoordinateLimit = 1000000000;
        return static_cast<int>(std::max(-kCoordinateLimit, std::min(kCoordinateLimit, value)));
    };
    int x = viewport[0] + boundedInteger(draw.x * scaleX + 0.5);
    int y = viewport[1] + viewport[3] - boundedInteger((draw.y + double(draw.extent)) * scaleY + 0.5);
    int width = boundedInteger(draw.extent * scaleX + 0.5);
    int height = boundedInteger(draw.extent * scaleY + 0.5);
    x = std::max(x, viewport[0]);
    y = std::max(y, viewport[1]);
    width = std::min(std::max(width, kMinimumCapture), viewport[0] + viewport[2] - x);
    height = std::min(std::max(height, kMinimumCapture), viewport[1] + viewport[3] - y);
    if (width <= 0 || height <= 0) {
        return CSE_RADAR_UNAVAILABLE;
    }
    if (!front_->InsideScene(x, y, width, height)) {
        return CSE_RADAR_DEVICE_LOST;
    }
    Uniforms uniforms;
    uniforms.clip = {{draw.x + draw.extent * 0.5f, draw.y + draw.extent * 0.5f, draw.extent * 0.5f,
        draw.shape == CSE_RADAR_SHAPE_SQUARE ? 1.0f : 0.0f}};
    uniforms.color = {{draw.darken, draw.darken, draw.darken, draw.opacity}};
    CopyFade(uniforms, draw.fade);
    InheritAlpha(uniforms, raster);
    return front_->Draw([&gpu = *impl_, x, y, width, height, quad = Quad(draw.x, draw.y, draw.extent, draw.extent),
        hud = draw.hud, uniforms, raster]() -> CseRadarResult {
        if (!gpu.CaptureBlur(gpu.radarBlur, x, y, static_cast<unsigned>(width), static_cast<unsigned>(height), false)) {
            return CSE_RADAR_DEVICE_LOST;
        }
        return gpu.Draw(quad, hud, uniforms, 0, raster, &gpu.radarBlur.filtered, 5);
    });
}

void RadarRendererGpu::BeginSmokedFrame() {
    front_->RetireBorrowedTextures();
    front_->smokedCaptured = false;
}

bool RadarRendererGpu::SmokedCaptureRequested() const {
    return front_->smokedRequested;
}

bool RadarRendererGpu::CaptureSmoked(int x, int y, int width, int height) {
    auto& front = *front_;
    const bool requested = front.smokedRequested;
    front.smokedRequested = false;
    front.smokedCaptured = false;
    if (!requested || width <= 0 || height <= 0) {
        return false;
    }
    const auto capture = [&front, &gpu = *impl_, x, y, width, height]() {
        gpu.smokedCaptured = false;
        gpu.smokedCaptured = gpu.CaptureBlur(gpu.smokedBlur, x, y, static_cast<unsigned>(width),
            static_cast<unsigned>(height), true);
        front.smokedCaptureFailed = !gpu.smokedCaptured;
        // A new frame of panels starts. Its calls still report the frame before, and later ones report this frame.
        front.smokedDrawFailed = gpu.panelFailed;
        gpu.panelFailed = false;
    };
    if (front.Threaded()) {
        if (!front.InsideScene(x, y, width, height)) {
            return false;
        }
        front.thread->Post(capture);
        front.smokedCaptured = true;
    } else {
        capture();
        front.smokedCaptured = impl_->smokedCaptured;
    }
    front.capturedScene = front.session.Extent();
    return front.smokedCaptured;
}

bool RadarRendererGpu::DrawSmoked(const ui::BackdropRect& panel, const ui::BackdropRect& clip, int width, int height,
    const ui::BackdropStyle& style, float radius, const RasterState& raster, float ceiling,
    const ui::GlassMaterial* material) {
    auto& front = *front_;
    front.smokedRequested = true;
    const auto scene = front.session.Extent();
    if (!front.smokedCaptured || front.capturedScene.width != scene.width ||
        front.capturedScene.height != scene.height ||
        panel.width <= 0 || panel.height <= 0 || width <= 0 || height <= 0) {
        return false;
    }
    using Coordinate = std::int64_t;
    const auto left = std::max<Coordinate>({0, panel.x, clip.x});
    const auto top = std::max<Coordinate>({0, panel.y, clip.y});
    const auto right = std::min<Coordinate>({width, Coordinate(panel.x) + panel.width, Coordinate(clip.x) + clip.width});
    const auto bottom = std::min<Coordinate>({height, Coordinate(panel.y) + panel.height, Coordinate(clip.y) + clip.height});
    if (left >= right || top >= bottom) {
        return true;
    }
    // The visible rectangle is one quad; the outline, fade and material are uniforms, so a panel keeps its retained
    // quad across style and material changes.
    const PanelKey key{{static_cast<std::uint32_t>(panel.x),
        static_cast<std::uint32_t>(panel.y), static_cast<std::uint32_t>(panel.width),
        static_cast<std::uint32_t>(panel.height), static_cast<std::uint32_t>(clip.x),
        static_cast<std::uint32_t>(clip.y), static_cast<std::uint32_t>(clip.width),
        static_cast<std::uint32_t>(clip.height), static_cast<std::uint32_t>(width),
        static_cast<std::uint32_t>(height)}};
    Uniforms uniforms;
    uniforms.glassRect = {{float(panel.x), float(panel.y), float(panel.width), float(panel.height)}};
    uniforms.glassShape = {{std::isfinite(radius) && radius > 0 ? radius : 0.0f, ui::GlassCornerExponent,
        float(width), float(height)}};
    uniforms.glassTone = {{1.0f - ui::UnitValue(style.darkness),
        std::isfinite(ceiling) && ceiling > 0 ? ui::UnitValue(ceiling) : 0.0f, 0.0f, 0.0f}};
    uniforms.glassFade = {{ui::UnitValue(style.opacityTop), ui::UnitValue(style.opacityBottom), 0.0f, 0.0f}};
    if (material && material->liquid) {
        uniforms.glassOptics = {{material->bevel, material->refraction, material->dispersion, material->rim}};
        uniforms.glassTone[2] = ui::UnitValue(material->frost);
        uniforms.glassTone[3] = 1.0f;
        uniforms.glassFade[2] = material->rimWidth;
    }
    auto draw = [&gpu = *impl_, key, quad = Quad(float(left), float(top), float(right - left), float(bottom - top)),
        hud = CseRadarHudSpace{float(width), float(height)}, uniforms, raster]() {
        return gpu.DrawPanel(key, quad, hud, uniforms, raster);
    };
    if (!front.Threaded()) {
        return draw();
    }
    // After a failure the caller draws its fallback over every panel, until a whole frame of panels has been drawn. The
    // failure does not say which panel it was, and one that fails each time must not stay invisible.
    const bool works = !front.smokedCaptureFailed && !front.smokedDrawFailed;
    front.thread->Post([&front, &gpu = *impl_, draw = std::move(draw)]() {
        if (gpu.smokedCaptured && !draw()) {
            gpu.panelFailed = true;
            front.smokedDrawFailed = true;
        }
    });
    return works;
}

bool RadarRendererGpu::Impl::DrawPanel(const PanelKey& key, const std::vector<CseRadarPrimitiveVertex>& quad,
    CseRadarHudSpace hud, const Uniforms& uniforms, const RasterState& raster) {
    auto found = panels.find(key);
    if (found == panels.end()) {
        constexpr std::size_t kMaximumPanelCacheBytes = 8 * 1024 * 1024;
        constexpr std::size_t kMaximumCachedPanels = 64;
        if (panelBytes >= kMaximumPanelCacheBytes || panels.size() >= kMaximumCachedPanels) {
            ClearPanels();
        }
        PanelMesh cached;
        cached.vertices = quad;
        std::string error;
        cached.gpu = session.CreateEffectMesh(cached.vertices.data(),
            cached.vertices.size() * sizeof(cached.vertices[0]), error);
        if (!cached.gpu) {
            return false;
        }
        panelBytes += cached.vertices.size() * sizeof(cached.vertices[0]);
        found = panels.emplace(key, std::move(cached)).first;
    }
    const auto& cached = found->second;
    auto mapping = raster;
    mapping.viewport = {{smokedBlur.originX, smokedBlur.originY,
        static_cast<int>(smokedBlur.width), static_cast<int>(smokedBlur.height)}};
    return Draw(cached.vertices, hud, uniforms, 0, mapping, &smokedBlur.filtered, kGlassEffect, nullptr,
        &smokedBlur.coarse, nullptr, false, false, false, cached.gpu) == CSE_RADAR_OK;
}

}
}
