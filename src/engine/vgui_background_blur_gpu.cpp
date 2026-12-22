#include "vgui_background_blur_gpu.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/radar_renderer_gpu.h"
#include "render/native/frame_stream.h"
namespace cse::radar {
std::uint64_t GraphicsGeneration();
}
namespace cse::ui {
void BeginGpuBackgroundFrame() {
    if (auto* session = render::BackendGpuSession()) {
        session->RadarEffects(radar::GraphicsGeneration()).BeginSmokedFrame();
    }
}
void CaptureGpuBackground(int x, int y, int width, int height) {
    if (auto* session = render::BackendGpuSession()) {
        auto& effects = session->RadarEffects(radar::GraphicsGeneration());
        if (effects.SmokedCaptureRequested() && width > 0 && height > 0) {
            const auto scene = session->EffectAccess();
            const bool validSceneRect = scene.color && x >= 0 && y >= 0 &&
                static_cast<std::uint64_t>(x) + width <= scene.width &&
                static_cast<std::uint64_t>(y) + height <= scene.height;
            render::FlushBackend(validSceneRect);
        }
        effects.CaptureSmoked(x, y, width, height);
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
