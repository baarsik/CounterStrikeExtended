// swds is the dedicated server engine. The software client renderer was removed, so
// this file provides the render-facing definitions that the retained shared engine
// code still links against. swds never initializes the client: CEngineAPI::Run
// refuses, and Host_Init skips video, drawing and rendering when cls.state is
// ca_dedicated. Unless a comment says otherwise, every entry point here is
// therefore unreachable from a running dedicated server.

#if defined(__APPLE__)
#include "VGui1NativeRuntime.h"
#endif
#include "vgui_EngineSurface.h"
#include "vgui_int.h"

#include <cstddef>

// No EngineSurface instance exists in this image: the interface is not exposed.
void EngineSurface::freeEngineSurface() {
}

void EngineSurface::refreshFileTextures() {
}

bool EngineSurface::deleteTexture(int) {
    return false;
}

#if defined(__APPLE__)
namespace cse_vgui1_native {
bool UploadEngineFontPage(IEngineSurface*, int, const unsigned char*, std::size_t) noexcept {
    return false;
}

bool RetireEngineFontPage(IEngineSurface*, int, bool) noexcept {
    return false;
}
} // namespace cse_vgui1_native
#endif

void VGui_ViewportPaintBackground(int*) {
}
