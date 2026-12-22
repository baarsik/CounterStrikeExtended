#include "night_vision.h"
#include "render/backend.h"
#include "render/native/gpu_session.h"
#include "render/native/gpu_effect_access.h"
#include "render/native/radar_renderer_gpu.h"
#include <cstdint>

namespace cse::radar {
std::uint64_t GraphicsGeneration();
}

namespace cse {
namespace nightvision {

bool GpuNightVisionAvailable() {
    return render::BackendGpuSession() != nullptr;
}

GpuPass ApplyGpuNightVision(const Frame& frame, int x, int y, int width, int height) {
    auto* session = render::BackendGpuSession();
    if (!session) {
        return GpuPass::Skipped;
    }
    // The engine's view size can briefly disagree with the scene target during a resize; skip those frames.
    const auto scene = session->EffectAccess();
    if (!scene.color || x < 0 || y < 0 || width <= 0 || height <= 0 ||
        static_cast<std::uint64_t>(x) + static_cast<unsigned>(width) > scene.width ||
        static_cast<std::uint64_t>(y) + static_cast<unsigned>(height) > scene.height) {
        return GpuPass::Skipped;
    }
    // Submit the recorded world and view model so the pass reads the finished scene.
    render::FlushBackend(true);
    const bool drawn = session->RadarEffects(radar::GraphicsGeneration()).DrawNightVision(frame, x, y, width, height);
    return drawn ? GpuPass::Applied : GpuPass::Failed;
}

} // namespace nightvision
} // namespace cse
