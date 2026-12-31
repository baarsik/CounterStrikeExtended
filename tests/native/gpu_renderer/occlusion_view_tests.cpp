// Ambient occlusion in whole views, which the engine's own functions draw through the real backend: without strength
// the other order of drawing shows the same picture, the shade falls only on the solid parts of the map, it costs no
// more passes than it needs, and night vision measures nearly the same brightness. Bloom, which shares that order,
// gives every kind of lamp a glow and leaves the rest of the picture alone.
#include "ambient_occlusion.h"
#include "backend.h"
#include "bloom.h"
#include "engine_view.h"
#include "gpu_session.h"
#include "legacy_dispatch.h"
#include "night_vision.h"
#include "session_fixture.h"

#include <algorithm>
#include <cmath>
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

extern decltype(&glClear) qglClear;
extern decltype(&glClearColor) qglClearColor;

namespace cse::radar {

// The backend keeps its device in these tests.
std::uint64_t GraphicsGeneration() {
    return 1;
}

} // namespace cse::radar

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
constexpr unsigned kColors = 3;
constexpr int kPixels = kWidth * kHeight;
using Picture = std::vector<std::uint8_t>;

class Engine {
public:
    explicit Engine(unsigned samples, bool threaded = true, bool hasLamps = false) {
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
        SetBackendShutdownCallback([]() {
            AmbientOcclusion_StopRenderer();
            Bloom_StopRenderer();
        });
        AmbientOcclusion_StartRenderer(*BackendGpuSession(), *BackendRenderThread());
        Bloom_StartRenderer(*BackendGpuSession(), *BackendRenderThread());
        CHECK(AmbientOcclusion_Support() == cse::EffectSupport::Yes && Bloom_Support() == cse::EffectSupport::Yes);
        SetUp(kWidth, kHeight, hasLamps);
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
    CHECK(console.empty() && AmbientOcclusion_MayDraw() && Bloom_MayDraw());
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

// One step of night vision without grain. The first one forgets everything and adapts to the picture at once, the later
// ones keep that.
void ApplyNightVision(bool first, int x, int y, int width, int height) {
    cse::nightvision::Frame frame{};
    frame.style = cse::nightvision::Style::GreenPhosphor;
    frame.exposureEv = cse::nightvision::kMaximumExposureEv;
    frame.resetAdaptation = first;
    CHECK(cse::nightvision::ApplyGpuNightVision(frame, x, y, width, height) == cse::nightvision::GpuPass::Applied);
}

void AdaptToView(int x, int y, int width, int height) {
    ApplyNightVision(true, x, y, width, height);
}

void ClearPicture(int grey) {
    const float level = static_cast<float>(grey) / cse::nightvision::kChannelMaximum;
    qglClearColor(level, level, level, 1.0f);
    qglClear(GL_COLOR_BUFFER_BIT);
}

// The brightness that night vision has adapted to, in levels. Only its shaders know that number, but the gain depends
// on nothing else, so the middle of some grey pictures tells it. Each of them is off by up to half a level of the
// screen, their mean by much less.
double AdaptedBrightness() {
    constexpr int kDarkest = 16;
    constexpr int kBrightest = 80;
    constexpr int kFewestPictures = 10;
    // Where the color depends on the gain the most, and without a halo.
    constexpr double kLowestTone = 0.3;
    constexpr double kHighestTone = 0.58;
    constexpr int kGreen = 1;
    using namespace cse::nightvision;
    double sum = 0.0;
    int count = 0;
    for (int grey = kDarkest; grey <= kBrightest; ++grey) {
        ClearPicture(grey);
        ApplyNightVision(false, 0, 0, kWidth, kHeight);
        std::uint8_t pixel[kChannels];
        CHECK(BackendReadPixels(false, kWidth / 2, kHeight / 2, 1, 1, kChannels, 1, pixel));
        const double tone = (pixel[kGreen] / kChannelMaximum - kGreenShadow.g) / (kGreenMid.g - kGreenShadow.g) *
            kRampMidpoint;
        if (tone < kLowestTone || tone > kHighestTone) {
            continue;
        }
        const double gain = -std::log(1.0 - tone) / kToneShoulder / (grey / kChannelMaximum);
        CHECK(gain > kMinimumGain && gain < kMaximumGain);
        sum += kTargetBrightness * std::exp2(kMaximumExposureEv) / gain * kChannelMaximum;
        ++count;
    }
    CHECK(count >= kFewestPictures);
    return sum / count;
}

// In levels.
struct Brightness {
    double view;     // The mean of the finished view.
    double measured; // What night vision has adapted to.
};
double viewBrightness = 0.0;

void MeasureAndAdaptToView(int x, int y, int width, int height) {
    CHECK(x == 0 && y == 0 && width == kWidth && height == kHeight);
    Picture picture(kPixels * kChannels);
    CHECK(BackendReadPixels(false, x, y, width, height, kChannels, 1, picture.data()));
    double sum = 0.0;
    for (int pixel = 0; pixel < kPixels; ++pixel) {
        const std::uint8_t* color = &picture[pixel * kChannels];
        sum += cse::nightvision::Luminance({static_cast<float>(color[0]), static_cast<float>(color[1]),
            static_cast<float>(color[2])});
    }
    viewBrightness = sum / kPixels;
    AdaptToView(x, y, width, height);
}

Brightness MeasureView(bool allowed, float strength) {
    settings.allowed = allowed;
    settings.strength = strength;
    settings.nightVision = MeasureAndAdaptToView;
    BeginBackendFrame(kWidth, kHeight);
    DrawView();
    const Brightness brightness = {viewBrightness, AdaptedBrightness()};
    PresentBackendFrame(false, true);
    CHECK(console.empty() && AmbientOcclusion_MayDraw());
    return brightness;
}

// Night vision amplifies by a number divided by the brightness of the finished view, so it sees the shade.
void NightVision() {
    constexpr float kGameStrength = -1.0f;
    // Of AdaptedBrightness.
    constexpr double kLargestError = 0.3;
    // Each of the passes that find the mean rounds to whole levels, mostly in the same direction.
    constexpr double kLargestRounding = 3.0;
    // So the result falls by whole levels too.
    constexpr double kStep = 1.0;
    constexpr double kLeastFall = 0.2;
    constexpr double kLargestFall = 0.7;
    const Engine engine(kDefaultSceneSamples);
    for (const int grey : {60, 100, 140}) {
        BeginBackendFrame(kWidth, kHeight);
        ClearPicture(grey);
        AdaptToView(0, 0, kWidth, kHeight);
        const double measured = AdaptedBrightness();
        PresentBackendFrame(false, true);
        std::printf("a grey picture of %d levels: measured %.2f\n", grey, measured);
        CHECK(std::fabs(measured - grey) < kLargestError);
    }
    for (const bool highQuality : {true, false}) {
        settings.highQuality = highQuality;
        const Brightness usual = MeasureView(false, kGameStrength);
        const Brightness shaded = MeasureView(true, kGameStrength);
        std::printf("%s quality: %.2f levels, %.2f with shade; measured %.2f and %.2f\n",
            highQuality ? "high" : "low", usual.view, shaded.view, usual.measured, shaded.measured);
        const double fall = usual.view - shaded.view;
        CHECK(fall > kLeastFall && fall < kLargestFall);
        CHECK(std::fabs(usual.measured - usual.view) < kLargestRounding);
        CHECK(std::fabs(usual.measured - shaded.measured - fall) < kStep + kLargestError);
    }
}

// What bloom changes in the colors of the view of these things. The alpha of a view with a glow belongs to smoke.
struct Glow {
    int brighter = 0; // Pixels.
    int darker = 0;   // Values.
    int left = kWidth;
    int right = 0;
};

Glow MeasureGlow(const std::vector<std::string>& things) {
    SetThings({things});
    settings.bloomAllowed = false;
    const Picture usual = DrawPicture();
    settings.bloomAllowed = true;
    const Picture glowing = DrawPicture();
    Glow glow;
    for (int pixel = 0; pixel < kPixels; ++pixel) {
        bool isBrighter = false;
        for (unsigned channel = 0; channel < kColors; ++channel) {
            const int change = glowing[pixel * kChannels + channel] - usual[pixel * kChannels + channel];
            isBrighter = isBrighter || change > 0;
            glow.darker += change < 0 ? 1 : 0;
        }
        if (isBrighter) {
            ++glow.brighter;
            glow.left = std::min(glow.left, pixel % kWidth);
            glow.right = std::max(glow.right, pixel % kWidth);
        }
    }
    return glow;
}

// Each kind of lamp glows where the view shows it, and a lamp that is off or behind something does not.
void Lamps() {
    constexpr bool kThreaded = true;
    constexpr bool kWithLamps = true;
    constexpr int kFewestPixels = 50;
    // The glow is tight, so most of the picture stays as it is.
    constexpr int kMostPixels = kPixels / 10;
    for (const unsigned samples : {kSingleSceneSample, kDefaultSceneSamples}) {
        const Engine engine(samples, kThreaded, kWithLamps);
        settings.allowed = false;
        Bloom_NewMap();
        const Glow wall = MeasureGlow({});
        int widest = 0;
        for (const char* name : {"lantern", "shade", "glow"}) {
            const Glow glow = MeasureGlow({name});
            std::printf("%u samples, %s: %d pixels brighter, columns %d to %d, %d values darker; the lamp on the wall "
                "alone %d, columns %d to %d\n", samples, name, glow.brighter, glow.left, glow.right, glow.darker,
                wall.brighter, wall.left, wall.right);
            CHECK(glow.brighter > wall.brighter + kFewestPixels && glow.brighter < kMostPixels && glow.darker == 0);
            widest = std::max(widest, glow.right - glow.left);
        }
        CHECK(wall.brighter > kFewestPixels && wall.darker == 0 && widest > wall.right - wall.left);

        SwitchOff("lantern", true);
        CHECK(MeasureGlow({"lantern"}).brighter == wall.brighter);
        SwitchOff("lantern", false);
        // Behind the crate of the world, seen from here.
        PlaceEntity("lantern", {170, 90, 20}, {0, 0, 0});
        CHECK(MeasureGlow({"lantern"}).brighter == wall.brighter);

        // Together with the shade, whose order it shares.
        PlaceEntity("lantern", {100, 150, 120}, {0, 0, 0});
        settings.allowed = true;
        const Glow both = MeasureGlow({"player", "lantern", "shade", "glow"});
        CHECK(both.brighter > wall.brighter && both.darker == 0);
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
    {"night-vision", NightVision},
    {"lamps", Lamps},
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
