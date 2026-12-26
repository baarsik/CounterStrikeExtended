// Counts the live VGUI1 bitmaps and pixel buffers of a test and stands for the TGA loader.
#pragma once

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
