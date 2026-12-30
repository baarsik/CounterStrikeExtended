#include "backend.h"
#include "native/gpu_session.h"
#include "native/legacy_dispatch.h"
#include "native/render_thread.h"
#include "../gpu_renderer/test_support.h"
#include "gl_slots.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << __LINE__ << ": " #condition << " " << SDL_GetError() << "\n"; \
        std::abort(); \
    } \
} while (false)

namespace {
std::string consoleText;
std::string debugText;

std::string FormatMessageText(const char* format, va_list arguments) {
    std::array<char, 1024> text{};
    std::vsnprintf(text.data(), text.size(), format, arguments);
    return text.data();
}
}

[[noreturn]] void Sys_Error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const std::string text = FormatMessageText(format, arguments);
    va_end(arguments);
    throw std::runtime_error(text);
}

void Con_Printf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    consoleText += FormatMessageText(format, arguments);
    va_end(arguments);
}

void Con_DPrintf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    debugText += FormatMessageText(format, arguments);
    va_end(arguments);
}

namespace {
constexpr int kBaselineSystemRamMiB = 8 * 1024;
int systemRamMiB = kBaselineSystemRamMiB;
int createdDeviceDebugMode = -1;

// Failures a driver can report after the renderer was chosen.
enum class StartupFault { None, Device, Acquire, IgnoredWork };
// Atomic because the render thread asks, too.
std::atomic<StartupFault> startupFault{StartupFault::None};
// Slowed render passes make a caller that does not wait return before they finish.
std::atomic<bool> slowPasses{false};
std::atomic<unsigned> finishedPasses{0};
std::atomic<std::thread::id> passThread;
std::atomic<unsigned> prefetchedAcquisitions{0};
// Reports the window presentable, whatever covers it, on a display so slow that every later frame comes too soon.
bool slowDisplay = false;
// Refuses the shaders for noise and smooth light.
std::atomic<bool> failSmoothShaders{false};
// Every case runs with the render thread and, given a last argument "inline", without it.
bool threaded = true;

bool StartBackend(SDL_Window* window, std::string& error) {
    // Virtual machines and SwiftShader have only software devices.
    constexpr bool kAllowSoftware = true;
    const bool started = cse::render::InitializeBackend(cse::render::fixture::TestBackend(), window, error,
        cse::render::kDefaultSceneSamples, kAllowSoftware, threaded);
    if (!started) {
        std::cerr << "not started: " << error << "\n";
    }
    return started;
}
}

// Supply installed RAM independently of the host so both runtime budgets are exercised.
extern "C" int SDLCALL SDL_GetSystemRAM(void) {
    return systemRamMiB;
}

extern "C" SDL_GPUDevice* SDLCALL SDL_CreateGPUDeviceWithProperties(SDL_PropertiesID properties) {
    if (startupFault == StartupFault::Device) {
        SDL_SetError("fixture device failure");
        return nullptr;
    }
    createdDeviceDebugMode = SDL_GetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, true);
    return cse::render::fixture::Original<decltype(&SDL_CreateGPUDeviceWithProperties)>(
        "SDL_CreateGPUDeviceWithProperties")(properties);
}

extern "C" SDL_GPUShader* SDLCALL SDL_CreateGPUShader(SDL_GPUDevice* device, const SDL_GPUShaderCreateInfo* info) {
    if (failSmoothShaders && std::strstr(info->entrypoint, "Smooth")) {
        SDL_SetError("fixture shader failure");
        return nullptr;
    }
    return cse::render::fixture::Original<decltype(&SDL_CreateGPUShader)>("SDL_CreateGPUShader")(device, info);
}

extern "C" bool SDLCALL SDL_WaitAndAcquireGPUSwapchainTexture(SDL_GPUCommandBuffer* command, SDL_Window* window,
    SDL_GPUTexture** texture, Uint32* width, Uint32* height) {
    if (startupFault == StartupFault::Acquire) {
        return SDL_SetError("fixture swapchain failure");
    }
    return cse::render::fixture::Original<decltype(&SDL_WaitAndAcquireGPUSwapchainTexture)>(
        "SDL_WaitAndAcquireGPUSwapchainTexture")(command, window, texture, width, height);
}

extern "C" bool SDLCALL SDL_AcquireGPUSwapchainTexture(SDL_GPUCommandBuffer* command, SDL_Window* window,
    SDL_GPUTexture** texture, Uint32* width, Uint32* height) {
    ++prefetchedAcquisitions;
    if (startupFault == StartupFault::Acquire) {
        return SDL_SetError("fixture swapchain failure");
    }
    return cse::render::fixture::Original<decltype(&SDL_AcquireGPUSwapchainTexture)>(
        "SDL_AcquireGPUSwapchainTexture")(command, window, texture, width, height);
}

extern "C" void SDLCALL SDL_DownloadFromGPUTexture(SDL_GPUCopyPass* pass, const SDL_GPUTextureRegion* source,
    const SDL_GPUTextureTransferInfo* destination) {
    // Fresh transfer memory is zero, so the pixel comes back transparent instead of opaque black.
    if (startupFault != StartupFault::IgnoredWork) {
        cse::render::fixture::Original<decltype(&SDL_DownloadFromGPUTexture)>("SDL_DownloadFromGPUTexture")(
            pass, source, destination);
    }
}

extern "C" void SDLCALL SDL_EndGPURenderPass(SDL_GPURenderPass* pass) {
    constexpr std::chrono::milliseconds kDelay(20);
    if (slowPasses) {
        std::this_thread::sleep_for(kDelay);
    }
    cse::render::fixture::Original<decltype(&SDL_EndGPURenderPass)>("SDL_EndGPURenderPass")(pass);
    passThread = std::this_thread::get_id();
    ++finishedPasses;
}

extern "C" SDL_WindowFlags SDLCALL SDL_GetWindowFlags(SDL_Window* window) {
    const auto flags = cse::render::fixture::Original<decltype(&SDL_GetWindowFlags)>("SDL_GetWindowFlags")(window);
    constexpr SDL_WindowFlags kNonpresenting = SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED;
    return slowDisplay ? flags & ~kNonpresenting : flags;
}

extern "C" const SDL_DisplayMode* SDLCALL SDL_GetCurrentDisplayMode(SDL_DisplayID display) {
    const auto* mode = cse::render::fixture::Original<decltype(&SDL_GetCurrentDisplayMode)>(
        "SDL_GetCurrentDisplayMode")(display);
    if (!slowDisplay || !mode) {
        return mode;
    }
    constexpr float kSlowRefreshRate = 0.01f;
    static SDL_DisplayMode slowMode;
    slowMode = *mode;
    slowMode.refresh_rate = kSlowRefreshRate;
    return &slowMode;
}

void CheckNoBackend() {
    using namespace cse::render;
    CHECK(!UsingGpu());
    CHECK(ActiveBackend() == Backend::OpenGL);
    CHECK(std::strcmp(BackendLabel(), "OpenGL") == 0);
    CHECK(!BackendGpuSession());
    CHECK(!BackendRecorder());
    CHECK(!BackendRenderThread());
    CHECK(BackendDeviceName()[0] == '\0');
}

unsigned shutdowns = 0;
bool threadRanAtShutdown = false;

// Where a feature releases what it keeps on the device, so the device and the thread still have to be there.
void OnShutdown() {
    using namespace cse::render;
    ++shutdowns;
    CHECK(UsingGpu() && BackendGpuSession() && BackendGpuSession()->EffectAccess().device);
    CHECK(BackendRenderThread());
    BackendRenderThread()->Drain();
    BackendRenderThread()->Run([]() {
        threadRanAtShutdown = true;
    });
}

void RequireShutdownCallback(bool threadWorks) {
    CHECK(shutdowns == 1);
    // A thread that has failed takes no more work, but can still be waited for.
    CHECK(threadRanAtShutdown || !threadWorks);
    // The next renderer has to ask for it again.
    cse::render::ShutdownBackend();
    CHECK(shutdowns == 1);
    shutdowns = 0;
    threadRanAtShutdown = false;
}

// A new renderer has a scene before its first frame, and keeps it while its window has no pixels.
void CheckSceneSize(int size) {
    using namespace cse::render;
    const auto expected = static_cast<std::uint32_t>(size);
    const SceneExtent scene = BackendGpuSession()->Extent();
    CHECK(scene.width == expected && scene.height == expected);
}

// What the game does at startup: every attempt has its own window, and a failed one leaves nothing behind.
void StartupAttempts() {
    using namespace cse::render;
    constexpr int kWindowSize = 32;
    constexpr unsigned kComponents = 4;
    CheckNoBackend();
    std::string error;
    for (const auto fault : {StartupFault::Device, StartupFault::Acquire, StartupFault::IgnoredWork,
            StartupFault::None}) {
        auto* window = SDL_CreateWindow("startup attempt", kWindowSize, kWindowSize, 0);
        CHECK(window);
        startupFault = fault;
        error.clear();
        const bool initialized = StartBackend(window, error);
        CHECK(initialized == (fault != StartupFault::Device));
        if (initialized) {
            CHECK(UsingGpu());
            CHECK(ActiveBackend() == fixture::TestBackend());
            CHECK(std::strcmp(BackendLabel(), BackendLabel(fixture::TestBackend())) == 0);
            CHECK(BackendDeviceName()[0] != '\0');
            CheckSceneSize(kWindowSize);
            SetBackendShutdownCallback(OnShutdown);
            CHECK(ProbeBackendFrame(error) == (fault == StartupFault::None));
            CHECK(error.empty() == (fault == StartupFault::None));
        }
        startupFault = StartupFault::None;
        if (fault == StartupFault::None) {
            CHECK(!BackendSceneActive());
            int width = 0;
            int height = 0;
            CHECK(BackendPresentedSize(width, height));
            std::array<unsigned char, kComponents> pixel{};
            CHECK(BackendReadPixels(true, 0, 0, 1, 1, kComponents, 1, pixel.data()));
            CHECK((pixel == std::array<unsigned char, kComponents>{{0, 0, 0, 255}}));
            BeginBackendFrame(0, 0);
            CheckSceneSize(kWindowSize);
            CHECK(shutdowns == 0);
            ShutdownBackend();
        } else {
            CHECK(!error.empty());
            CheckNoBackend();
        }
        if (initialized) {
            RequireShutdownCallback(fault == StartupFault::None);
        }
        SDL_DestroyWindow(window);
    }
    // OpenGL needs no session, and nothing to present before its context exists.
    CHECK(InitializeBackend(Backend::OpenGL, nullptr, error));
    CHECK(ProbeBackendFrame(error));
    CheckNoBackend();

    AddStartupNote("first");
    AddStartupNote("second 100%");
    CHECK(consoleText.empty());
    PrintStartupNotes();
    CHECK(consoleText == "first\nsecond 100%\n");
    PrintStartupNotes();
    CHECK(consoleText == "first\nsecond 100%\n");
}

void RuntimeTextureBudgets(SDL_Window* window) {
    using namespace cse::render;
    constexpr std::size_t kGiB = std::size_t{1024} * 1024 * 1024;
    struct Case {
        int ramMiB;
        std::size_t textureBytes;
    };
    // Catch an inclusive threshold, a 16 GiB cutoff, incorrect RAM units and unknown-RAM handling.
    const std::array<Case, 9> cases{{
        {-1, kGiB}, {0, kGiB}, {4096, kGiB}, {8191, kGiB}, {8192, kGiB},
        {8193, 2 * kGiB}, {12288, 2 * kGiB}, {16384, 2 * kGiB},
        {std::numeric_limits<int>::max(), 2 * kGiB}
    }};
    for (const auto& test : cases) {
        systemRamMiB = test.ramMiB;
        std::string error;
        CHECK(StartBackend(window, error));
        CHECK(BackendRecorder());
        CHECK(BackendRecorder()->Limits().capture.textureStorageBytes == test.textureBytes);
        ShutdownBackend();
    }
}

// The backend draws on the render thread and never lets the game run more than one frame ahead of it.
void Pacing() {
    using namespace cse::render;
    constexpr int kFrameDimension = 32;
    const auto draw = []() {
        BeginBackendFrame(kFrameDimension, kFrameDimension);
        CseRenderClearColor(0, 1, 0, 1);
        CseRenderClear(GL_COLOR_BUFFER_BIT);
        CseRenderBegin(GL_QUADS);
        CseRenderVertex2f(-1, -1);
        CseRenderVertex2f(1, -1);
        CseRenderVertex2f(1, 1);
        CseRenderVertex2f(-1, 1);
        CseRenderEnd();
    };
    const auto passesOf = [](const auto& work) {
        WaitForBackend();
        const unsigned before = finishedPasses;
        work();
        WaitForBackend();
        return finishedPasses - before;
    };
    const auto presentFrame = [&draw]() {
        draw();
        PresentBackendFrame(false, true);
    };
    const auto flushView = [&draw]() {
        draw();
        FlushBackendView();
    };
    presentFrame();
    const unsigned framePasses = passesOf(presentFrame);
    const unsigned viewPasses = passesOf(flushView);
    CHECK(framePasses > 0);
    CHECK(viewPasses > 0);
    CHECK((passThread.load() != std::this_thread::get_id()) == threaded);

    slowPasses = true;
    unsigned finished = finishedPasses;
    presentFrame();
    presentFrame();
    // The second frame may still be in progress, the first may not.
    CHECK(finishedPasses - finished >= framePasses);
    WaitForBackend();
    CHECK(finishedPasses - finished >= 2 * framePasses);

    finished = finishedPasses;
    flushView();
    if (threaded) {
        // Nothing came before this view, so the caller goes on while it is drawn.
        CHECK(finishedPasses - finished < viewPasses);
    }
    flushView();
    CHECK(finishedPasses - finished >= viewPasses);

    // A caller that asks for it, and VSync, wait for their own frame.
    for (const bool vsync : {false, true}) {
        WaitForBackend();
        finished = finishedPasses;
        draw();
        PresentBackendFrame(vsync, true, !vsync);
        CHECK(finishedPasses - finished >= framePasses);
    }
    slowPasses = false;
}

// Without VSync, Metal shows game frames no faster than the display does. Other frames always reach the window.
void PresentLimit() {
    using namespace cse::render;
    constexpr int kFrameDimension = 32;
    constexpr int kPixelPosition = 8;
    constexpr unsigned kComponents = 4;
    if (ActiveBackend() != Backend::Metal) {
        return;
    }
    const auto present = [](float green, bool limitToRefreshRate) {
        BeginBackendFrame(kFrameDimension, kFrameDimension);
        CseRenderClearColor(0, green, 0, 1);
        CseRenderClear(GL_COLOR_BUFFER_BIT);
        const unsigned before = prefetchedAcquisitions;
        PresentBackendFrame(false, false, true, limitToRefreshRate);
        return prefetchedAcquisitions - before;
    };
    slowDisplay = true;
    // Frames ask for a drawable until two were shown, by which the schedule can lag after a pause.
    constexpr int kPresentations = 200;
    constexpr Uint32 kPollMilliseconds = 10;
    int requests = 0;
    while (requests < kPresentations && present(0, true) == 1) {
        ++requests;
        SDL_Delay(kPollMilliseconds);
    }
    CHECK(requests >= 2 && requests < kPresentations);
    CHECK(present(1, true) == 0);
    // Screenshots still show the latest frame, and skipping one is not a pause.
    std::array<unsigned char, kComponents> pixel{};
    CHECK(BackendReadPixels(true, kPixelPosition, kPixelPosition, 1, 1, kComponents, 1, pixel.data()));
    CHECK((pixel == std::array<unsigned char, kComponents>{{0, 255, 0, 255}}));
    CHECK(debugText.find("paused") == std::string::npos);
    CHECK(present(0, false) == 1);
    slowDisplay = false;
}

// The console says once per renderer that smooth colors are missing, and the picture is the usual one.
void SmoothColorNotice(SDL_Window* window) {
    using namespace cse::render;
    constexpr int kFrameDimension = 16;
    constexpr int kFrames = 3;
    constexpr char kNotice[] = "smooth colors and light unavailable: ";
    const auto draw = [](SmoothColor mode) {
        BeginBackendFrame(kFrameDimension, kFrameDimension);
        CseRenderClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        CseRenderViewport(0, 0, kFrameDimension, kFrameDimension);
        CseRenderEnable(GL_DEPTH_TEST);
        SetBackendSmoothColor(mode);
        CseRenderColor4f(0.3f, 0.5f, 0.7f, 1.0f);
        CseRenderBegin(GL_TRIANGLES);
        CseRenderVertex3f(-1, -1, 0);
        CseRenderVertex3f(3, -1, 0);
        CseRenderVertex3f(-1, 3, 0);
        CseRenderEnd();
        SetBackendSmoothColor(SmoothColor::Off);
        std::vector<unsigned char> picture(kFrameDimension * kFrameDimension * 4);
        CHECK(BackendReadPixels(false, 0, 0, kFrameDimension, kFrameDimension, 4, 1, picture.data()));
        return picture;
    };
    CseRenderDisable(GL_CULL_FACE);
    const auto usual = draw(SmoothColor::Off);
    CHECK(draw(SmoothColor::Noise) != usual);
    CHECK(consoleText.find(kNotice) == std::string::npos);
    ShutdownBackend();
    failSmoothShaders = true;
    for (int start = 0; start < 2; ++start) {
        std::string error;
        CHECK(StartBackend(window, error));
        CseRenderDisable(GL_CULL_FACE);
        consoleText.clear();
        for (int frame = 0; frame < kFrames; ++frame) {
            CHECK(draw(SmoothColor::NoiseAndLight) == usual);
        }
        const auto notice = consoleText.find(kNotice);
        CHECK(notice != std::string::npos && consoleText.find(kNotice, notice + 1) == std::string::npos);
        CHECK(consoleText.find("fixture shader failure") != std::string::npos);
        ShutdownBackend();
    }
    failSmoothShaders = false;
}

void LargeTexturePrecache() {
    using namespace cse::render;
    constexpr GLsizei kPrecacheDimension = 1024;
    constexpr std::size_t kRgbaComponents = 4;
    // A 768 MiB precache covers custom model sets that already exceed 650 MiB before drawing.
    constexpr std::size_t kTextureCount = 192;
    constexpr unsigned char kFirstColor = 127;
    constexpr unsigned char kLastColor = 191;
    std::array<GLuint, kTextureCount> textures{};
    std::vector<unsigned char> pixels(kPrecacheDimension * kPrecacheDimension * kRgbaComponents, kFirstColor);
    CseRenderGenTextures(static_cast<GLsizei>(textures.size()), textures.data());
    for (std::size_t index = 0; index < textures.size(); ++index) {
        CHECK(textures[index]);
        if (index == textures.size() - 1) {
            std::fill(pixels.begin(), pixels.end(), kLastColor);
        }
        CseRenderBindTexture(GL_TEXTURE_2D, textures[index]);
        CseRenderTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        CseRenderTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        CseRenderTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kPrecacheDimension, kPrecacheDimension, 0,
            GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        CHECK(BackendUploadSucceeded());
    }
    // Precache must keep both early and late textures usable when they are first drawn.
    constexpr int kFrameDimension = 32;
    const std::array<std::size_t, 2> sampled{{0, textures.size() - 1}};
    for (const auto index : sampled) {
        BeginBackendFrame(kFrameDimension, kFrameDimension);
        CseRenderViewport(0, 0, kFrameDimension, kFrameDimension);
        CseRenderEnable(GL_TEXTURE_2D);
        CseRenderTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        CseRenderBindTexture(GL_TEXTURE_2D, textures[index]);
        CseRenderBegin(GL_QUADS);
        CseRenderVertex2f(-1, -1);
        CseRenderVertex2f(1, -1);
        CseRenderVertex2f(1, 1);
        CseRenderVertex2f(-1, 1);
        CseRenderEnd();
        std::array<unsigned char, kRgbaComponents> pixel{};
        CHECK(BackendReadPixels(false, kFrameDimension / 2, kFrameDimension / 2, 1, 1,
            kRgbaComponents, 1, pixel.data()));
        const auto expected = index == 0 ? kFirstColor : kLastColor;
        for (const auto component : pixel) {
            CHECK(component == expected);
        }
    }
    CseRenderDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
    CHECK(BackendUploadSucceeded());
}

int main(int argc, char** argv) {
    using namespace cse::render;
    std::string error;
    if (argc > 1 && std::string(argv[argc - 1]) == "inline") {
        threaded = false;
        --argc;
    }
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    fixture::FailOnSdlAssertions();
    if (argc == 2 && std::string(argv[1]) == "startup") {
        StartupAttempts();
        SDL_Quit();
        std::cout << "startup failures, first frame and renderer retry passed\n";
        return 0;
    }
    auto* window = SDL_CreateWindow("backend lifecycle", 32, 32, 0);
    CHECK(window);
    if (argc == 2 && std::string(argv[1]) == "ram-budget") {
        RuntimeTextureBudgets(window);
        SDL_DestroyWindow(window);
        SDL_Quit();
        std::cout << "runtime texture budgets at the installed-RAM threshold passed\n";
        return 0;
    }
    CHECK(StartBackend(window, error));
    CHECK(UsingGpu());
    if (argc == 2 && std::string(argv[1]) == "device-mode") {
        CHECK(createdDeviceDebugMode == CSE_EXPECT_GPU_DEBUG_DEVICE);
        ShutdownBackend();
        SDL_DestroyWindow(window);
        SDL_Quit();
        std::cout << "runtime GPU device validation matches the build configuration\n";
        return 0;
    }
    CHECK(!BackendSceneActive());
    int absentWidth = 1;
    int absentHeight = 1;
    CHECK(!BackendPresentedSize(absentWidth, absentHeight));
    CHECK(absentWidth == 0 && absentHeight == 0);
    CHECK(!SDL_GL_GetCurrentContext());
    if (argc == 2 && std::string(argv[1]) == "pacing") {
        Pacing();
        ShutdownBackend();
        SDL_DestroyWindow(window);
        SDL_Quit();
        std::cout << "render thread use and frame pacing passed\n";
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "present-limit") {
        PresentLimit();
        ShutdownBackend();
        SDL_DestroyWindow(window);
        SDL_Quit();
        std::cout << "presentation limit passed\n";
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "smooth-color") {
        SmoothColorNotice(window);
        SDL_DestroyWindow(window);
        SDL_Quit();
        std::cout << "missing smooth colors are reported once\n";
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "large-precache") {
        LargeTexturePrecache();
        ShutdownBackend();
        SDL_DestroyWindow(window);
        SDL_Quit();
        std::cout << "large texture precache and first-use rendering passed\n";
        return 0;
    }
    // Startup uploads/state happen before the first ordinary frame.
    GLuint texture = 0;
    CseRenderGenTextures(1, &texture);
    CHECK(texture);
    CseRenderBindTexture(GL_TEXTURE_2D, texture);
    CseRenderTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::numeric_limits<float>::max());
    CHECK(BackendUploadSucceeded());
    const std::array<unsigned char, 4> texel{{255, 255, 255, 255}};
    CseRenderTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel.data());
    CHECK(BackendUploadSucceeded());
    BeginBackendFrame(32, 32);
    CHECK(BackendSceneActive());
    CseRenderViewport(0, 0, 32, 32);
    constexpr std::size_t kWorldComponents = 7;
    constexpr std::size_t kEndpoints = 2;
    const std::array<float, kWorldComponents * kEndpoints> segment{{
        -1, 0, 0, 0, 0, 0, 0,
         1, 0, 0, 1, 0, 1, 0,
    }};
    CHECK(!SubmitBackendSurface(&segment, segment.data(), kEndpoints, kWorldComponents, 0, false));
    CseRenderBegin(GL_POLYGON);
    CseRenderVertex3fv(segment.data());
    CseRenderVertex3fv(segment.data() + kWorldComponents);
    CseRenderEnd();
    CseRenderColor4ub(128, 64, 255, 192);
    CHECK(SubmitBackendQuad({{-1, -1, 1, 1}}, {{0, 0, 1, 1}}));
    std::array<unsigned char, 4> quadPixel{};
    // A cubemap face can exceed the current scene size. Reject its readback and keep rendering.
    CHECK(!BackendReadPixels(false, 32, 0, 1, 1, 4, 1, quadPixel.data()));
    CHECK(BackendReadPixels(false, 8, 8, 1, 1, 4, 1, quadPixel.data()));
    CHECK((quadPixel == std::array<unsigned char, 4>{{128, 64, 255, 192}}));
    CseRenderColor4f(1, 1, 1, 1);
    CseRenderClearColor(1, 0, 0, 1);
    CseRenderClear(GL_COLOR_BUFFER_BIT);
    FlushBackend();
    CHECK(BackendSceneActive());
    // Flush leaves the session reusable without discarding current state.
    CseRenderClearColor(0, 1, 0, 1);
    CseRenderClear(GL_COLOR_BUFFER_BIT);
    PresentBackendFrame(false, true);
    CHECK(!BackendSceneActive());
    std::array<unsigned char, 4> pixel{};
    CHECK(BackendReadPixels(true, 8, 8, 1, 1, 4, 1, pixel.data()));
    CHECK(pixel[0] == 0 && pixel[1] == 255 && pixel[3] == 255);
    CseRenderReadBuffer(GL_FRONT);
    CseRenderPixelStorei(GL_PACK_ALIGNMENT, 4);
    pixel[3] = 77;
    CseRenderReadPixels(8, 8, 1, 1, GL_RGB, GL_UNSIGNED_BYTE, pixel.data());
    CHECK(pixel[0] == 0 && pixel[1] == 255 && pixel[3] == 77);
    BeginBackendFrame(16, 16);
    CseRenderClearColor(0, 0, 1, 1);
    CseRenderClear(GL_COLOR_BUFFER_BIT);
    CHECK(BackendReadPixels(false, 8, 8, 1, 1, 4, 1, pixel.data()));
    CHECK(pixel[2] == 255);
    CHECK(SDL_SetWindowSize(window, 48, 32));
    CHECK(SDL_SyncWindow(window));
    SDL_PumpEvents();
    // A window event can precede the next frame. Screenshot reads the retained prior presentation.
    int captureWidth = 0;
    int captureHeight = 0;
    CHECK(BackendPresentedSize(captureWidth, captureHeight));
    std::vector<unsigned char> capture(captureWidth * captureHeight * 4);
    CHECK(BackendReadPixels(true, 0, 0, captureWidth, captureHeight, 4, 1, capture.data()));
    CHECK(captureWidth == 32 && captureHeight == 32);
    CHECK(capture[0] == 0 && capture[1] == 255 && capture[3] == 255);
    BeginBackendFrame(16, 16);
    CHECK(BackendUploadSucceeded());
    PresentBackendFrame(false, false);
    CHECK(BackendPresentedSize(captureWidth, captureHeight));
    CHECK(captureWidth == 48 && captureHeight == 32);
    CHECK(BackendReadPixels(true, 47, 31, 1, 1, 4, 1, pixel.data()));
    CHECK(pixel[2] == 255);
    CHECK(SDL_MinimizeWindow(window));
    CHECK(SDL_SyncWindow(window));
    SDL_PumpEvents();
    PresentBackendFrame(false, true);
    CHECK(SDL_RestoreWindow(window));
    CHECK(SDL_SyncWindow(window));
    SDL_PumpEvents();
    PresentBackendFrame(false, false);
    CHECK(BackendPresentedSize(captureWidth, captureHeight));
    CHECK(captureWidth == 48 && captureHeight == 32);
    CHECK(BackendReadPixels(true, 47, 31, 1, 1, 4, 1, pixel.data()));
    CHECK(pixel[2] == 255);
    CseRenderDeleteTextures(1, &texture);
    // A nested glBegin is ignored as an OpenGL error. Re-entering the frame lifecycle still cannot
    // discard the unfinished primitive to recover silently.
    CseRenderBegin(GL_TRIANGLES);
    CseRenderBegin(GL_TRIANGLES);
    CHECK(BackendUploadSucceeded());
    bool failurePreserved = false;
    try {
        BeginBackendFrame(16, 16);
    } catch (const std::runtime_error& failure) {
        // A fatal error names the renderer and the way out.
        const std::string text = failure.what();
        CHECK(text.find(BackendLabel()) == 0);
        CHECK(text.find("-gl") != std::string::npos);
        failurePreserved = true;
    }
    CHECK(failurePreserved);
    ShutdownBackend();
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::cout << "backend startup, flush, presentation, between-frame capture, resize, teardown passed\n";
}
