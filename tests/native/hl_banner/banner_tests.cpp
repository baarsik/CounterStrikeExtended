// Loads many banners into one label with the production loader and the real VGUI1 bitmap.
#include "bitmap_fixture.h"
#include "vgui_bitmap_pixels.h"

namespace {
bool resolutionFileExists = true;
}

struct {
    const char* pfnGetGameDirectory() { return "valve"; }
} gEngfuncs;

#define XRES( x ) ( x )
#define YRES( y ) ( y )

BitmapTGA* LoadTGAForRes( const char* )
{
    return resolutionFileExists ? new BitmapTGA( nullptr, true ) : nullptr;
}

// The image is not in the game's search paths.
BitmapTGA* vgui_LoadTGA( const char* )
{
    return nullptr;
}

struct CImageLabel {
    BitmapTGA* m_pTGA = nullptr;
    Image* image = nullptr;
    int wide = 0;

    void setSize( int newWide, int ) { wide = newWide; }
    void setImage( Image* newImage ) { image = newImage; }
    void LoadImage( const char* name );
};

#include "banner.inc"

int main()
{
    constexpr int BANNER_COUNT = 100;
    CImageLabel label;
    label.LoadImage( "banner.tga" );
    BitmapTGA* const first = label.m_pTGA;
    for ( int count = 1; count <= BANNER_COUNT; ++count ) {
        nextSize = 1 + count % 7;
        nextColor = static_cast<unsigned char>( count );
        resolutionFileExists = count % 2 == 0;
        label.LoadImage( "banner.tga" );
        // Each painted bitmap creates a texture that is never deleted, so the label must keep its first one.
        Require( label.m_pTGA == first && label.image == first, "a banner uses another texture" );
        Require( label.wide == nextSize && first->PixelsWide() == nextSize, "a banner has the wrong size" );
        Require( first->Pixel( nextSize - 1 ) == nextColor, "a banner shows the pixels of another" );
        Require( liveArrays == 1 && liveObjects == 1, "a replaced banner stayed in memory" );
    }

    nextSize = 0;
    label.LoadImage( "missing.tga" );
    Require( label.wide == 0 && first->Pixel( 0 ) == -1, "a missing banner shows the previous one" );
    Require( liveArrays == 0 && liveObjects == 1, "a missing banner kept memory" );
    nextSize = 4;
    label.LoadImage( "banner.tga" );
    Require( label.wide == 4 && first->Pixel( 3 ) == nextColor, "a banner after a missing one is not shown" );
    return EXIT_SUCCESS;
}
