// What night_vision.cpp needs from the rest of the engine.
#include "night_vision.h"
#include "night_vision_gl.h"
#include "quakedef.h"
#include "client.h"
#include "conprint.h"
#include "render.h"
#include "sys.h"
#include "view.h"
#include "render/backend.h"
#include "render/native/legacy_dispatch.h"
#include "request_sides.h"

#include <cstring>

int host_framecount = 0;
client_state_t cl;

namespace {

bool isMainView = true;
bool rendererWorks = true;
int applied = 0;

} // namespace

bool R_IsMainView() {
    return isMainView;
}

double Sys_FloatTime() {
    constexpr double kFramesPerSecond = 100.0;
    return host_framecount / kFramesPerSecond;
}

int V_FadeAlpha() {
    return 0;
}

void Con_Printf(const char*, ...) {
}

namespace cse {
namespace render {

struct NightVisionGl::Impl {};

NightVisionGl::NightVisionGl() = default;
NightVisionGl::~NightVisionGl() = default;

bool NightVisionGl::Supported() {
    return rendererWorks;
}

bool NightVisionGl::Apply(const nightvision::Frame&, int, int, int, int) {
    ++applied;
    return true;
}

const std::string& NightVisionGl::LastError() const {
    static const std::string error = "test renderer";
    return error;
}

void NightVisionGl::Shutdown() {
}

bool UsingGpu() {
    return false;
}

const char* BackendLabel() {
    return "Test";
}

bool LegacyIndexedDrawingAllowed() {
    return true;
}

} // namespace render
} // namespace cse

namespace night_vision_requests {

void StartEngine() {
    cse::nightvision::Shutdown();
    // Requests of the last test must not count.
    host_framecount += 10;
    isMainView = true;
    rendererWorks = true;
}

void* EngineFactory(const char* name, int* result) {
    return Sys_GetFactoryThis()(name, result);
}

void NextFrame() {
    ++host_framecount;
}

void SetMainView(bool isMain) {
    isMainView = isMain;
}

void SetRendererWorks(bool works) {
    rendererWorks = works;
}

bool DrawEndOfView() {
    constexpr int kWidth = 640;
    constexpr int kHeight = 480;
    const int before = applied;
    cse::nightvision::ApplyToView(0, 0, kWidth, kHeight);
    return applied != before;
}

} // namespace night_vision_requests
