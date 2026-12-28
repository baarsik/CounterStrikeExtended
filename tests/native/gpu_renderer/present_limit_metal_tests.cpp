// Without VSync, the game can show no more frames than its display does. The window stays hidden: the cases state that
// it can present and count how often the session asks it for a drawable.
#include "session_fixture.h"

using namespace cse::render;
using namespace cse::render::fixture;

namespace {

constexpr int kWindowWidth = 32;
constexpr int kWindowHeight = 16;
// So slow that a second frame within the test is always over the limit.
constexpr float kSlowRefreshRate = 0.01f;
constexpr unsigned kFramesAfterPause = 2;
constexpr Pixel kRed{{255, 0, 0, 255}};
constexpr Pixel kGreen{{0, 255, 0, 255}};

void Render(GpuSession& session, std::uint64_t serial, const DrawPacket& draw, std::string& error) {
    FrameSnapshot frame;
    frame.info = {serial, 1, kTargetSize, kTargetSize};
    frame.events = {FrameEvent{}};
    frame.draws = {draw};
    CHECK(session.Render(frame, error));
}

PresentationRequest Describe(const GpuSession& session, bool limited, std::string& error) {
    PresentationRequest request;
    CHECK(session.DescribePresentation(false, false, request, error));
    request.windowCanPresent = true;
    request.limitToRefreshRate = limited;
    request.refreshRate = kSlowRefreshRate;
    return request;
}

void RefreshRate(const GpuSession& session, SDL_Window* window, std::string& error) {
    PresentationRequest request;
    CHECK(session.DescribePresentation(false, false, request, error));
    const auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    CHECK(mode);
    CHECK(request.refreshRate == mode->refresh_rate);
    CHECK(!request.limitToRefreshRate);
}

// Presents limited frames until the helper thread has a drawable ready for one of them.
void PresentUntilShown(GpuSession& session, const PresentationRequest& limited, std::string& error) {
    constexpr int kPresentations = 200;
    constexpr Uint32 kPollMilliseconds = 10;
    const unsigned shown = presentationProbe.nonblockingAcquisitions;
    for (int attempt = 0; attempt < kPresentations && presentationProbe.nonblockingAcquisitions == shown; ++attempt) {
        CHECK(session.Present(limited, error));
        // A frame that found no drawable leaves its turn to the next frame.
        CHECK(session.LastPresentation().attempted && !session.LastPresentation().rateLimited);
        if (presentationProbe.nonblockingAcquisitions == shown) {
            SDL_Delay(kPollMilliseconds);
        }
    }
    CHECK(presentationProbe.nonblockingAcquisitions == shown + 1);
}

void Limit(GpuSession& session, std::string& error) {
    const auto limited = Describe(session, true, error);
    CHECK(session.SelectPresentMode(limited, error));
    presentationProbe = {};
    presentationProbe.active = true;
    std::uint64_t serial = 0;
    Render(session, ++serial, Solid(1, 0, 0), error);
    constexpr unsigned kUnreadyFrames = 5;
    presentationProbe.prefetchNotReady = true;
    for (unsigned frame = 0; frame < kUnreadyFrames; ++frame) {
        CHECK(session.Present(limited, error));
    }
    CHECK(presentationProbe.nonblockingCalls == kUnreadyFrames);
    presentationProbe.prefetchNotReady = false;
    // The first frames after a pause may use the one frame by which the schedule can lag.
    for (unsigned frame = 0; frame < kFramesAfterPause; ++frame) {
        PresentUntilShown(session, limited, error);
    }
    const unsigned requests = presentationProbe.nonblockingCalls;

    // The frame over the limit asks for no drawable, but it is drawn and kept for screenshots.
    Render(session, ++serial, Solid(0, 1, 0), error);
    CHECK(session.Present(limited, error));
    CHECK(presentationProbe.nonblockingCalls == requests);
    CHECK(!session.LastPresentation().attempted);
    CHECK(session.LastPresentation().rateLimited);
    CHECK(ReadPresentedPixel(session, kWindowWidth / 2, kWindowHeight / 2, error) == kGreen);

    // A frame that must be seen, such as a loading image, ignores the limit.
    Render(session, ++serial, Solid(1, 0, 0), error);
    CHECK(session.Present(Describe(session, false, error), error));
    CHECK(presentationProbe.nonblockingCalls == requests + 1);
    CHECK(session.LastPresentation().attempted && !session.LastPresentation().rateLimited);
    CHECK(ReadPresentedPixel(session, kWindowWidth / 2, kWindowHeight / 2, error) == kRed);
    presentationProbe.active = false;
}

}

int main() {
    std::string error;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    auto* window = SDL_CreateWindow("Present limit fixture", kWindowWidth, kWindowHeight, SDL_WINDOW_HIDDEN);
    CHECK(window);
    GpuSession session;
    CHECK(OpenSession(session, window, error));
    CHECK(session.Resize(kTargetSize, kTargetSize, 1, error));
    RefreshRate(session, window, error);
    Limit(session, error);
    session.Shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::cout << "Present limit passed\n";
    return EXIT_SUCCESS;
}
