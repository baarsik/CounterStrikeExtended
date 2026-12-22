#include "engine/registry.h"
#include "engine/utlvector.h"
#include "public/native_restart_command_line.h"
#include "engine/native_video_restart.h"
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
bool fixtureMetal = false;
bool UsingMetal() { return fixtureMetal; }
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
        return std::strcmp(text, "Metal") == 0 ? 1 : 0;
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
    static constexpr int kOpenGLRendererRow = 0;
    static constexpr int kMetalRendererRow = 1;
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
        cse::render::fixtureMetal = std::strcmp(activeMetal, "1") == 0;
        std::strcpy(menu.m_OrigSettings.renderer, cse::render::fixtureMetal ? "metal" : "gl");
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
    const std::string result = menu_fixture::registry->ReadString("MacVideoRenderer", "");
    menu_fixture::registry->Shutdown();
    return result;
}

#if defined(CSE_MENU_CHECKS)
int main() {
    using namespace menu_fixture;
    char output[cse_restart::GeneratedCommandCapacity]{};
    g_pPostRestartCmdLineArgs = output;
    char directory[] = "/tmp/cse-video-menu-XXXXXX";
    char* originalDirectory = getcwd(nullptr, 0);
    assert(originalDirectory && mkdtemp(directory) && chdir(directory) == 0);
    menu_fixture::registry->Init();
    // Report the live backend, not the legacy hardware-class name or saved preference.
    cse::render::fixtureMetal = true;
    char rendererName[16]{};
    VideoMode_GetCurrentRenderer(rendererName, sizeof(rendererName), nullptr, nullptr, nullptr);
#if defined(CSE_ENABLE_METAL)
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
    assert(rendererControl.GetActiveItem() == COptionsSubVideo::kMetalRendererRow);
    currentMenu.ApplyVidSettings(false);
    assert(output[0] == '\0');
    assert(std::strcmp(menu_fixture::registry->ReadString("MacVideoRenderer", "unset"), "unset") == 0);
    // Explicit menu choices must override either active backend and save the requested preference.
    rendererControl.activeItem = COptionsSubVideo::kOpenGLRendererRow;
    currentMenu.ApplyVidSettings(false);
    assert(std::strcmp(output, " -gl -windowed -w 800 -h 600") == 0);
    assert(std::strcmp(menu_fixture::registry->ReadString("MacVideoRenderer", ""), "gl") == 0);
    output[0] = '\0';
    currentMenu.m_OrigSettings = currentMenu.m_CurrentSettings;
    rendererControl.activeItem = COptionsSubVideo::kMetalRendererRow;
    cse::render::fixtureMetal = false;
    currentMenu.ApplyVidSettings(false);
    assert(std::strcmp(output, " -metal -windowed -w 800 -h 600") == 0);
    assert(std::strcmp(menu_fixture::registry->ReadString("MacVideoRenderer", ""), "metal") == 0);
    output[0] = '\0';
#else
    assert(std::strcmp(rendererName, "gl") == 0);
    ClientCommand(const_cast<char*>("_setrenderer metal windowed"));
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    assert(!diagnostic.empty());
#endif
    cse::render::fixtureMetal = false;
    // Repeated updates retain the final requested value, then drain exactly once.
    nativeVideoRestart.SetRenderer(1, true, true);
    nativeVideoRestart.SetRenderer(1, false);
    nativeVideoRestart.SetSize(640, 480);
    nativeVideoRestart.SetSize(1024, 768);
    Host_Quit_Restart_f();
#if defined(CSE_MENU_WIN32_BEHAVIOR)
    assert(output[0] == '\0');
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
    output[0] = '\0';
    cls.state = 0;
    std::puts("retained non-Apple host command branch: no native restart flags, bounded resume suffix");
#else
    assert(std::strcmp(output, " -gl -fullscreen -w 1024 -h 768") == 0);
    output[0] = '\0';
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    cse::render::fixtureMetal = true;
    ClientCommand(const_cast<char*>("_setrenderer gl fullscreen"));
    Host_Quit_Restart_f();
    assert(std::strcmp(output, " -gl -fullscreen") == 0);
    output[0] = '\0';
    cse::render::fixtureMetal = false;
    // Both actual Host_Init and Host_Shutdown invoke this exact reset body;
    // extraction also checks placement before their session-specific operations.
    nativeVideoRestart.SetRenderer(1, false);
    nativeVideoRestart.SetSize(1920, 1080);
    Host_ResetNativeVideoRestart();
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    // The removed software renderer is refused without recording a restart request.
    ClientCommand(const_cast<char*>("_setrenderer software windowed"));
    Host_Quit_Restart_f();
    assert(output[0] == '\0');
    // A renderer-only request must not synthesize dimensions, and vice versa.
    nativeVideoRestart.SetRenderer(1, false);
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
    nativeVideoRestart.SetRenderer(1, false);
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
    nativeVideoRestart.SetRenderer(1, false);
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
