// Presentation to a window: letterboxing, allocation failures, resizes that race acquisition, and the retained image
// that screenshots read. Behavior of the Metal layer itself is in presentation_metal_tests.cpp.
#include "radar_renderer_gpu.h"
#include "session_fixture.h"

using namespace cse::render;
using namespace cse::render::fixture;

namespace {

constexpr int kWideWidth = 32;
constexpr int kWideHeight = 16;
constexpr unsigned kOpaque = 255;

// Starts counting the renderer's presentation calls.
PresentationProbe& StartProbe() {
    presentationProbe = {};
    presentationProbe.active = true;
    return presentationProbe;
}

void CheckLetterbox(GpuSession& session, std::string& error) {
    CHECK((ReadPresentedPixel(session, 0, 0, error) == Pixel{{0, 0, 0, kOpaque}}));
    CHECK((ReadPresentedPixel(session, kWideWidth - 1, kWideHeight - 1, error) == Pixel{{0, 0, 0, kOpaque}}));
    CHECK((ReadPresentedPixel(session, kWideWidth / 2, 0, error) == Pixel{{255, 0, 0, kOpaque}}));
    CHECK((ReadPresentedPixel(session, kWideWidth / 2, kWideHeight / 2, error) == Pixel{{255, 0, 0, kOpaque}}));
}

void HiddenAndEmptyWindows(GpuSession& session, std::string& error) {
    StartProbe();
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.swapchainCalls == 0 && presentationProbe.nonblockingCalls == 0);
    CHECK(presentationProbe.blits == 1 && presentationProbe.clears == 1);
    presentationProbe.active = false;
    CheckLetterbox(session, error);
    StartProbe().zeroWindowPixels = true;
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.swapchainCalls == 0 && presentationProbe.nonblockingCalls == 0);
    CHECK(session.LastPresentation().zeroSizedDrawable);
    presentationProbe.active = false;
    CheckLetterbox(session, error);
}

void ShownWindow(GpuSession& session, SDL_Window* window, std::string& error) {
    ShowWindow(window, error);
    StartProbe().zeroWindowPixels = true;
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.swapchainCalls == 0 && presentationProbe.nonblockingCalls == 0);
    presentationProbe.active = false;
    CheckLetterbox(session, error);
    // Stale SDL flags do not stop presentation to a window that the system shows. Without the system's view they do.
    StartProbe().staleWindowFlags = true;
    CHECK(session.Present(true, true, error));
    presentationProbe.active = false;
    const auto& presentation = session.LastPresentation();
    CHECK(presentation.sdlNonpresenting);
    CHECK(presentation.attempted == (presentation.nativeKnown && presentation.nativeVisible &&
        !presentation.nativeMinimized && presentation.nativeUnoccluded));
    CHECK(presentationProbe.swapchainCalls == (presentation.attempted ? 1u : 0u));
#ifdef _WIN32
    CHECK(presentation.attempted);
#endif
    session.EnableDiagnostics(true);
    StartProbe().noSwapchainTexture = true;
    CHECK(session.Present(true, true, error));
    CHECK(session.Diagnostics().drawableMisses == 1 && session.LastPresentation().consecutiveDrawableMisses == 1);
    CHECK(presentationProbe.acquisitions == 0);
    StartProbe();
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.swapchainCalls == 1 && presentationProbe.acquisitions == 1);
    CHECK(session.Diagnostics().drawableMisses == 1 && session.LastPresentation().consecutiveDrawableMisses == 0);
    presentationProbe.active = false;
    CheckLetterbox(session, error);
}

// Only the Metal helper thread skips images. The other drivers wait for an older frame, not for the display.
void PacingChanges(GpuSession& session, std::string& error) {
    if (TestBackend() == Backend::Metal) {
        return;
    }
    constexpr unsigned kPresentations = 32;
    for (const bool vsync : {false, true, false}) {
        StartProbe();
        for (unsigned index = 0; index < kPresentations; ++index) {
            CHECK(session.Present(vsync, true, error));
        }
        CHECK(presentationProbe.swapchainCalls == kPresentations && presentationProbe.nonblockingCalls == 0);
        CHECK(presentationProbe.acquisitions == kPresentations);
        presentationProbe.active = false;
        CheckLetterbox(session, error);
    }
}

void AllocationFailures(GpuSession& session, SDL_Window* window, std::string& error) {
    constexpr int kWiderWidth = 40;
    ResizeWindow(window, kWiderWidth, kWideHeight, error);
    // Feasible allocation failures happen before acquiring a swapchain image.
    StartProbe().allocationsUntilFailure = 1;
    CHECK(!session.Present(true, true, error));
    CHECK(error.find("fixture final-color allocation failure") != std::string::npos);
    CHECK(presentationProbe.cancellations == 0 && presentationProbe.acquisitions == 0);
    presentationProbe.active = false;
    CHECK(session.Present(true, true, error));
    // A post-acquisition drawable change must retire by submission, preserving the allocation diagnostic.
    StartProbe().mismatch = true;
    presentationProbe.allocationsUntilFailure = 1;
    CHECK(!session.Present(true, true, error));
    CHECK(error.find("fixture final-color allocation failure") != std::string::npos);
    CHECK(presentationProbe.acquisitions == 1);
    // The scene was committed before the drawable wait; the failed presentation commands still submit.
    CHECK(presentationProbe.submissionsBeforeAcquire == 1);
    CHECK(presentationProbe.cancellations == 0 && presentationProbe.submissions == 2);
    presentationProbe.active = false;
    CHECK(session.Present(true, true, error));
    CHECK(session.Finish(error));
}

// The resolve of an unscaled multisample scene is both the presented image and the next readback source.
void RetainedResolve(GpuSession& session, SDL_Window* window, std::string& error) {
    constexpr int kCenter = kTargetSize / 2;
    const Pixel red{{255, 0, 0, kOpaque}};
    const Pixel green{{0, 255, 0, kOpaque}};
    const Pixel blue{{0, 0, 255, kOpaque}};
    ResizeWindow(window, kTargetSize, kTargetSize, error);
    CHECK(OpenSession(session, window, error));
    CHECK(session.Resize(kTargetSize, kTargetSize, 4, error));
    CHECK(session.SampleCount() == 4);
    FrameSnapshot frame;
    frame.info = {1, 1, kTargetSize, kTargetSize};
    frame.events = {FrameEvent{}};
    frame.draws = {Solid(1, 0, 0)};
    CHECK(session.Render(frame, error));
    StartProbe();
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.acquisitions == 1 && presentationProbe.blits == 1);
    CHECK(presentationProbe.fullOverwrites == 1 && presentationProbe.clears == 0);
    // The GPU renders the scene while the CPU waits for a drawable; only the drawable copy follows.
    CHECK(presentationProbe.submissionsBeforeAcquire == 1 && presentationProbe.submissions == 2);
    presentationProbe.active = false;
    // Reading the next resolved scene must preserve the last presented pixels.
    frame.draws[0] = Solid(0, 1, 0);
    StartProbe().allocationsUntilFailure = 1;
    CHECK(!session.Render(frame, error, SceneOutput::Resolved));
    CHECK(error.find("fixture final-color allocation failure") != std::string::npos);
    presentationProbe.active = false;
    CHECK(ReadScenePixel(session, kCenter, kCenter, error) == red);
    CHECK(ReadPresentedPixel(session, kCenter, kCenter, error) == red);
    StartProbe().allocationsUntilFailure = 1;
    CHECK(session.Render(frame, error, SceneOutput::ResolvedIfAvailable));
    CHECK(error.empty() && presentationProbe.allocationsUntilFailure == 0);
    presentationProbe.active = false;
    // The backdrop must sample the new resolve, even when the first allocation failed.
    constexpr std::uint64_t kBackdropEpoch = 1;
    CseRadarBackdropDraw backdrop{};
    backdrop.size = sizeof(backdrop);
    backdrop.rendererEpoch = kBackdropEpoch;
    backdrop.hud = {kTargetSize, kTargetSize};
    backdrop.extent = kTargetSize;
    backdrop.shape = CSE_RADAR_SHAPE_SQUARE;
    backdrop.darken = 1;
    backdrop.opacity = 1;
    CHECK(session.RadarEffects(kBackdropEpoch).DrawRadarBackdrop(backdrop, frame.draws[0].raster) == CSE_RADAR_OK);
    CHECK(ReadScenePixel(session, kCenter, kCenter, error) == green);
    CHECK(ReadPresentedPixel(session, kCenter, kCenter, error) == red);
    CHECK(session.Present(true, true, error));
    // Resolve in the draw pass. Reusing the original resolve target must
    // preserve the most recent presentation and the new scene's exact pixels.
    session.EnableDiagnostics(true);
    frame.draws[0] = Solid(0, 0, 1);
    CHECK(session.Render(frame, error, SceneOutput::Resolved));
    CHECK(ReadScenePixel(session, kCenter, kCenter, error) == blue);
    CHECK(session.Diagnostics().renderPasses == 1 && session.Diagnostics().sceneResolves == 1);
    CHECK(session.Resize(kTargetSize * 2, kTargetSize, 4, error));
    CHECK(ReadPresentedPixel(session, kCenter, kCenter, error) == green);
    session.Shutdown();
}

void ScaledAndCopiedScenes(GpuSession& session, SDL_Window* window, std::string& error) {
    // Matching aspect ratios must cover every drawable pixel even at a non-integral scale.
    constexpr int kSceneWidth = 800;
    constexpr int kSceneHeight = 600;
    constexpr int kDrawableWidth = 228;
    constexpr int kDrawableHeight = 171;
    const Pixel red{{255, 0, 0, kOpaque}};
    ResizeWindow(window, kDrawableWidth, kDrawableHeight, error);
    CHECK(OpenSession(session, window, error));
    CHECK(session.Resize(kSceneWidth, kSceneHeight, 1, error));
    FrameSnapshot solid;
    solid.info = {1, 1, kSceneWidth, kSceneHeight};
    solid.events = {MakeClear(kClearColor, {{1, 0, 0, 1}})};
    CHECK(session.Render(solid, error));
    CHECK(session.Present(true, true, error));
    for (const int x : {0, kDrawableWidth - 1}) {
        for (const int y : {0, kDrawableHeight - 1}) {
            CHECK(ReadPresentedPixel(session, x, y, error) == red);
        }
    }
    session.Shutdown();
    // An unscaled single-sample scene is copied, not blitted, into the retained presentation,
    // which stays readable while the next scene loads and overwrites the scene color.
    CHECK(OpenSession(session, window, error));
    CHECK(session.Resize(kDrawableWidth, kDrawableHeight, 1, error));
    solid.info = {1, 1, kDrawableWidth, kDrawableHeight};
    CHECK(session.Render(solid, error));
    StartProbe();
    CHECK(session.Present(true, true, error));
    CHECK(presentationProbe.blits == (presentationProbe.acquisitions ? 1u : 0u));
    presentationProbe.active = false;
    solid.events[0].clear.color = {{0, 0, 1, 1}};
    CHECK(session.Render(solid, error));
    CHECK(ReadPresentedPixel(session, kDrawableWidth - 1, kDrawableHeight - 1, error) == red);
    CHECK((ReadScenePixel(session, kDrawableWidth - 1, kDrawableHeight - 1, error) == Pixel{{0, 0, 255, kOpaque}}));
    session.Shutdown();
}

}

int main() {
    std::string error;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    // Titled Windows windows have a minimum width above these sizes.
    auto* window = SDL_CreateWindow("GPU presentation fixture", kWideWidth, kWideHeight,
        SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS);
    CHECK(window);
    ResizeWindow(window, kWideWidth, kWideHeight, error);
    GpuSession session;
    CHECK(OpenSession(session, window, error));
    CHECK(session.Resize(kTargetSize, kTargetSize, 1, error));
    FrameSnapshot frame;
    frame.info = {1, 1, kTargetSize, kTargetSize};
    frame.events = {FrameEvent{}};
    frame.draws = {Solid(1, 0, 0)};
    CHECK(session.Render(frame, error));
    HiddenAndEmptyWindows(session, error);
    ShownWindow(session, window, error);
    PacingChanges(session, error);
    AllocationFailures(session, window, error);
    session.Shutdown();
    RetainedResolve(session, window, error);
    ScaledAndCopiedScenes(session, window, error);
    session.Shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::cout << "GPU presentation passed\n";
    return EXIT_SUCCESS;
}
