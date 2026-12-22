// Presentation behavior of the Metal layer and AppKit: live window visibility, prefetched drawables and the
// drawable pool.
#include "metal_drawable.h"
#include "session_fixture.h"
#include <atomic>
#include <objc/runtime.h>

using namespace cse::render;
using namespace cse::render::fixture;

namespace {

constexpr int kWindowWidth = 32;
constexpr int kWindowHeight = 16;
constexpr int kPrefetchPresentations = 200;
constexpr Uint32 kPrefetchPollMilliseconds = 10;

std::atomic<unsigned> missingLayerDrawables{0};

// Replaces -[CAMetalLayer nextDrawable] while the fixture models a compositor that supplies no drawable.
void* MissingLayerDrawable(void*, SEL) {
    ++missingLayerDrawables;
    return nullptr;
}

void CheckLetterbox(GpuSession& session, std::string& error) {
    CHECK((ReadPresentedPixel(session, 0, 0, error) == Pixel{{0, 0, 0, 255}}));
    CHECK((ReadPresentedPixel(session, kWindowWidth / 2, 0, error) == Pixel{{255, 0, 0, 255}}));
}

void PresentUntilPrefetched(GpuSession& session, std::string& error) {
    presentationProbe = {};
    presentationProbe.active = true;
    for (int attempt = 0; attempt < kPrefetchPresentations && presentationProbe.nonblockingAcquisitions == 0;
        ++attempt) {
        CHECK(session.Present(false, true, error));
        if (presentationProbe.nonblockingAcquisitions == 0) {
            SDL_Delay(kPrefetchPollMilliseconds);
        }
    }
    presentationProbe.active = false;
    CHECK(presentationProbe.nonblockingAcquisitions == 1);
}

// Stale SDL flags do not stop presentation to a window AppKit shows; a window AppKit cannot
// show here, such as one covered on this desktop, keeps the wait-free skip.
void StaleFlags(GpuSession& session, SDL_Window* window, std::string& error) {
    CHECK(SDL_ShowWindow(window));
    CHECK(SDL_SyncWindow(window));
    // AppKit reports a fixture window unoccluded only once its application is active.
    CHECK(SDL_RaiseWindow(window));
    MetalWindowVisibility visibility;
    // The window server reports a newly shown window's occlusion asynchronously.
    constexpr int kOcclusionPolls = 50;
    constexpr Uint32 kOcclusionPollMilliseconds = 20;
    for (int poll = 0; poll < kOcclusionPolls; ++poll) {
        SDL_PumpEvents();
        CHECK(QueryMetalWindowVisibility(window, visibility));
        if (visibility.occlusionVisible) {
            break;
        }
        SDL_Delay(kOcclusionPollMilliseconds);
    }
    CHECK(visibility.visible && !visibility.miniaturized);
    presentationProbe = {};
    presentationProbe.active = true;
    presentationProbe.staleWindowFlags = true;
    CHECK(session.Present(true, true, error));
    presentationProbe.active = false;
    // Occlusion can change after the poll, so compare with the state Present read.
    const auto& presentation = session.LastPresentation();
    CHECK(presentation.sdlNonpresenting && presentation.nativeKnown && presentation.nativeVisible);
    CHECK(!presentation.nativeMinimized);
    CHECK(presentation.attempted == presentation.nativeUnoccluded);
    CHECK(presentationProbe.swapchainCalls == (presentation.attempted ? 1u : 0u));
    CHECK(presentation.consecutiveDrawableMisses == 0);
}

// Uncapped presentation never waits for a drawable on the render thread: it skips until the
// helper thread has one ready, then presents it. An unready drawable is not a layer miss.
void PrefetchedDrawables(GpuSession& session, std::string& error) {
    session.EnableDiagnostics(true);
    PresentUntilPrefetched(session, error);
    CHECK(presentationProbe.swapchainCalls == 0);
    CHECK(presentationProbe.blits >= 1);
    CHECK(session.Diagnostics().drawableMisses == 0);
    CHECK(session.Diagnostics().drawablesNotReady == presentationProbe.nonblockingCalls - 1);
    CHECK(session.LastPresentation().consecutiveDrawableMisses == 0);
    // Drawables the layer fails to supply to the helper thread are drawable misses, not unready drawables.
    auto* nextDrawable = class_getInstanceMethod(objc_getClass("CAMetalLayer"), sel_registerName("nextDrawable"));
    CHECK(nextDrawable);
    constexpr unsigned kHelperMisses = 3;
    const IMP original = method_setImplementation(nextDrawable, reinterpret_cast<IMP>(&MissingLayerDrawable));
    for (int attempt = 0; attempt < kPrefetchPresentations && missingLayerDrawables < kHelperMisses; ++attempt) {
        CHECK(session.Present(false, true, error));
        SDL_Delay(kPrefetchPollMilliseconds);
    }
    method_setImplementation(nextDrawable, original);
    CHECK(missingLayerDrawables >= kHelperMisses);
    // Present until the helper supplies a drawable again, which also ends its run of misses.
    PresentUntilPrefetched(session, error);
    CHECK(session.Diagnostics().drawableMisses == missingLayerDrawables);
    CHECK(session.LastPresentation().consecutiveDrawableMisses == 0);
}

// Titled and borderless windows keep the default drawable pool while prefetching.
void DrawablePool(GpuSession& session, SDL_Window* window, int defaultDrawableCount, std::string& error) {
    CHECK(MetalDrawableCount(window) == defaultDrawableCount);
    CheckLetterbox(session, error);
    for (const bool bordered : {false, true}) {
        CHECK(SDL_SetWindowBordered(window, bordered));
        CHECK(SDL_SyncWindow(window));
        CHECK(session.Present(false, true, error));
        CHECK(MetalDrawableCount(window) == defaultDrawableCount);
    }
    // VSync waits for the layer's next drawable again.
    presentationProbe = {};
    presentationProbe.active = true;
    CHECK(session.Present(true, true, error));
    presentationProbe.active = false;
    CHECK(presentationProbe.swapchainCalls == 1 && presentationProbe.nonblockingCalls == 0);
    CHECK(MetalDrawableCount(window) == defaultDrawableCount);
    CheckLetterbox(session, error);
}

}

int main() {
    std::string error;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    auto* window = SDL_CreateWindow("Metal presentation fixture", kWindowWidth, kWindowHeight, SDL_WINDOW_HIDDEN);
    CHECK(window);
    GpuSession session;
    CHECK(OpenSession(session, window, error));
    CHECK(session.Resize(kTargetSize, kTargetSize, 1, error));
    FrameSnapshot frame;
    frame.info = {1, 1, kTargetSize, kTargetSize};
    frame.events = {FrameEvent{}};
    frame.draws = {Solid(1, 0, 0)};
    CHECK(session.Render(frame, error));
    StaleFlags(session, window, error);
    constexpr int kDefaultDrawableCount = 3;
    CHECK(MetalDrawableCount(window) == kDefaultDrawableCount);
    PrefetchedDrawables(session, error);
    DrawablePool(session, window, kDefaultDrawableCount, error);
    session.Shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::cout << "Metal presentation passed\n";
    return EXIT_SUCCESS;
}
