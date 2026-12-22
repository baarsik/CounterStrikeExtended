// Loads many banners into one label with the production loader and the real VGUI1 bitmap.
#include "VGUI.h"
#include "VGUI_Bitmap.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace {
int liveArrays = 0;
int liveObjects = 0;
int nextSize = 1;
unsigned char nextColor = 0;
bool resolutionFileExists = true;

void Require( bool condition, const char* message )
{
    if ( !condition ) {
        std::fprintf( stderr, "%s\n", message );
        std::exit( EXIT_FAILURE );
    }
}

void* Allocate( std::size_t bytes, int& live )
{
    void* memory = std::malloc( bytes ? bytes : 1 );
    if ( !memory ) {
        std::abort();
    }
    ++live;
    return memory;
}

void Release( void* memory, int& live )
{
    if ( memory ) {
        --live;
        std::free( memory );
    }
}
}

// Bitmap pixels are the only arrays here, and bitmaps are the only objects.
void* operator new( std::size_t bytes ) { return Allocate( bytes, liveObjects ); }
void* operator new[]( std::size_t bytes ) { return Allocate( bytes, liveArrays ); }
void operator delete( void* memory ) noexcept { Release( memory, liveObjects ); }
void operator delete[]( void* memory ) noexcept { Release( memory, liveArrays ); }
void operator delete( void* memory, std::size_t ) noexcept { Release( memory, liveObjects ); }
void operator delete[]( void* memory, std::size_t ) noexcept { Release( memory, liveArrays ); }

namespace vgui {
struct FileInputStream {
    FileInputStream( const char*, bool ) {}
    void close() {}
};

// Stands for the file loader: a size of zero is a file that is missing or damaged.
class BitmapTGA : public Bitmap {
public:
    BitmapTGA( FileInputStream*, bool )
    {
        if ( nextSize ) {
            setSize( nextSize, nextSize );
            for ( int index = 0; index < nextSize; ++index ) {
                setRGBA( index, index, nextColor, nextColor, nextColor, nextColor );
            }
        }
    }
    int Pixel( int position ) { return _rgba ? _rgba[4 * ( position * PixelsWide() + position )] : -1; }
    int PixelsWide()
    {
        int wide = 0;
        int tall = 0;
        getSize( wide, tall );
        return wide;
    }
};
}
using namespace vgui;

struct {
    const char* pfnGetGameDirectory() { return "valve"; }
} gEngfuncs;

#define XRES( x ) ( x )
#define YRES( y ) ( y )

BitmapTGA* LoadTGAForRes( const char* )
{
    return resolutionFileExists ? new BitmapTGA( nullptr, true ) : nullptr;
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
