// Ambient occlusion in whole views, which the engine's own functions draw through the real backend: without strength
// the other order of drawing shows the same picture, the shade falls only on the solid parts of the map, and it costs
// no more passes than it needs.
#include "ambient_occlusion.h"
#include "backend.h"
#include "engine_view.h"
#include "gpu_session.h"
#include "session_fixture.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string error;
std::string console;

}

[[noreturn]] void Sys_Error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stderr, format, arguments);
    va_end(arguments);
    std::exit(EXIT_FAILURE);
}

void Con_Printf(const char* format, ...) {
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    console += text;
}

void Con_DPrintf(const char*, ...) {
}

namespace {

using namespace occlusion_views;
using namespace cse::render;

constexpr int kWidth = 400;
constexpr int kHeight = 300;
constexpr unsigned kChannels = 4;
constexpr int kPixels = kWidth * kHeight;
using Picture = std::vector<std::uint8_t>;

class Engine {
public:
    explicit Engine(unsigned samples, bool threaded = true) {
        CHECK(SDL_Init(SDL_INIT_VIDEO));
        fixture::FailOnSdlAssertions();
        window = SDL_CreateWindow("ambient occlusion", kWidth, kHeight, SDL_WINDOW_HIDDEN);
        CHECK(window);
        // Virtual machines and SwiftShader have only software devices.
        constexpr bool kAllowSoftware = true;
        CHECK(InitializeBackend(fixture::TestBackend(), window, error, samples, kAllowSoftware, threaded));
        fixture::ReportDevice(BackendGpuSession()->EffectAccess().device);
        BeginBackendFrame(kWidth, kHeight);
        CHECK(BackendGpuSession()->EffectAccess().samples ==
            (samples == kSingleSceneSample ? SDL_GPU_SAMPLECOUNT_1 : SDL_GPU_SAMPLECOUNT_4));
        settings = {};
        SetBackendShutdownCallback(AmbientOcclusion_StopRenderer);
        AmbientOcclusion_StartRenderer(*BackendGpuSession(), *BackendRenderThread());
        CHECK(AmbientOcclusion_Support() == cse::EffectSupport::Yes);
        SetUp(kWidth, kHeight);
    }

    ~Engine() {
        ShutdownBackend();
        SDL_DestroyWindow(window);
        SDL_Quit();
    }

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

private:
    SDL_Window* window = nullptr;
};

Picture DrawPicture() {
    TakeEvents();
    BeginBackendFrame(kWidth, kHeight);
    DrawView();
    Picture picture(kPixels * kChannels);
    CHECK(BackendReadPixels(false, 0, 0, kWidth, kHeight, kChannels, 1, picture.data()));
    PresentBackendFrame(false, true);
    // A shade that fails would leave the usual picture.
    CHECK(console.empty() && AmbientOcclusion_MayDraw());
    return picture;
}

int DifferentPixels(const Picture& first, const Picture& second) {
    int count = 0;
    for (int pixel = 0; pixel < kPixels; ++pixel) {
        count += std::memcmp(&first[pixel * kChannels], &second[pixel * kChannels], kChannels) != 0 ? 1 : 0;
    }
    return count;
}

// Two views in a row, because the depth trick treats them differently.
std::vector<Picture> DrawPictures(bool allowed, float strength) {
    settings.allowed = allowed;
    settings.strength = strength;
    std::vector<Picture> pictures;
    pictures.push_back(DrawPicture());
    pictures.push_back(DrawPicture());
    return pictures;
}

void StrengthZero() {
    constexpr float kGameStrength = -1.0f;
    // The least that the shade must change to show that it was drawn.
    constexpr int kFewestShadedPixels = kPixels / 50;
    constexpr float kFogDensity = 0.0015f;
    for (const unsigned samples : {kSingleSceneSample, kDefaultSceneSamples}) {
        const Engine engine(samples);
        for (const bool smoothColors : {false, true}) {
            for (const float fog : {0.0f, kFogDensity}) {
                for (const bool depthTrick : {false, true}) {
                    settings.smoothColors = smoothColors;
                    SetGameFog(fog);
                    SetDepthTrick(depthTrick);
                    // The fog and the trick need some views to settle.
                    DrawPictures(false, 0.0f);
                    DrawPictures(false, 0.0f);
                    const std::vector<Picture> usual = DrawPictures(false, 0.0f);
                    const std::vector<Picture> without = DrawPictures(true, 0.0f);
                    const std::vector<Picture> shaded = DrawPictures(true, kGameStrength);
                    for (std::size_t view = 0; view < usual.size(); ++view) {
                        const int differences = DifferentPixels(usual[view], without[view]);
                        const int shade = DifferentPixels(usual[view], shaded[view]);
                        std::printf("%u samples, smooth colors %d, fog %g, depth trick %d, view %zu: "
                            "%d pixels differ without strength, %d with it\n", samples, smoothColors, fog, depthTrick,
                            view, differences, shade);
                        CHECK(differences == 0);
                        CHECK(shade > kFewestShadedPixels);
                    }
                }
            }
        }
    }
}

// What is drawn after the shade and hides what is behind it looks as without shade. Its pixels are those that change
// with its colors.
void LaterThings() {
    constexpr int kFewestPixels = kPixels / 100;
    const Engine engine(kSingleSceneSample);
    settings.allowed = false;
    settings.otherColors = true;
    SetUp(kWidth, kHeight);
    const Picture otherColors = DrawPicture();
    settings.otherColors = false;
    SetUp(kWidth, kHeight);
    const Picture usual = DrawPicture();
    settings.allowed = true;
    const Picture shaded = DrawPicture();
    int later = 0;
    int laterShaded = 0;
    int darker = 0;
    int brighter = 0;
    for (int pixel = 0; pixel < kPixels; ++pixel) {
        const std::uint8_t* before = &usual[pixel * kChannels];
        const std::uint8_t* after = &shaded[pixel * kChannels];
        const bool changes = std::memcmp(before, after, kChannels) != 0;
        if (std::memcmp(before, &otherColors[pixel * kChannels], kChannels) != 0) {
            ++later;
            laterShaded += changes ? 1 : 0;
            continue;
        }
        darker += changes ? 1 : 0;
        for (unsigned channel = 0; channel < kChannels; ++channel) {
            brighter += after[channel] > before[channel] ? 1 : 0;
        }
    }
    std::printf("%d pixels of later things, %d of them shaded; %d other pixels darker, %d values brighter\n", later,
        laterShaded, darker, brighter);
    CHECK(later > kFewestPixels && laterShaded == 0);
    CHECK(darker > kFewestPixels && brighter == 0);
}

struct Work {
    std::uint64_t passes;
    std::uint64_t resolves;
    std::uint64_t copies;
    std::uint64_t draws;
    std::uint64_t effects;
};

// What one frame costs, until it is presented.
Work DrawFrame(bool allowed) {
    settings.allowed = allowed;
    WaitForBackend();
    const GpuSession& session = *BackendGpuSession();
    const RenderFrameCounters before = session.Diagnostics();
    BeginBackendFrame(kWidth, kHeight);
    DrawView();
    constexpr bool kWait = true;
    PresentBackendFrame(false, true, kWait);
    const RenderFrameCounters& after = session.Diagnostics();
    return {after.renderPasses - before.renderPasses, after.sceneResolves - before.sceneResolves,
        after.copyPasses - before.copyPasses, after.drawPackets - before.drawPackets,
        after.effectDraws - before.effectDraws};
}

void Passes() {
    for (const unsigned samples : {kSingleSceneSample, kDefaultSceneSamples}) {
        for (const bool threaded : {true, false}) {
            const Engine engine(samples, threaded);
            BackendGpuSession()->EnableDiagnostics(true);
            DrawFrame(false);
            const Work usual = DrawFrame(false);
            DrawFrame(true);
            const Work shaded = DrawFrame(true);
            const Work again = DrawFrame(false);
            for (const Work& work : {usual, shaded, again}) {
                std::printf("%u samples: %llu passes, %llu resolves, %llu copies, %llu draws, %llu effects\n", samples,
                    static_cast<unsigned long long>(work.passes), static_cast<unsigned long long>(work.resolves),
                    static_cast<unsigned long long>(work.copies), static_cast<unsigned long long>(work.draws),
                    static_cast<unsigned long long>(work.effects));
            }
            // Four of the shade, and one because the draws of the scene go on after it. The resolve that the shade
            // reads belongs to the pass before it, so it costs none.
            constexpr std::uint64_t kPassesOfShade = 4;
            CHECK(shaded.passes - usual.passes == kPassesOfShade + 1);
            CHECK(shaded.resolves - usual.resolves == (samples == kSingleSceneSample ? 0 : 1));
            CHECK(shaded.draws == usual.draws);
            CHECK(shaded.effects - usual.effects == 1);
            CHECK(again.passes == usual.passes && again.resolves == usual.resolves && again.copies == usual.copies &&
                again.draws == usual.draws && again.effects == usual.effects);
        }
    }
}

struct Case {
    const char* name;
    void (*run)();
};

constexpr Case kCases[] = {
    {"strength-zero", StrengthZero},
    {"later-things", LaterThings},
    {"passes", Passes},
};

} // namespace

int main(int argc, char** argv) {
    for (const Case& test : kCases) {
        if (argc == 2 && std::strcmp(argv[1], test.name) == 0) {
            test.run();
            return EXIT_SUCCESS;
        }
    }
    std::cerr << "Name one of the cases of this file\n";
    return EXIT_FAILURE;
}
