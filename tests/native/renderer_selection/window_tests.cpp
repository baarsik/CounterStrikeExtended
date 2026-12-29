// Runs the engine's own window and renderer startup. Built with CSE_GPU_D3D12 and CSE_GPU_VULKAN on every system: where
// one of them has no driver, its attempt fails for real and the fallback is exercised for real.
#include "backend.h"
#include "../../../src/common/renderer_choice.h"
#include "../../../src/engine/headless.h"
#include "../gpu_renderer/test_support.h"
#include "gl_slots.h"
#include <SDL3/SDL.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#endif

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << __LINE__ << ": " #condition << " " << failureText << "\n"; \
        std::exit(EXIT_FAILURE); \
    } \
} while (false)

using byte = unsigned char;

namespace {
constexpr int kGameIconBufferBytes = 1024;
constexpr unsigned kHalfLifeAppId = 70;

std::set<std::string> launchFlags;
std::string failureText;
std::string consoleText;
const char* gl_renderer = nullptr;
unsigned graphicsGenerations = 0;
unsigned featureStarts = 0;

std::string FormatText(const char* format, va_list arguments) {
    char text[2048]{};
    std::vsnprintf(text, sizeof(text), format, arguments);
    return text;
}
}

[[noreturn]] void Sys_Error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const std::string text = FormatText(format, arguments);
    va_end(arguments);
    throw std::runtime_error(text);
}

void Con_Printf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    consoleText += FormatText(format, arguments);
    va_end(arguments);
}

void Con_DPrintf(const char*, ...) {
}

int COM_CheckParm(const char* parameter) {
    return launchFlags.count(parameter) ? 1 : 0;
}

struct Registry {
    std::map<std::string, std::string> values;
    // Every value written, in order.
    std::vector<std::string> attempts;

    // Shares one buffer between calls, as the Windows registry reader does.
    const char* ReadString(const char* key, const char* defaultValue) {
        static char text[512];
        const auto value = values.find(key);
        std::snprintf(text, sizeof(text), "%s", value == values.end() ? defaultValue : value->second.c_str());
        return text;
    }

    void WriteString(const char* key, const char* value) {
        values[key] = value;
        if (std::strcmp(key, cse::render::kRendererAttemptKey) == 0) {
            attempts.push_back(value);
        }
    }

    void WriteInt(const char* key, int value) {
        values[key] = std::to_string(value);
    }
} registryState;
Registry* registry = &registryState;

void SDL_SetAttributes(bool) {
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
}

bool LoadTGA(char*, byte*, int, int*, int*) {
    return false;
}

unsigned GetGameAppID() {
    return kHalfLifeAppId;
}

const char* Q_strstr(const char* text, const char* search) {
    return std::strstr(text, search);
}

namespace cse {
namespace radar {
void AdvanceGraphicsGeneration() {
    ++graphicsGenerations;
}
}

// The engine keeps mouse capture per window, and refuses to bind a second one before the first is released.
struct MouseWindow {
    SDL_Window* bound = nullptr;

    bool Bind(SDL_Window* window) {
        const bool free = !bound;
        bound = window;
        return free;
    }

    bool Invalidate(SDL_Window* window) {
        const bool matches = bound == window;
        bound = nullptr;
        return matches;
    }
};

MouseWindow& NativeMouseWindowState() {
    static MouseWindow state;
    return state;
}
}

// Only auto_window reads the game's window, and it needs a headless game, which this fixture never starts.
struct Game {
    void* GetMainWindow() {
        return nullptr;
    }
} gameState;
Game* game = &gameState;

namespace {
// What the launch switches made of one start.
struct RendererOptions {
    unsigned samples = 0;
    bool threaded = false;
};

// When set, a start stores its options here and fails before it needs a device, or counts as started without one.
RendererOptions* recordedOptions = nullptr;
bool recordedStartSucceeds = false;
}

// The extended features may use the renderer from now on.
void CL_StartCseFeatureDrawing() {
    CHECK(recordedStartSucceeds || (cse::render::UsingGpu() && cse::render::BackendGpuSession() &&
        cse::render::BackendRenderThread()));
    ++featureStarts;
}

namespace cse {
namespace render {
bool InitializeRecordedBackend(Backend backend, SDL_Window* window, std::string& error,
    unsigned samples = kDefaultSceneSamples, bool allowSoftware = false, bool threaded = true) {
    if (recordedOptions) {
        recordedOptions->samples = samples;
        recordedOptions->threaded = threaded;
        if (recordedStartSucceeds) {
            return true;
        }
        error = "only the options are recorded";
        return false;
    }
    return InitializeBackend(backend, window, error, samples, allowSoftware, threaded);
}
}
}

#define InitializeBackend InitializeRecordedBackend
#include "window_startup.inc"
#undef InitializeBackend

namespace {
[[maybe_unused]] constexpr auto kAutomationWindow = &SetAutomationWindowShown;

int WindowCount() {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_free(windows);
    return count;
}

void CloseGameWindow(GameWindow& opened) {
    cse::render::ShutdownBackend();
    DiscardGameWindow(opened);
    CHECK(WindowCount() == 0);
    CHECK(!cse::NativeMouseWindowState().bound);
    std::string error;
    CHECK(cse::render::InitializeBackend(cse::render::Backend::OpenGL, nullptr, error));
}

void Prepare(std::set<std::string> flags, const char* saved) {
    launchFlags = std::move(flags);
    registryState = Registry{};
    registry->WriteInt(cse::render::kVideoStartKey, 1);
    registry->WriteString(cse::render::kSavedRendererKey, saved);
    consoleText.clear();
    failureText.clear();
    featureStarts = 0;
}

// Opens the game window and returns the renderer that started.
cse::render::Backend Open(std::set<std::string> flags, const char* saved) {
    using namespace cse::render;
    Prepare(std::move(flags), saved);
    try {
        GameWindow opened = OpenGameWindow("renderer startup");
        const Backend active = ActiveBackend();
        PrintStartupNotes();
        CHECK(opened.window && WindowCount() == 1);
        CHECK(cse::NativeMouseWindowState().bound == opened.window);
        CHECK(!(SDL_GetWindowFlags(opened.window) & SDL_WINDOW_HIDDEN));
        CHECK(SDL_TextInputActive(opened.window));
        const bool openGL = active == Backend::OpenGL;
        CHECK(((SDL_GetWindowFlags(opened.window) & SDL_WINDOW_OPENGL) != 0) == openGL);
        CHECK((opened.context != nullptr) == openGL);
        CHECK((SDL_GL_GetCurrentContext() != nullptr) == openGL);
        CHECK(UsingGpu() == !openGL);
        // Only for the renderer that started, not for one that failed before it.
        CHECK(featureStarts == (openGL ? 0u : 1u));
        // Only a saved choice that could not start is dropped.
        Backend choice = Backend::OpenGL;
        const bool dropped = launchFlags.empty() && ParseBackend(saved, choice) && BackendCompiled(choice) &&
            choice != active;
        CHECK(std::strcmp(registry->ReadString(kSavedRendererKey, ""), dropped ? "" : saved) == 0);
        CHECK((consoleText.find("reset to automatic") != std::string::npos) == dropped);
        std::cout << "started " << BackendLabel() << "\n" << consoleText;
        CloseGameWindow(opened);
        return active;
    } catch (const std::runtime_error& error) {
        failureText = error.what();
        CHECK(!"startup failed");
    }
    return Backend::OpenGL;
}

std::string OpenFails(std::set<std::string> flags, const char* saved) {
    Prepare(std::move(flags), saved);
    try {
        OpenGameWindow("renderer startup");
    } catch (const std::runtime_error& error) {
        failureText = error.what();
    }
    std::cout << "reported: " << failureText << "\n";
    CHECK(!failureText.empty());
    CHECK(WindowCount() == 0 && !cse::render::UsingGpu());
    CHECK(featureStarts == 0);
    cse::render::PrintStartupNotes();
    return failureText;
}

bool Reported(cse::render::Backend backend) {
    return consoleText.find(std::string(cse::render::BackendLabel(backend)) + " could not start: ") !=
        std::string::npos;
}

RendererOptions OptionsFor(std::set<std::string> flags) {
    RendererOptions options;
    recordedOptions = &options;
    flags.insert(cse::render::BackendFlag(cse::render::Backend::Vulkan));
    OpenFails(std::move(flags), "");
    recordedOptions = nullptr;
    return options;
}

void CheckSwitches() {
    using namespace cse::render;
    const auto standard = OptionsFor({});
    CHECK(standard.threaded && standard.samples == kDefaultSceneSamples);
    const auto withoutThread = OptionsFor({"-norenderthread"});
    CHECK(!withoutThread.threaded && withoutThread.samples == kDefaultSceneSamples);
    const auto singleSample = OptionsFor({"-nomsaa"});
    CHECK(singleSample.threaded && singleSample.samples == kSingleSceneSample);

    // OptionsFor has checked that a renderer that fails starts no features.
    RendererOptions options;
    recordedOptions = &options;
    recordedStartSucceeds = true;
    Prepare({BackendFlag(Backend::Vulkan)}, "");
    GameWindow opened = OpenGameWindow("renderer startup");
    CHECK(opened.window && featureStarts == 1);
    DiscardGameWindow(opened);
    recordedStartSucceeds = false;
    recordedOptions = nullptr;
}
}

// With "switches", checks the options that the launch switches choose, without a device or a window on the screen.
// With other arguments, starts once with them as launch flags: "window_tests -d3d12 -nomsaa".
int main(int argc, char** argv) {
    using namespace cse::render;
    fixture::FailOnSdlAssertions();
    if (argc > 1 && std::strcmp(argv[1], "switches") == 0) {
        CHECK(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
        CHECK(SDL_Init(SDL_INIT_VIDEO));
        CheckSwitches();
        SDL_Quit();
        std::cout << "launch switches reached the renderer\n";
        return 0;
    }
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    if (argc > 1) {
        Open(std::set<std::string>(argv + 1, argv + argc), "");
        SDL_Quit();
        return 0;
    }

    CHECK(Open({"-gl"}, "vulkan") == Backend::OpenGL);
    CHECK(consoleText.find("could not start") == std::string::npos);

    // Each renderer that starts from its flag is one the automatic order may reach; the others must be reported.
    bool starts[kBackendCount] = {};
    for (const auto backend : {Backend::Direct3D12, Backend::Vulkan}) {
        const std::string flag = BackendFlag(backend);
        Prepare({flag}, BackendName(backend));
        try {
            GameWindow opened = OpenGameWindow("renderer probe");
            starts[static_cast<std::size_t>(backend)] = true;
            CHECK(ActiveBackend() == backend);
            CloseGameWindow(opened);
        } catch (const std::runtime_error& error) {
            failureText = error.what();
            PrintStartupNotes();
        }
        std::cout << flag << ": " << (failureText.empty() ? "started" : failureText) << "\n";
        if (!starts[static_cast<std::size_t>(backend)]) {
            // The message names the way out, and the next launch neither asks about a crash nor repeats the choice.
            CHECK(failureText.find(std::string(BackendLabel(backend)) + " initialization: ") == 0);
            CHECK(failureText.find("Restart with -gl and remove any " + flag + " flag.") != std::string::npos);
            CHECK(std::strcmp(registry->ReadString(kSavedRendererKey, "unset"), "") == 0);
            CHECK(std::strcmp(registry->ReadString(kVideoStartKey, ""), "0") == 0);
            CHECK(std::strcmp(registry->ReadString(kRendererAttemptKey, ""), "") == 0);
            CHECK(WindowCount() == 0 && !UsingGpu());
        }
    }

    for (const char* saved : {"", "d3d12", "vulkan", "gl", "metal"}) {
        const auto active = Open({}, saved);
        BackendRequest request;
        request.compiled = CompiledBackends();
        request.saved = saved;
        const auto candidates = SelectBackend(request);
        // Everything ahead of the renderer that started must have been tried and reported.
        for (std::size_t index = 0; index < candidates.count && candidates.order[index] != active; ++index) {
            CHECK(Reported(candidates.order[index]));
        }
        CHECK(!Reported(active));
#if defined(_WIN32)
        CHECK(!registryState.attempts.empty() && registryState.attempts.back() == BackendName(active));
#endif
        std::cout << "saved \"" << saved << "\": " << BackendLabel(active) << "\n";
    }

    CHECK(OpenFails({"-gl", "-vulkan"}, "gl").find("Renderer selection: ") == 0);
    CHECK(OpenFails({"-metal"}, "").find("not available in this build") != std::string::npos);
    CHECK(std::strcmp(registry->ReadString(kVideoStartKey, ""), "0") == 0);

    CHECK(Open({"-gl", "-d3d"}, "") == Backend::OpenGL);
    CHECK(consoleText.find("-d3d is ignored") != std::string::npos);

    SDL_Quit();
    std::cout << "renderer startup, fallback and failure messages passed\n";
}
