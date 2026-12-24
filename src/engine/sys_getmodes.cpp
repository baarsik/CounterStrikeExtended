#include "render/backend.h"
#include "../common/sdl3_keyboard.h"

#if defined(CSE_DEDICATED_ENGINE)

// swds is the dedicated server engine. It has no renderer and never creates a
// video mode, so videomode stays null and no display modes are reported.
#include "ivideomode.h"
#include "registry.h"
#include "igame.h"
#include "common.h"

IVideoMode* videomode;

void VideoMode_GetCurrentRenderer(char* name, int nameLength, int* windowed, int* hdModels, int* addons) {
    if (name && nameLength > 0) {
        name[0] = '\0';
    }
    if (windowed) {
        *windowed = 0;
    }
    if (hdModels) {
        *hdModels = registry->ReadInt("hdmodels", 0) > 0;
    }
    if (addons) {
        *addons = registry->ReadInt("addons_folder", 0) > 0;
    }
}

void VideoMode_GetVideoModes(vmode_s** modes, int* count) {
    *count = 0;
    *modes = nullptr;
}

extern "C" void VideoMode_RestoreVideo() {
}

extern "C" int VideoMode_IsWindowed() {
    return 0;
}

extern "C" qboolean R_UseLegacyRender() {
    return game->OnlyLegacyRender();
}

extern "C" void VideoMode_GetCurrentVideoMode(int*, int*, int*) {
}

extern "C" void VideoMode_SetVideoMode(int width, int height, int bitsPerPixel) {
    registry->WriteInt("DisplayWidth", width);
    registry->WriteInt("DisplayHeight", height);
    registry->WriteInt("DisplayBPP", bitsPerPixel);
}

extern "C" void VideoMode_SwitchMode(int, int windowed) {
    // Only the hardware engine can present a client.
    registry->WriteString("EngineDLL", "hw.dll");
    registry->WriteInt("EngineD3D", 0);
    registry->WriteInt("ScreenWindowed", windowed);
}

#else

#include "ivideomode.h"
#include "registry.h"
#include "snd_win.h"
#include "utlvector.h"
#include "igame.h"
#include "common.h"
#include "conprint.h"
#include "vid.h"
#include "filesystem.h"
#include "sys.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include <cstring>
#if defined(_WIN32)
#include <malloc.h>
#define alloca _alloca
#endif
#include "video_platform.h"
#include "../common/display_preference.h"
#include "headless.h"
#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH(L"engine\\sys_getmodes.cpp")
#if !defined(_WIN32)
#include <alloca.h>
#endif
#include "gl_model.h"
#include <SDL3/SDL_opengl.h>
#include "glquake.h"

#define MAX_VIDEO_MODES 32

#define STARTUP_IMAGE_BYTES ( 256 * 256 * 4 )

extern "C" void VOX_Init();
extern "C" void VID_UpdateWindowVars( RECT* windowRect, int centerX, int centerY );
extern int gD3DMode;

IVideoMode* videomode;
int bNeedsFullScreenModeSwitch;

class CVideoMode_Common : public IVideoMode
{
public:
	CVideoMode_Common();
	virtual ~CVideoMode_Common();
	bool Init( void* ) override;
	void PlayStartupSequence() override;
	void Shutdown() override;
	bool AddMode( int width, int height, int bitsPerPixel ) override;
	vmode_s* GetMode( int index ) override;
	int GetModeCount() override;
	bool IsWindowedMode() const override;
	bool GetInitialized() const override;
	void SetInitialized( bool initialized ) override;
	void UpdateWindowPosition() override;
	void FlipScreen() override;
	void RestoreVideo() override;
	void ReleaseVideo() override;
	virtual int MaxBitsPerPixel();

protected:
	virtual void ReleaseFullScreen();
	virtual void ChangeDisplaySettingsToFullscreen();
	vmode_s* GetCurrentMode() override;
	void AdjustWindowForMode();
	static float CalculatePixelAspect( unsigned int width, unsigned int height );

private:
	void CenterEngineWindow( CseGameWindowHandle window, int width, int height );
	void DrawStartupGraphic( CseGameWindowHandle window );
	void LoadStartupGraphic();

	struct bimage_t
	{
		unsigned char* buffer;
		int x;
		int y;
		int width;
		int height;
		bool scaled;
		bool fit;
	};

	vmode_s m_rgModeList[MAX_VIDEO_MODES];
	vmode_s m_safeMode;
	int m_nNumModes;
	int m_nGameMode;
	bool m_bInitialized;
	CUtlVector<bimage_t> m_ImageID;
	int m_iBaseResX;
	int m_iBaseResY;

protected:
	bool m_bWindowed;
};

class CVideoMode_OpenGL : public CVideoMode_Common
{
public:
	CVideoMode_OpenGL( bool windowed );
	~CVideoMode_OpenGL() override;
	const char* GetName() override;
	bool Init( void* ) override;
	void ReleaseVideo() override;
	void RestoreVideo() override;
	void FlipScreen() override;

private:
	void ReleaseFullScreen() override;
	void ChangeDisplaySettingsToFullscreen() override;
};

void VideoMode_Create()
{
	bool windowed = registry->ReadInt( "ScreenWindowed", 0 ) != 0;

	if ( COM_CheckParm( "-sw" ) || COM_CheckParm( "-startwindowed" ) || COM_CheckParm( "-windowed" )
		 || COM_CheckParm( "-window" ) )
		windowed = true;
	else if ( COM_CheckParm( "-full" ) || COM_CheckParm( "-fullscreen" ) )
		windowed = false;

    if (cse::headless::Enabled()) {
        // The video mode's constructor starts SDL's video subsystem, which decides whether the app enters the Dock.
        cse::headless::PrepareProcess();
        windowed = true;
    } else {
        registry->WriteInt("ScreenWindowed", windowed);
    }

	gD3DMode = 0;

	videomode = new CVideoMode_OpenGL( windowed );
	if ( !videomode )
		ASSERT_AT(videomode, 2362);
}

bool CVideoMode_Common::AddMode( int width, int height, int bitsPerPixel )
{
	int i;

	if ( m_nNumModes >= MAX_VIDEO_MODES )
		return false;

	for ( i = 0; i < m_nNumModes; i++ )
	{
		if ( m_rgModeList[i].width == width && m_rgModeList[i].height == height && m_rgModeList[i].bpp == bitsPerPixel )
			return true;
	}

	i = m_nNumModes++;
	m_rgModeList[i].width = width;
	m_rgModeList[i].height = height;
	m_rgModeList[i].bpp = bitsPerPixel;
	return true;
}

vmode_s* CVideoMode_Common::GetMode( int index )
{
	if ( index >= m_nNumModes || index < 0 )
		return &m_safeMode;
	return &m_rgModeList[index];
}

vmode_s* CVideoMode_Common::GetCurrentMode()
{
	return GetMode( m_nGameMode );
}

int CVideoMode_Common::GetModeCount()
{
	return m_nNumModes;
}

bool CVideoMode_Common::IsWindowedMode() const
{
	return m_bWindowed;
}

bool CVideoMode_Common::GetInitialized() const
{
	return m_bInitialized;
}

void CVideoMode_Common::SetInitialized( bool initialized )
{
	m_bInitialized = initialized;
}

int CVideoMode_Common::MaxBitsPerPixel()
{
	return 32;
}

float CVideoMode_Common::CalculatePixelAspect( unsigned int width, unsigned int height )
{
	if ( width > 639 )
		return 1.0f;
	return (float)( (double)height / (int)width * ( 4.0f / 3.0f ) );
}

SDL_DisplayID VideoMode_SelectedDisplay() {
    SDL_DisplayID selected = SDL_GetPrimaryDisplay();
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    if (!displays) {
        return selected;
    }
    std::vector<std::string> names;
    names.reserve(static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        const char* name = SDL_GetDisplayName(displays[index]);
        names.emplace_back(name ? name : "");
    }
    const cse::display::Preference preference{
        registry->ReadString(cse::display::NameKey, ""),
        registry->ReadInt(cse::display::IndexKey, cse::display::PrimaryDisplay)};
    const int position = cse::display::Resolve(names, preference);
    if (position != cse::display::PrimaryDisplay) {
        selected = displays[position];
    }
    SDL_free(displays);
    return selected;
}

void SetupSDLVideoModes() {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        Sys_Error("SDL video initialization failed: %s", SDL_GetError());
    }
    int count = 0;
    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(VideoMode_SelectedDisplay(), &count);
    for (int index = 0; index < count; ++index) {
        if (!videomode->AddMode(modes[index]->w, modes[index]->h, 32)) {
            break;
        }
    }
    SDL_free(modes);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

static int VideoModeCompare( const void* arg1, const void* arg2 )
{
	const vmode_s* mode1 = (const vmode_s*)arg1;
	const vmode_s* mode2 = (const vmode_s*)arg2;

	if ( mode1->width < mode2->width )
		return -1;
	if ( mode1->width > mode2->width )
		return 1;
	if ( mode1->height < mode2->height )
		return -1;
	if ( mode1->height > mode2->height )
		return 1;
	return 0;
}

bool CVideoMode_Common::Init(void *) {
    SDL_DisplayMode desktop;
    int width, height;
    int arg;
    int i, mode;

    if (!game->CreateGameWindow()) {
        return false;
    }

    const SDL_DisplayID display = VideoMode_SelectedDisplay();
    const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(display);
    if (!desktopMode) {
        Sys_Error("SDL desktop mode unavailable: %s", SDL_GetError());
    }
    desktop = *desktopMode;
    m_safeMode.width = desktop.w;
    m_safeMode.height = desktop.h;
    m_safeMode.bpp = 32;

    width = registry->ReadInt("DisplayWidth", desktop.w);
    height = registry->ReadInt("DisplayHeight", desktop.h);

    registry->ReadInt("DisplayBPP", 32);
    COM_CheckParm("-16bpp");
    COM_CheckParm("-24bpp");
    COM_CheckParm("-32bpp");
    MaxBitsPerPixel();

    m_nNumModes = 0;
    SetupSDLVideoModes();
    if (m_nNumModes >= 2) {
        qsort(m_rgModeList, m_nNumModes, sizeof(m_rgModeList[0]), VideoModeCompare);
    }

    arg = COM_CheckParm("-width");
    if (arg) {
        width = atoi(com_argv[arg + 1]);
    }
    arg = COM_CheckParm("-w");
    if (arg) {
        width = atoi(com_argv[arg + 1]);
    }
    arg = COM_CheckParm("-height");
    if (arg) {
        height = atoi(com_argv[arg + 1]);
    }
    arg = COM_CheckParm("-h");
    if (arg) {
        height = atoi(com_argv[arg + 1]);
    }

    if (IsWindowedMode()) {
        SDL_Rect bounds;

        if (SDL_GetDisplayBounds(display, &bounds)) {
            if (width > bounds.w) {
                width = bounds.w;
            }
            if (height > bounds.h) {
                height = bounds.h;
            }
        }
    }

    if (width > 0 && height < 0) {
        height = (int)(width * 3.0 / 4.0);
    }

    mode = -1;
    for (i = 0; i < m_nNumModes; i++) {
        if (m_rgModeList[i].width == width) {
            mode = i;
            if (m_rgModeList[i].height == height) {
                break;
            }
        }
    }
    if (mode < 0) {
        mode = 0;
    }
    m_nGameMode = mode;

    if ((IsWindowedMode() || !COM_CheckParm("-nofbo")) && (COM_CheckParm("-forceres") || m_nNumModes < 2)) {
        m_rgModeList[mode].width = width;
        m_rgModeList[mode].height = height;
        if (!m_nNumModes) {
            m_nNumModes = 1;
        }
    }

    registry->WriteInt("DisplayWidth", m_rgModeList[mode].width);
    registry->WriteInt("DisplayHeight", m_rgModeList[mode].height);
    registry->WriteInt("DisplayBPP", m_rgModeList[mode].bpp);

    LoadStartupGraphic();
    AdjustWindowForMode();
    return true;
}

void CVideoMode_Common::CenterEngineWindow(CseGameWindowHandle window, int width, int height) {
    SDL_Rect bounds{};
    SDL_GetDisplayBounds(VideoMode_SelectedDisplay(), &bounds);

    // Display bounds share one desktop coordinate space, so a secondary display starts away from the origin.
    const int x = bounds.x + (std::max)(0, (bounds.w - width) / 2);
    const int y = bounds.y + (std::max)(0, (bounds.h - height) / 2);

    game->SetWindowXY(x, y);
    SDL_SetWindowPosition((SDL_Window *)window, x, y);
}

void CVideoMode_Common::AdjustWindowForMode()
{
	vmode_s* mode = GetCurrentMode();
	int width, height;

	if ( !mode )
		ASSERT_AT(mode, 586);

	Snd_ReleaseBuffer();

	vid.width = mode->width;
	vid.height = mode->height;

	if ( IsWindowedMode() )
	{
		width = m_rgModeList[m_nGameMode].width;
		height = m_rgModeList[m_nGameMode].height;
	}
	else
	{
		width = mode->width;
		height = mode->height;
        // SDL makes a window fullscreen on the display that holds it, so move it there first.
        SDL_Rect bounds{};
        SDL_GetDisplayBounds(VideoMode_SelectedDisplay(), &bounds);
        SDL_SetWindowPosition(reinterpret_cast<SDL_Window*>(game->GetMainWindow()), bounds.x, bounds.y);
		ChangeDisplaySettingsToFullscreen();
	}

	game->SetWindowSize( width, height );
	CenterEngineWindow( game->GetMainWindow(), width, height );

	Snd_AcquireBuffer();
	VOX_Init();
	UpdateWindowPosition();
}

void CVideoMode_Common::LoadStartupGraphic()
{
	FileHandle_t file;
	unsigned int size;
	char* buffer;
	char* data;
	char token[512];

	file = FS_Open( "resource/BackgroundLoadingLayout.txt", "rt" );
	if ( !file )
		return;

	size = FS_Size( file );
	buffer = (char*)alloca( size + 1 );
	memset( buffer, 0, size + 1 );
	FS_Read( buffer, size, 1, file );
	FS_Close( file );

	data = buffer;
	while ( data && *data )
	{
		data = FS_ParseFile( data, token, NULL );
		if ( !data || !token[0] )
			break;

		if ( !_stricmp( token, "resolution" ) )
		{
			data = FS_ParseFile( data, token, NULL );
			m_iBaseResX = atoi( token );
			data = FS_ParseFile( data, token, NULL );
			m_iBaseResY = atoi( token );
		}
		else
		{
			bimage_t& image = m_ImageID[m_ImageID.AddToTail()];

			image.buffer = (byte*)malloc( STARTUP_IMAGE_BYTES );
			if ( !LoadTGA( token, image.buffer, STARTUP_IMAGE_BYTES, &image.width, &image.height ) )
			{
				free( image.buffer );
				m_ImageID.Remove( m_ImageID.Count() - 1 );
				return;
			}

			data = FS_ParseFile( data, token, NULL );
			image.scaled = !_stricmp( token, "scaled" );
			image.fit = !_stricmp( token, "fit" );
			data = FS_ParseFile( data, token, NULL );
			image.x = atoi( token );
			data = FS_ParseFile( data, token, NULL );
			image.y = atoi( token );
		}
	}
}

void VideoMode_GetCurrentRenderer(char* name, int nameLength, int* windowed, int* hdModels, int* addons) {
    if (name && nameLength > 0) {
        const char* renderer = cse::render::UsingGpu() ?
            cse::render::BackendName(cse::render::ActiveBackend()) : videomode->GetName();
        snprintf(name, static_cast<std::size_t>(nameLength), "%s", renderer);
    }
    if (windowed) {
        *windowed = videomode->IsWindowedMode();
    }
    if (hdModels) {
        *hdModels = registry->ReadInt("hdmodels", 0) > 0;
    }
    if (addons) {
        *addons = registry->ReadInt("addons_folder", 0) > 0;
    }
}

void VideoMode_GetVideoModes( vmode_s** modes, int* count )
{
	*count = videomode->GetModeCount();
	*modes = videomode->GetMode( 0 );
}

extern "C" void VideoMode_RestoreVideo()
{
	videomode->RestoreVideo();
}

extern "C" int VideoMode_IsWindowed()
{
	return videomode && videomode->IsWindowedMode();
}

extern "C" qboolean R_UseLegacyRender()
{
	return game->OnlyLegacyRender();
}

extern "C" void VideoMode_GetCurrentVideoMode( int* width, int* height, int* bitsPerPixel )
{
	vmode_s* mode = videomode->GetCurrentMode();

	if ( !mode )
		return;

	if ( width )
		*width = mode->width;
	if ( height )
		*height = mode->height;
	if ( bitsPerPixel )
		*bitsPerPixel = mode->bpp;
}

extern "C" void VideoMode_SetVideoMode( int width, int height, int bitsPerPixel )
{
	registry->WriteInt( "DisplayWidth", width );
	registry->WriteInt( "DisplayHeight", height );
	registry->WriteInt( "DisplayBPP", bitsPerPixel );
}

extern "C" void VideoMode_SwitchMode( int, int windowed )
{
    // The software and Direct3D wrapper modes have been removed; only the hardware engine presents a client.
    registry->WriteString("EngineDLL", "hw.dll");
    registry->WriteInt("EngineD3D", 0);
    registry->WriteInt("ScreenWindowed", windowed);
}

#ifdef _MSC_VER
#pragma warning( suppress: 26495 )
#endif
CVideoMode_Common::CVideoMode_Common() : m_nNumModes(0), m_nGameMode(0), m_bInitialized(false), m_bWindowed(false) {
#if defined(__APPLE__)
    if (!cse::ConfigureKeyboardMapping()) {
        Sys_Error("SDL keyboard configuration failed: %s", SDL_GetError());
    }
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        Sys_Error("SDL video initialization failed: %s", SDL_GetError());
    }
    SDL_DisplayMode mode;

    const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(VideoMode_SelectedDisplay());
    if (!desktopMode) {
        Sys_Error("SDL desktop mode unavailable: %s", SDL_GetError());
    }
    mode = *desktopMode;
    m_safeMode.width = mode.w;
    m_safeMode.height = mode.h;
    m_safeMode.bpp = 32;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

CVideoMode_OpenGL::CVideoMode_OpenGL( bool windowed )
{
	m_bWindowed = windowed;
}

CVideoMode_Common::~CVideoMode_Common()
{
}

CVideoMode_OpenGL::~CVideoMode_OpenGL()
{
}

const char* CVideoMode_OpenGL::GetName()
{
	return "gl";
}

void CVideoMode_Common::FlipScreen()
{
}

void CVideoMode_Common::RestoreVideo()
{
}

void CVideoMode_Common::ReleaseVideo()
{
}

void CVideoMode_Common::ReleaseFullScreen()
{
}

void CVideoMode_Common::ChangeDisplaySettingsToFullscreen()
{
}

void CVideoMode_OpenGL::FlipScreen()
{
	Sys_Error( "This shouldn't be called\n" );
}

void CVideoMode_OpenGL::RestoreVideo()
{
	if ( IsWindowedMode() )
		return;

	AdjustWindowForMode();
    if (!cse::headless::Enabled() || cse::headless::Shown()) {
        SDL_ShowWindow(reinterpret_cast<SDL_Window*>(game->GetMainWindow()));
    }
}

void CVideoMode_OpenGL::ReleaseVideo()
{
	if ( !IsWindowedMode() )
		ReleaseFullScreen();
}

void CVideoMode_Common::UpdateWindowPosition()
{
	int x, y, width, height;
	RECT rect;

	game->GetWindowRect( &x, &y, &width, &height );

	rect.left = x;
	rect.top = y;
	rect.right = x + width;
	rect.bottom = y + height;
	VID_UpdateWindowVars( &rect, x + width / 2, y + height / 2 );
}

bool CVideoMode_OpenGL::Init( void* instance )
{
	bool initialized = CVideoMode_Common::Init( instance );

	SetInitialized( initialized );
	return initialized;
}

void CVideoMode_Common::PlayStartupSequence()
{
	if ( !COM_CheckParm( "-novid" ) )
		game->PlayStartupVideos();

	DrawStartupGraphic( game->GetMainWindow() );
}

void CVideoMode_Common::Shutdown()
{
	ReleaseFullScreen();

	if ( !GetInitialized() )
		return;

	SetInitialized( false );
	m_nGameMode = 0;
	videomode = NULL;
	delete this;
}

void CVideoMode_OpenGL::ReleaseFullScreen()
{
	if ( !IsWindowedMode() )
		SDL_SetWindowFullscreen( (SDL_Window*)game->GetMainWindow(), 0 );
}

void CVideoMode_OpenGL::ChangeDisplaySettingsToFullscreen() {
    if (IsWindowedMode()) {
        return;
    }
    SDL_Window *window = (SDL_Window *)game->GetMainWindow();
    // GL fallback has already selected its render-resolution mode.
    if (!bNeedsFullScreenModeSwitch) {
        bool selectedRefresh = false;
#if defined(_WIN32)
        // With OpenGL on Windows, GL_SetMode changes the desktop's refresh rate instead.
        const int frequencyParm = cse::render::UsingGpu() ? COM_CheckParm("-freq") : 0;
#else
        const int frequencyParm = COM_CheckParm("-freq");
#endif
        if (frequencyParm > 0 && frequencyParm + 1 < com_argc) {
            const int refresh = atoi(com_argv[frequencyParm + 1]);
            const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
            const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(display);
            if (refresh > 0 && desktop) {
                int count = 0;
                SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &count);
                for (int index = 0; index < count && !selectedRefresh; ++index) {
                    const SDL_DisplayMode* mode = modes[index];
                    // Cocoa exposes 1x and Retina modes with the same logical size.
                    if (mode->w == desktop->w && mode->h == desktop->h &&
                        mode->pixel_density == desktop->pixel_density && std::round(mode->refresh_rate) == refresh) {
                        selectedRefresh = SDL_SetWindowFullscreenMode(window, mode);
                    }
                }
                SDL_free(modes);
            }
            if (!selectedRefresh) {
                Con_DPrintf("Frequency %d is not supported at the desktop resolution\n", refresh);
            }
        }
        if (!selectedRefresh && !SDL_SetWindowFullscreenMode(window, nullptr)) {
            Sys_Error("Failed to select desktop fullscreen: %s", SDL_GetError());
        }
    }
    if (!SDL_SetWindowFullscreen(window, true)) {
        Sys_Error("Failed to enter fullscreen: %s", SDL_GetError());
    }
}

void CVideoMode_Common::DrawStartupGraphic(CseGameWindowHandle window) {
    int width, height;
    int i, bit, row;
    float xScale, yScale;
    float fitScale, fitAdjWidth, fitAdjHeight;
    int fitOffsetX, fitOffsetY;
    CUtlVector<GLuint> vecGLTex;

    if (!m_ImageID.Count()) {
        return;
    }

    SDL_GetWindowSizeInPixels((SDL_Window *)window, &width, &height);

    if (cse::render::UsingGpu()) {
        cse::render::BeginBackendFrame(width, height);
    }
    qglViewport(0, 0, width, height);
    qglDisable(GL_DEPTH_TEST);
    qglEnable(GL_TEXTURE_2D);
    qglMatrixMode(GL_MODELVIEW);
    qglLoadIdentity();
    qglMatrixMode(GL_PROJECTION);
    qglLoadIdentity();
    qglOrtho(0.0, width, height, 0.0, -1.0, 1.0);
    qglClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    qglClear(GL_COLOR_BUFFER_BIT);

    xScale = (float)width / (float)m_iBaseResX;
    yScale = (float)height / (float)m_iBaseResY;

    fitScale = yScale;
    fitAdjWidth = (float)m_iBaseResX * fitScale;
    fitAdjHeight = (float)m_iBaseResY * fitScale;
    if ((float)width > fitAdjWidth) {
        fitScale = xScale;
        fitAdjWidth = (float)m_iBaseResX * fitScale;
        fitAdjHeight = (float)m_iBaseResY * fitScale;
    }
    fitOffsetX = width / 2 - (int)(fitAdjWidth * 0.5f);
    fitOffsetY = height / 2 - (int)(fitAdjHeight * 0.5f);

    for (i = 0; i < m_ImageID.Count(); i++) {
        bimage_t &image = m_ImageID[i];
        int x, y, right, bottom;
        int wide2, tall2;
        int tex;
        float topu, topv;
        byte *pToUse;
        byte *pExpanded;

        if (image.scaled) {
            x = image.x ? (int)ceil((double)(image.x * xScale)) : 0;
            y = image.y ? (int)ceil((double)(image.y * yScale)) : 0;
            right = (int)ceil((double)((image.x + image.width) * xScale));
            bottom = (int)ceil((double)((image.y + image.height) * yScale));
        } else if (image.fit) {
            x = fitOffsetX + (image.x ? (int)ceil((double)(image.x * fitScale)) : 0);
            y = fitOffsetY + (image.y ? (int)ceil((double)(image.y * fitScale)) : 0);
            right = x + (int)ceil((double)(image.width * fitScale));
            bottom = y + (int)ceil((double)(image.height * fitScale));
        } else {
            x = image.x;
            y = image.y;
            right = x + image.width;
            bottom = y + image.height;
        }

        tex = vecGLTex.AddToTail();
        qglGenTextures(1, &vecGLTex[tex]);
        qglBindTexture(GL_TEXTURE_2D, vecGLTex[tex]);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        qglPixelStorei(GL_UNPACK_ALIGNMENT, 1);

        wide2 = tall2 = 1;
        for (bit = 0; bit < 32; bit++) {
            wide2 = 1 << bit;
            if (wide2 >= image.width) {
                break;
            }
        }
        for (bit = 0; bit < 32; bit++) {
            tall2 = 1 << bit;
            if (tall2 >= image.height) {
                break;
            }
        }

        pToUse = image.buffer;
        pExpanded = NULL;
        if (wide2 != image.width || tall2 != image.height) {
            pExpanded = new byte[4 * wide2 * tall2];
            if (!pExpanded) {
                return;
            }

            memset(pExpanded, 0, 4 * wide2 * tall2);
            if (image.width > 0) {
                for (row = 0; row < image.height; row++) {
                    memcpy(pExpanded + 4 * wide2 * row, image.buffer + 4 * image.width * row, 4 * image.width);
                }
            }
            pToUse = pExpanded;
        }

        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, wide2, tall2, 0, GL_RGBA, GL_UNSIGNED_BYTE, pToUse);

        topu = topv = 1.0f;
        if (pExpanded) {
            topu = (float)image.width / (float)wide2;
            topv = (float)image.height / (float)tall2;
            delete[] pExpanded;
        }

        qglBegin(GL_QUADS);
        qglTexCoord2f(0.0f, topv);
        qglVertex3f(static_cast<float>(x), static_cast<float>(bottom), 0);
        qglTexCoord2f(topu, topv);
        qglVertex3f(static_cast<float>(right), static_cast<float>(bottom), 0);
        qglTexCoord2f(topu, 0.0f);
        qglVertex3f(static_cast<float>(right), static_cast<float>(y), 0);
        qglTexCoord2f(0.0f, 0.0f);
        qglVertex3f(static_cast<float>(x), static_cast<float>(y), 0);
        qglEnd();
    }

    if (cse::render::UsingGpu()) {
        cse::render::PresentBackendFrame(false, true);
    } else {
        SDL_GL_SwapWindow((SDL_Window*)window);
    }

    for (i = 0; i < vecGLTex.Count(); i++) {
        qglDeleteTextures(1, &vecGLTex[i]);
    }
    vecGLTex.Purge();

    for (i = 0; i < m_ImageID.Count(); i++) {
        if (m_ImageID[i].buffer) {
            free(m_ImageID[i].buffer);
        }
    }
    m_ImageID.Purge();
}

#endif
