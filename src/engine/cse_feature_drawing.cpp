#include "cse_feature_drawing.h"

#include "ambient_occlusion.h"
#include "bloom.h"
#include "cse_client_features.h"
#include "cvar.h"
#include "render/backend.h"
#include "soft_smoke.h"
#include "volumetric_fog.h"

namespace {

constexpr char kAmbientOcclusion[] = "ambient_occlusion";
constexpr char kBloom[] = "bloom";
constexpr char kSoftSmoke[] = "soft_smoke";
constexpr char kVolumetricFog[] = "volumetric_fog";

// 1 High, 0 Low. Read for every view, so a change applies at once.
// cvar_t predates const strings; the engine never writes through the initial name or value pointers.
cvar_t cl_effect_quality = {const_cast<char*>("cl_effect_quality"), const_cast<char*>("1"),
    FCVAR_ARCHIVE | FCVAR_PRIVILEGED, 0.0f, nullptr};

// For an effect that reads the depth of the scene. The first question creates everything the effect needs. It creates
// nothing if the renderer is known to be unable.
Drawing DrawingOfEffect(bool mayCreate, bool (*mayDraw)(), cse::EffectSupport (*support)()) {
    if (!mayCreate && mayDraw()) {
        return Drawing::Full;
    }
    switch (support()) {
        case cse::EffectSupport::Yes:
        // Nothing speaks against it, and a server must not refuse a player only because of that.
        case cse::EffectSupport::Undecided:
            return Drawing::Full;
        case cse::EffectSupport::OnlyWithoutAntialiasing:
            return Drawing::OnlyWithoutAntialiasing;
        case cse::EffectSupport::No:
            break;
    }
    return Drawing::None;
}

Drawing DrawingOfAmbientOcclusion(const cse::fog::Fog*, bool mayCreate) {
    return DrawingOfEffect(mayCreate, AmbientOcclusion_MayDraw, AmbientOcclusion_Support);
}

// Reading the scene a second time costs as much at every quality, so Low leaves bloom out. What it needs is created
// all the same, because the quality can change at any time.
Drawing DrawingOfBloom(const cse::fog::Fog*, bool mayCreate) {
    const Drawing drawing = DrawingOfEffect(mayCreate, Bloom_MayDraw, Bloom_Support);
    return drawing == Drawing::Full && !CL_HighEffectQuality() ? Drawing::OnlyHighQuality : drawing;
}

Drawing DrawingOfSoftSmoke(const cse::fog::Fog*, bool mayCreate) {
    return DrawingOfEffect(mayCreate, SoftSmoke_MayDraw, SoftSmoke_Support);
}

Drawing DrawingOfVolumetricFog(const cse::fog::Fog* fog, bool mayCreate) {
    // Matched fog hides exactly what flat fog hides, so flat fog can take its place. Nothing can replace free fog.
    // Without fog there is nothing to draw, which is no reason to leave a server either.
    const bool canReplace = fog == nullptr || fog->kind == cse::fog::Kind::Matched;
    const Drawing without = canReplace ? Drawing::Flat : Drawing::None;
    // Creates what the renderer needs only for a map that has fog.
    const bool canDraw = fog != nullptr && mayCreate ? VolumetricFog_CanDraw() : VolumetricFog_MayDraw();
    return canDraw ? Drawing::Full : without;
}

#if defined(CSE_ENABLE_GPU_RENDERER)
void StopDrawing() {
    AmbientOcclusion_StopRenderer();
    Bloom_StopRenderer();
    VolumetricFog_StopRenderer();
    SoftSmoke_StopRenderer();
}
#endif

} // namespace

void CL_InitCseFeatureDrawing() {
    Cvar_RegisterVariable(&cl_effect_quality);
    CL_SetCseDrawingCheck(kAmbientOcclusion, DrawingOfAmbientOcclusion, AmbientOcclusion_MayDraw);
    CL_SetCseDrawingCheck(kBloom, DrawingOfBloom, Bloom_MayDraw);
    CL_SetCseDrawingCheck(kSoftSmoke, DrawingOfSoftSmoke, SoftSmoke_MayDraw);
    CL_SetCseDrawingCheck(kVolumetricFog, DrawingOfVolumetricFog, VolumetricFog_MayDraw);
    CL_SetCseFogCheck(VolumetricFog_IsDrawn);
}

void CL_StartCseFeatureDrawing() {
#if defined(CSE_ENABLE_GPU_RENDERER)
    cse::render::GpuSession& session = *cse::render::BackendGpuSession();
    cse::render::RenderThread& thread = *cse::render::BackendRenderThread();
    cse::render::SetBackendShutdownCallback(StopDrawing);
    AmbientOcclusion_StartRenderer(session, thread);
    Bloom_StartRenderer(session, thread);
    SoftSmoke_StartRenderer(session, thread);
    VolumetricFog_StartRenderer(session, thread);
#endif
}

bool CL_HighEffectQuality() {
    return cl_effect_quality.value != 0.0f;
}

bool AmbientOcclusion_Allowed() {
    return CL_CseFeatureVersion(kAmbientOcclusion) != 0;
}

bool Bloom_Allowed() {
    return CL_CseFeatureVersion(kBloom) != 0;
}

bool SoftSmoke_Allowed() {
    return CL_CseFeatureVersion(kSoftSmoke) != 0;
}

bool VolumetricFog_Allowed() {
    return CL_CseFeatureVersion(kVolumetricFog) != 0;
}
