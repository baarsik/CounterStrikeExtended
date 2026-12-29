#include "cse_feature_drawing.h"

#include "cse_client_features.h"
#include "cvar.h"
#include "render/backend.h"
#include "soft_smoke.h"

namespace {

constexpr char kSoftSmoke[] = "soft_smoke";

// 1 High, 0 Low. Read for every view, so a change applies at once.
// cvar_t predates const strings; the engine never writes through the initial name or value pointers.
cvar_t cl_effect_quality = {const_cast<char*>("cl_effect_quality"), const_cast<char*>("1"),
    FCVAR_ARCHIVE | FCVAR_PRIVILEGED, 0.0f, nullptr};

Drawing DrawingOfSoftSmoke(const cse::fog::Fog*, bool mayCreate) {
    if (!mayCreate && SoftSmoke_MayDraw()) {
        return Drawing::Full;
    }
    // Creates nothing either if the renderer is known to be unable.
    switch (SoftSmoke_Support()) {
        case SoftSmokeSupport::Yes:
        // Nothing speaks against it, and a server must not refuse a player only because of that.
        case SoftSmokeSupport::Undecided:
            return Drawing::Full;
        case SoftSmokeSupport::OnlyWithoutAntialiasing:
            return Drawing::OnlyWithoutAntialiasing;
        case SoftSmokeSupport::No:
            break;
    }
    return Drawing::None;
}

#if defined(CSE_ENABLE_GPU_RENDERER)
void StopDrawing() {
    SoftSmoke_StopRenderer();
}
#endif

} // namespace

void CL_InitCseFeatureDrawing() {
    Cvar_RegisterVariable(&cl_effect_quality);
    CL_SetCseDrawingCheck(kSoftSmoke, DrawingOfSoftSmoke, SoftSmoke_MayDraw);
}

void CL_StartCseFeatureDrawing() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    cse::render::GpuSession& session = *cse::render::BackendGpuSession();
    cse::render::RenderThread& thread = *cse::render::BackendRenderThread();
    cse::render::SetBackendShutdownCallback(StopDrawing);
    SoftSmoke_StartRenderer(session, thread);
#endif
}

bool CL_HighEffectQuality() {
    return cl_effect_quality.value != 0.0f;
}

bool SoftSmoke_Allowed() {
    return CL_CseFeatureVersion(kSoftSmoke) != 0;
}
