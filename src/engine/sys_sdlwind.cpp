#include "render/backend.h"
#if !defined(CSE_DEDICATED_ENGINE)
#include "../common/renderer_choice.h"
#include "automation/Automation.h"
#include "cse_feature_drawing.h"
#include "registry.h"
#include "screen.h"
#include "glquake.h"
#endif
#include "../public/radar_engine_api.h"
#if defined(__APPLE__)
#include "VGui1NativeRuntime.h"
#endif
#include "../common/sdl3_input.h"
#include "headless.h"
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
#include "../common/sdl3_native_mouse_bridge.h"
#endif
#include "../common/sdl3_keyboard.h"
#if INTPTR_MAX > INT32_MAX
#include "native_mouse_window.h"
#endif

namespace {
cse::FractionalMotion s_wheelMotion;
}

#if defined( CSE_DEDICATED_ENGINE )

#include "sys_sdlwind.h"

#include "common.h"
#include "filesystem.h"
#include "host.h"
#include "keys.h"
#include "cmd.h"
#include "conprint.h"
#include "cvar.h"
#include "model.h"
#include "iengine.h"
#include "ivideomode.h"
#include "cd.h"
#include "server.h"
#include "sys.h"
#include "vgui_intwrap2.h"
#include "vgui_int.h"
#include "webm_video.h"
#include "vgui2/BaseUISurface.h"
#include "cdll_int.h"
#include "client.h"
#include "../common/dll_state.h"

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#define HALFLIFE_APPID			70
#define GAME_ICON_BUFFER_BYTES	( 256 * 256 * 4 )

extern char g_szfullClientName[];
extern cvar_t cl_mousegrab;
extern cvar_t cl_skipvid;
extern cvar_t m_rawinput;
extern bool s_bCursorVisible;

#if defined( _WIN32 )
extern int g_bIsCZeroRitual;
extern int g_bIsHL1;
#endif
qboolean bPausedByCareer;
unsigned mouseCode;

bool BIsValveGame();

CGame g_Game;
IGame* game = &g_Game;

CGame::~CGame()
{
}

#ifdef _MSC_VER
#pragma warning( suppress: 26495 )
#endif
CGame::CGame() {
    m_y = 0;
    m_x = 0;
    m_height = 0;
    m_width = 0;
    m_bActiveApp = true;
    m_bMultiplayer = false;
    m_bExpectSyntheticMouseMotion = false;
    m_nMouseTargetX = 0;
    m_nMouseTargetY = 0;
    m_nWarpDelta = 0;
    m_bCursorVisible = true;
    m_bLegacyRender = false;
    m_hSDLWindow = nullptr;
    m_hSDLRenderer = nullptr;
    m_hSDLGLContext = nullptr;
    m_bCreatedRenderer = false;
}

bool CGame::Init( void* )
{
	return true;
}

CseGameWindowHandle CGame::GetMainWindow() {
    return reinterpret_cast<CseGameWindowHandle>(m_hSDLWindow);
}

CseGameWindowHandle* CGame::GetMainWindowAddress() {
    return reinterpret_cast<CseGameWindowHandle*>(&m_hSDLWindow);
}

void CGame::SetWindowXY( int x, int y )
{
	m_x = x;
	m_y = y;
}

void CGame::GetWindowRect( int* x, int* y, int* w, int* h )
{
	if ( x )
		*x = m_x;
	if ( y )
		*y = m_y;
	if ( w )
		*w = m_width;
	if ( h )
		*h = m_height;
}

bool CGame::IsActiveApp()
{
	return m_bActiveApp;
}

bool CGame::IsMultiplayer()
{
	return m_bMultiplayer;
}

bool CGame::Shutdown() {
    if (videomode) {
        videomode->ReleaseVideo();
    }
    if (!m_hSDLWindow) {
        return true;
    }

#if defined(__APPLE__)
    if (cse_vgui1_native::RendererWillDestroy() != cse_vgui1_native::Result::Ready) {
        std::fputs("Native VGUI1 renderer retirement pending; retaining device\n", stderr);
        return false;
    }
#endif
#if INTPTR_MAX > INT32_MAX
    if (!cse::NativeMouseWindowState().Invalidate(m_hSDLWindow)) {
        std::fputs("Native input policy retirement pending; retaining window\n", stderr);
        return false;
    }
#endif
    if (m_hSDLRenderer && m_bCreatedRenderer) {
        SDL_DestroyRenderer(m_hSDLRenderer);
    }
    if (m_hSDLGLContext) {
#if !defined(CSE_DEDICATED_ENGINE)
        cse::radar::AdvanceGraphicsGeneration();
#endif
        SDL_GL_DestroyContext(m_hSDLGLContext);
        m_hSDLGLContext = nullptr;
    }
    SDL_Window *window = m_hSDLWindow;
    m_hSDLRenderer = NULL;
    SDL_DestroyWindow(window);
    m_hSDLWindow = NULL;
    SDL_Quit();
    return true;
}

void CGame::PlayAVIAndWait( const char* fileName )
{
	WebMPlayer player;
	player.PlayVideo( fileName, m_hSDLWindow );
}

void CGame::SetCursorVisible(bool bState) {
    m_bCursorVisible = bState;
    if (!bState && cl_mousegrab.value == 0.0f) {
        SDL_SetWindowMouseGrab(m_hSDLWindow, false);
    }
}

void CGame::SetWindowSize(int w, int h) {
    SDL_SetWindowSize(m_hSDLWindow, w, h);
    SDL_SyncWindow(m_hSDLWindow);
    UpdateWindowMetrics();
    ClearScreen();
}

void CGame::PlayStartupVideos()
{
	if ( cl_skipvid.value > 0.0f )
		return;

	Con_Printf( "Playing Startup Videos...\n" );
	char szTemp[512];
	_snprintf( szTemp, sizeof( szTemp ) - 1, "../%s/media/StartupVids.txt", com_gamedir );
	COM_FixSlashes( szTemp );

	int length = 0;
	char* pbuffer = (char*)COM_LoadFile( szTemp, 5, &length );
	if ( !pbuffer || length == 0 )
		return;

	SetCursorVisible( false );

	char szFileName[MAX_PATH];
	char* parse = pbuffer;
	while ( true )
	{
		parse = (char*)COM_Parse( parse );
		if ( Q_strlen( com_token ) <= 0 )
			break;
        if (FS_GetLocalPath(com_token, szFileName, sizeof(szFileName))) {
            PlayAVIAndWait(szFileName);
        } else {
            Con_Printf("Startup video not found: %s\n", com_token);
        }
	}

	free( pbuffer );
	SetCursorVisible( true );
}

qboolean BUsesSDLInput()
{
	static bool s_bUseRawInput;

	s_bUseRawInput = BIsValveGame();
	if ( Q_strstr( g_szfullClientName, "valve\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "cstrike\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "tfc\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "dod\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "gearbox\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "bshift\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "czeror\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "czero\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "opfor\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "dmc\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	if ( Q_strstr( g_szfullClientName, "ricochet\\cl_dlls\\client" ) )
		s_bUseRawInput = true;
	return s_bUseRawInput;
}

void GetWindowNameFromGameDir( char* output, int outputBufferSize )
{
	FileHandle_t file = FS_Open( "liblist.gam", "rt" );
	if ( !file )
		return;

	while ( !FS_EndOfFile( file ) )
	{
		char line[512];
		line[0] = 0;
		FS_ReadLine( line, sizeof( line ) - 1, file );
		line[sizeof( line ) - 1] = 0;
		if ( Q_strnicmp( line, "game", 4 ) != 0 )
			continue;

		char* openQuote = strchr( line, '\"' );
		if ( !openQuote )
			break;

		const char* nameStart = openQuote + 1;
		char* closeQuote = strchr( openQuote + 1, '\"' );
		if ( !closeQuote )
			break;

		const int nameLength = (int)( closeQuote - nameStart );
		if ( nameLength < outputBufferSize )
		{
			strncpy( output, nameStart, nameLength );
			output[nameLength] = 0;
		}
		break;
	}

	FS_Close( file );
}

void SDL_SetAttributes( bool tryNewCtx )
{
	SDL_GL_ResetAttributes();
	SDL_GL_SetAttribute( SDL_GL_DOUBLEBUFFER, 1 );
	SDL_GL_SetAttribute( SDL_GL_ACCELERATED_VISUAL, 1 );
	SDL_GL_SetAttribute( SDL_GL_DEPTH_SIZE, 24 );
	SDL_GL_SetAttribute( SDL_GL_RED_SIZE, 4 );
	SDL_GL_SetAttribute( SDL_GL_GREEN_SIZE, 4 );
	SDL_GL_SetAttribute( SDL_GL_BLUE_SIZE, 4 );
	SDL_GL_SetAttribute( SDL_GL_ALPHA_SIZE, 0 );

	if ( videomode->IsWindowedMode() )
	{
		SDL_GL_SetAttribute( SDL_GL_MULTISAMPLEBUFFERS, 1 );
		SDL_GL_SetAttribute( SDL_GL_MULTISAMPLESAMPLES, 4 );
	}

	if ( tryNewCtx )
	{
		SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 4 );
		SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 2 );
		SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY );
	}
}

bool CGame::CreateGameWindow() {
    if (!cse::ConfigureKeyboardMapping()) {
        Sys_Error("SDL keyboard configuration failed: %s", SDL_GetError());
    }
    s_wheelMotion.Reset();
    m_bLegacyRender = false;
    if (COM_CheckParm("-noontop")) {
        SDL_SetHint("SDL_ALLOW_TOPMOST", "0");
    }
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        Sys_Error("SDL initialization failed: %s", SDL_GetError());
    }
    SDL_SetAttributes(true);

    char gameWindowName[512];
    Q_strcpy(gameWindowName, "Half-Life");
    GetWindowNameFromGameDir(gameWindowName, sizeof(gameWindowName));

    const SDL_WindowFlags windowFlags =
        COM_CheckParm("-noborder") == 0 ? SDL_WINDOW_HIDDEN : SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS;
    m_hSDLWindow = SDL_CreateWindow(gameWindowName, 640, 480, windowFlags);
    if (!m_hSDLWindow) {
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
        SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 3);
        SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 3);
        SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 3);
        m_hSDLWindow = SDL_CreateWindow(gameWindowName, 640, 480, windowFlags);
        if (!m_hSDLWindow) {
            Sys_Error("Failed to create SDL Window");
        }
    }

#if INTPTR_MAX > INT32_MAX
    if (!cse::NativeMouseWindowState().Bind(m_hSDLWindow)) {
        Sys_Error("Native SDL mouse window initialization failed");
    }
#endif

    byte *buffer = (byte *)malloc(GAME_ICON_BUFFER_BYTES);
    int width = 0;
    int height = 0;
    if (LoadTGA("game.tga", buffer, GAME_ICON_BUFFER_BYTES, &width, &height)) {
        if (GetGameAppID() != HALFLIFE_APPID) {
            byte *rowScratch = (byte *)malloc(4 * width);
            for (int row = 0; row < height / 2; ++row) {
                memcpy(rowScratch, &buffer[4 * width * row], 4 * width);
                memcpy(&buffer[4 * width * row], &buffer[4 * width * (height - 1 - row)], 4 * width);
                memcpy(&buffer[4 * width * (height - 1 - row)], rowScratch, 4 * width);
            }
            free(rowScratch);
        }

        SDL_Surface *iconSurface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, buffer, 4 * width);
        if (iconSurface) {
            SDL_SetWindowIcon(m_hSDLWindow, iconSurface);
            SDL_DestroySurface(iconSurface);
        }
    }
    free(buffer);

    SDL_ShowWindow(m_hSDLWindow);
    SDL_StartTextInput(m_hSDLWindow);

    m_bCreatedRenderer = false;
    m_hSDLRenderer = SDL_GetRenderer(m_hSDLWindow);
    if (!m_hSDLRenderer) {
        m_hSDLRenderer = SDL_CreateRenderer(m_hSDLWindow, nullptr);
        m_bCreatedRenderer = true;
    }
#if defined(__APPLE__)
    if (!m_hSDLRenderer || cse_vgui1_native::RendererCreated() != cse_vgui1_native::Result::Ready) {
        Sys_Error("Native VGUI1 renderer generation could not be established");
        return false;
    }
#endif
    ClearScreen();

    m_nMouseTargetX = 320;
    m_nMouseTargetY = 240;
    m_nWarpDelta = 213;
    return true;
}

void CGame::SetActiveApp( bool active )
{
	m_bActiveApp = active;
}

void CGame::ClearScreen()
{
	if ( m_hSDLRenderer )
	{
		SDL_SetRenderDrawColor( m_hSDLRenderer, 0, 0, 0, 0 );
		SDL_RenderClear( m_hSDLRenderer );
		SDL_RenderPresent( m_hSDLRenderer );
	}
}

void CGame::AppActivate( bool fActive )
{
	if ( fActive )
	{
		fprintf( stderr, "AppActive: active\n" );
		if ( host_initialized )
		{
			ClearIOStates();
#if defined(__APPLE__)
            CDAudio_AppFocusChanged(true);
#elif defined( _WIN32 )
			cdaudio->Resume();
#else
			cdaudio->MP3_Resume_Audio();
#endif
			if ( videomode->GetInitialized() )
			{
				if ( !VGuiWrap2_IsGameUIVisible() )
					ClientDLL_ActivateMouse();
				g_BaseUISurface.CalculateMouseVisible();
				int dx = 0;
				int dy = 0;
				g_BaseUISurface.GetMouseDelta( &dx, &dy );
			}
			if ( VGuiWrap2_IsInCareerMatch() && bPausedByCareer )
			{
				Cmd_ExecuteString( "unpause", src_command );
				bPausedByCareer = false;
			}
		}
	}
	else
	{
        s_wheelMotion.Reset();
		fprintf( stderr, "AppActive: not active\n" );
		if ( host_initialized )
		{
			if ( videomode->GetInitialized() && !VGuiWrap2_IsGameUIVisible() )
				ClientDLL_DeactivateMouse();
#if defined(__APPLE__)
            CDAudio_AppFocusChanged(false);
#else
			cdaudio->Pause();
#endif
			if ( VGuiWrap2_IsInCareerMatch() && !cl.paused )
			{
				Cmd_ExecuteString( "setpause", src_command );
				bPausedByCareer = true;
			}
		}
	}
	m_bActiveApp = fActive;
}

void CGame::SleepUntilInput(int time) {
    SDL_Event ev;
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
    const auto nextEvent = [&](bool wait) {
        cse::RefreshNativeMouseCapture();
        if (!cse::RefreshNativeGameplayShortcuts()) {
            // Peep retrieves queued lifecycle/quit without native dispatch while
            // keyboard policy retirement is still unresolved.
            return SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0;
        }
        return wait ? SDL_WaitEventTimeout(&ev, time) : SDL_PollEvent(&ev);
    };
    if (cse::RefreshNativeGameplayShortcuts()) {
        SDL_PumpEvents();
    }
    cse::RefreshNativeMouseCapture();
    cse::NativeMouseWindowState().RefreshCursorPolicy();
    if (!nextEvent(true)) {
        return;
    }
#else
    SDL_PumpEvents();
    if (!SDL_WaitEventTimeout(&ev, time)) {
        return;
    }
#endif

    do {
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
        cse::RefreshNativeMouseCapture();
        if (!cse::NativeMouseWindowState().CaptureAllowed()) {
            m_bExpectSyntheticMouseMotion = false;
        }
        if (!cse::NativeMouseWindowState().InputAllowed(ev)) {
            continue;
        }
#endif
        if (ev.type == SDL_EVENT_TEXT_INPUT) {
            if (key_dest == key_message) {
                const int copyLength =
                    static_cast<int>(cse::Utf8PrefixBytes(ev.text.text, KEY_CHAT_BUFFER_BYTES - 1 - chat_bufferlen));
                memcpy(&chat_buffer[chat_bufferlen], ev.text.text, copyLength);
                chat_bufferlen += copyLength;
                chat_buffer[chat_bufferlen] = 0;
            }
        } else if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP || ev.type == SDL_EVENT_QUIT ||
                   cse::IsWindowLifecycleEvent(ev.type)) {
            if (cse::IsWindowLifecycleEvent(ev.type)) {
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
                cse::NativeMouseWindowState().InvalidateInteraction();
#endif
                switch (ev.type) {
                case SDL_EVENT_WINDOW_RESTORED:
                case SDL_EVENT_WINDOW_SHOWN:
                case SDL_EVENT_WINDOW_FOCUS_GAINED:
                    g_Game.AppActivate(true);
                    break;
                case SDL_EVENT_WINDOW_MINIMIZED:
                case SDL_EVENT_WINDOW_HIDDEN:
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    g_Game.AppActivate(false);
                    break;
                case SDL_EVENT_WINDOW_MOVED:
                    if (videomode->IsWindowedMode()) {
                        game->SetWindowXY(ev.window.data1, ev.window.data2);
                        videomode->UpdateWindowPosition();
                    }
                    break;
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    UpdateWindowMetrics();
                    videomode->UpdateWindowPosition();
                    break;
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    if (eng->GetState() == DLL_ACTIVE) {
                        eng->SetQuitting(1);
                    }
                    return;
                default:
                    break;
                }
            } else if (ev.type == SDL_EVENT_QUIT) {
                if (ev.type == SDL_EVENT_QUIT && eng->GetState() == DLL_ACTIVE) {
                    eng->SetQuitting(1);
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) {
                int key = 0;
                int scancode = ev.key.scancode;
                if (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_RGUI) {
                    switch (scancode) {
                    case SDL_SCANCODE_TAB:
                        key = K_TAB;
                        break;
                    case SDL_SCANCODE_RETURN:
                        key = K_ENTER;
                        break;
                    case SDL_SCANCODE_ESCAPE:
                        key = K_ESCAPE;
                        break;
                    case SDL_SCANCODE_SPACE:
                        key = K_SPACE;
                        break;
                    case SDL_SCANCODE_APOSTROPHE:
                        key = '\'';
                        break;
                    case SDL_SCANCODE_COMMA:
                        key = ',';
                        break;
                    case SDL_SCANCODE_MINUS:
                        key = '-';
                        break;
                    case SDL_SCANCODE_PERIOD:
                        key = '.';
                        break;
                    case SDL_SCANCODE_SLASH:
                        key = '/';
                        break;
                    case SDL_SCANCODE_0:
                        key = '0';
                        break;
                    case SDL_SCANCODE_1:
                        key = '1';
                        break;
                    case SDL_SCANCODE_2:
                        key = '2';
                        break;
                    case SDL_SCANCODE_3:
                        key = '3';
                        break;
                    case SDL_SCANCODE_4:
                        key = '4';
                        break;
                    case SDL_SCANCODE_5:
                        key = '5';
                        break;
                    case SDL_SCANCODE_6:
                        key = '6';
                        break;
                    case SDL_SCANCODE_7:
                        key = '7';
                        break;
                    case SDL_SCANCODE_8:
                        key = '8';
                        break;
                    case SDL_SCANCODE_9:
                        key = '9';
                        break;
                    case SDL_SCANCODE_SEMICOLON:
                        key = ';';
                        break;
                    case SDL_SCANCODE_EQUALS:
                        key = '=';
                        break;
                    case SDL_SCANCODE_LEFTBRACKET:
                        key = '[';
                        break;
                    case SDL_SCANCODE_BACKSLASH:
                        key = '\\';
                        break;
                    case SDL_SCANCODE_RIGHTBRACKET:
                        key = ']';
                        break;
                    case SDL_SCANCODE_GRAVE:
                        key = '`';
                        break;
                    case SDL_SCANCODE_A:
                        key = 'a';
                        break;
                    case SDL_SCANCODE_B:
                        key = 'b';
                        break;
                    case SDL_SCANCODE_C:
                        key = 'c';
                        break;
                    case SDL_SCANCODE_D:
                        key = 'd';
                        break;
                    case SDL_SCANCODE_E:
                        key = 'e';
                        break;
                    case SDL_SCANCODE_F:
                        key = 'f';
                        break;
                    case SDL_SCANCODE_G:
                        key = 'g';
                        break;
                    case SDL_SCANCODE_H:
                        key = 'h';
                        break;
                    case SDL_SCANCODE_I:
                        key = 'i';
                        break;
                    case SDL_SCANCODE_J:
                        key = 'j';
                        break;
                    case SDL_SCANCODE_K:
                        key = 'k';
                        break;
                    case SDL_SCANCODE_L:
                        key = 'l';
                        break;
                    case SDL_SCANCODE_M:
                        key = 'm';
                        break;
                    case SDL_SCANCODE_N:
                        key = 'n';
                        break;
                    case SDL_SCANCODE_O:
                        key = 'o';
                        break;
                    case SDL_SCANCODE_P:
                        key = 'p';
                        break;
                    case SDL_SCANCODE_Q:
                        key = 'q';
                        break;
                    case SDL_SCANCODE_R:
                        key = 'r';
                        break;
                    case SDL_SCANCODE_S:
                        key = 's';
                        break;
                    case SDL_SCANCODE_T:
                        key = 't';
                        break;
                    case SDL_SCANCODE_U:
                        key = 'u';
                        break;
                    case SDL_SCANCODE_V:
                        key = 'v';
                        break;
                    case SDL_SCANCODE_W:
                        key = 'w';
                        break;
                    case SDL_SCANCODE_X:
                        key = 'x';
                        break;
                    case SDL_SCANCODE_Y:
                        key = 'y';
                        break;
                    case SDL_SCANCODE_Z:
                        key = 'z';
                        break;
                    case SDL_SCANCODE_BACKSPACE:
                        key = K_BACKSPACE;
                        break;
                    case SDL_SCANCODE_UP:
                        key = K_UPARROW;
                        break;
                    case SDL_SCANCODE_DOWN:
                        key = K_DOWNARROW;
                        break;
                    case SDL_SCANCODE_LEFT:
                        key = K_LEFTARROW;
                        break;
                    case SDL_SCANCODE_RIGHT:
                        key = K_RIGHTARROW;
                        break;
                    case SDL_SCANCODE_LALT:
                    case SDL_SCANCODE_RALT:
                        key = K_ALT;
                        break;
                    case SDL_SCANCODE_LCTRL:
                    case SDL_SCANCODE_RCTRL:
                        key = K_CTRL;
                        break;
                    case SDL_SCANCODE_LSHIFT:
                    case SDL_SCANCODE_RSHIFT:
                        key = K_SHIFT;
                        break;
                    case SDL_SCANCODE_F1:
                        key = K_F1;
                        break;
                    case SDL_SCANCODE_F2:
                        key = K_F2;
                        break;
                    case SDL_SCANCODE_F3:
                        key = K_F3;
                        break;
                    case SDL_SCANCODE_F4:
                        key = K_F4;
                        break;
                    case SDL_SCANCODE_F5:
                        key = K_F5;
                        break;
                    case SDL_SCANCODE_F6:
                        key = K_F6;
                        break;
                    case SDL_SCANCODE_F7:
                        key = K_F7;
                        break;
                    case SDL_SCANCODE_F8:
                        key = K_F8;
                        break;
                    case SDL_SCANCODE_F9:
                        key = K_F9;
                        break;
                    case SDL_SCANCODE_F10:
                        key = K_F10;
                        break;
                    case SDL_SCANCODE_F11:
                        key = K_F11;
                        break;
                    case SDL_SCANCODE_F12:
                        key = K_F12;
                        break;
                    case SDL_SCANCODE_INSERT:
                        key = K_INS;
                        break;
                    case SDL_SCANCODE_DELETE:
                        key = K_DEL;
                        break;
                    case SDL_SCANCODE_PAGEDOWN:
                        key = K_PGDN;
                        break;
                    case SDL_SCANCODE_PAGEUP:
                        key = K_PGUP;
                        break;
                    case SDL_SCANCODE_HOME:
                        key = K_HOME;
                        break;
                    case SDL_SCANCODE_END:
                        key = K_END;
                        break;
                    case SDL_SCANCODE_KP_7:
                        key = K_KP_HOME;
                        break;
                    case SDL_SCANCODE_KP_8:
                        key = K_KP_UPARROW;
                        break;
                    case SDL_SCANCODE_KP_9:
                        key = K_KP_PGUP;
                        break;
                    case SDL_SCANCODE_KP_4:
                        key = K_KP_LEFTARROW;
                        break;
                    case SDL_SCANCODE_KP_5:
                        key = K_KP_5;
                        break;
                    case SDL_SCANCODE_KP_6:
                        key = K_KP_RIGHTARROW;
                        break;
                    case SDL_SCANCODE_KP_1:
                        key = K_KP_END;
                        break;
                    case SDL_SCANCODE_KP_2:
                        key = K_KP_DOWNARROW;
                        break;
                    case SDL_SCANCODE_KP_3:
                        key = K_KP_PGDN;
                        break;
                    case SDL_SCANCODE_KP_ENTER:
                        key = K_KP_ENTER;
                        break;
                    case SDL_SCANCODE_KP_0:
                        key = K_KP_INS;
                        break;
                    case SDL_SCANCODE_KP_PERIOD:
                    case SDL_SCANCODE_KP_DECIMAL:
                        key = K_KP_DEL;
                        break;
                    case SDL_SCANCODE_KP_DIVIDE:
                        key = K_KP_SLASH;
                        break;
                    case SDL_SCANCODE_KP_MINUS:
                        key = K_KP_MINUS;
                        break;
                    case SDL_SCANCODE_KP_PLUS:
                        key = K_KP_PLUS;
                        break;
                    case SDL_SCANCODE_CAPSLOCK:
                        key = K_CAPSLOCK;
                        break;
                    case SDL_SCANCODE_KP_MULTIPLY:
                        key = K_KP_MUL;
                        break;
                    case SDL_SCANCODE_LGUI:
                    case SDL_SCANCODE_RGUI:
                        key = K_WIN;
                        break;
                    case SDL_SCANCODE_PAUSE:
                        key = K_PAUSE;
                        break;
                    default:
                        break;
                    }
                }
                eng->TrapKey_Event(key, ev.type == SDL_EVENT_KEY_DOWN);
            }
        } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
            const int steps = cse::WheelSteps(s_wheelMotion, ev.wheel.y, ev.wheel.direction);
            const int pulse = cse::EngineWheelPulse(steps);
            const int wheelKey = pulse > 0 ? K_MWHEELUP : K_MWHEELDOWN;
            if (pulse != 0) {
                eng->TrapKey_Event(wheelKey, true);
                eng->TrapKey_Event(wheelKey, false);
            }
        } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            unsigned newMouseCode = mouseCode;
            const bool pressed = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            switch (ev.button.button) {
            case SDL_BUTTON_LEFT:
                newMouseCode = pressed ? (mouseCode | 1) : (mouseCode & ~1u);
                mouseCode = newMouseCode;
                break;
            case SDL_BUTTON_MIDDLE:
                newMouseCode = pressed ? (mouseCode | 4) : (mouseCode & ~4u);
                mouseCode = newMouseCode;
                break;
            case SDL_BUTTON_RIGHT:
                newMouseCode = pressed ? (mouseCode | 2) : (mouseCode & ~2u);
                mouseCode = newMouseCode;
                break;
            case 4:
            case 6:
            case 8:
                newMouseCode = pressed ? (mouseCode | 8) : (mouseCode & ~8u);
                mouseCode = newMouseCode;
                break;
            case 5:
            case 7:
            case 9:
                newMouseCode = pressed ? (mouseCode | 0x10) : (mouseCode & ~0x10u);
                mouseCode = newMouseCode;
                break;
            default:
                break;
            }
            eng->TrapMouse_Event(newMouseCode, pressed);
        } else if (ev.type == SDL_EVENT_MOUSE_MOTION
#if defined(_WIN32)
                   && m_rawinput.value == 0.0f && !g_bIsCStrike && !g_bIsCZero && !g_bIsTFC && !g_bIsHL1 &&
                   !g_bIsCZeroRitual
#else
                   && (cl_mousegrab.value == 0.0f || m_rawinput.value == 0.0f)
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
                   && cse::NativeMouseWindowState().CaptureAllowed()
                   && CseSdl_QueryMouseModeV1(CSE_SDL_MOUSE_MODE_CONTRACT_V1) == CseSdlMouseModeAbsolute
#endif
#endif
                   && m_bActiveApp && !g_BaseUISurface.IsCursorVisible() && !s_bCursorVisible && BUsesSDLInput()) {
            if (m_bExpectSyntheticMouseMotion && ev.motion.x == m_nMouseTargetX && ev.motion.y == m_nMouseTargetY) {
                m_bExpectSyntheticMouseMotion = false;
                continue;
            }

            if (!m_bCursorVisible) {
                const int warpDelta = m_nWarpDelta;
                if (ev.motion.x < m_nMouseTargetX - warpDelta || ev.motion.x > warpDelta + m_nMouseTargetX ||
                    ev.motion.y < m_nMouseTargetY - warpDelta || ev.motion.y > warpDelta + m_nMouseTargetY) {
                    ClientDLL_IN_Accumulate();
                    SDL_WarpMouseInWindow(m_hSDLWindow, static_cast<float>(m_nMouseTargetX),
                                          static_cast<float>(m_nMouseTargetY));
                    m_bExpectSyntheticMouseMotion = true;
                    // Pinned Cocoa excludes the synchronous warp from relative motion.
                    // A post-warp pump/drain discards physical input arriving during that pump.
#if !defined(__APPLE__) || INTPTR_MAX <= INT32_MAX
                    SDL_PumpEvents();
                    float deltaX = 0.0f;
                    float deltaY = 0.0f;
                    SDL_GetRelativeMouseState(&deltaX, &deltaY);
#endif
                }
            }
        }

        VGui_CallEngineSurfaceAppHandler(&ev, NULL);
    } while (
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
        nextEvent(false));
#else
        SDL_PollEvent(&ev));
#endif
}

bool CGame::OnlyLegacyRender() const
{
	return m_bLegacyRender;
}

#else

#include "sys_sdlwind.h"

#include "common.h"
#include "filesystem.h"
#include "host.h"
#include "keys.h"
#include "cmd.h"
#include "conprint.h"
#include "cvar.h"
#include "iengine.h"
#include "ivideomode.h"
#include "cd.h"
#include "server.h"
#include "sys.h"
#include "vgui_intwrap2.h"
#include "vgui_int.h"
#include "webm_video.h"
#include "vgui2/BaseUISurface.h"
#include "cdll_int.h"
#include "client.h"
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>

#include <cstring>
#include "gl_model.h"
#include <SDL3/SDL_opengl.h>

namespace
{
constexpr int kHalfLifeAppId = 70;
constexpr int kGameIconBufferBytes = 0x40000;
constexpr int kEngineActive = 1;

bool s_bUseSDLInputRaw;
}

extern char g_szfullClientName[];
extern cvar_t cl_mousegrab;
extern cvar_t cl_skipvid;
extern cvar_t m_rawinput;
extern const char* gl_renderer;
extern bool s_bCursorVisible;

#if defined( _WIN32 )
bool bPausedByCareer;
extern int g_bIsCZeroRitual;
extern int g_bIsHL1;
#else
qboolean bPausedByCareer;
#endif
unsigned mouseCode;

bool BIsValveGame();

CGame g_Game;
IGame* game = &g_Game;

static int EngineKeyForSDLScancode( int scancode )
{
	if ( scancode < SDL_SCANCODE_A || scancode > SDL_SCANCODE_RGUI )
		return 0;

	switch ( static_cast<SDL_Scancode>( scancode ) )
	{
	case SDL_SCANCODE_TAB:
		return K_TAB;
	case SDL_SCANCODE_RETURN:
		return K_ENTER;
	case SDL_SCANCODE_ESCAPE:
		return K_ESCAPE;
	case SDL_SCANCODE_SPACE:
		return K_SPACE;
	case SDL_SCANCODE_APOSTROPHE:
		return '\'';
	case SDL_SCANCODE_COMMA:
		return ',';
	case SDL_SCANCODE_MINUS:
		return '-';
	case SDL_SCANCODE_PERIOD:
		return '.';
	case SDL_SCANCODE_SLASH:
		return '/';
	case SDL_SCANCODE_0:
		return '0';
	case SDL_SCANCODE_1:
		return '1';
	case SDL_SCANCODE_2:
		return '2';
	case SDL_SCANCODE_3:
		return '3';
	case SDL_SCANCODE_4:
		return '4';
	case SDL_SCANCODE_5:
		return '5';
	case SDL_SCANCODE_6:
		return '6';
	case SDL_SCANCODE_7:
		return '7';
	case SDL_SCANCODE_8:
		return '8';
	case SDL_SCANCODE_9:
		return '9';
	case SDL_SCANCODE_SEMICOLON:
		return ';';
	case SDL_SCANCODE_EQUALS:
		return '=';
	case SDL_SCANCODE_LEFTBRACKET:
		return '[';
	case SDL_SCANCODE_BACKSLASH:
		return '\\';
	case SDL_SCANCODE_RIGHTBRACKET:
		return ']';
	case SDL_SCANCODE_GRAVE:
		return '`';
	case SDL_SCANCODE_A:
		return 'a';
	case SDL_SCANCODE_B:
		return 'b';
	case SDL_SCANCODE_C:
		return 'c';
	case SDL_SCANCODE_D:
		return 'd';
	case SDL_SCANCODE_E:
		return 'e';
	case SDL_SCANCODE_F:
		return 'f';
	case SDL_SCANCODE_G:
		return 'g';
	case SDL_SCANCODE_H:
		return 'h';
	case SDL_SCANCODE_I:
		return 'i';
	case SDL_SCANCODE_J:
		return 'j';
	case SDL_SCANCODE_K:
		return 'k';
	case SDL_SCANCODE_L:
		return 'l';
	case SDL_SCANCODE_M:
		return 'm';
	case SDL_SCANCODE_N:
		return 'n';
	case SDL_SCANCODE_O:
		return 'o';
	case SDL_SCANCODE_P:
		return 'p';
	case SDL_SCANCODE_Q:
		return 'q';
	case SDL_SCANCODE_R:
		return 'r';
	case SDL_SCANCODE_S:
		return 's';
	case SDL_SCANCODE_T:
		return 't';
	case SDL_SCANCODE_U:
		return 'u';
	case SDL_SCANCODE_V:
		return 'v';
	case SDL_SCANCODE_W:
		return 'w';
	case SDL_SCANCODE_X:
		return 'x';
	case SDL_SCANCODE_Y:
		return 'y';
	case SDL_SCANCODE_Z:
		return 'z';
	case SDL_SCANCODE_BACKSPACE:
		return K_BACKSPACE;
	case SDL_SCANCODE_UP:
		return K_UPARROW;
	case SDL_SCANCODE_DOWN:
		return K_DOWNARROW;
	case SDL_SCANCODE_LEFT:
		return K_LEFTARROW;
	case SDL_SCANCODE_RIGHT:
		return K_RIGHTARROW;
	case SDL_SCANCODE_LALT:
	case SDL_SCANCODE_RALT:
		return K_ALT;
	case SDL_SCANCODE_LCTRL:
	case SDL_SCANCODE_RCTRL:
		return K_CTRL;
	case SDL_SCANCODE_LSHIFT:
	case SDL_SCANCODE_RSHIFT:
		return K_SHIFT;
	case SDL_SCANCODE_F1:
		return K_F1;
	case SDL_SCANCODE_F2:
		return K_F2;
	case SDL_SCANCODE_F3:
		return K_F3;
	case SDL_SCANCODE_F4:
		return K_F4;
	case SDL_SCANCODE_F5:
		return K_F5;
	case SDL_SCANCODE_F6:
		return K_F6;
	case SDL_SCANCODE_F7:
		return K_F7;
	case SDL_SCANCODE_F8:
		return K_F8;
	case SDL_SCANCODE_F9:
		return K_F9;
	case SDL_SCANCODE_F10:
		return K_F10;
	case SDL_SCANCODE_F11:
		return K_F11;
	case SDL_SCANCODE_F12:
		return K_F12;
	case SDL_SCANCODE_INSERT:
		return K_INS;
	case SDL_SCANCODE_DELETE:
		return K_DEL;
	case SDL_SCANCODE_PAGEDOWN:
		return K_PGDN;
	case SDL_SCANCODE_PAGEUP:
		return K_PGUP;
	case SDL_SCANCODE_HOME:
		return K_HOME;
	case SDL_SCANCODE_END:
		return K_END;
	case SDL_SCANCODE_KP_7:
		return K_KP_HOME;
	case SDL_SCANCODE_KP_8:
		return K_KP_UPARROW;
	case SDL_SCANCODE_KP_9:
		return K_KP_PGUP;
	case SDL_SCANCODE_KP_4:
		return K_KP_LEFTARROW;
	case SDL_SCANCODE_KP_5:
		return K_KP_5;
	case SDL_SCANCODE_KP_6:
		return K_KP_RIGHTARROW;
	case SDL_SCANCODE_KP_1:
		return K_KP_END;
	case SDL_SCANCODE_KP_2:
		return K_KP_DOWNARROW;
	case SDL_SCANCODE_KP_3:
		return K_KP_PGDN;
	case SDL_SCANCODE_KP_ENTER:
		return K_KP_ENTER;
	case SDL_SCANCODE_KP_0:
		return K_KP_INS;
	case SDL_SCANCODE_KP_PERIOD:
	case SDL_SCANCODE_KP_DECIMAL:
		return K_KP_DEL;
	case SDL_SCANCODE_KP_DIVIDE:
		return K_KP_SLASH;
	case SDL_SCANCODE_KP_MINUS:
		return K_KP_MINUS;
	case SDL_SCANCODE_KP_PLUS:
		return K_KP_PLUS;
	case SDL_SCANCODE_CAPSLOCK:
		return K_CAPSLOCK;
	case SDL_SCANCODE_KP_MULTIPLY:
		return K_KP_MUL;
	case SDL_SCANCODE_LGUI:
	case SDL_SCANCODE_RGUI:
		return K_WIN;
	case SDL_SCANCODE_PAUSE:
		return K_PAUSE;
	default:
		return 0;
	}
}

static void MarkClientUsesSDLInput( const char* pathFragment )
{
	if ( Q_strstr( g_szfullClientName, pathFragment ) )
		s_bUseSDLInputRaw = true;
}

CGame::~CGame()
{
}

CGame::CGame()
{
	m_y = 0;
	m_x = 0;
	m_height = 0;
	m_width = 0;
	m_bActiveApp = true;
	m_bMultiplayer = false;
	m_bExpectSyntheticMouseMotion = false;
	m_nMouseTargetX = 0;
	m_nMouseTargetY = 0;
	m_nWarpDelta = 0;
	m_bCursorVisible = true;
	m_bLegacyRender = false;
	m_hSDLWindow = nullptr;
	m_hSDLRenderer = nullptr;
	m_bCreatedRenderer = false;
	m_hSDLGLContext = nullptr;
}

bool CGame::Init( void* pvInstance )
{
	( void )pvInstance;
	return true;
}

CseGameWindowHandle CGame::GetMainWindow() {
    return reinterpret_cast<CseGameWindowHandle>(m_hSDLWindow);
}

CseGameWindowHandle* CGame::GetMainWindowAddress() {
    return reinterpret_cast<CseGameWindowHandle*>(&m_hSDLWindow);
}

void CGame::SetWindowXY( int x, int y )
{
	m_x = x;
	m_y = y;
}

void CGame::GetWindowRect( int* x, int* y, int* w, int* h )
{
	if ( x )
		*x = m_x;
	if ( y )
		*y = m_y;
	if ( w )
		*w = m_width;
	if ( h )
		*h = m_height;
}

bool CGame::IsActiveApp()
{
	return m_bActiveApp != 0;
}

bool CGame::IsMultiplayer()
{
	return m_bMultiplayer != 0;
}

bool CGame::Shutdown() {
#if defined(__APPLE__)
    if (cse_vgui1_native::RendererWillDestroy() != cse_vgui1_native::Result::Ready) {
        std::fputs("Native VGUI1 renderer retirement pending; retaining device\n", stderr);
        return false;
    }
#endif
#if INTPTR_MAX > INT32_MAX
    if (!cse::NativeMouseWindowState().Invalidate(m_hSDLWindow)) {
        std::fputs("Native input policy retirement pending; retaining window\n", stderr);
        return false;
    }
#endif
    if (m_hSDLRenderer && m_bCreatedRenderer) {
        SDL_DestroyRenderer(m_hSDLRenderer);
    }
    if (cse::render::UsingGpu()) {
        cse::radar::AdvanceGraphicsGeneration();
        cse::render::ShutdownBackend();
    }
    if (m_hSDLGLContext) {
#if !defined(CSE_DEDICATED_ENGINE)
        cse::radar::AdvanceGraphicsGeneration();
#endif
        SDL_GL_DestroyContext(m_hSDLGLContext);
        m_hSDLGLContext = nullptr;
    }
    SDL_Window *window = m_hSDLWindow;
    m_hSDLRenderer = nullptr;
    SDL_DestroyWindow(window);
    m_hSDLWindow = nullptr;
    SDL_Quit();
    return true;
}

void CGame::PlayAVIAndWait( const char* fileName )
{
	WebMPlayer player;
	player.PlayVideo( fileName, m_hSDLWindow );
}

void CGame::SetCursorVisible(bool bState) {
    m_bCursorVisible = bState;
    if (!bState && cl_mousegrab.value == 0.0f) {
        SDL_SetWindowMouseGrab(m_hSDLWindow, false);
    }
}

void CGame::SetWindowSize(int w, int h) {
    SDL_SetWindowSize(m_hSDLWindow, w, h);
    SDL_SyncWindow(m_hSDLWindow);
    UpdateWindowMetrics();
    ClearScreen();
}

void CGame::PlayStartupVideos()
{
	if ( cl_skipvid.value > 0.0f )
		return;

	Con_Printf( "Playing Startup Videos...\n" );
	char szTemp[512];
	_snprintf( szTemp, sizeof( szTemp ) - 1, "../%s/media/StartupVids.txt", com_gamedir );
	COM_FixSlashes( szTemp );

	int length = 0;
	char* pbuffer = reinterpret_cast<char*>( COM_LoadFile( szTemp, 5, &length ) );
	if ( !pbuffer || length == 0 )
		return;

	SetCursorVisible( false );

	char szFileName[MAX_PATH];
	char* parse = pbuffer;
	while ( true )
	{
		parse = const_cast<char*>( COM_Parse( parse ) );
		if ( Q_strlen( com_token ) <= 0 )
			break;
        if (FS_GetLocalPath(com_token, szFileName, sizeof(szFileName))) {
            PlayAVIAndWait(szFileName);
        } else {
            Con_Printf("Startup video not found: %s\n", com_token);
        }
	}

	std::free( pbuffer );
	SetCursorVisible( true );
}

qboolean BUsesSDLInput()
{
	s_bUseSDLInputRaw = BIsValveGame();
#if defined( _WIN32 )
	MarkClientUsesSDLInput( "valve\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "cstrike\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "tfc\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "dod\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "gearbox\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "bshift\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "czeror\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "czero\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "opfor\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "dmc\\cl_dlls\\client" );
	MarkClientUsesSDLInput( "ricochet\\cl_dlls\\client" );
#else
	MarkClientUsesSDLInput( "valve/cl_dlls/client" );
	MarkClientUsesSDLInput( "cstrike/cl_dlls/client" );
	MarkClientUsesSDLInput( "tfc/cl_dlls/client" );
	MarkClientUsesSDLInput( "dod/cl_dlls/client" );
	MarkClientUsesSDLInput( "gearbox/cl_dlls/client" );
	MarkClientUsesSDLInput( "bshift/cl_dlls/client" );
	MarkClientUsesSDLInput( "czeror/cl_dlls/client" );
	MarkClientUsesSDLInput( "czero/cl_dlls/client" );
	MarkClientUsesSDLInput( "opfor/cl_dlls/client" );
	MarkClientUsesSDLInput( "dmc/cl_dlls/client" );
	MarkClientUsesSDLInput( "ricochet/cl_dlls/client" );
#endif
	return s_bUseSDLInputRaw ? 1 : 0;
}

void GetWindowNameFromGameDir( char* output, int outputBufferSize )
{
	FileHandle_t file = FS_Open( "liblist.gam", "rt" );
	if ( !file )
		return;

	while ( !FS_EndOfFile( file ) )
	{
		char line[512];
		line[0] = 0;
		FS_ReadLine( line, 511, file );
		line[511] = 0;
		if ( Q_strnicmp( line, "game", 4 ) != 0 )
			continue;

		char* openQuote = std::strchr( line, '\"' );
		if ( !openQuote )
			break;

		const char* nameStart = openQuote + 1;
		char* closeQuote = std::strchr( openQuote + 1, '\"' );
		if ( !closeQuote )
			break;

		const int nameLength = static_cast<int>( closeQuote - nameStart );
		if ( nameLength < outputBufferSize )
		{
			std::strncpy( output, nameStart, nameLength );
			output[nameLength] = 0;
		}
		break;
	}

	FS_Close( file );
}

void SDL_SetAttributes( bool tryNewCtx )
{
	SDL_GL_ResetAttributes();
	SDL_GL_SetAttribute( SDL_GL_DOUBLEBUFFER, 1 );
	SDL_GL_SetAttribute( SDL_GL_ACCELERATED_VISUAL, 1 );
	SDL_GL_SetAttribute( SDL_GL_DEPTH_SIZE, 24 );
	SDL_GL_SetAttribute( SDL_GL_RED_SIZE, 4 );
	SDL_GL_SetAttribute( SDL_GL_GREEN_SIZE, 4 );
	SDL_GL_SetAttribute( SDL_GL_BLUE_SIZE, 4 );
	SDL_GL_SetAttribute( SDL_GL_ALPHA_SIZE, 0 );

	if ( videomode->IsWindowedMode() )
	{
		SDL_GL_SetAttribute( SDL_GL_MULTISAMPLEBUFFERS, 1 );
		SDL_GL_SetAttribute( SDL_GL_MULTISAMPLESAMPLES, 4 );
	}

	if ( tryNewCtx )
	{
		SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 4 );
		SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 2 );
		SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY );
	}
}

// Stops a -headless start that nobody could control, or whose image could not be read.
static void RequireHeadlessStart(bool openGL) {
    const int parameter = COM_CheckParm("-automation");
    const bool automation = parameter > 0 && parameter + 1 < com_argc && com_argv[parameter + 1] &&
        com_argv[parameter + 1][0] != '-';
    const std::string problem = cse::headless::StartupProblem({cse::headless::Enabled(), automation, openGL});
    if (!problem.empty()) {
        // The launcher must not take a refused start for a crash.
        registry->WriteInt(cse::render::kVideoStartKey, 0);
        Sys_Error("%s", problem.c_str());
    }
}

namespace {
constexpr int kStartupWindowWidth = 640;
constexpr int kStartupWindowHeight = 480;

// A window with a started renderer. The GPU backend owns its own state, so only OpenGL has something to hold here.
struct GameWindow {
    SDL_Window* window = nullptr;
    SDL_GLContext context = nullptr;
    bool legacyRender = false;
};

cse::render::BackendCandidates SelectRenderers() {
    using namespace cse::render;
    if (COM_CheckParm("-d3d")) {
        AddStartupNote("-d3d is ignored: the renderer it selected has been removed.");
    }
    BackendRequest request;
    request.compiled = CompiledBackends();
    for (std::size_t index = 0; index < kBackendCount; ++index) {
        const auto backend = static_cast<Backend>(index);
        if (COM_CheckParm(BackendFlag(backend).c_str())) {
            request.flags |= BackendBit(backend);
        }
    }
    const std::string saved = registry->ReadString(kSavedRendererKey, "");
    request.saved = saved.c_str();
    return SelectBackend(request);
}

SDL_Window* CreateHiddenWindow(cse::render::Backend backend, const char* title, std::string& error) {
    const bool openGL = backend == cse::render::Backend::OpenGL;
    SDL_WindowFlags flags = SDL_WINDOW_HIDDEN;
    if (openGL) {
        SDL_SetAttributes(true);
        flags |= SDL_WINDOW_OPENGL;
    }
    if (COM_CheckParm("-noborder")) {
        flags |= SDL_WINDOW_BORDERLESS;
    }
    if (cse::headless::Enabled()) {
        // Watching a shown window must not take the keyboard focus from the person at the computer.
        flags |= SDL_WINDOW_NOT_FOCUSABLE;
    }
    SDL_Window* window = SDL_CreateWindow(title, kStartupWindowWidth, kStartupWindowHeight, flags);
    if (!window && openGL) {
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
        SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 3);
        SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 3);
        SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 3);
        window = SDL_CreateWindow(title, kStartupWindowWidth, kStartupWindowHeight, flags);
    }
    if (!window) {
        error = std::string("Failed to create SDL window: ") + SDL_GetError();
    }
    return window;
}

void SetGameWindowIcon(SDL_Window* window) {
    byte *buffer = static_cast<byte *>(std::malloc(kGameIconBufferBytes));
    int width = 0;
    int height = 0;
    if (LoadTGA(const_cast<char *>("game.tga"), buffer, kGameIconBufferBytes, &width, &height)) {
        if (GetGameAppID() != kHalfLifeAppId) {
            byte *rowScratch = static_cast<byte *>(std::malloc(4 * width));
            for (int row = 0; row < height / 2; ++row) {
                std::memcpy(rowScratch, &buffer[4 * width * row], 4 * width);
                std::memcpy(&buffer[4 * width * row], &buffer[4 * width * (height - 1 - row)], 4 * width);
                std::memcpy(&buffer[4 * width * (height - 1 - row)], rowScratch, 4 * width);
            }
            std::free(rowScratch);
        }

        SDL_Surface *iconSurface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, buffer, 4 * width);
        if (iconSurface) {
            SDL_SetWindowIcon(window, iconSurface);
            SDL_DestroySurface(iconSurface);
        }
    }
    std::free(buffer);
}

void ShowGameWindow(SDL_Window* window) {
    if (cse::headless::Enabled() && !cse::headless::Shown()) {
        return;
    }
    SDL_ShowWindow(window);
    SDL_StartTextInput(window);
}

// auto_window. Only a headless game keeps its window hidden, so no other game has something to show.
bool SetAutomationWindowShown(bool shown) {
    if (!cse::headless::Enabled()) {
        return false;
    }
    cse::headless::SetShown(reinterpret_cast<SDL_Window*>(game->GetMainWindow()), shown);
    return true;
}

int OpenGLSize(SDL_GLAttr attribute, const char* name) {
    int size = 0;
    if (!SDL_GL_GetAttribute(attribute, &size)) {
        Con_Printf("Failed to get GL %s size (%s)\n", name, SDL_GetError());
        return 0;
    }
    return size;
}

bool StartOpenGL(GameWindow& target, std::string& error) {
    constexpr int kUnusableColorBits = 2;
    constexpr int kUnusableDepthBits = 15;
    ShowGameWindow(target.window);
    cse::radar::AdvanceGraphicsGeneration();
    if (!cse::render::InitializeBackend(cse::render::Backend::OpenGL, target.window, error)) {
        return false;
    }
    target.context = SDL_GL_CreateContext(target.window);
    if (!target.context) {
        SDL_SetAttributes(false);
        target.legacyRender = true;
        cse::radar::AdvanceGraphicsGeneration();
        target.context = SDL_GL_CreateContext(target.window);
    }
    if (!target.context) {
        error = std::string("Failed to create SDL Window: ") + SDL_GetError();
        return false;
    }

    const int red = OpenGLSize(SDL_GL_RED_SIZE, "RED");
    const int green = OpenGLSize(SDL_GL_GREEN_SIZE, "GREEN");
    const int blue = OpenGLSize(SDL_GL_BLUE_SIZE, "BLUE");
    const int alpha = OpenGLSize(SDL_GL_ALPHA_SIZE, "ALPHA");
    const int depth = OpenGLSize(SDL_GL_DEPTH_SIZE, "DEPTH");
    Con_Printf("GL_SIZES:  r:%d g:%d b:%d a:%d depth:%d\n", red, green, blue, alpha, depth);
    if (red <= kUnusableColorBits || green <= kUnusableColorBits || blue <= kUnusableColorBits ||
        depth <= kUnusableDepthBits || (gl_renderer && Q_strstr(gl_renderer, "GDI Generic"))) {
        error = "Failed to create SDL Window, unsupported video mode. A 16-bit color depth desktop is required and a"
            " supported GL driver.\n";
        return false;
    }
    return true;
}

#if defined(_WIN32)
// The embedded browser stages its own Vulkan loader beside the game, where the default search finds it first. That
// loader does not know the installed graphics drivers.
void PreferSystemVulkanLoader() {
    if (SDL_GetHint(SDL_HINT_VULKAN_LIBRARY)) {
        return;
    }
    char directory[MAX_PATH]{};
    const UINT length = GetSystemDirectoryA(directory, static_cast<UINT>(sizeof(directory)));
    if (length == 0 || length >= sizeof(directory)) {
        return;
    }
    const std::string loader = std::string(directory) + "\\vulkan-1.dll";
    if (GetFileAttributesA(loader.c_str()) != INVALID_FILE_ATTRIBUTES) {
        SDL_SetHint(SDL_HINT_VULKAN_LIBRARY, loader.c_str());
    }
}
#endif

bool StartGpuRenderer(GameWindow& target, cse::render::Backend backend, bool allowSoftware, std::string& error) {
#if defined(_WIN32)
    if (backend == cse::render::Backend::Vulkan) {
        PreferSystemVulkanLoader();
    }
#endif
#if defined(__APPLE__)
    // Cocoa supplies images only to a window that is on screen.
    ShowGameWindow(target.window);
#endif
    target.legacyRender = true;
    cse::radar::AdvanceGraphicsGeneration();
    const unsigned samples = COM_CheckParm("-nomsaa") ? cse::render::kSingleSceneSample :
        cse::render::kDefaultSceneSamples;
    const bool threaded = !COM_CheckParm("-norenderthread");
    if (!cse::render::InitializeBackend(backend, target.window, error, samples, allowSoftware, threaded)) {
        return false;
    }
#if !defined(__APPLE__)
    // Shown only now, so a renderer without a usable device does not flash a window.
    ShowGameWindow(target.window);
#endif
    if (!cse::render::ProbeBackendFrame(error)) {
        return false;
    }
    CL_StartCseFeatureDrawing();
    return true;
}

void DiscardGameWindow(GameWindow& target) {
    if (target.window) {
#if INTPTR_MAX > INT32_MAX
        if (!cse::NativeMouseWindowState().Invalidate(target.window)) {
            Sys_Error("Native SDL mouse window could not be released");
        }
#endif
        if (target.context) {
            SDL_GL_DestroyContext(target.context);
        }
        SDL_DestroyWindow(target.window);
        // Focus and visibility changes of the discarded window must not reach the game through the next one.
        SDL_FlushEvents(SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
    }
    target = GameWindow{};
}

// Every attempt gets its own window: one that has presented through Direct3D 12 or Vulkan cannot present with OpenGL.
bool TryRenderer(cse::render::Backend backend, bool requestedByFlag, const char* title, GameWindow& target,
    std::string& error) {
#if defined(_WIN32)
    // Survives a driver crash, so the launcher can name the renderer and offer OpenGL.
    registry->WriteString(cse::render::kRendererAttemptKey, cse::render::BackendName(backend));
#endif
    target.window = CreateHiddenWindow(backend, title, error);
    if (!target.window) {
        return false;
    }
#if INTPTR_MAX > INT32_MAX
    if (!cse::NativeMouseWindowState().Bind(target.window)) {
        Sys_Error("Native SDL mouse window initialization failed");
    }
#endif
    SetGameWindowIcon(target.window);
    const bool started = backend == cse::render::Backend::OpenGL ? StartOpenGL(target, error) :
        StartGpuRenderer(target, backend, requestedByFlag, error);
    if (!started) {
        DiscardGameWindow(target);
    }
    return started;
}

// The message below tells the player what to change, so the launcher does not have to ask about a crash as well.
void ForgetFailedStart(cse::render::Backend backend) {
    using namespace cse::render;
    registry->WriteInt(kVideoStartKey, 0);
#if defined(_WIN32)
    registry->WriteString(kRendererAttemptKey, "");
#endif
    Backend saved = Backend::OpenGL;
    if (ParseBackend(registry->ReadString(kSavedRendererKey, ""), saved) && saved == backend) {
        registry->WriteString(kSavedRendererKey, "");
    }
}

[[noreturn]] void ReportNoRenderer(const cse::render::BackendCandidates& candidates, const std::string& lastError,
    const std::string& allErrors) {
    using namespace cse::render;
    if (candidates.count > 1) {
        Sys_Error("No renderer could be started.\n%s", allErrors.c_str());
    }
    const Backend backend = candidates.order[0];
    if (backend == Backend::OpenGL) {
        Sys_Error("%s", lastError.c_str());
    }
    ForgetFailedStart(backend);
    Sys_Error("%s initialization: %s. Restart with -gl and remove any %s flag.", BackendLabel(backend),
        lastError.c_str(), BackendFlag(backend).c_str());
}

GameWindow OpenGameWindow(const char* title) {
    const auto candidates = SelectRenderers();
    if (candidates.error) {
        registry->WriteInt(cse::render::kVideoStartKey, 0);
        Sys_Error("Renderer selection: %s", candidates.error);
    }
    const bool requestedByFlag = candidates.source == cse::render::SelectionSource::Flag;
    GameWindow result;
    std::string error;
    std::string allErrors;
    for (std::size_t index = 0; index < candidates.count; ++index) {
        const auto backend = candidates.order[index];
        error.clear();
        if (TryRenderer(backend, requestedByFlag, title, result, error)) {
            if (index > 0 && candidates.source == cse::render::SelectionSource::Saved) {
                // Otherwise every launch would try the broken choice first, and Options would show the running
                // renderer as already selected.
                registry->WriteString(cse::render::kSavedRendererKey, "");
                cse::render::AddStartupNote("The saved renderer choice was reset to automatic.");
            }
            return result;
        }
        cse::render::AddStartupNote(std::string(cse::render::BackendLabel(backend)) + " could not start: " + error);
        allErrors += std::string(cse::render::BackendLabel(backend)) + ": " + error + "\n";
    }
    ReportNoRenderer(candidates, error, allErrors);
}
}

bool CGame::CreateGameWindow() {
    if (!cse::ConfigureKeyboardMapping()) {
        Sys_Error("SDL keyboard configuration failed: %s", SDL_GetError());
    }
    s_wheelMotion.Reset();
    const bool headless = cse::headless::Enabled();
    if (headless) {
        const auto candidates = SelectRenderers();
        RequireHeadlessStart(candidates.count > 0 && candidates.order[0] == cse::render::Backend::OpenGL);
    }
    if (COM_CheckParm("-noontop")) {
        SDL_SetHint("SDL_ALLOW_TOPMOST", "0");
    }
#if !defined(_WIN32)
    SDL_SetHint("SDL_VIDEO_X11_XRANDR", "1");
    SDL_SetHint("SDL_VIDEO_X11_XVIDMODE", "1");
#endif
    // The client polls gamepads, so filtering their events would not be enough for a headless game.
    if (!SDL_InitSubSystem(headless ? SDL_INIT_VIDEO : SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        Sys_Error("SDL initialization failed: %s", SDL_GetError());
    }
    if (headless) {
        // SDL starts with the real Caps Lock state, which VGUI polls as well.
        SDL_SetModState(SDL_KMOD_NONE);
    }

    char gameWindowName[512];
    Q_strcpy(gameWindowName, "Half-Life");
    GetWindowNameFromGameDir(gameWindowName, sizeof(gameWindowName));

    const GameWindow opened = OpenGameWindow(gameWindowName);
    // Automatic selection can fall back to OpenGL.
    RequireHeadlessStart(!cse::render::UsingGpu());
    m_hSDLWindow = opened.window;
    m_hSDLGLContext = opened.context;
    m_bLegacyRender = opened.legacyRender;
    m_hSDLRenderer = nullptr;
    m_bCreatedRenderer = false;
    cse::automation::SetClientHooks({SCR_CaptureScreenshot, SetAutomationWindowShown});

#if defined(__APPLE__)
    if (cse_vgui1_native::RendererCreated() != cse_vgui1_native::Result::Ready) {
        Sys_Error("Native VGUI1 renderer generation could not be established");
        return false;
    }
#endif
    // A GPU renderer has already presented its first frame.
    if (!cse::render::UsingGpu()) {
        ClearScreen();
    }

    m_nMouseTargetX = 320;
    m_nMouseTargetY = 240;
    m_nWarpDelta = 213;
    return true;
}

void CGame::SetActiveApp( bool active )
{
	m_bActiveApp = active;
}

void CGame::ClearScreen() {
    if (cse::render::UsingGpu()) {
        int width = 0;
        int height = 0;
        cse::render::BackendDrawableSize(width, height);
        cse::render::BeginBackendFrame(width, height);
        qglClearColor(0, 0, 0, 0);
        qglClear(GL_COLOR_BUFFER_BIT);
        cse::render::PresentBackendFrame(false, true);
    } else {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        SDL_GL_SwapWindow(m_hSDLWindow);
    }
}

void CGame::AppActivate( bool fActive )
{
    // A headless game always counts as active, whatever has the focus.
    if (cse::headless::Enabled()) {
        return;
    }
	if ( fActive )
	{
		std::fprintf( stderr, "AppActive: active\n" );
		if ( host_initialized )
		{
			ClearIOStates();
#if defined(__APPLE__)
            CDAudio_AppFocusChanged(true);
#elif defined( _WIN32 )
			cdaudio->Resume();
#else
			cdaudio->MP3_Resume_Audio();
#endif
			if ( videomode->GetInitialized() )
			{
				if ( !VGuiWrap2_IsGameUIVisible() )
					ClientDLL_ActivateMouse();
				g_BaseUISurface.CalculateMouseVisible();
				int dx = 0;
				int dy = 0;
				g_BaseUISurface.GetMouseDelta( &dx, &dy );
			}
			if ( VGuiWrap2_IsInCareerMatch() && bPausedByCareer )
			{
				Cmd_ExecuteString( "unpause", src_command );
				bPausedByCareer = false;
			}
		}
	}
	else
	{
        s_wheelMotion.Reset();
		std::fprintf( stderr, "AppActive: not active\n" );
		if ( host_initialized )
		{
			if ( videomode->GetInitialized() && !VGuiWrap2_IsGameUIVisible() )
				ClientDLL_DeactivateMouse();
#if defined(__APPLE__)
            CDAudio_AppFocusChanged(false);
#else
			cdaudio->Pause();
#endif
			if ( VGuiWrap2_IsInCareerMatch() && !cl.paused )
			{
				Cmd_ExecuteString( "setpause", src_command );
				bPausedByCareer = true;
			}
		}
	}
	m_bActiveApp = fActive;
}

void CGame::SleepUntilInput(int time) {
    SDL_Event ev;
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
    const auto nextEvent = [&](bool wait) {
        cse::RefreshNativeMouseCapture();
        if (!cse::RefreshNativeGameplayShortcuts()) {
            // Peep retrieves queued lifecycle/quit without native dispatch while
            // keyboard policy retirement is still unresolved.
            return SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0;
        }
        return wait ? SDL_WaitEventTimeout(&ev, time) : SDL_PollEvent(&ev);
    };
    if (cse::RefreshNativeGameplayShortcuts()) {
        SDL_PumpEvents();
    }
    cse::RefreshNativeMouseCapture();
    cse::NativeMouseWindowState().RefreshCursorPolicy();
    if (!nextEvent(true)) {
        return;
    }
#else
    SDL_PumpEvents();
    if (!SDL_WaitEventTimeout(&ev, time)) {
        return;
    }
#endif

    do {
        if (cse::headless::IgnoresEvent(ev)) {
            continue;
        }
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
        cse::RefreshNativeMouseCapture();
        if (!cse::NativeMouseWindowState().CaptureAllowed()) {
            m_bExpectSyntheticMouseMotion = false;
        }
        if (!cse::NativeMouseWindowState().InputAllowed(ev)) {
            continue;
        }
#endif
        if (ev.type == SDL_EVENT_TEXT_INPUT) {
            if (key_dest == key_message) {
                const int copyLength =
                    static_cast<int>(cse::Utf8PrefixBytes(ev.text.text, KEY_CHAT_BUFFER_BYTES - 1 - chat_bufferlen));
                memcpy(&chat_buffer[chat_bufferlen], ev.text.text, copyLength);
                chat_bufferlen += copyLength;
                chat_buffer[chat_bufferlen] = 0;
            }
        } else if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP || ev.type == SDL_EVENT_QUIT ||
                   cse::IsWindowLifecycleEvent(ev.type)) {
            if (cse::IsWindowLifecycleEvent(ev.type)) {
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
                cse::NativeMouseWindowState().InvalidateInteraction();
#endif
                switch (ev.type) {
                case SDL_EVENT_WINDOW_RESTORED:
                case SDL_EVENT_WINDOW_SHOWN:
                case SDL_EVENT_WINDOW_FOCUS_GAINED:
                    g_Game.AppActivate(true);
                    break;
                case SDL_EVENT_WINDOW_MINIMIZED:
                case SDL_EVENT_WINDOW_HIDDEN:
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    g_Game.AppActivate(false);
                    break;
                case SDL_EVENT_WINDOW_MOVED:
                    if (videomode->IsWindowedMode()) {
                        game->SetWindowXY(ev.window.data1, ev.window.data2);
                        videomode->UpdateWindowPosition();
                    }
                    break;
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    UpdateWindowMetrics();
                    videomode->UpdateWindowPosition();
                    break;
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    if (eng->GetState() == kEngineActive) {
                        eng->SetQuitting(1);
                    }
                    return;
                default:
                    break;
                }
            } else if (ev.type == SDL_EVENT_QUIT) {
                if (ev.type == SDL_EVENT_QUIT && eng->GetState() == kEngineActive) {
                    eng->SetQuitting(1);
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                const int key = EngineKeyForSDLScancode(ev.key.scancode);
                eng->TrapKey_Event(key, true);
            } else if (ev.type == SDL_EVENT_KEY_UP) {
                const int key = EngineKeyForSDLScancode(ev.key.scancode);
                eng->TrapKey_Event(key, false);
            }
        } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
            const int steps = cse::WheelSteps(s_wheelMotion, ev.wheel.y, ev.wheel.direction);
            const int pulse = cse::EngineWheelPulse(steps);
            const int wheelKey = pulse > 0 ? K_MWHEELUP : K_MWHEELDOWN;
            if (pulse != 0) {
                eng->TrapKey_Event(wheelKey, true);
                eng->TrapKey_Event(wheelKey, false);
            }
        } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            unsigned newMouseCode = mouseCode;
            const bool pressed = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            switch (ev.button.button) {
            case SDL_BUTTON_LEFT:
                newMouseCode = pressed ? (mouseCode | 1) : (mouseCode & ~1u);
                mouseCode = newMouseCode;
                break;
            case SDL_BUTTON_MIDDLE:
                newMouseCode = pressed ? (mouseCode | 4) : (mouseCode & ~4u);
                mouseCode = newMouseCode;
                break;
            case SDL_BUTTON_RIGHT:
                newMouseCode = pressed ? (mouseCode | 2) : (mouseCode & ~2u);
                mouseCode = newMouseCode;
                break;
            case 4:
            case 6:
            case 8:
                newMouseCode = pressed ? (mouseCode | 8) : (mouseCode & ~8u);
                mouseCode = newMouseCode;
                break;
            case 5:
            case 7:
            case 9:
                newMouseCode = pressed ? (mouseCode | 0x10) : (mouseCode & ~0x10u);
                mouseCode = newMouseCode;
                break;
            default:
                break;
            }
            eng->TrapMouse_Event(newMouseCode, pressed);
        } else if (ev.type == SDL_EVENT_MOUSE_MOTION
#if defined(_WIN32)
                   && m_rawinput.value == 0.0f && !g_bIsCStrike && !g_bIsCZero && !g_bIsTFC && !g_bIsHL1 &&
                   !g_bIsCZeroRitual
#else
                   && (cl_mousegrab.value == 0.0f || m_rawinput.value == 0.0f)
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
                   && cse::NativeMouseWindowState().CaptureAllowed()
                   && CseSdl_QueryMouseModeV1(CSE_SDL_MOUSE_MODE_CONTRACT_V1) == CseSdlMouseModeAbsolute
#endif
#endif
                   && m_bActiveApp && !g_BaseUISurface.IsCursorVisible() && !s_bCursorVisible && BUsesSDLInput()) {
            if (m_bExpectSyntheticMouseMotion && ev.motion.x == m_nMouseTargetX && ev.motion.y == m_nMouseTargetY) {
                m_bExpectSyntheticMouseMotion = false;
                continue;
            }

            if (!m_bCursorVisible) {
                const int warpDelta = m_nWarpDelta;
                if (ev.motion.x < m_nMouseTargetX - warpDelta || ev.motion.x > warpDelta + m_nMouseTargetX ||
                    ev.motion.y < m_nMouseTargetY - warpDelta || ev.motion.y > warpDelta + m_nMouseTargetY) {
                    ClientDLL_IN_Accumulate();
                    SDL_WarpMouseInWindow(m_hSDLWindow, static_cast<float>(m_nMouseTargetX),
                                          static_cast<float>(m_nMouseTargetY));
                    m_bExpectSyntheticMouseMotion = true;
                    // Pinned Cocoa excludes the synchronous warp from relative motion.
                    // A post-warp pump/drain discards physical input arriving during that pump.
#if !defined(__APPLE__) || INTPTR_MAX <= INT32_MAX
                    SDL_PumpEvents();
                    float deltaX = 0.0f;
                    float deltaY = 0.0f;
                    SDL_GetRelativeMouseState(&deltaX, &deltaY);
#endif
                }
            }
        }

        VGui_CallEngineSurfaceAppHandler(&ev, nullptr);
    } while (
#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
        nextEvent(false));
#else
        SDL_PollEvent(&ev));
#endif
}

bool CGame::OnlyLegacyRender() const
{
	return m_bLegacyRender != 0;
}

#endif

void CGame::UpdateWindowMetrics() {
    int windowWidth = 0;
    int windowHeight = 0;
    SDL_GetWindowSize(m_hSDLWindow, &windowWidth, &windowHeight);
    SDL_GetWindowSizeInPixels(m_hSDLWindow, &m_width, &m_height);
    m_nMouseTargetX = windowWidth / 2;
    m_nMouseTargetY = windowHeight / 2;
    constexpr int minimumWarpDistance = 200;
    constexpr int windowWarpDivisor = 3;
    const int warpDistance = windowHeight / windowWarpDivisor;
    m_nWarpDelta = warpDistance < minimumWarpDistance ? minimumWarpDistance : warpDistance;
}

#if defined(__APPLE__) && INTPTR_MAX > INT32_MAX
bool cse::RefreshNativeMouseCapture() {
    if (cse::headless::Enabled()) {
        return false;
    }
    const bool activeApp = game && game->IsActiveApp();
    const bool gameplayContext = activeApp && key_dest == key_game && !con_forcedup &&
                                 !VGuiWrap2_IsGameUIVisible() && !VGuiWrap2_IsConsoleVisible();
    const NativeMouseCaptureHooks hooks{
        []() {
            if (host_initialized) {
                ClearIOStates();
            }
            mouseCode = 0;
            s_wheelMotion.Reset();
        },
        [](bool active) {
            ClientDLL_SetNativeMouseCapture(active);
        }
    };
    return NativeMouseWindowState().RefreshInteraction(activeApp, gameplayContext, hooks);
}

bool cse::RefreshNativeGameplayShortcuts() {
    const bool gameplayKeyboard = !cse::headless::Enabled() && game && game->IsActiveApp() &&
                                  key_dest == key_game && !con_forcedup && !VGuiWrap2_IsGameUIVisible() &&
                                  !VGuiWrap2_IsConsoleVisible();
    return NativeMouseWindowState().RefreshGameplayShortcuts(gameplayKeyboard);
}
#endif
