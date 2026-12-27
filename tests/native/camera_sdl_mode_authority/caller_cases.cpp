#include <cstdio>
#include <cstdlib>
#include "fixture_sdl.h"
#include "cvardef.h"

static int modeRequests = 0;
static bool CallerMode(SDL_Window *window, bool enabled) {
    ++modeRequests;
    return SDL_SetWindowRelativeMouseMode(window, enabled);
}
// The actual window owner calls the actual SDK bodies; its mode requests, pumps and drains are counted.
#pragma push_macro("SDL_SetWindowRelativeMouseMode")
#pragma push_macro("SDL_PumpEvents")
#pragma push_macro("SDL_GetRelativeMouseState")
#undef SDL_SetWindowRelativeMouseMode
#undef SDL_PumpEvents
#undef SDL_GetRelativeMouseState
#define SDL_SetWindowRelativeMouseMode CallerMode
#define SDL_PumpEvents FixturePump
#define SDL_GetRelativeMouseState FixtureDrain
#include "../../../src/engine/native_mouse_window.cpp"
#include "../../../src/engine/vgui/Cursor.h"
#include "sdl3_policy.h"

namespace cse {
namespace headless {
static bool Enabled() {
    return false;
}
}

// Only window identity: the native cursor, shortcut and interaction services have separate fixtures.
NativeMousePlatform NativeMouseDefaultPlatform() {
    return {FixtureNativeWindowProperty, [](void *) {
        return true;
    }, [](void *, int, int) {
        return true;
    }, [](void *, int, int, float *, float *) {
        return false;
    }};
}

bool RefreshNativeGameplayShortcuts() {
    return NativeMouseWindowState().RefreshGameplayShortcuts(true);
}
}

static void Require(bool value, const char *expression, int line) {
    if (!value) {
        std::fprintf(stderr, "caller:%d:%s\n", line, expression);
        std::exit(FixtureAssertionFailureExit);
    }
}
#define REQUIRE(expression) Require((expression), #expression, __LINE__)

struct ControlledGame {
    void *GetMainWindow() {
        return FixtureWindow(0);
    }
    void SetCursorVisible(bool visible) {
        lastVisible = visible;
    }
    bool lastVisible = true;
};
static ControlledGame gameStorage;
static ControlledGame *game = &gameStorage;
static cvar_t m_rawinput{};
static cvar_t cl_mousegrab{};
static int usesSdlInput = 1;
static int BUsesSDLInput() {
    return usesSdlInput;
}

struct CallerState {
    bool lastRaw = false;
    bool lastCapture = false;
    float deltaX = 17.0f;
    float deltaY = 19.0f;
};
static void BaseCaller(CallerState &state, bool wasVisible, bool visible) {
    const bool s_bCursorVisible = visible;
    bool &s_bUsedRawInputLast = state.lastRaw;
#if defined(__APPLE__)
    const auto _currentCursor = visible ? vgui2::dc_arrow : vgui2::dc_none;
    bool &s_bUsedNativeCaptureLast = state.lastCapture;
#endif
    float &m_deltax = state.deltaX;
    float &m_deltay = state.deltaY;
#include "base_caller.inc"
}
static void WrapCaller(CallerState &state, bool wasVisible, bool visible) {
    const bool s_bCursorVisible = visible;
    bool &s_bUsedRawInputLast = state.lastRaw;
#include "wrap_caller.inc"
}
#undef SDL_SetWindowRelativeMouseMode
#undef SDL_PumpEvents
#undef SDL_GetRelativeMouseState
#pragma pop_macro("SDL_GetRelativeMouseState")
#pragma pop_macro("SDL_PumpEvents")
#pragma pop_macro("SDL_SetWindowRelativeMouseMode")

void RunCallerCases() {
#if defined(__APPLE__)
    // The window owner drains once for each request, before it asks for the mode.
    constexpr int FailedRequestDrains = 1;
#else
    constexpr int FailedRequestDrains = 0;
#endif
    cse::NativeMouseWindow &mouseWindow = cse::NativeMouseWindowState();
    for (int owner = 0; owner < 2; ++owner) {
        FixtureReset();
        REQUIRE(mouseWindow.Invalidate(nullptr) && mouseWindow.Bind(FixtureWindow(0)));
        FixtureClearCounts();
        CallerState state;
        modeRequests = 0;
        m_rawinput.value = 1.0f;
        cl_mousegrab.value = 1.0f;
        FixtureFailBackend(true);
        const auto call = owner == 0 ? BaseCaller : WrapCaller;
        const auto ownerTag = owner == 0 ? cse::NativeCursorOwner::VGui2 : cse::NativeCursorOwner::VGui1;
        // A failed request commits nothing: the caller keeps its cache and the owner asks for a retry.
        call(state, true, false);
        REQUIRE(modeRequests == 1 && !state.lastRaw && mouseWindow.NeedsRetry(ownerTag));
        REQUIRE(!SDL_GetMouse()->relative_mode && !SDL_GetWindowRelativeMouseMode(FixtureWindow(0)));
        REQUIRE(FixtureGetCounts().backendEnable == 1);
        REQUIRE(FixtureGetCounts().pumps == 0 && FixtureGetCounts().relativeDrains == FailedRequestDrains);
        REQUIRE(state.deltaX == 17.0f && state.deltaY == 19.0f);
        // The unchanged request reaches the recovered backend.
        FixtureFailBackend(false);
        call(state, false, false);
        REQUIRE(modeRequests == 2 && state.lastRaw && !mouseWindow.NeedsRetry(ownerTag));
        REQUIRE(FixtureGetCounts().backendEnable == 2);
        REQUIRE(SDL_GetMouse()->relative_mode && SDL_GetWindowRelativeMouseMode(FixtureWindow(0)));
        REQUIRE(FixtureGetCounts().pumps == 1 && FixtureGetCounts().relativeDrains == FailedRequestDrains + 1);
        // After success it stays quiet until the cursor becomes visible again.
        call(state, false, false);
        REQUIRE(modeRequests == 2 && FixtureGetCounts().backendEnable == 2 && FixtureGetCounts().pumps == 1);
        call(state, false, true);
        REQUIRE(modeRequests == 3 && FixtureGetCounts().backendDisable == 1);
        REQUIRE(!SDL_GetMouse()->relative_mode && !SDL_GetWindowRelativeMouseMode(FixtureWindow(0)));
        std::printf("actual caller=%s failed enable is retried: requests=%d backendenable=%d pump=%d drain=%d\n",
            owner == 0 ? "BaseUISurface" : "EngineSurfaceWrap", modeRequests, FixtureGetCounts().backendEnable,
            FixtureGetCounts().pumps, FixtureGetCounts().relativeDrains);
    }
    REQUIRE(mouseWindow.Invalidate(nullptr));
}
