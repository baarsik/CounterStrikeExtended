#include "night_vision.h"
#include "render/backend.h"
#include "render/native/metal_session.h"
#include "render/native/radar_renderer_gpu.h"

namespace cse::radar {
std::uint64_t GraphicsGeneration();
}

namespace cse {
namespace nightvision {

bool MetalNightVisionAvailable() {
    return render::BackendMetalSession() != nullptr;
}

bool ApplyMetalNightVision(const Frame& frame, int x, int y, int width, int height) {
    auto* session = render::BackendMetalSession();
    if (!session) {
        return false;
    }
    // Submit the recorded world and view model so the pass reads the finished scene.
    render::FlushBackend(true);
    return session->RadarEffects(radar::GraphicsGeneration()).DrawNightVision(frame, x, y, width, height);
}

} // namespace nightvision
} // namespace cse
