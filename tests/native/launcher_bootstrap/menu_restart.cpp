#include "engine/registry.h"
#include "engine/utlvector.h"
#include "public/native_restart_command_line.h"
#include "engine/native_video_restart.h"
#if defined(CSE_MENU_WIN32_BEHAVIOR)
#undef __APPLE__
#endif
#include "common/renderer_choice.h"
#if defined(CSE_MENU_WIN32_BEHAVIOR)
#define __APPLE__ 1
#endif
// The registry resolves hl.conf through the user data root; unset, it stays in the working directory.
#include "common/user_data_directory.h"
#include <cassert>
#include <climits>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstdarg>
#include <unistd.h>

namespace cse { namespace render {
Backend fixtureBackend = Backend::OpenGL;
Backend ActiveBackend() {
    return fixtureBackend;
}
bool UsingGpu() {
    return fixtureBackend != Backend::OpenGL;
}
}}

// Only unrelated GUI/server operations are substituted. Menu command generation,
// command handlers, native video setters and disk registry are extracted verbatim.
namespace menu_fixture {
#define Q_strncpy std::strncpy
#include "menu_registry.inc"
#undef Q_strncpy
#include "menu_video.inc"

constexpr int ca_dedicated = 1;
constexpr int ca_active = 2;
constexpr int DLL_QUIT = 3;
constexpr int FALSE = 0;
struct ClientState {
    int state = 0;
    char trueaddress[sizeof("loopback")]{};
    char servername[64]{};
} cls;
struct ServerState {
    bool active = false;
} sv;
struct ServerStatic {
    int maxclients = 0;
} svs;
int giActive;
int giStateInfo;
char* g_pPostRestartCmdLineArgs;
std::vector<std::string> tokens;
int Cmd_Argc() {
    return static_cast<int>(tokens.size());
}
const char* Cmd_Argv(int index) {
    return tokens.at(index).c_str();
}
int Q_strcasecmp(const char* left, const char* right) {
    return strcasecmp(left, right);
}
int Q_atoi(const char* text) {
    return std::atoi(text);
}
void Cbuf_AddText(const char*) {}
void Cbuf_Execute() {}
bool Host_IsServerActive() {
    return false;
}
void Host_ShutdownServer(int) {}
void CL_Disconnect() {}
void NET_Config(int) {}
void Cache_Force_Flush() {}
void Sys_Error(const char*, ...) {
    throw std::runtime_error("restart buffer overflow");
}
std::string diagnostic;
void Con_Printf(const char* format, ...) {
    char buffer[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    diagnostic = buffer;
}
struct VideoMode {
    const char* GetName() { return "gl"; }
    bool IsWindowedMode() { return true; }
} videoMode;
VideoMode* videomode = &videoMode;
#include "menu_renderer_report.inc"
#if defined(CSE_MENU_WIN32_BEHAVIOR)
#undef __APPLE__
#endif
#include "menu_host.inc"
#if defined(CSE_MENU_WIN32_BEHAVIOR)
#define __APPLE__ 1
#endif

void ClientCommand(char* text) {
    tokens = cse_restart::GeneratedArguments(text);
    if (tokens[0] == "_setvideomode") {
        Host_SetVideoMode_f();
    } else if (tokens[0] == "_setrenderer") {
        Host_SetRenderer_f();
    } else if (tokens[0] == "_restart") {
        Host_Quit_Restart_f();
    } else {
        throw std::runtime_error("unexpected menu command");
    }
}
struct EngineFunctions {
    void (*pfnClientCmd)(char*) = ClientCommand;
} engineFunctions;
EngineFunctions* engine = &engineFunctions;
#include "menu_renderers.inc"

// The row that shows a label; OpenGL's label is a localization token.
int RendererRow(const char* label) {
    for (int row = 0; row < RendererCount; ++row) {
        if (std::strcmp(RendererChoices[row].label, label) == 0) {
            return row;
        }
    }
    return 0;
}

struct Control {
    const char* text = "";
    bool selected = false;
    int activeItem = -1;
    void GetText(char* output, std::size_t capacity) {
        std::snprintf(output, capacity, "%s", text);
    }
    int GetActiveItem() {
        if (activeItem >= 0) {
            return activeItem;
        }
        return RendererRow(text);
    }
    void ActivateItemByRow(int row) { activeItem = row; }
    bool IsSelected() {
        return selected;
    }
    void ApplyChanges() {}
};
class COptionsSubVideo {
public:
    struct Settings {
        int w = 800;
        int h = 600;
        int bpp = 16;
        int windowed = 1;
        char renderer[16] = "gl";
    };
    Settings m_CurrentSettings;
    Settings m_OrigSettings;
    Control* m_pMode = nullptr;
    Control* m_pRenderer = nullptr;
    Control* m_pDisplayMode = nullptr;
    Control* m_pVsync = nullptr;
    static constexpr int kFullscreenRow = 0;
    static constexpr int kWindowedRow = 1;
    int m_iStartRenderer = -1;
    void ApplyVidSettings(bool forceRefresh);
    void SetCurrentRendererComboItem();
};
#define stricmp strcasecmp
#include "menu_gameui.inc"
#undef stricmp
}

void FixtureApplyVideoSettings(char* restart, const char* renderer) {
    using namespace menu_fixture;
    menu_fixture::registry->Init();
    g_pPostRestartCmdLineArgs = restart;
    const char* requestedResolution = std::getenv("CSE_BOOTSTRAP_MENU_RESOLUTION");
    Control mode{requestedResolution ? requestedResolution : "1024 x 768", false};
    Control selectedRenderer{renderer, false};
    Control displayMode{"", false, COptionsSubVideo::kFullscreenRow};
    COptionsSubVideo menu;
    if (const char* activeMetal = std::getenv("CSE_BOOTSTRAP_ACTIVE_METAL")) {
        cse::render::fixtureBackend = std::strcmp(activeMetal, "1") == 0 ? cse::render::Backend::Metal :
            cse::render::Backend::OpenGL;
        std::strcpy(menu.m_OrigSettings.renderer, BackendName(cse::render::fixtureBackend));
        menu.m_CurrentSettings = menu.m_OrigSettings;
    }
    menu.m_pMode = &mode;
    menu.m_pRenderer = &selectedRenderer;
    menu.m_pDisplayMode = &displayMode;
    if (std::strcmp(renderer, "@size-only") == 0) {
        ClientCommand(const_cast<char*>("_setvideomode 1024 768 16"));
        ClientCommand(const_cast<char*>("_restart"));
        return;
    }
    if (std::strcmp(renderer, "@renderer-only") == 0) {
        ClientCommand(const_cast<char*>("_setrenderer gl fullscreen"));
        ClientCommand(const_cast<char*>("_restart"));
        return;
    }
    menu.ApplyVidSettings(false);
    assert(menu_fixture::registry->ReadInt("ScreenWindowed", -1) == 0);
    assert(menu_fixture::registry->ReadInt("DisplayWidth", -1) == menu.m_CurrentSettings.w);
    assert(menu_fixture::registry->ReadInt("DisplayHeight", -1) == menu.m_CurrentSettings.h);
    menu_fixture::registry->Shutdown();
}

std::string FixtureSavedRenderer() {
    menu_fixture::registry->Init();
    const std::string result = menu_fixture::registry->ReadString(cse::render::kSavedRendererKey, "");
    menu_fixture::registry->Shutdown();
    return result;
}

#if defined(CSE_MENU_CHECKS)
namespace menu_fixture {
void CheckSavedRenderer(const char* expected) {
    assert(std::strcmp(registry->ReadString(cse::render::kSavedRendererKey, ""), expected) == 0);
}

// Restarts and compares what the launcher receives.
void CheckRestart(const char* expected) {
    Host_Quit_Restart_f();
    assert(std::strcmp(g_pPostRestartCmdLineArgs, expected) == 0);
    g_pPostRestartCmdLineArgs[0] = '\0';
}

void CheckRefused(const char* command) {
    diagnostic.clear();
    ClientCommand(const_cast<char*>(command));
    assert(!diagnostic.empty());
    CheckRestart("");
}

#if defined(CSE_MENU_WIN32_BEHAVIOR)
// Applies the menu with a renderer row and a window size, starting from the running renderer.
void ApplyMenu(int row, const char* resolution) {
    Control mode{resolution, false};
    Control renderer{"", false, row};
    Control displayMode{"", false, COptionsSubVideo::kWindowedRow};
    COptionsSubVideo menu;
    std::memset(menu.m_OrigSettings.renderer, 0, sizeof(menu.m_OrigSettings.renderer));
    VideoMode_GetCurrentRenderer(menu.m_OrigSettings.renderer, sizeof(menu.m_OrigSettings.renderer), nullptr, nullptr,
        nullptr);
    menu.m_OrigSettings.bpp = 32;
    menu.m_CurrentSettings = menu.m_OrigSettings;
    menu.m_pMode = &mode;
    menu.m_pRenderer = &renderer;
    menu.m_pDisplayMode = &displayMode;
    if (row < 0) {
        menu.SetCurrentRendererComboItem();
    }
    menu.ApplyVidSettings(false);
}

void WindowsRendererRules() {
    using cse::render::Backend;
    using cse::render::fixtureBackend;
    constexpr int kUnchanged = -1;
    assert(RendererCount == 3);
    const int direct3D12Row = RendererRow("Direct3D 12");
    const int vulkanRow = RendererRow("Vulkan");
    assert(direct3D12Row == 1 && vulkanRow == 2);

    // The menu starts on the running renderer, and an unchanged Apply does nothing.
    for (const auto backend : {Backend::OpenGL, Backend::Direct3D12, Backend::Vulkan}) {
        fixtureBackend = backend;
        ApplyMenu(kUnchanged, "800 x 600");
        assert(g_pPostRestartCmdLineArgs[0] == '\0');
        CheckSavedRenderer("");
        // A new size keeps the launch flags and saves no renderer.
        ApplyMenu(kUnchanged, "1024 x 768");
        assert(std::strcmp(g_pPostRestartCmdLineArgs, " -windowed -w 1024 -h 768") == 0);
        g_pPostRestartCmdLineArgs[0] = '\0';
        CheckSavedRenderer("");
    }

    // A changed renderer is saved, and the restart drops the flags instead of adding one, so it can fall back.
    fixtureBackend = Backend::Direct3D12;
    ApplyMenu(vulkanRow, "800 x 600");
    assert(std::strcmp(g_pPostRestartCmdLineArgs, " -savedrenderer -windowed -w 800 -h 600") == 0);
    g_pPostRestartCmdLineArgs[0] = '\0';
    CheckSavedRenderer("vulkan");
    ApplyMenu(0, "800 x 600");
    assert(std::strcmp(g_pPostRestartCmdLineArgs, " -savedrenderer -windowed -w 800 -h 600") == 0);
    g_pPostRestartCmdLineArgs[0] = '\0';
    CheckSavedRenderer("gl");

    // OpenGL running in place of the saved renderer is not pinned by a new size.
    registry->WriteString(cse::render::kSavedRendererKey, "d3d12");
    fixtureBackend = Backend::OpenGL;
    ApplyMenu(kUnchanged, "1280 x 720");
    g_pPostRestartCmdLineArgs[0] = '\0';
    CheckSavedRenderer("d3d12");

    // Changing the choice back before the restart must undo the first save.
    fixtureBackend = Backend::Direct3D12;
    ClientCommand(const_cast<char*>("_setrenderer vulkan windowed"));
    CheckSavedRenderer("vulkan");
    ClientCommand(const_cast<char*>("_setrenderer D3D12 fullscreen"));
    CheckSavedRenderer("d3d12");
    CheckRestart(" -savedrenderer -fullscreen");
    CheckRestart("");

    CheckRefused("_setrenderer d3d windowed");
    CheckRefused("_setrenderer software windowed");
    CheckRefused("_setrenderer metal windowed");
    CheckRefused("_setrenderer vulkan2 windowed");
    CheckSavedRenderer("d3d12");
    fixtureBackend = Backend::OpenGL;
}

// Which launch parameters the launcher drops for each restart text.
void RestartParameterRules() {
    using cse::render::RestartReplacesParameter;
    const std::vector<std::string> none;
    for (const char* kept : {"-gl", "-d3d12", "-vulkan", "-metal", "-windowed", "-w", "-height"}) {
        assert(!RestartReplacesParameter(kept, none));
    }
    assert(RestartReplacesParameter("+connect", none));
    const auto changed = cse_restart::GeneratedArguments(" -savedrenderer -windowed -w 800 -h 600");
    for (const char* dropped : {"-gl", "-d3d", "-d3d12", "-vulkan", "-metal", "-software", "-savedrenderer",
            "-fullscreen", "-width", "-height"}) {
        assert(RestartReplacesParameter(dropped, changed));
    }
    const auto resized = cse_restart::GeneratedArguments(" -windowed -w 800 -h 600");
    assert(!RestartReplacesParameter("-gl", resized));
    assert(!RestartReplacesParameter("-savedrenderer", resized));
}
#endif
}

int main() {
    using namespace menu_fixture;
    char output[cse_restart::GeneratedCommandCapacity]{};
    g_pPostRestartCmdLineArgs = output;
    char directory[] = "/tmp/cse-video-menu-XXXXXX";
    char* originalDirectory = getcwd(nullptr, 0);
    assert(originalDirectory && mkdtemp(directory) && chdir(directory) == 0);
    menu_fixture::registry->Init();
    // Report the live backend, not the legacy hardware-class name or saved preference.
    char rendererName[16]{};
    VideoMode_GetCurrentRenderer(rendererName, sizeof(rendererName), nullptr, nullptr, nullptr);
    assert(std::strcmp(rendererName, "gl") == 0);
#if defined(CSE_MENU_WIN32_BEHAVIOR)
    WindowsRendererRules();
    RestartParameterRules();
#elif defined(CSE_GPU_METAL)
    cse::render::fixtureBackend = cse::render::Backend::Metal;
    VideoMode_GetCurrentRenderer(rendererName, sizeof(rendererName), nullptr, nullptr, nullptr);
    assert(std::strcmp(rendererName, "metal") == 0);
    char shortName[2] = {'x', 'x'};
    VideoMode_GetCurrentRenderer(shortName, sizeof(shortName), nullptr, nullptr, nullptr);
    assert(shortName[0] == 'm' && shortName[1] == '\0');
    Control rendererControl{"Metal", false};
    COptionsSubVideo currentMenu{};
    currentMenu.m_pRenderer = &rendererControl;
    std::strcpy(currentMenu.m_CurrentSettings.renderer, "metal");
    std::strcpy(currentMenu.m_OrigSettings.renderer, "metal");
    currentMenu.SetCurrentRendererComboItem();
    assert(rendererControl.GetActiveItem() == RendererRow("Metal"));
    currentMenu.ApplyVidSettings(false);
    assert(output[0] == '\0');
    assert(std::strcmp(menu_fixture::registry->ReadString("MacVideoRenderer", "unset"), "unset") == 0);
    // Explicit menu choices must override either active backend and save the requested preference.
    rendererControl.activeItem = 0;
    currentMenu.ApplyVidSettings(false);
    assert(std::strcmp(output, " -gl -windowed -w 800 -h 600") == 0);
    assert(std::strcmp(menu_fixture::registry->ReadString("MacVideoRenderer", ""), "gl") == 0);
    output[0] = '\0';
    currentMenu.m_OrigSettings = currentMenu.m_CurrentSettings;
    rendererControl.activeItem = RendererRow("Metal");
    cse::render::fixtureBackend = cse::render::Backend::OpenGL;
    currentMenu.ApplyVidSettings(false);
    assert(std::strcmp(output, " -metal -windowed -w 800 -h 600") == 0);
    assert(std::strcmp(menu_fixture::registry->ReadString("MacVideoRenderer", ""), "metal") == 0);
    output[0] = '\0';
#else
    CheckRefused("_setrenderer metal windowed");
#endif
    cse::render::fixtureBackend = cse::render::Backend::OpenGL;
    // Repeated updates retain the final requested value, then drain exactly once.
    nativeVideoRestart.SetRenderer("-metal", true);
    nativeVideoRestart.SetRenderer("-gl", false);
    nativeVideoRestart.SetSize(640, 480);
    nativeVideoRestart.SetSize(1024, 768);
    Host_Quit_Restart_f();
#if defined(CSE_MENU_WIN32_BEHAVIOR)
    assert(std::strcmp(output, " -gl -fullscreen -w 1024 -h 768") == 0);
    output[0] = '\0';
    // The reconnect suffix is bounded by the launcher's buffer and dropped whole when it does not fit.
    cls.state = ca_active;
    std::strcpy(cls.trueaddress, "loopback");
    std::strcpy(cls.servername, "localhost:27015");
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " +connect localhost:27015") == 0);
    // The name can come from a remote redirect, so it must not add launcher arguments.
    output[0] = '\0';
    for (const char* unsafeName : {"localhost +exec evil.cfg", "a -game b", "\"quoted\"", "a;quit", "a\tb", " ", ""}) {
        std::strcpy(cls.servername, unsafeName);
        Host_Quit_Restart_f();
        assert(output[0] == '\0');
    }
    std::strcpy(cls.servername, " [::1]");
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    std::strcpy(cls.servername, " my-host_1.example:27015\n");
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " +connect my-host_1.example:27015") == 0);
    output[0] = '\0';
    std::strcpy(cls.servername, "localhost:27015");
    const std::string suffix = " +connect localhost:27015";
    std::fill(std::begin(output), std::end(output), 'x');
    output[sizeof(output) - suffix.size()] = '\0';
    const std::string full = output;
    diagnostic.clear();
    Host_Quit_Restart_f();
    assert(full == output && diagnostic.find("too long") != std::string::npos);
    cls.state = 0;
    // Video settings are bounded the same way, and are not carried into a later restart.
    nativeVideoRestart.SetSize(1024, 768);
    diagnostic.clear();
    std::fill(std::begin(output), std::end(output), 'x');
    output[sizeof(output) - 1] = '\0';
    const std::string crowded = output;
    Host_Quit_Restart_f();
    assert(crowded == output && diagnostic.find("too long") != std::string::npos);
    output[0] = '\0';
    CheckRestart("");
    std::puts("Windows host commands: saved renderer, kept launch flags, bounded resume and video suffixes passed");
#else
    assert(std::strcmp(output, " -gl -fullscreen -w 1024 -h 768") == 0);
    output[0] = '\0';
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    ClientCommand(const_cast<char*>("_setrenderer gl fullscreen"));
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " -gl -fullscreen") == 0);
    output[0] = '\0';
    // Both actual Host_Init and Host_Shutdown invoke this exact reset body;
    // extraction also checks placement before their session-specific operations.
    nativeVideoRestart.SetRenderer("-gl", false);
    nativeVideoRestart.SetSize(1920, 1080);
    Host_ResetNativeVideoRestart();
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    // Removed and unavailable renderers are refused without recording a restart request.
    CheckRefused("_setrenderer software windowed");
    CheckRefused("_setrenderer d3d windowed");
    CheckRefused("_setrenderer d3d12 windowed");
    // A renderer-only request must not synthesize dimensions, and vice versa.
    nativeVideoRestart.SetRenderer("-gl", false);
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " -gl -fullscreen") == 0);
    output[0] = '\0';
    nativeVideoRestart.SetSize(INT_MIN, INT_MAX);
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " -w -2147483648 -h 2147483647") == 0);
    // Existing reconnect/load suffixes and video updates share the same bounded
    // append, preserving the actual host's network/single-player restart signal.
    output[0] = '\0';
    cls.state = ca_active;
    std::strcpy(cls.trueaddress, "loopback");
    std::strcpy(cls.servername, "localhost +exec evil.cfg");
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    std::strcpy(cls.servername, "localhost:27015");
    nativeVideoRestart.SetRenderer("-gl", false);
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " +connect localhost:27015 -gl -fullscreen") == 0);
    output[0] = '\0';
    sv.active = true;
    svs.maxclients = 1;
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " +load quick") == 0);
    cls.state = 0;
    sv.active = false;
    // The shared caller capacity is exact, including NUL. Rejection must not
    // partially overwrite the command, and a retry keeps the pending settings.
    nativeVideoRestart.SetRenderer("-gl", false);
    const std::string addition = " -gl -fullscreen";
    std::fill(std::begin(output), std::end(output), 'x');
    output[sizeof(output) - addition.size()] = '\0';
    const std::string before = output;
    bool rejected = false;
    try {
        Host_Quit_Restart_f();
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    assert(rejected && before == output);
    output[sizeof(output) - addition.size() - 1] = '\0';
    Host_Quit_Restart_f();
    assert(std::strlen(output) == sizeof(output) - 1);
    assert(std::strcmp(output + sizeof(output) - addition.size() - 1, addition.c_str()) == 0);
    nativeVideoRestart.SetSize(1, 1);
    std::fill(std::begin(output), std::end(output), 'x');
    assert(!nativeVideoRestart.Append(output, sizeof(output)));
    assert(std::all_of(std::begin(output), std::end(output), [](char c) { return c == 'x'; }));
    assert(!nativeVideoRestart.Append(nullptr, sizeof(output)));
    assert(!nativeVideoRestart.Append(output, 0));
    Host_ResetNativeVideoRestart();
    std::puts("native host restart: replacement, drain, lifecycle reset, independent groups, exact bounds passed");
#endif
    menu_fixture::registry->Shutdown();
    unlink("hl.conf");
    assert(chdir(originalDirectory) == 0);
    std::free(originalDirectory);
    rmdir(directory);
    return 0;
}
#endif
