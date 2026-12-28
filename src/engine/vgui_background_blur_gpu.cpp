#include "vgui_background_blur_gpu.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/radar_renderer_gpu.h"
#include "render/native/frame_stream.h"
namespace cse::radar {
std::uint64_t GraphicsGeneration();
}
namespace cse::ui {
namespace {
// A capture reads the finished scene, so the draws recorded before it have to reach it first.
void FlushForCapture(const render::GpuSession& session, int x, int y, int width, int height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    const auto scene = session.Extent();
    const bool validSceneRect = x >= 0 && y >= 0 &&
        static_cast<std::uint64_t>(x) + width <= scene.width &&
        static_cast<std::uint64_t>(y) + height <= scene.height;
    render::FlushBackend(validSceneRect);
}
}
void BeginGpuBackgroundFrame() {
    if (auto* session = render::BackendGpuSession()) {
        session->RadarEffects(radar::GraphicsGeneration()).BeginSmokedFrame();
    }
}
void CaptureGpuBackground(int x, int y, int width, int height) {
    if (auto* session = render::BackendGpuSession()) {
        auto& effects = session->RadarEffects(radar::GraphicsGeneration());
        if (effects.SmokedCaptureRequested()) {
            FlushForCapture(*session, x, y, width, height);
        }
        effects.CaptureSmoked(x, y, width, height);
    }
}
void RecaptureGpuBackground(int x, int y, int width, int height) {
    auto* session = render::BackendGpuSession();
    if (!session || !render::BackendRecorder()) {
        return;
    }
    auto& effects = session->RadarEffects(radar::GraphicsGeneration());
    if (effects.SmokedRecaptureRequested()) {
        FlushForCapture(*session, x, y, width, height);
        effects.RecaptureSmoked(x, y, width, height);
    }
}
void CaptureGpuSurfaces(const UncapturedSurfaces::List& surfaces, int width, int height) {
    auto* session = render::BackendGpuSession();
    if (!session || !render::BackendRecorder() || !surfaces.count) {
        return;
    }
    auto& effects = session->RadarEffects(radar::GraphicsGeneration());
    if (effects.SmokedCaptured()) {
        render::FlushBackend(true);
        effects.CaptureSmokedSurfaces(surfaces.rects.data(), surfaces.count, width, height);
    }
}
bool DrawGpuBackground(const BackdropRect& panel, const BackdropRect& clip, int width, int height,
    const BackdropStyle& style, float radius, float ceiling, const GlassMaterial* material) {
    auto* session = render::BackendGpuSession();
    if (!session || !render::BackendRecorder()) {
        return false;
    }
    render::FlushBackend();
    return session->RadarEffects(radar::GraphicsGeneration()).DrawSmoked(panel, clip, width, height, style, radius,
        render::BackendRecorder()->State().raster, ceiling, material);
}
}
