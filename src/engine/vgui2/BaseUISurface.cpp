#include "../../common/sdl3_input.h"
#include "../../common/sdl3_cursor.h"
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
#include "../../common/sdl3_native_mouse_bridge.h"
#endif
#include "../../common/sdl3_keyboard.h"
#include "BaseUISurface.h"
#include "VGuiAutomation.h"
#include "../keys.h"
#include "../image_consistency.h"
#include "../vgui_EngineSurface.h"
#include "../vgui/IPanel.h"
#include "../vgui/IInput.h"
#include "../vgui/IInputInternal.h"
#include "../../vgui2/vgui_surfacelib/vgui_key_translation.h"
#include "../../vgui2/vgui_surfacelib/FontManager.h"
#include "../../vgui2/vgui_surfacelib/FontTextureCache.h"
#include "../../vgui2/vgui_surfacelib/LinuxFont.h"
#include "../unicode_strtools.h"
#include "../vgui/Dar.h"
#include "../html/ichromehtmlwrapper.h"
#include "../igame.h"
#include "../vgui/IScheme.h"
#include "../../external/steamworks/isteamapps.h"
#include "../vgui/Cursor.h"
#include "../common.h"
#include "../cvar.h"
#include <SDL3/SDL.h>
#include "../filesystem.h"
#include "../headless.h"
#include "../../common/interface_language.h"
#include "../../public/vgui_glass_optics.h"
#include "../../public/vgui_style.h"
#include "../ivideomode.h"
#include "../vid.h"
#include "../../vgui2/controls/controls.h"
#include "engine_apiproxy.h"
#include "cdll_int.h"
#include "../glquake.h"

#include <algorithm>
#include <cstring>
#include <cstdio>

#include <cstdlib>
#include "../sdl3_window.h"
#if !defined( CSE_DEDICATED_ENGINE )
#include "../hud_scale.h"
#endif

#if defined(__APPLE__)
#include "../sys.h"
#include "../../vgui2/vgui_surfacelib/native/MacFontRegistration.h"
#elif !defined( _WIN32 )
#include <fontconfig/fontconfig.h>
#endif

#undef PlaySound
#ifdef CreateFont
#undef CreateFont
#endif

#define MAX_DEFAULT_CURSORS 20

#define MOUSE_BUTTON_EXTRA_3 6
#define MOUSE_BUTTON_EXTRA_4 7
#define MOUSE_BUTTON_EXTRA_5 8
#define MOUSE_BUTTON_EXTRA_6 9

#define MINIMIZED_PLAT ( (vgui2::SurfacePlat*)1 )

extern cl_enginefunc_t gEngfuncs;
extern qboolean BUsesSDLInput();
extern cvar_t m_rawinput;
extern cvar_t cl_mousegrab;
SDL_Keycode GetSDLKeycodeFromEngineKey( int keynum );

vgui2::IInputInternal* g_InputInternal;

static cse::FractionalMotion s_wheelMotion;
static SDL_Cursor* staticDefaultCursor[MAX_DEFAULT_CURSORS];
static SDL_Cursor* staticCurrentCursor;
static bool s_bCursorVisible = true;
static bool s_bUsedRawInputLast;
#if defined(__APPLE__)
static bool s_bUsedNativeCaptureLast;
#endif

cvar_t sdl_double_click_size = { "sdl_double_click_size", "2" };
cvar_t sdl_double_click_time = { "sdl_double_click_time", "400" };
cvar_t vgui_style = {
    const_cast<char*>(cse::ui::VGuiStyleCvar), const_cast<char*>("1"), FCVAR_ARCHIVE
};
// Smoked surfaces draw the liquid optics by default; 0 keeps the flat smoked composite.
cvar_t vgui_glass_optics = {
    const_cast<char*>(cse::ui::GlassOpticsCvar), const_cast<char*>("1"), FCVAR_ARCHIVE
};

static vgui2::Dar<vgui2::VPANEL> staticPopupList;

vgui2::IInputInternal* inputinternal()
{
	return g_InputInternal;
}

static void CheckModState() {
    struct ModifierKey_t {
        SDL_Keymod modifier;
        vgui2::KeyCode key;
    };

    static const ModifierKey_t modifierKeys[] = {
        {SDL_KMOD_LSHIFT, vgui2::KEY_LSHIFT}, {SDL_KMOD_LALT, vgui2::KEY_LALT}, {SDL_KMOD_LCTRL, vgui2::KEY_LCONTROL},
        {SDL_KMOD_RSHIFT, vgui2::KEY_RSHIFT}, {SDL_KMOD_RALT, vgui2::KEY_RALT}, {SDL_KMOD_RCTRL, vgui2::KEY_RCONTROL},
        {SDL_KMOD_CAPS, vgui2::KEY_CAPSLOCK}, {SDL_KMOD_LGUI, vgui2::KEY_LWIN}, {SDL_KMOD_RGUI, vgui2::KEY_RWIN},
    };
    static Uint32 s_lastModifierCode;

    Uint32 changed = s_lastModifierCode ^ SDL_GetModState();
    for (const ModifierKey_t &mod : modifierKeys) {
        if (!(changed & mod.modifier)) {
            continue;
        }

        if (s_lastModifierCode & mod.modifier) {
            g_InputInternal->InternalKeyCodeReleased(mod.key);
        } else {
            g_InputInternal->InternalKeyCodePressed(mod.key);
            g_InputInternal->InternalKeyCodeTyped(mod.key);
        }
    }
    s_lastModifierCode = SDL_GetModState();
}

void BaseUISurface::AppHandler(void *event, void *) {
    SDL_Event ev = *(const SDL_Event *)event;
    switch (ev.type) {
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        s_wheelMotion.Reset();
        break;
    case SDL_EVENT_KEY_DOWN:
        g_InputInternal->InternalKeyCodePressed(KeyCode_VirtualKeyToVGUI(ev.key.key));
        g_InputInternal->InternalKeyCodeTyped(KeyCode_VirtualKeyToVGUI(ev.key.key));
        CheckModState();
        break;
    case SDL_EVENT_KEY_UP:
        g_InputInternal->InternalKeyCodeReleased(KeyCode_VirtualKeyToVGUI(ev.key.key));
        CheckModState();
        break;
    case SDL_EVENT_TEXT_INPUT:
        for (unsigned int i = 0; ev.text.text && ev.text.text[i];) {
            uchar32 ch;
            bool error;
            int bytes = Q_UTF8ToUChar32(&ev.text.text[i], ch, error);
            if (error) {
                break;
            }
            const cse::Utf16Character units = cse::EncodeUtf16(ch);
            g_InputInternal->InternalKeyTyped(static_cast<wchar_t>(units.first));
            if (units.count == 2) {
                g_InputInternal->InternalKeyTyped(static_cast<wchar_t>(units.second));
            }
            i += bytes;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION: {
        int x = 0;
        int y = 0;
        cse::WindowToEngineMousePosition((SDL_Window *)game->GetMainWindow(), ev.motion.x, ev.motion.y, x, y);
        cse::vgui_automation::OnRealMouseMotion();
        g_InputInternal->InternalCursorMoved(x, y);
    }
        m_deltax += ev.motion.xrel;
        m_deltay += ev.motion.yrel;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        vgui2::MouseCode button = vgui2::MOUSE_LEFT;
        switch (ev.button.button) {
        case SDL_BUTTON_LEFT:
            button = vgui2::MOUSE_LEFT;
            break;
        case SDL_BUTTON_MIDDLE:
            button = vgui2::MOUSE_MIDDLE;
            break;
        case SDL_BUTTON_RIGHT:
            button = vgui2::MOUSE_RIGHT;
            break;
        case SDL_BUTTON_X1:
        case MOUSE_BUTTON_EXTRA_3:
        case MOUSE_BUTTON_EXTRA_5:
            button = vgui2::MOUSE_4;
            break;
        case SDL_BUTTON_X2:
        case MOUSE_BUTTON_EXTRA_4:
        case MOUSE_BUTTON_EXTRA_6:
            button = vgui2::MOUSE_5;
            break;
        }

        if (ev.type != SDL_EVENT_MOUSE_BUTTON_DOWN) {
            g_InputInternal->InternalMouseReleased(button);
            break;
        }

        if (m_bGotMouseButtonDown &&
            cse::WithinDoubleClickTime(m_MouseButtonDownTimeStamp, ev.button.timestamp, sdl_double_click_time.value) &&
            sdl_double_click_size.value >= std::fabs(ev.button.x - m_MouseButtonDownX) &&
            sdl_double_click_size.value >= std::fabs(ev.button.y - m_MouseButtonDownY)) {
            m_bGotMouseButtonDown = false;
            g_InputInternal->InternalMouseDoublePressed(button);
        } else {
            m_MouseButtonDownTimeStamp = ev.button.timestamp;
            m_MouseButtonDownX = ev.button.x;
            m_MouseButtonDownY = ev.button.y;
            m_bGotMouseButtonDown = true;
            g_InputInternal->InternalMousePressed(button);
        }
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        cse::DispatchWheelSteps(s_wheelMotion, ev.wheel, [](int steps) {
            g_InputInternal->InternalMouseWheeled(steps);
        });
        break;
    }
}

bool BaseUISurface::DeleteTextureByID(int texture) {
    // BaseUI initializes this adapter with the engine's EngineSurface007 factory instance.
    auto* surface = static_cast<EngineSurface*>(_engineSurface);
    if (!surface || !surface->deleteTexture(texture)) {
        return false;
    }
    cse::engine_image::ForgetFileTexture(surface, texture);
    if (m_iCurrentTexture == texture) {
        m_iCurrentTexture = 0;
    }
    return true;
}

void BaseUISurface::GetMouseDelta(int *x, int *y) {
    *x = static_cast<int>(m_deltax);
    *y = static_cast<int>(m_deltay);
    m_deltax -= static_cast<float>(*x);
    m_deltay -= static_cast<float>(*y);
}

bool BaseUISurface::SupportsFeature( SurfaceFeature_e feature )
{
#if defined( CSE_DEDICATED_ENGINE )
	return feature == ESCAPE_KEY && m_bSupportsEsc;
#else
	switch ( feature )
	{
	case ANTIALIASED_FONTS:
	case DROPSHADOW_FONTS:
		return true;
	case ESCAPE_KEY:
		return m_bSupportsEsc;
	default:
		return false;
	}
#endif
}

void BaseUISurface::CalculateMouseVisible() {
    if (m_bIgnoreMouseVisCalc) {
        return;
    }

    _needMouse = false;
    _needKB = false;
    for (int i = 0; i < vgui2::surface()->GetPopupCount(); i++) {
        VPANEL panel = vgui2::surface()->GetPopup(i);
        bool visible = vgui2::ipanel()->IsVisible(panel);
        VPANEL parent = vgui2::ipanel()->GetParent(panel);
        while (parent && visible) {
            if (!vgui2::ipanel()->IsVisible(parent)) {
                visible = false;
                break;
            }
            parent = vgui2::ipanel()->GetParent(parent);
        }

        if (visible) {
            _needMouse |= vgui2::ipanel()->IsMouseInputEnabled(panel);
            _needKB |= vgui2::ipanel()->IsKeyBoardInputEnabled(panel);
        }
    }

    UnlockCursor();
    if (_needMouse) {
        SetCursor(vgui2::dc_arrow);
        return;
    }

    SetCursor(vgui2::dc_none);
    LockCursor();
    if (!cse::headless::Enabled() && !m_rawinput.value && BUsesSDLInput()
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
        && CseSdl_QueryMouseModeV1(CSE_SDL_MOUSE_MODE_CONTRACT_V1) == CseSdlMouseModeAbsolute
#endif
    ) {
        int wide, tall;
        SDL_GetWindowSize((SDL_Window *)game->GetMainWindow(), &wide, &tall);
        SDL_WarpMouseInWindow((SDL_Window *)game->GetMainWindow(), static_cast<float>(wide / 2),
                              static_cast<float>(tall / 2));

#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
        if (!cse::RefreshNativeGameplayShortcuts()) {
            return;
        }
#endif
        SDL_PumpEvents();
        SDL_GetRelativeMouseState(nullptr, nullptr);
    }
}

void BaseUISurface::PlaySound( const char* filename )
{
	gEngfuncs.pfnPlaySoundByName( (char*)filename, 1.0f );
}

BaseUISurface::VPANEL BaseUISurface::GetModalPanel()
{
	return _restrictedPanel;
}

bool BaseUISurface::VGUI2MouseControl()
{
	return m_bVGUI2MouseControl;
}

void BaseUISurface::SetVGUI2MouseControl( bool state )
{
	m_bVGUI2MouseControl = state;
}

void BaseUISurface::SetScreenBounds( int x, int y, int width, int height )
{
	m_iSurfaceBounds[0] = x;
	m_iSurfaceBounds[1] = y;
	m_iSurfaceBounds[2] = width;
	m_iSurfaceBounds[3] = height;
}

static void InitializeDefaultCursors() {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        SDL_InitSubSystem(SDL_INIT_VIDEO);
    }

    staticDefaultCursor[vgui2::dc_none] = NULL;
    staticDefaultCursor[vgui2::dc_arrow] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    staticDefaultCursor[vgui2::dc_ibeam] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
    staticDefaultCursor[vgui2::dc_hourglass] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAIT);
    staticDefaultCursor[vgui2::dc_crosshair] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
    staticDefaultCursor[vgui2::dc_up] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
    staticDefaultCursor[vgui2::dc_sizenwse] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NWSE_RESIZE);
    staticDefaultCursor[vgui2::dc_sizenesw] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NESW_RESIZE);
    staticDefaultCursor[vgui2::dc_sizewe] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
    staticDefaultCursor[vgui2::dc_sizens] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
    staticDefaultCursor[vgui2::dc_sizeall] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
    staticDefaultCursor[vgui2::dc_no] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NOT_ALLOWED);
    staticDefaultCursor[vgui2::dc_hand] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
    staticCurrentCursor = staticDefaultCursor[vgui2::dc_arrow];
}

#ifdef _MSC_VER
#pragma warning( suppress: 26495 )
#endif
BaseUISurface::BaseUISurface()
    : _restrictedPanel(0), m_hCurrentFont(0), m_iCurrentTexture(0), m_pChromeController(NULL), _cursorLocked(false),
      _proportionalBaseWidth(640), _proportionalBaseHeight(480), _needMouse(true), _needKB(true),
      m_bVGUI2MouseControl(false), m_bFullScreen(false), m_bSupportsEsc(false), m_deltax(0), m_deltay(0),
      _proportionalBaseWidth_HD(1280), _proportionalBaseHeight_HD(720) {
    m_bTranslateExtendedKeys = true;
#if defined(__APPLE__)
    if (!cse::ConfigureMacKeyRepeat()) {
        std::fputs("SDL key-repeat configuration failed before UI startup\n", stderr);
        std::abort();
    }
#endif
#if !defined(CSE_DEDICATED_ENGINE) && !defined(__APPLE__)
    InitializeDefaultCursors();
#endif
}

BaseUISurface g_BaseUISurface;

using vgui2::ISurface;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( BaseUISurface, ISurface, "VGUI_Surface026", g_BaseUISurface );

BaseUISurface::~BaseUISurface()
{
	m_bAllowJavaScript = false;
	m_CustomFontFileNames.RemoveAll();
}

void BaseUISurface::Init( VPANEL embeddedPanel, IEngineSurface* engineSurface, IHTMLChromeController* chromeController )
{
#if defined(__APPLE__) && !defined(CSE_DEDICATED_ENGINE)
    // CGame owns SDL video. Creating Cocoa cursors in the global constructor can deadlock dyld.
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        Sys_Error("Hardware surface initialization requires the game video owner");
    }
#endif
#if defined(CSE_DEDICATED_ENGINE) || defined(__APPLE__)
    InitializeDefaultCursors();
#endif
	_engineSurface = engineSurface;
	SetEmbeddedPanel( embeddedPanel );
    const std::string language = FileSystem_GetInterfaceLanguage();
    SetLanguage(language.c_str());
	m_pEmulatedMouseImage = vgui2::scheme()->GetImage( "gfx/vgui/mouse", false );
	Cvar_RegisterVariable( &sdl_double_click_size );
	Cvar_RegisterVariable( &sdl_double_click_time );
    Cvar_RegisterVariable(&vgui_style);
    Cvar_RegisterVariable(&vgui_glass_optics);

	m_pChromeController = chromeController;
	if ( m_pChromeController )
	{
#if INTPTR_MAX <= INT32_MAX
		m_pChromeController->Init( "htmlcache", "htmlcookies" );
#endif
		m_pChromeController->SetCefThreadTargetFrameRate( 60 );
	}
}

void BaseUISurface::Shutdown() {
    if (m_pChromeController) {
        m_pChromeController->Shutdown();
#if INTPTR_MAX > INT32_MAX
        m_pChromeController = nullptr;
#endif
    }

#if defined(_WIN32)
    for (int i = 0; i < m_CustomFontFileNames.Count(); i++) {
        // AddCustomFontFile falls back to a public registration when the private one fails.
        const char* fontPath = m_CustomFontFileNames[i].String();
        if (!RemoveFontResourceExA(fontPath, FR_PRIVATE, NULL)) {
            RemoveFontResourceA(fontPath);
        }
    }
#elif defined(__APPLE__)
    cse::fonts::ReleaseMacCustomFonts(this);
#endif
    m_CustomFontFileNames.RemoveAll();

    for (int i = 0; i < MAX_DEFAULT_CURSORS; i++) {
        if (staticDefaultCursor[i]) {
            SDL_DestroyCursor(staticDefaultCursor[i]);
            staticDefaultCursor[i] = nullptr;
        }
    }
    staticPopupList.RemoveAll();
}

void BaseUISurface::SurfaceGetCursorPos(int &x, int &y) {
    if (cse::vgui_automation::GetCursorOverride(x, y)) {
        return;
    }
    cse::GetEngineMousePosition((SDL_Window *)game->GetMainWindow(), &x, &y);
}

void BaseUISurface::SurfaceSetCursorPos(int x, int y) {
    cse::WarpEngineMousePosition((SDL_Window *)game->GetMainWindow(), x, y);
}

void BaseUISurface::SetCursor(vgui2::HCursor cursor) {
    _currentCursor = cursor;
    if (_cursorLocked) {
        return;
    }

    bool wasVisible = s_bCursorVisible;
    s_bCursorVisible = true;
    switch (cursor) {
    case vgui2::dc_user:
        s_bCursorVisible = false;
        staticCurrentCursor = NULL;
        break;
    case vgui2::dc_none:
        s_bCursorVisible = false;
        staticCurrentCursor = staticDefaultCursor[cursor];
        break;
    case vgui2::dc_arrow:
    case vgui2::dc_ibeam:
    case vgui2::dc_hourglass:
    case vgui2::dc_crosshair:
    case vgui2::dc_up:
    case vgui2::dc_sizenwse:
    case vgui2::dc_sizenesw:
    case vgui2::dc_sizewe:
    case vgui2::dc_sizens:
    case vgui2::dc_sizeall:
    case vgui2::dc_no:
    case vgui2::dc_hand:
        staticCurrentCursor = staticDefaultCursor[cursor];
        [[fallthrough]];
    default:
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
        if (cse::NativeMouseWindowState().CaptureAllowed()) {
            SDL_SetCursor(staticCurrentCursor);
        }
#else
        SDL_SetCursor(staticCurrentCursor);
#endif
        break;
    }

    const bool useRawInput = m_rawinput.value && BUsesSDLInput();
#if defined(__APPLE__)
    const bool gameplayCapture = _currentCursor == vgui2::dc_none;
#elif INTPTR_MAX > INT32_MAX
    constexpr bool gameplayCapture = true;
#endif
    SDL_Window *window = (SDL_Window *)game->GetMainWindow();
    const bool grabMouse = !s_bCursorVisible && cl_mousegrab.value != 0.0f && !cse::headless::Enabled();
#if INTPTR_MAX > INT32_MAX
    cse::NativeMouseWindow &mouseWindow = cse::NativeMouseWindowState();
    if (cse::CursorRequestChanged(wasVisible, s_bCursorVisible, s_bUsedRawInputLast, useRawInput) ||
        mouseWindow.NeedsRetry(cse::NativeCursorOwner::VGui2)
#if defined(__APPLE__)
        || s_bUsedNativeCaptureLast != gameplayCapture
#endif
    ) {
        cse::NativeCursorTransaction transaction;
        if (mouseWindow.Begin(window, cse::NativeCursorOwner::VGui2, s_bCursorVisible, useRawInput, transaction,
                              gameplayCapture
#if defined(__APPLE__)
                              , grabMouse ? cse::NativeMouseGrab::Enabled : cse::NativeMouseGrab::Disabled
#endif
                              )) {
#if !defined(__APPLE__)
            SDL_SetWindowMouseGrab(window, grabMouse);
#endif
            if (transaction.Current() && transaction.Changed()) {
#if defined(__APPLE__)
                if (!cse::RefreshNativeGameplayShortcuts()) {
                    return;
                }
#endif
                SDL_PumpEvents();
            }
#if !defined(__APPLE__)
            if (transaction.Current() && transaction.Changed()) {
                SDL_GetRelativeMouseState(nullptr, nullptr);
            }
#endif
            if (transaction.Current()) {
                if (transaction.Changed()) {
                    m_deltax = 0.0f;
                    m_deltay = 0.0f;
                }
                game->SetCursorVisible(s_bCursorVisible);
            }
            if (transaction.Commit()) {
                s_bUsedRawInputLast = useRawInput;
#if defined(__APPLE__)
                s_bUsedNativeCaptureLast = gameplayCapture;
#endif
            }
        }
    }
#else
    if (cse::CursorRequestChanged(wasVisible, s_bCursorVisible, s_bUsedRawInputLast, useRawInput)) {
        cse::ApplyCursorVisibility(window, s_bCursorVisible, useRawInput);
        SDL_SetWindowMouseGrab(window, grabMouse);
        SDL_PumpEvents();
        SDL_GetRelativeMouseState(nullptr, nullptr);
        m_deltax = 0.0f;
        m_deltay = 0.0f;
        game->SetCursorVisible(s_bCursorVisible);
    }
    s_bUsedRawInputLast = useRawInput;
#endif
}

bool BaseUISurface::m_bTranslateExtendedKeys = true;

vgui2::VPANEL BaseUISurface::GetEmbeddedPanel()
{
	return _embeddedPanel;
}

void BaseUISurface::SetEmbeddedPanel( vgui2::VPANEL panel )
{
	_embeddedPanel = panel;
}

void BaseUISurface::DrawSetTextFont( vgui2::HFont font )
{
	m_hCurrentFont = font;
}

bool BaseUISurface::IsCursorVisible()
{
	return _currentCursor != vgui2::dc_none;
}

void BaseUISurface::UnlockCursor()
{
	_cursorLocked = false;
}

void BaseUISurface::LockCursor()
{
	_cursorLocked = true;
}

void BaseUISurface::SetTranslateExtendedKeys( bool state )
{
	m_bTranslateExtendedKeys = state;
}

bool BaseUISurface::NeedKBInput()
{
	return _needKB;
}

bool BaseUISurface::HasCursorPosFunctions()
{
	return true;
}

void BaseUISurface::SetAllowHTMLJavaScript( bool state )
{
	m_bAllowJavaScript = state;
}

const char* BaseUISurface::GetLanguage()
{
	return m_szLanguage;
}

void BaseUISurface::SetProportionalBase( int width, int height )
{
	_proportionalBaseWidth = width;
	_proportionalBaseHeight = height;
}

void BaseUISurface::SetHDProportionalBase( int width, int height )
{
	_proportionalBaseWidth_HD = width;
	_proportionalBaseHeight_HD = height;
}

void BaseUISurface::ResetCurrentTexture()
{
	m_iCurrentTexture = 0;
}

void BaseUISurface::ResetViewPort()
{
	_engineSurface->resetViewPort();
}

void BaseUISurface::DrawFilledRect( int x0, int y0, int x1, int y1 )
{
	_engineSurface->drawFilledRect( x0, y0, x1, y1 );
}

void BaseUISurface::DrawOutlinedRect( int x0, int y0, int x1, int y1 )
{
	_engineSurface->drawOutlinedRect( x0, y0, x1, y1 );
}

void BaseUISurface::DrawLine( int x0, int y0, int x1, int y1 )
{
	_engineSurface->drawLine( x0, y0, x1, y1 );
}

void BaseUISurface::DrawPolyLine( int* x, int* y, int count )
{
	_engineSurface->drawPolyLine( x, y, count );
}

void BaseUISurface::DrawTexturedPolygon( vgui2::VGuiVertex* vertices, int count )
{
	_engineSurface->drawTexturedPolygon( vertices, count );
}

void BaseUISurface::DrawSetColor( int red, int green, int blue, int alpha )
{
	_engineSurface->drawSetColor( red, green, blue, 255 - alpha );
}

void BaseUISurface::DrawSetTextColor( int red, int green, int blue, int alpha )
{
	_engineSurface->drawSetTextColor( red, green, blue, 255 - alpha );
}

void BaseUISurface::DrawSetTextPos( int x, int y )
{
	_engineSurface->drawSetTextPos( x, y );
}

void BaseUISurface::DrawGetTextPos( int& x, int& y )
{
	_engineSurface->drawGetTextPos( x, y );
}

void BaseUISurface::DrawFlushText()
{
	_engineSurface->drawFlushText();
}

void BaseUISurface::DrawTexturedRect( int x0, int y0, int x1, int y1 )
{
	_engineSurface->drawTexturedRect( x0, y0, x1, y1 );
}

void BaseUISurface::DrawTexturedRectAdd( int x0, int y0, int x1, int y1 )
{
	_engineSurface->drawTexturedRectAdd( x0, y0, x1, y1 );
}

void BaseUISurface::DrawGetTextureSize( int texture, int& width, int& height )
{
	_engineSurface->drawGetTextureSize( texture, width, height );
}

void BaseUISurface::DrawSetTextureFile( int texture, const char* filename, int hardwareFilter, bool forceReload )
{
	_engineSurface->drawSetTextureFile( texture, filename, hardwareFilter, forceReload );
}

void BaseUISurface::DrawSetTextureRGBA(
	int texture, const unsigned char* rgba, int width, int height, int hardwareFilter, bool )
{
	_engineSurface->drawSetTextureRGBA( texture, (const char*)rgba, width, height, hardwareFilter, 0 );
}

void BaseUISurface::DrawUpdateRegionTextureBGRA(
	int texture, int x, int y, const unsigned char* bgra, int width, int height )
{
	_engineSurface->drawUpdateRegionTextureBGRA( texture, x, y, bgra, width, height );
}

void BaseUISurface::DrawSetTextureBGRA( int texture, const unsigned char* bgra, int width, int height )
{
	_engineSurface->drawSetTextureBGRA( texture, (const char*)bgra, width, height, 1, 0 );
}

void BaseUISurface::DrawSetColor( Color color )
{
	DrawSetColor( color.r(), color.g(), color.b(), color.a() );
}

void BaseUISurface::DrawSetTextColor( Color color )
{
	DrawSetTextColor( color.r(), color.g(), color.b(), color.a() );
}

void BaseUISurface::DrawSetTexture( int texture )
{
	if ( texture != m_iCurrentTexture )
	{
		_engineSurface->drawSetTexture( texture );
		m_iCurrentTexture = texture;
	}
}

int BaseUISurface::CreateNewTextureID( bool )
{
	return _engineSurface->createNewTextureID();
}

bool BaseUISurface::IsTextureIDValid( int texture )
{
	return _engineSurface->isTextureIdValid( texture ) != 0;
}

void BaseUISurface::GetScreenSize( int& width, int& height )
{
	SCREENINFO screenInfo;
	screenInfo.iSize = sizeof( screenInfo );
	// GetScreenInfo measures the HUD message font through this surface, which selects that font. Panels ask
	// for the screen size while painting, so keep their text font current.
	const vgui2::HFont currentFont = m_hCurrentFont;
	gEngfuncs.pfnGetScreenInfo( &screenInfo );
	m_hCurrentFont = currentFont;
	width = screenInfo.iWidth;
	height = screenInfo.iHeight;
}

void BaseUISurface::GetWorkspaceBounds( int& x, int& y, int& width, int& height )
{
	x = 0;
	y = 0;
	vgui2::ipanel()->GetSize( _embeddedPanel, width, height );
}

void BaseUISurface::GetAbsoluteWindowBounds( int& x, int& y, int& width, int& height )
{
	x = m_iSurfaceBounds[0];
	y = m_iSurfaceBounds[1];
	width = m_iSurfaceBounds[2];
	height = m_iSurfaceBounds[3];
}

void BaseUISurface::GetProportionalBase( int& width, int& height )
{
	int screenWide, screenTall;
	GetScreenSize( screenWide, screenTall );
	width = _proportionalBaseWidth < screenWide ? _proportionalBaseWidth : screenWide;
	height = _proportionalBaseHeight < screenTall ? _proportionalBaseHeight : screenTall;
}

void BaseUISurface::GetHDProportionalBase( int& width, int& height )
{
	int screenWide, screenTall;
	GetScreenSize( screenWide, screenTall );
	width = _proportionalBaseWidth_HD < screenWide ? _proportionalBaseWidth_HD : screenWide;
	height = _proportionalBaseHeight_HD < screenTall ? _proportionalBaseHeight_HD : screenTall;
}

void BaseUISurface::RunFrame()
{
	if ( m_pChromeController )
		m_pChromeController->RunFrame();
}

void BaseUISurface::RestrictPaintToSinglePanel( vgui2::VPANEL panel )
{
	_restrictedPanel = panel;
	vgui2::input()->SetAppModalSurface( panel );
}

void BaseUISurface::SetTopLevelFocus( vgui2::VPANEL panel )
{
	while ( panel )
	{
		if ( vgui2::ipanel()->IsPopup( panel ) )
		{
			BringToFront( panel );
			return;
		}
		panel = vgui2::ipanel()->GetParent( panel );
	}
}

void BaseUISurface::AddPanel( vgui2::VPANEL panel )
{
	if ( vgui2::ipanel()->IsPopup( panel ) )
		CreatePopup( panel, false, false, false, true, true );
}

void BaseUISurface::SolveTraverse( vgui2::VPANEL panel, bool forceApplySchemeSettings )
{
#if INTPTR_MAX > INT32_MAX
    if (!panel) {
        return;
    }
#endif
	InternalSchemeSettingsTraverse( panel, forceApplySchemeSettings );
	InternalThinkTraverse( panel );
	InternalSolveTraverse( panel );
}

void BaseUISurface::InternalSchemeSettingsTraverse( vgui2::VPANEL panel, bool forceApplySchemeSettings )
{
	for ( int i = 0; i < vgui2::ipanel()->GetChildCount( panel ); i++ )
	{
		vgui2::VPANEL child = vgui2::ipanel()->GetChild( panel, i );
		if ( forceApplySchemeSettings || vgui2::ipanel()->IsVisible( child ) )
			InternalSchemeSettingsTraverse( child, forceApplySchemeSettings );
	}
	vgui2::ipanel()->PerformApplySchemeSettings( panel );
}

void BaseUISurface::InternalThinkTraverse( vgui2::VPANEL panel )
{
	vgui2::ipanel()->Think( panel );
	for ( int i = 0; i < vgui2::ipanel()->GetChildCount( panel ); i++ )
	{
		vgui2::VPANEL child = vgui2::ipanel()->GetChild( panel, i );
		if ( vgui2::ipanel()->IsVisible( child ) )
			InternalThinkTraverse( child );
	}
}

void BaseUISurface::InternalSolveTraverse( vgui2::VPANEL panel )
{
	vgui2::ipanel()->Solve( panel );
	for ( int i = 0; i < vgui2::ipanel()->GetChildCount( panel ); i++ )
	{
		vgui2::VPANEL child = vgui2::ipanel()->GetChild( panel, i );
		if ( vgui2::ipanel()->IsVisible( child ) )
			InternalSolveTraverse( child );
	}
}

vgui2::VPANEL BaseUISurface::GetTopmostPopup()
{
	if ( staticPopupList.GetCount() > 0 )
		return staticPopupList[staticPopupList.GetCount() - 1];
	return 0;
}

int BaseUISurface::GetPopupCount()
{
	return staticPopupList.GetCount();
}

vgui2::VPANEL BaseUISurface::GetPopup( int index )
{
	return staticPopupList[index];
}

bool BaseUISurface::ShouldPaintChildPanel( vgui2::VPANEL panel )
{
	if ( _restrictedPanel && !vgui2::ipanel()->HasParent( panel, _restrictedPanel ) )
		return false;

	bool isPopup = vgui2::ipanel()->IsPopup( panel );
	if ( isPopup )
	{
		int index = staticPopupList.FindElement( panel );
		if ( index != -1 )
			vgui2::ipanel()->Render_SetPopupVisible( staticPopupList[index], true );
	}
	return !isPopup;
}

void BaseUISurface::ReleasePanel( vgui2::VPANEL panel )
{
	staticPopupList.RemoveElement( panel );
	if ( panel == _restrictedPanel )
		_restrictedPanel = 0;
}

void BaseUISurface::CreatePopup( vgui2::VPANEL panel, bool, bool, bool, bool mouseInput, bool keyboardInput )
{
	if ( !vgui2::ipanel()->GetParent( panel ) )
		vgui2::ipanel()->SetParent( panel, GetEmbeddedPanel() );

	vgui2::ipanel()->SetPopup( panel, true );
	if ( !staticPopupList.HasElement( panel ) )
		staticPopupList.AddElement( panel );
	vgui2::ipanel()->SetKeyBoardInputEnabled( panel, keyboardInput );
	vgui2::ipanel()->SetMouseInputEnabled( panel, mouseInput );
}

void BaseUISurface::BringToFront( vgui2::VPANEL panel )
{
	vgui2::ipanel()->MoveToFront( panel );
	if ( vgui2::ipanel()->IsPopup( panel ) )
		staticPopupList.MoveElementToEnd( panel );
}

void BaseUISurface::MovePopupToFront( vgui2::VPANEL panel )
{
	staticPopupList.MoveElementToEnd( panel );
}

void BaseUISurface::MovePopupToBack( vgui2::VPANEL panel )
{
	staticPopupList.RemoveElement( panel );
	staticPopupList.InsertElementAt( panel, 0 );
}

void BaseUISurface::PaintTraverse( vgui2::VPANEL panel )
{
	if ( !vgui2::ipanel()->IsVisible( panel ) )
		return;

	if ( panel != GetEmbeddedPanel() )
	{
		vgui2::ipanel()->PaintTraverse( panel, true, true );
		return;
	}

	if ( _restrictedPanel )
		panel = _restrictedPanel;

	for ( int i = 0; i < staticPopupList.GetCount(); i++ )
		vgui2::ipanel()->Render_SetPopupVisible( staticPopupList[i], false );

	vgui2::ipanel()->PaintTraverse( panel, true, true );

	for ( int i = 0; i < staticPopupList.GetCount(); i++ )
	{
		if ( vgui2::ipanel()->Render_GetPopupVisible( staticPopupList[i] ) )
			vgui2::ipanel()->PaintTraverse( staticPopupList[i], true, true );
	}
}

void BaseUISurface::PushMakeCurrent( vgui2::VPANEL panel, bool useInsets )
{
	int insets[4] = {};
	int absExtents[4];
	int clipRect[4];
	int wide, tall;

	m_iCurrentTexture = 0;
	if ( useInsets )
		vgui2::ipanel()->GetInset( panel, insets[0], insets[1], insets[2], insets[3] );

	vgui2::ipanel()->GetAbsPos( panel, absExtents[0], absExtents[1] );
	vgui2::ipanel()->GetSize( panel, wide, tall );
	absExtents[2] = absExtents[0] + wide;
	absExtents[3] = absExtents[1] + tall;

	vgui2::ipanel()->GetClipRect( panel, clipRect[0], clipRect[1], clipRect[2], clipRect[3] );
	_engineSurface->pushMakeCurrent( insets, absExtents, clipRect, false );
}

void BaseUISurface::PopMakeCurrent( vgui2::VPANEL )
{
	_engineSurface->popMakeCurrent();
}

bool BaseUISurface::AddCustomFontFile(const char* filename) {
#if defined(__APPLE__)
    return cse::fonts::RegisterMacCustomFontFile(this, vgui2::filesystem(), filename);
#else
#if defined(_WIN32)
    char localPath[MAX_PATH];
#else
    constexpr int FontPathBytes = 4096;
    char localPath[FontPathBytes];
#endif
    const char* resolvedPath =
        vgui2::filesystem()->GetLocalPath(filename, localPath, static_cast<int>(sizeof(localPath)));
    if (!resolvedPath || !resolvedPath[0]) {
        return false;
    }

    // Shutdown unregisters the tracked paths, so record the path that was registered, once, and only on success.
    const CUtlSymbol fontPath(resolvedPath);
    for (int i = 0; i < m_CustomFontFileNames.Count(); i++) {
        if (m_CustomFontFileNames[i] == fontPath) {
            return true;
        }
    }

#if defined(_WIN32)
    const bool added = AddFontResourceExA(resolvedPath, FR_PRIVATE, NULL) > 0 || AddFontResourceA(resolvedPath) > 0;
#else
    const bool added = FcInit() == FcTrue && FcConfigAppFontAddFile(NULL, (const FcChar8*)resolvedPath) == FcTrue;
#endif
    if (added) {
        m_CustomFontFileNames.AddToTail(fontPath);
    }
    return added;
#endif
}

void BaseUISurface::DrawSetSubTextureRGBA( int texture, int x, int y, const unsigned char* rgba, int width, int height )
{
	_engineSurface->drawSetSubTextureRGBA( texture, x, y, rgba, width, height );
}

void BaseUISurface::DrawSetTextureRGBAWithAlphaChannel(
	int texture, const unsigned char* rgba, int width, int height, int hardwareFilter, bool )
{
	_engineSurface->drawSetTextureRGBA( texture, (const char*)rgba, width, height, hardwareFilter, 1 );
}

void BaseUISurface::SetLanguage(const char* language) {
    static_assert(sizeof(m_szLanguage) == cse::interface_language::LanguageBufferBytes,
        "Interface language limit must match the surface field");
    const std::string selected = cse::interface_language::Resolve(nullptr, language);
    if (std::strcmp(m_szLanguage, selected.c_str()) != 0) {
        g_FontTextureCache.ClearForLanguage();
    }
    std::memcpy(m_szLanguage, selected.c_str(), selected.size() + 1);
    FontManager().SetLanguage(selected.c_str());
}

void BaseUISurface::SetSupportsEsc( bool state )
{
	m_bSupportsEsc = state;
}

void BaseUISurface::CreateBrowser( vgui2::VPANEL, IHTMLResponses* responses, bool, const char* )
{
	if ( m_pChromeController )
		m_pChromeController->CreateBrowser( responses, false, "Valve Half-Life" );
}

void BaseUISurface::RemoveBrowser( vgui2::VPANEL, IHTMLResponses* responses )
{
	if ( m_pChromeController )
		m_pChromeController->RemoveBrowser( responses );
}

IHTMLChromeController* BaseUISurface::AccessChromeHTMLController()
{
	return m_pChromeController;
}

vgui2::HFont BaseUISurface::CreateFont()
{
	return FontManager().CreateFont();
}

bool BaseUISurface::AddGlyphSetToFont(
	vgui2::HFont font, const char* name, int tall, int weight, int blur, int scanlines, int flags, int, int )
{
#if defined(__APPLE__)
    // The schemes name the game's symbol font without listing it under CustomFontFiles, because Windows supplies
    // Marlett as a system font. Without it, menu check marks and submenu arrows draw as plain letters.
    if (name && strcasecmp(name, "Marlett") == 0) {
        AddCustomFontFile("resource/marlett.ttf");
    }
#endif
	return FontManager().AddGlyphSetToFont( font, name, tall, weight, blur, scanlines, flags );
}

int BaseUISurface::GetFontTall( vgui2::HFont font )
{
	return FontManager().GetFontTall( MeasuredFont( font ) );
}

void BaseUISurface::GetCharABCwide( vgui2::HFont font, int ch, int& a, int& b, int& c )
{
	FontManager().GetCharABCwide( MeasuredFont( font ), ch, a, b, c );
}

int BaseUISurface::GetCharacterWidth( vgui2::HFont font, int ch )
{
	return FontManager().GetCharacterWidth( MeasuredFont( font ), ch );
}

void BaseUISurface::GetTextSize( vgui2::HFont font, const wchar_t* text, int& width, int& height )
{
	FontManager().GetTextSize( MeasuredFont( font ), text, width, height );
}

int BaseUISurface::GetFontAscent( vgui2::HFont font, wchar_t ch )
{
	return FontManager().GetFontAscent( MeasuredFont( font ), ch );
}

int BaseUISurface::GetFontBlur( vgui2::HFont font )
{
	return FontManager().GetFontBlur( font );
}

bool BaseUISurface::IsAdditive( vgui2::HFont font )
{
	return FontManager().IsAdditive( font );
}

bool BaseUISurface::IsMinimized( VPANEL panel )
{
	return vgui2::ipanel()->Plat( panel ) == MINIMIZED_PLAT;
}

void BaseUISurface::SetMinimized( VPANEL panel, bool state )
{
	if ( state )
	{
		vgui2::ipanel()->SetPlat( panel, MINIMIZED_PLAT );
		vgui2::ipanel()->SetVisible( panel, false );
	}
	else
	{
		vgui2::ipanel()->SetPlat( panel, NULL );
	}
}

void BaseUISurface::SetForegroundWindow( VPANEL panel )
{
	BringToFront( panel );
}

void BaseUISurface::PaintHTMLWindow( IHTML* )
{
}

void BaseUISurface::DeleteHTMLWindow( IHTML* )
{
}

void BaseUISurface::SetAsTopMost( VPANEL, bool )
{
}

void BaseUISurface::SetPanelVisible( VPANEL, bool )
{
}

void BaseUISurface::FlashWindow( VPANEL, bool )
{
}

void BaseUISurface::SetTitle( VPANEL, const wchar_t* )
{
}

void BaseUISurface::SetAsToolBar( VPANEL, bool )
{
}

vgui2::VPANEL BaseUISurface::GetNotifyPanel()
{
	return 0;
}

bool BaseUISurface::RecreateContext( VPANEL )
{
	return true;
}

void BaseUISurface::SwapBuffers( VPANEL )
{
}

void BaseUISurface::Invalidate( VPANEL )
{
}

void BaseUISurface::SetModalPanel( VPANEL )
{
}

void BaseUISurface::PanelRequestFocus( VPANEL )
{
}

void BaseUISurface::SetNotifyIcon( VPANEL, HTexture, VPANEL, const char* )
{
}

void BaseUISurface::EnableMouseCapture( VPANEL, bool )
{
}

bool BaseUISurface::IsWithin( int, int )
{
	return true;
}

vgui2::IHTML* BaseUISurface::CreateHTMLWindow( IHTMLEvents*, VPANEL )
{
	return NULL;
}

void BaseUISurface::DrawPrintText( const wchar_t* text, int length )
{
	if ( !text )
		return;

	for ( int i = 0; i < length; i++ )
		DrawUnicodeChar( text[i] );
}

vgui2::KeyCode GetVGUI2KeyCodeForBind( const char* binding )
{
	const char* keyName = Key_NameForBinding( binding );
	if ( !keyName )
		return vgui2::KEY_NONE;

	char buf[256];
	strcpy( buf, keyName );
#if defined( _WIN32 )
	_strupr( buf );
#endif

	SDL_Keycode keyCode = GetSDLKeycodeFromEngineKey( Key_StringToKeynum( buf ) );
	if ( keyCode > 0 )
		return KeyCode_VirtualKeyToVGUI( keyCode );
	return vgui2::KEY_NONE;
}

void BaseUISurface::DrawUnicodeChar( wchar_t ch )
{
	if ( !m_hCurrentFont )
		return;

	int x, y;
	DrawGetTextPos( x, y );

	int tall = GetFontTall( m_hCurrentFont );
	int a, b, c;
	GetCharABCwide( m_hCurrentFont, ch, a, b, c );

	bool underlined = FontManager().GetFontUnderlined( m_hCurrentFont );
	const bool drewMagnified = DrawMagnifiedHudChar( ch, x, y, false );
	x += a;
	int wide = b;
	if ( underlined )
	{
		wide = c + a + b;
		x -= a;
	}

	if ( !drewMagnified )
	{
		int texture = 0;
		float texCoords[4];
		if ( !g_FontTextureCache.GetTextureForChar( m_hCurrentFont, ch, &texture, texCoords ) )
		{
			return;
		}
		if ( texture != -1 )
		{
			DrawSetTexture( texture );
		}

		DrawPrintChar( x, y, wide, tall, texCoords[0], texCoords[1], texCoords[2], texCoords[3] );
	}
	x += wide;
	if ( !underlined )
		x += c;
	DrawSetTextPos( x, y );
}

void BaseUISurface::DrawUnicodeCharAdd( wchar_t ch )
{
	if ( !m_hCurrentFont )
		return;

	int x, y;
	DrawGetTextPos( x, y );

	int tall = GetFontTall( m_hCurrentFont );
	int a, b, c;
	GetCharABCwide( m_hCurrentFont, ch, a, b, c );
	const bool drewMagnified = DrawMagnifiedHudChar( ch, x, y, true );
	x += a;

	if ( !drewMagnified )
	{
		int texture = 0;
		float texCoords[4];
		if ( !g_FontTextureCache.GetTextureForChar( m_hCurrentFont, ch, &texture, texCoords ) )
		{
			return;
		}
		if ( texture != -1 )
		{
			DrawSetTexture( texture );
		}

		_engineSurface->drawPrintCharAdd( x, y, b, tall, texCoords[0], texCoords[1], texCoords[2], texCoords[3] );
	}
	DrawSetTextPos( b + c + x, y );
}

vgui2::HFont BaseUISurface::MeasuredFont(vgui2::HFont font) {
#if defined(CSE_DEDICATED_ENGINE)
    return font;
#else
    // HUD text on a magnified canvas keeps the size it has on the screen: it is measured in canvas units by the
    // font's canvas font, and DrawMagnifiedHudChar draws its glyphs from the font itself.
    const int scale = cse::hudscale::CanvasScale();
    if (scale <= 1) {
        return font;
    }
    const vgui2::HFont canvasFont = FontManager().GetCanvasFont(font, scale);
    return canvasFont != 0 ? canvasFont : font;
#endif
}

#if !defined(CSE_DEDICATED_ENGINE)
namespace {
// Where the last magnified glyph left the pen, in canvas units and in screen pixels. A glyph that starts where
// the last one ended continues from the screen position, so a string keeps the font's own spacing, which canvas
// units can only round.
struct MagnifiedPen {
    vgui2::HFont font = 0;
    int scale = 0;
    int canvasX = 0;
    int canvasY = 0;
    int screenX = 0;
};

MagnifiedPen magnifiedPen;
}
#endif

bool BaseUISurface::DrawMagnifiedHudChar(wchar_t ch, int penX, int penY, bool additive) {
#if defined(CSE_DEDICATED_ENGINE)
    static_cast<void>(ch);
    static_cast<void>(penX);
    static_cast<void>(penY);
    static_cast<void>(additive);
    return false;
#else
    // The caller lays the glyph out in canvas units with the canvas font's metrics. The glyph itself comes from
    // the font at its own size, placed in screen pixels, so HUD text matches the same font in menus.
    const int scale = cse::hudscale::CanvasScale();
    if (scale <= 1) {
        return false;
    }
    CFontManager& fonts = FontManager();
    const vgui2::HFont font = fonts.CanvasSource(m_hCurrentFont);
    CLinuxFont* face = fonts.GetFontForChar(font, ch);
    int texture = 0;
    float texCoords[4];
    if (!face || !g_FontTextureCache.GetTextureForChar(font, ch, &texture, texCoords)) {
        return false;
    }

    // A continued string stays within one canvas unit of its layout, so its end, which the caller placed by
    // canvas widths, cannot run into what follows. Within that, letters keep the font's spacing.
    const int layoutPen = penX * scale;
    const bool continues = magnifiedPen.font == font && magnifiedPen.scale == scale &&
        magnifiedPen.canvasX == penX && magnifiedPen.canvasY == penY;
    const int maximumDrift = scale - 1;
    // Parenthesized, as the engine defines min, max and clamp macros.
    const int screenPen = continues ?
        (std::min)((std::max)(magnifiedPen.screenX, layoutPen - maximumDrift), layoutPen + maximumDrift) : layoutPen;
    // The glyph cache stores the face's cell: the glyph's ink, or its whole advance for an underlined face. The
    // widths come through the font manager, as Windows.h here renames CLinuxFont::GetCharABCWidths.
    int a = 0;
    int b = 0;
    int c = 0;
    fonts.GetCharABCwide(font, ch, a, b, c);
    int x = screenPen + a;
    int wide = b;
    if (face->GetUnderlined()) {
        x = screenPen;
        wide = a + b + c;
    }
    if (texture != -1) {
        DrawSetTexture(texture);
    }
    // BaseUI initializes this adapter with the engine's EngineSurface007 factory instance.
    static_cast<EngineSurface*>(_engineSurface)->drawPrintCharScreenPixels(x, penY * scale, wide, face->GetHeight(),
        texCoords[0], texCoords[1], texCoords[2], texCoords[3], scale, additive);

    int canvasA = 0;
    int canvasB = 0;
    int canvasC = 0;
    fonts.GetCharABCwide(fonts.GetCanvasFont(font, scale), ch, canvasA, canvasB, canvasC);
    magnifiedPen = {font, scale, penX + canvasA + canvasB + canvasC, penY, screenPen + a + b + c};
    return true;
#endif
}

bool BaseUISurface::setFullscreenMode( int, int, int )
{
	m_bFullScreen = true;
	return false;
}

void BaseUISurface::setWindowedMode()
{
	m_bFullScreen = false;
}

bool BaseUISurface::HasFocus()
{
	return true;
}

void BaseUISurface::SetAsTopMost( bool )
{
}

void BaseUISurface::SetAsToolBar( bool )
{
}

void BaseUISurface::EnableMouseCapture( bool )
{
}

void BaseUISurface::ApplyChanges()
{
}

void BaseUISurface::DrawPrintChar( int x, int y, int wide, int tall, float s0, float t0, float s1, float t1 )
{
	_engineSurface->drawPrintChar( x, y, wide, tall, s0, t0, s1, t1 );
}

void BaseUISurface::SetNotifyIcon( vgui2::Image*, VPANEL, const char* )
{
}

bool BaseUISurface::SetWatchForComputerUse( bool )
{
	return false;
}

double BaseUISurface::GetTimeSinceLastUse()
{
	return 0.0;
}
