#include "night_vision.h"
#include "night_vision_gl.h"
#include "quakedef.h"
#include "client.h"
#include "conprint.h"
#include "render.h"
#include "shake.h"
#include "sys.h"
#include "view.h"
#include "render/backend.h"
#include "render/native/legacy_dispatch.h"
#include <cstdint>
#include <optional>
#include <string>

namespace cse {
namespace nightvision {
namespace {

render::NightVisionGl renderer;
RequestSlot slot;
// The client library draws the Classic style itself. It submits it so that other effects know of it.
RequestSlot classicSlot;
AdaptationClock adaptationClock;
FadeHoldClock fadeHoldClock;
// Set by the first failure and kept until Shutdown, so a failing renderer is not retried every frame.
bool unavailable = false;

std::uint64_t FrameNumber() {
    return static_cast<std::uint64_t>(host_framecount);
}

// Shutdown clears the mark only on OpenGL; on a GPU renderer it lasts for the process, since Shutdown is not reached
// there.
void MarkUnavailable(const std::string& reason) {
    if (!unavailable) {
        unavailable = true;
        Con_Printf("Night vision effect unavailable: %s\n", reason.c_str());
    }
    adaptationClock.Reset();
}

void MarkGpuPassFailed() {
    MarkUnavailable(std::string(render::BackendLabel()) + " night vision pass failed");
}

// OpenGL only: false while capturing, and false (marking the effect unavailable) when the renderer cannot run.
bool GlReady() {
    if (!render::LegacyIndexedDrawingAllowed()) {
        return false;
    }
    if (!renderer.Supported()) {
        MarkUnavailable(renderer.LastError());
        return false;
    }
    return true;
}

bool CSE_ABI_CALL Available() {
    if (unavailable) {
        return false;
    }
    if (render::UsingGpu()) {
#if defined(CSE_ENABLE_GPU_RENDERER)
        return GpuNightVisionAvailable();
#else
        return false;
#endif
    }
    return GlReady();
}

bool CSE_ABI_CALL Submit(const Request* request) {
    if (IsClassic(request)) {
        classicSlot.Submit(*request, FrameNumber());
        return false;
    }
    const std::optional<Request> sanitized = Sanitize(request);
    if (!sanitized || !Available()) {
        return false;
    }
    slot.Submit(*sanitized, FrameNumber());
    return true;
}

NightVisionApi api{sizeof(NightVisionApi), NightVisionVersion, Available, Submit};

void* CreateNightVision() {
    return &api;
}
EXPOSE_INTERFACE_FN(CreateNightVision, NightVisionApi, NightVisionInterface);

} // namespace

void ApplyToView(int x, int y, int width, int height) {
    // Secondary views keep the clock so they do not restart the main view's adaptation every frame.
    if (!R_IsMainView()) {
        return;
    }
    const std::uint64_t frameNumber = FrameNumber();
    const std::optional<Request> request = slot.Current(frameNumber);
    // An empty rectangle is transient (for example mid mode change): skip the frame without marking a failure.
    if (!request || unavailable || x < 0 || y < 0 || width <= 0 || height <= 0) {
        adaptationClock.Reset();
        return;
    }
    const Step step = adaptationClock.Advance(frameNumber, Sys_FloatTime(), width, height);
    const FadeLight fade = FadeInput(V_FadeAlpha(), (cl.sf.fadeFlags & FFADE_MODULATE) != 0, cl.sf.fader,
        cl.sf.fadeg, cl.sf.fadeb);
    const FadePhase phase{(cl.sf.fadeFlags & FFADE_STAYOUT) != 0, (cl.sf.fadeFlags & FFADE_OUT) != 0, cl.sf.fadeEnd};
    const bool holdFade = fadeHoldClock.Advance(phase, cl.time);
    const Frame frame = MakeFrame(*request, step, fade, holdFade, frameNumber);
    if (render::UsingGpu()) {
#if defined(CSE_ENABLE_GPU_RENDERER)
        const GpuPass pass = ApplyGpuNightVision(frame, x, y, width, height);
        if (pass == GpuPass::Skipped) {
            adaptationClock.Reset();
        } else if (pass == GpuPass::Failed) {
            MarkGpuPassFailed();
        }
#else
        MarkGpuPassFailed();
#endif
        return;
    }
    if (!GlReady()) {
        adaptationClock.Reset();
        return;
    }
    if (!renderer.Apply(frame, x, y, width, height)) {
        MarkUnavailable(renderer.LastError());
    }
}

bool IsOn() {
    const std::uint64_t frameNumber = FrameNumber();
    return R_IsMainView() && (classicSlot.Current(frameNumber).has_value() ||
        (!unavailable && slot.Current(frameNumber).has_value()));
}

void Shutdown() {
    if (!render::UsingGpu()) {
        renderer.Shutdown();
    } // GPU night vision resources retire with their owning session, before its device.
    slot.Clear();
    classicSlot.Clear();
    adaptationClock.Reset();
    fadeHoldClock.Reset();
    unavailable = false;
}

} // namespace nightvision
} // namespace cse
