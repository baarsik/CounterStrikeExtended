#pragma once
#include "backend_selection.h"
#include "fog_grid.h"
#include "scene_alpha.h"
#include "smooth_color.h"
#include <array>
#include <cstddef>
#include <string>

struct SDL_Window;

namespace cse {
namespace render {
class FrameRecorder;
class GpuSession;
class RenderThread;

#if defined(CSE_DEDICATED_ENGINE)
inline void ClearBackendSurfaceMeshes() {
}
inline bool UsingGpu() {
    return false;
}
inline Backend ActiveBackend() {
    return Backend::OpenGL;
}
inline const char* BackendLabel() {
    return BackendLabel(Backend::OpenGL);
}
inline GpuSession* BackendGpuSession() {
    return nullptr;
}
inline void SetBackendFogGrid(FogGrid) {
}
inline void SetBackendSmoothColor(SmoothColor) {
}
inline void SetBackendSceneAlpha(SceneAlpha) {
}
inline void ClearBackendSceneAlpha(const std::array<int, 4>&) {
}
#else
// True when the engine draws through SDL_GPU and no OpenGL context exists.
bool UsingGpu();
Backend ActiveBackend();
// The active renderer's name for messages.
const char* BackendLabel();
// The graphics adapter the active SDL_GPU renderer runs on, or an empty string.
const char* BackendDeviceName();
void ClearBackendSurfaceMeshes();
bool SubmitBackendQuad(const std::array<float, 4>& bounds, const std::array<float, 4>& uv);
bool SubmitBackendSurface(const void* identity, const float* vertices, std::size_t count, std::size_t stride,
    float scroll, bool detail);
// Ripples the texture per pixel in the following draws, whose coordinates count water tiles. The phase is in radians.
// Returns false on OpenGL, where the caller moves the coordinates itself.
bool BeginBackendWater(float phase);
void EndBackendWater();
// Marks the following draws for volumetric fog until the next call. Without a grid in the session, see
// GpuSession::SetSceneFog, they look as usual. Does nothing on OpenGL.
void SetBackendFogGrid(FogGrid mode);
// Marks the following draws for noise and smooth light until the next call. If the session cannot create the shaders,
// the draws look as usual and the console says so once. Does nothing on OpenGL.
void SetBackendSmoothColor(SmoothColor mode);
// Marks what the following draws do to the alpha of the scene until the next call. Does nothing on OpenGL.
void SetBackendSceneAlpha(SceneAlpha mode);
// Makes the alpha of a part of the scene 1 and leaves everything else as it is. The part is given as for glScissor.
// Does nothing on OpenGL.
void ClearBackendSceneAlpha(const std::array<int, 4>& part);
constexpr unsigned kDefaultSceneSamples = 4;
constexpr unsigned kSingleSceneSample = 1;
// Makes a renderer active on a window. OpenGL only becomes the active renderer, since its context belongs to the
// window's owner. On failure nothing stays initialized and another renderer can be tried on a new window. When
// threaded, SDL_GPU work runs on a thread of its own while the caller records the next frame; every function here
// still belongs to the window's thread.
bool InitializeBackend(Backend backend, SDL_Window* window, std::string& error,
    unsigned samples = kDefaultSceneSamples, bool allowSoftware = false, bool threaded = true);
// Clears, reads back and presents one frame, returning errors that would be fatal in a later frame. A driver can create
// a device and still fail here. Leaves the same clean state as a failed InitializeBackend.
bool ProbeBackendFrame(std::string& error);
// Reports something about renderer startup. The window opens before the console exists, so the text goes to stderr and
// is repeated in the console by PrintStartupNotes.
void AddStartupNote(const std::string& note);
void PrintStartupNotes();
void ShutdownBackend();
// Called once, right before the running SDL_GPU renderer shuts down for any reason, while its device and its thread
// still work. For everything outside the renderer that keeps resources on the device.
void SetBackendShutdownCallback(void (*callback)());
void BeginBackendFrame(int width, int height);
// Returns once the previous frame is presented, so the game is never more than one frame ahead. With VSync, or to
// wait on purpose, it returns once this frame is presented. With limitToRefreshRate, a frame that comes sooner than the
// display can show it may be drawn without reaching the window; leave it off for an image that must be seen.
void PresentBackendFrame(bool vsync, bool preserveAspect, bool wait = false, bool limitToRefreshRate = false);
void FlushBackend(bool resolveIfAvailable = false);
// Waits until everything that was flushed has been drawn.
void WaitForBackend();
// Submits a view that will not be presented, and waits for the one before it.
void FlushBackendView();
bool BackendReadPixels(bool presented, int x, int y, int width, int height, unsigned components,
    unsigned alignment, void* pixels);
bool BackendUploadSucceeded();
void BackendDrawableSize(int& width, int& height);
// Captures use the retained presentation, which can predate a pending window resize.
bool BackendPresentedSize(int& width, int& height);
// Private engine services; callers must flush captured work before executing session operations. While the render
// thread works, use the session only for its extent and its effects.
FrameRecorder* BackendRecorder();
GpuSession* BackendGpuSession();
// Runs the session's work. Never null while an SDL_GPU renderer is active, even if it works without a thread.
RenderThread* BackendRenderThread();
bool BackendSceneActive();
#endif
}
}
