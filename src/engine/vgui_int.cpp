#include "vgui_int.h"
#include "native_gameui_retirement.h"
#include "vgui_intwrap2.h"
#include "vgui_EngineSurface.h"
#include "const.h"
#include "filesystem.h"
#if defined(_WIN32)
#include <Windows.h>
#else
#include "../common/legacy_bmp_records.h"
using BITMAPFILEHEADER = cse_bmp::FileHeader;
using BITMAPINFOHEADER = cse_bmp::InfoHeader;
using RGBQUAD = cse_bmp::PaletteEntry;
#endif
#include <cstddef>
#include <cstdlib>
#include <cstring>

namespace {
enum class NativeVGuiShutdownPhase { Browser, Wrap1, Wrap2, EngineSurface, Complete };
NativeVGuiShutdownPhase nativeVGuiShutdownPhase = NativeVGuiShutdownPhase::Complete;
bool nativeVGuiShutdownBusy = false;
}

void VGui_Startup()
{
    nativeVGuiShutdownPhase = NativeVGuiShutdownPhase::Browser;
	VGuiWrap_Startup();
	VGuiWrap2_Startup();
}

void VGui_Shutdown()
{
#if INTPTR_MAX > INT32_MAX
    cse::TryShutdownNativeVGui();
#else
    VGuiWrap_Shutdown();
    VGuiWrap2_Shutdown();
    EngineSurface::freeEngineSurface();
#endif
}

bool cse::TryShutdownNativeVGui() {
    if (nativeVGuiShutdownBusy) {
        return false;
    }
    nativeVGuiShutdownBusy = true;
    struct Guard {
        ~Guard() {
            nativeVGuiShutdownBusy = false;
        }
    } guard;
    for (;;) {
        switch (nativeVGuiShutdownPhase) {
        case NativeVGuiShutdownPhase::Browser:
#if INTPTR_MAX > INT32_MAX
            if (!TryRetireNativeGameUI()) {
                return false;
            }
#endif
            nativeVGuiShutdownPhase = NativeVGuiShutdownPhase::Wrap1;
            break;
        case NativeVGuiShutdownPhase::Wrap1:
            if (!TryShutdownNativeVGuiWrap1()) {
                return false;
            }
            nativeVGuiShutdownPhase = NativeVGuiShutdownPhase::Wrap2;
            break;
        case NativeVGuiShutdownPhase::Wrap2:
            if (!TryShutdownNativeVGuiWrap2()) {
                return false;
            }
            nativeVGuiShutdownPhase = NativeVGuiShutdownPhase::EngineSurface;
            break;
        case NativeVGuiShutdownPhase::EngineSurface:
            EngineSurface::freeEngineSurface();
            nativeVGuiShutdownPhase = NativeVGuiShutdownPhase::Complete;
            break;
        case NativeVGuiShutdownPhase::Complete:
            return true;
        }
    }
}

void VGui_CallEngineSurfaceAppHandler( void* event, void* userData )
{
	if ( !VGuiWrap2_CallEngineSurfaceAppHandler( event, userData ) )
		VGuiWrap_CallEngineSurfaceAppHandler( event, userData );
}

void* VGui_GetPanel()
{
	return VGuiWrap_GetPanel();
}

void VGui_ReleaseMouse()
{
	VGuiWrap_ReleaseMouse();
	VGuiWrap2_ReleaseMouse();
}

void VGui_GetMouse()
{
	VGuiWrap_GetMouse();
	VGuiWrap2_GetMouse();
}

void VGui_SetVisible( int state )
{
	VGuiWrap_SetVisible( state );
	VGuiWrap2_SetVisible( state );
}

void VGui_Paint()
{
	if ( VGuiWrap2_UseVGUI1() )
		VGuiWrap_Paint( !VGuiWrap2_IsGameUIVisible() );
	else
		VGuiWrap_Paint( 0 );
	VGuiWrap2_Paint();
}

int VGui_GameUIKeyPressed()
{
	return VGuiWrap2_GameUIKeyPressed();
}

int VGui_Key_Event( int down, int keynum, const char* currentBinding )
{
	return VGuiWrap2_Key_Event( down, keynum, currentBinding ) != 0;
}

int VGui_LoadBMP( FileHandle_t file, byte* buffer, int bufferSize, int* width, int* height )
{
    constexpr unsigned int BMP_MAGIC = 0x4D42; // "BM"
    constexpr unsigned int BMP_COMPRESSION_RGB = 0;
    constexpr unsigned int BMP_BITS_PER_PIXEL = 8;
    constexpr unsigned int BMP_PALETTE_ENTRIES = 256;
    constexpr unsigned long long BMP_ROW_ALIGNMENT = 4;
    constexpr unsigned long long OUTPUT_BYTES_PER_PIXEL = 4; // RGBA
    constexpr byte OPAQUE_ALPHA = 255;

	BITMAPFILEHEADER bmfh;
	int loaded = 0;

    unsigned int fileSize = FS_Size( file );
    if ( bufferSize > 0 && fileSize >= sizeof( bmfh ) + sizeof( BITMAPINFOHEADER )
         && FS_Read( &bmfh, sizeof( bmfh ), 1, file ) == (int)sizeof( bmfh ) && bmfh.bfType == BMP_MAGIC )
	{
        unsigned int bodySize = fileSize - (unsigned int)sizeof( bmfh );
        byte* image = (byte*)malloc( bodySize );
        if ( image && FS_Read( image, (int)bodySize, 1, file ) == (int)bodySize )
		{
            const BITMAPINFOHEADER* bmih = (const BITMAPINFOHEADER*)image;
            unsigned int paletteEntries = bmih->biClrUsed ? bmih->biClrUsed : BMP_PALETTE_ENTRIES;
            // Rows are stored padded to a multiple of four bytes.
            unsigned long long pitch =
                ( (unsigned long long)bmih->biWidth + BMP_ROW_ALIGNMENT - 1 ) & ~( BMP_ROW_ALIGNMENT - 1 );
            unsigned long long paletteEnd =
                (unsigned long long)bmih->biSize + (unsigned long long)paletteEntries * sizeof( RGBQUAD );
            unsigned long long pixelsStart = bmfh.bfOffBits;

            bool validHeader = bmih->biSize >= sizeof( BITMAPINFOHEADER ) && bmih->biBitCount == BMP_BITS_PER_PIXEL
                && bmih->biCompression == BMP_COMPRESSION_RGB && bmih->biWidth > 0 && bmih->biHeight > 0
                && paletteEntries <= BMP_PALETTE_ENTRIES && paletteEnd <= bodySize;
            bool validPixels = validHeader && pixelsStart >= sizeof( bmfh )
                && pixelsStart - sizeof( bmfh ) + pitch * (unsigned long long)bmih->biHeight <= bodySize
                && (unsigned long long)bmih->biWidth * (unsigned long long)bmih->biHeight * OUTPUT_BYTES_PER_PIXEL
                    <= (unsigned long long)bufferSize;

            if ( validPixels )
			{
                RGBQUAD palette[BMP_PALETTE_ENTRIES];
                memset( palette, 0, sizeof( palette ) );
                memcpy( palette, image + bmih->biSize, paletteEntries * sizeof( RGBQUAD ) );

                *width = bmih->biWidth;
                *height = bmih->biHeight;

                // The checks above keep every offset below within the int-sized buffers, so it fits size_t
                const byte* pixels = image + static_cast<std::size_t>( pixelsStart - sizeof( bmfh ) );
                for ( int i = 0; i < *height; i++ )
                {
                    const std::size_t sourceRow = static_cast<std::size_t>( *height - i - 1 );
                    const std::size_t destinationRow = static_cast<std::size_t>( i );
                    const byte* src = pixels + sourceRow * static_cast<std::size_t>( pitch );
                    byte* dest = buffer + destinationRow * static_cast<std::size_t>( *width * OUTPUT_BYTES_PER_PIXEL );
                    for ( int j = 0; j < *width; j++, dest += static_cast<std::size_t>( OUTPUT_BYTES_PER_PIXEL ) )
                    {
                        dest[0] = palette[src[j]].rgbRed;
                        dest[1] = palette[src[j]].rgbGreen;
                        dest[2] = palette[src[j]].rgbBlue;
                        dest[3] = OPAQUE_ALPHA;
                    }
                }

                loaded = 1;
			}
		}

		free( image );
	}

	FS_Close( file );
	return loaded;
}
