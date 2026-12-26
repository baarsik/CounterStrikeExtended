#include "engine_tests.cpp"
#include <dlfcn.h>
#include <thread>
#include "../../../../src/launcher/native/VGui1HostImageOwner.h"
#include "native_socket_lifetime.h"
#include "radar_engine_api.h"
#include "render/backend.h"
#include "../common/renderer_choice.h"
extern "C" int CseNativeRuntimeOpenV1(const cse::native_runtime::BindingV1 *binding) noexcept;
extern "C" int CseNativeRuntimeCloseV1() noexcept;
namespace cse_mac_runtime {
struct ControlledImageOwner {
    int leaves = 0;
    int closes = 0;
    cse_vgui1_host::Result LeaveRoot() {
        ++leaves;
        return cse_vgui1_host::Result::Ready;
    }
    cse_vgui1_host::Result Close() {
        ++closes;
        return cse_vgui1_host::Result::Closed;
    }
};
struct ControlledSocketOwner {
    bool retires = true;
    int retirements = 0;
    bool Retire() {
        ++retirements;
        return retires;
    }
};
class Session {
    public:
    bool Close() noexcept;
    bool entered_ = true;
    bool active_ = true;
    int (*close_)() = CseNativeRuntimeCloseV1;
    ControlledImageOwner owner_;
    ControlledSocketOwner sockets_;
    void *fontPreload_ = dlopen(nullptr, RTLD_LAZY);
};
#include "launcher_close.inc"
} // namespace cse_mac_runtime
namespace {
using CreateInterfaceFn = void *(*)(const char *, int *);
int filesystemShutdowns = 0;
int registryShutdowns = 0;
int argumentInits = 0;
int rootCloses = 0;
int memoryShutdowns = 0;
int systemShutdowns = 0;
int steamShutdowns = 0;
int backendShutdowns = 0;
int graphicsGenerations = 0;
bool hostRetirementSuccess = true;
bool gpuRendering = false;
bool socketsAdmitted = true;
bool socketsRetire = true;
void (*onDelay)() = nullptr;
bool g_bIsDedicatedServer = false;
char *g_pPostRestartCmdLineArgs = nullptr;
void Q_strncpy_s(char *destination, const char *source, std::size_t size) {
    std::snprintf(destination, size, "%s", source);
}
void TraceInit(const char *, const char *, int) {}
void TraceShutdown(const char *, int) {}
void Sys_InitArgv(char *) {
    ++argumentInits;
}
void Steam_InitClient() {}
void Steam_ShutdownClient() {
    ++steamShutdowns;
}
void Sys_ShutdownMemory() {
    CHECK(engineUnloads == 1);
    ++memoryShutdowns;
}
void Sys_Shutdown() {
    CHECK(memoryShutdowns == 1);
    ++systemShutdowns;
}
void Sys_ShutdownGame() {
    CHECK(false); // Only a dedicated server unloads through the older path.
}
int FileSystem_Init(char *, CreateInterfaceFn) {
    return 1;
}
void VideoMode_Create() {}
struct Registry {
    void Init() {}
    void WriteInt(const char *, int) {}
    void Shutdown() {
        ++registryShutdowns;
        CleanupStage();
    }
} registryStorage;
Registry *registry = &registryStorage;
using CEngine = Engine;
#include "engine_unload.inc"
#include CSE_SHUTDOWN_BODY
#include CSE_LISTEN_BODY
} // namespace
cse::NativeGameInitState cse::nativeGameInit;
void cse::ResetNativeHostShutdown() {}
bool cse::TryShutdownNativeHost() {
    // Shortcuts are only off for certain once the frame loop has run and quit.
    CHECK(!shortcuts || !engineLoadSuccess);
    if (!hostRetirementSuccess) {
        return false;
    }
    ++engineUnloads;
    return true;
}
bool cse::TryUnloadNativeEngine() {
    return engine.TryUnload();
}
bool cse::render::UsingGpu() {
    return gpuRendering;
}
void cse::render::ShutdownBackend() {
    CHECK(destroyedWindows == 0);
    ++backendShutdowns;
}
void cse::radar::AdvanceGraphicsGeneration() {
    ++graphicsGenerations;
}
bool cse::socket_lifetime::Admitted() noexcept {
    return socketsAdmitted;
}
cse::socket_lifetime::Status cse::socket_lifetime::Retire() noexcept {
    return socketsRetire ? Status::Retired : Status::LiveSockets;
}
#include "retirement_guard.inc"
#include "game_retirement.inc"
void FileSystem_Shutdown() {
    ++filesystemShutdowns;
    CleanupStage();
}
#include "shutdown_phases.inc"
namespace cse_vgui1_native {
Result ConfigureEmbedded(const BindingV2 &) noexcept {
    return Result::Ready;
}
Result CloseEmbedded() noexcept {
    ++rootCloses;
    return Result::Closed;
}
Result RendererWillDestroy(bool) noexcept {
    CleanupStage();
    return fontRetirementSuccess ? Result::Ready : Result::Busy;
}
} // namespace cse_vgui1_native
extern "C" void SDLCALL SDL_DestroyRenderer(SDL_Renderer *) {}
extern "C" bool SDLCALL SDL_GL_DestroyContext(SDL_GLContext) {
    return true;
}
extern "C" void SDLCALL SDL_DestroyWindow(SDL_Window *) {
    CHECK(!shortcuts);
    ++destroyedWindows;
}
extern "C" void SDLCALL SDL_Quit() {
    CHECK(!shortcuts);
    ++sdkQuits;
}
extern "C" void SDLCALL SDL_Delay(Uint32 milliseconds) {
    CHECK(milliseconds == 1 && gameFrames == 0);
    ++delayCalls;
    // Every wait must have something to wait for, or the production loop would never end.
    CHECK(onDelay);
    const auto callback = onDelay;
    onDelay = nullptr;
    callback();
}
namespace {
void ReenterShutdown() {
    CHECK(!cse::FinishNativeListenShutdown());
    CHECK(!cse::BeginNativeListenShutdown(true, true, true));
    CHECK(CseNativeRuntimeCloseV1() == static_cast<int>(cse_vgui1_native::Result::Busy));
}
void ResetLifecycle() {
    CHECK(cse::FinishNativeListenShutdown());
    CHECK(active->Invalidate(nullptr));
    Reset();
    shortcutSuccess = true;
    shortcuts = false;
    shortcutWrites = 0;
    videoInitSuccess = true;
    gameInitSuccess = true;
    engineLoadSuccess = true;
    fontRetirementSuccess = true;
    releases = 0;
    videoShutdowns = 0;
    engineUnloads = 0;
    gameFrames = 0;
    destroyedWindows = 0;
    sdkQuits = 0;
    delayCalls = 0;
    filesystemShutdowns = 0;
    registryShutdowns = 0;
    memoryShutdowns = 0;
    systemShutdowns = 0;
    steamShutdowns = 0;
    backendShutdowns = 0;
    graphicsGenerations = 0;
    hostRetirementSuccess = true;
    gpuRendering = false;
    queued.clear();
    nextEvent = 0;
    g_Game = CGame{};
    key_dest = key_game;
    Bind(*active);
    Cursor(false);
    CHECK(cse::RefreshNativeGameplayShortcuts());
    expectedAtDispatch = true;
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    queued.push_back(quit);
}
int Listen() {
    char directory[] = ".";
    char command[] = "hl";
    char restart[8]{};
    return RunListenServer(nullptr, directory, command, restart, nullptr, nullptr);
}
void AllowRemoval() {
    CHECK(engineUnloads == 0);
    shortcutSuccess = true;
    expectedAtDispatch = false;
}
void FailRemovalAfterQuit() {
    // The queued Quit is delivered normally; native disable at the outer boundary must retry.
    shortcutSuccess = false;
    onDelay = AllowRemoval;
}
void AllowHostRetirement() {
    CHECK(engineUnloads == 0 && memoryShutdowns == 0 && destroyedWindows == 0 && filesystemShutdowns == 0);
    CHECK(engine.m_nDLLState == DLL_ACTIVE);
    hostRetirementSuccess = true;
}
void CheckRendererRetirementPending() {
    CHECK(destroyedWindows == 0 && sdkQuits == 0);
    CHECK(videoShutdowns == 0 && filesystemShutdowns == 0 && registryShutdowns == 0);
    CHECK(CseNativeRuntimeCloseV1() == static_cast<int>(cse_vgui1_native::Result::Busy));
}
void FinishThroughRootClose() {
    CheckRendererRetirementPending();
    fontRetirementSuccess = true;
    CHECK(CseNativeRuntimeCloseV1() == cse::native_runtime::Closed);
}
void FinishThroughLauncherClose() {
    CHECK(engineUnloads == 1);
    CheckRendererRetirementPending();
    cse_mac_runtime::Session session;
    CHECK(!session.Close());
    CHECK(session.owner_.leaves == 0 && session.owner_.closes == 0 && session.entered_);
    CHECK(session.sockets_.retirements == 0 && session.fontPreload_);
    fontRetirementSuccess = true;
    onCleanupStage = ReenterShutdown;
    CHECK(CseNativeRuntimeCloseV1() == cse::native_runtime::Closed);
    CHECK(destroyedWindows == 1 && sdkQuits == 1 && videoShutdowns == 1);
    // Open engine sockets keep the engine image and the font loaded until they retire.
    session.sockets_.retires = false;
    CHECK(!session.Close());
    CHECK(session.owner_.leaves == 1 && session.owner_.closes == 0 && session.active_ && session.fontPreload_);
    session.sockets_.retires = true;
    CHECK(session.Close());
    CHECK(session.owner_.leaves == 1 && session.owner_.closes == 1 && !session.entered_);
    CHECK(session.sockets_.retirements == 2 && !session.active_ && !session.fontPreload_);
}
} // namespace
int main() {
    active = &cse::NativeMouseWindowState();
    cse::native_runtime::BindingV1 binding{};
    binding.structBytes = sizeof(binding);
    binding.version = cse::native_runtime::BindingVersion;
    socketsAdmitted = false;
    CHECK(CseNativeRuntimeOpenV1(&binding) == static_cast<int>(cse_vgui1_native::Result::Busy));
    CHECK(Listen() == 0 && argumentInits == 0);
    socketsAdmitted = true;
    CHECK(CseNativeRuntimeOpenV1(&binding) == cse::native_runtime::Ready);
    // Actual bootstrap is called before any fixture window/video setup. Worker
    // rejection comes from pthread_main_np, independently of SDL's default true.
    CHECK(CseNativeRuntimeCloseV1() == cse::native_runtime::Closed);
    const int closes = rootCloses;
    int workerResult = 0;
    std::thread worker([&]() {
        workerResult = CseNativeRuntimeCloseV1();
    });
    worker.join();
    CHECK(workerResult == static_cast<int>(cse_vgui1_native::Result::Busy));
    CHECK(rootCloses == closes);
    // Windowless/dedicated closure remains a no-op for the listen/window owners.
    CHECK(CseNativeRuntimeCloseV1() == cse::native_runtime::Closed);
    socketsRetire = false;
    CHECK(CseNativeRuntimeCloseV1() == static_cast<int>(cse_vgui1_native::Result::Busy));
    socketsRetire = true;

    for (const bool gpu : {false, true}) {
        ResetLifecycle();
        gpuRendering = gpu;
        CHECK(Listen() == 0);
        CHECK(engineUnloads == 1 && destroyedWindows == 1 && sdkQuits == 1 && delayCalls == 0);
        CHECK(memoryShutdowns == 1 && systemShutdowns == 1 && engine.m_nDLLState == DLL_INACTIVE);
        CHECK(backendShutdowns == (gpu ? 1 : 0) && graphicsGenerations == backendShutdowns);
        CHECK(videoShutdowns == 1 && filesystemShutdowns == 1 && registryShutdowns == 1);
        CHECK(CseNativeRuntimeCloseV1() == cse::native_runtime::Closed);
        CHECK(filesystemShutdowns == 1 && registryShutdowns == 1);
    }

    // A host that cannot retire yet keeps everything it depends on until the next try.
    ResetLifecycle();
    hostRetirementSuccess = false;
    onDelay = AllowHostRetirement;
    CHECK(Listen() == 0);
    CHECK(delayCalls == 1 && engineUnloads == 1 && memoryShutdowns == 1 && systemShutdowns == 1);
    CHECK(destroyedWindows == 1 && filesystemShutdowns == 1 && registryShutdowns == 1);

    // A later renderer retirement failure must stop dependent cleanup and hold the listen server, and
    // the actual root close retries Game then completes each remaining stage once.
    ResetLifecycle();
    fontRetirementSuccess = false;
    onDelay = FinishThroughLauncherClose;
    CHECK(Listen() == 0);
    CHECK(delayCalls == 1 && destroyedWindows == 1 && sdkQuits == 1 && videoShutdowns == 1);
    CHECK(filesystemShutdowns == 1 && registryShutdowns == 1);
    CHECK(CseNativeRuntimeCloseV1() == cse::native_runtime::Closed);
    CHECK(filesystemShutdowns == 1 && registryShutdowns == 1);

    for (int failure = 0; failure < 3; ++failure) {
        ResetLifecycle();
        videoInitSuccess = failure != 0;
        gameInitSuccess = failure != 1;
        engineLoadSuccess = failure != 2;
        fontRetirementSuccess = false;
        onDelay = FinishThroughRootClose;
        CHECK(Listen() == (failure == 1 ? 0 : 2));
        // A failed load still retires the parts of the engine that had started.
        CHECK(delayCalls == 1 && engineUnloads == (failure == 2 ? 1 : 0));
        CHECK(systemShutdowns == engineUnloads && steamShutdowns == 1 - engineUnloads);
        CHECK(destroyedWindows == 1 && sdkQuits == 1);
        CHECK(filesystemShutdowns == 1 && registryShutdowns == 1);
    }
    // Native failure before eng->Unload returns to the existing outer loop,
    // admitting no gameplay frame and no unload until the next safe retry.
    ResetLifecycle();
    scene.onPump = FailRemovalAfterQuit;
    CHECK(Listen() == 0);
    CHECK(delayCalls == 1 && gameFrames == 0 && engineUnloads == 1);
    CHECK(CseNativeRuntimeCloseV1() == cse::native_runtime::Closed);
    // Recursive calls at every external cleanup stage cannot skip or duplicate work.
    for (int stage = 0; stage < 4; ++stage) {
        ResetLifecycle();
        onCleanupStage = ReenterShutdown;
        // Each prior stage is selected away to put the callback at the desired boundary.
        CHECK(cse::BeginNativeListenShutdown(stage == 0, stage <= 1, stage <= 2));
        CHECK(cse::FinishNativeListenShutdown());
    }
    CHECK(!g_bIsDedicatedServer);
    std::printf("actual-lifecycle-shortcuts checks=%d\n", checks);
    return 0;
}
