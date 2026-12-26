// Loads the voice icons as each map does, with the production loader and the real VGUI1 bitmap.
#include "bitmap_fixture.h"
#include "vgui_bitmap_pixels.h"

namespace {
int missingIcon = -1;
int loads = 0;

BitmapTGA* LoadIconFile()
{
    return loads++ == missingIcon ? nullptr : new BitmapTGA( nullptr, true );
}

BitmapTGA* vgui_LoadTGA( const char* ) { return LoadIconFile(); }
BitmapTGA* vgui_LoadTGANoInvertAlpha( const char* ) { return LoadIconFile(); }
}

#define TRUE 1
constexpr int VOICE_MAX_PLAYERS = 32;

struct {
    unsigned char* COM_LoadFile( const char*, int, int* ) { return nullptr; }
    void COM_ParseFile( char*, char* ) {}
    void COM_FreeFile( void* ) {}
    int pfnSPR_Load( const char* ) { return 1; }
} gEngfuncs;

struct ImagePanel {
    Image* image = nullptr;

    void setImage( Image* newImage ) { image = newImage; }
    void setVisible( bool ) {}
};

struct CVoiceStatus {
    BitmapTGA* m_pLocalBitmap = nullptr;
    BitmapTGA* m_pAckBitmap = nullptr;
    BitmapTGA* m_pSpeakerLabelIcon = nullptr;
    BitmapTGA* m_pScoreboardNeverSpoken = nullptr;
    BitmapTGA* m_pScoreboardNotSpeaking = nullptr;
    BitmapTGA* m_pScoreboardSpeaking = nullptr;
    BitmapTGA* m_pScoreboardSpeaking2 = nullptr;
    BitmapTGA* m_pScoreboardSquelch = nullptr;
    BitmapTGA* m_pScoreboardBanned = nullptr;
    ImagePanel label;
    ImagePanel* m_pLocalLabel = &label;
    float m_VoiceHeadModelHeight = 0;
    int m_VoiceHeadModel = 0;
    ImagePanel button;
    ImagePanel* m_pBanButtons[VOICE_MAX_PLAYERS] = { &button };

    int VidInit();
    void FreeBitmaps();
    void ClearPanelImages();
};

#include "voice.inc"

int main()
{
    constexpr int MAP_COUNT = 20;
    constexpr int ICON_COUNT = 9;
    CVoiceStatus status;
    status.VidInit();
    BitmapTGA* const local = status.m_pLocalBitmap;
    BitmapTGA* const banned = status.m_pScoreboardBanned;
    for ( int map = 1; map <= MAP_COUNT; ++map ) {
        nextSize = 1 + map % 7;
        nextColor = static_cast<unsigned char>( map );
        status.VidInit();
        Require( liveArrays == ICON_COUNT && liveObjects == ICON_COUNT,
            "the icons of an earlier map stayed in memory" );
        // Each painted bitmap creates a texture that is never deleted.
        Require( status.m_pLocalBitmap == local && status.m_pScoreboardBanned == banned,
            "an icon uses another texture" );
        Require( status.label.image == local, "the talking label lost its icon" );
        Require( local->PixelsWide() == nextSize && banned->Pixel( nextSize - 1 ) == nextColor, "an icon is outdated" );
        int red = 0;
        int green = 0;
        int blue = 0;
        int alpha = 0;
        Color color;
        local->getColor( color );
        color.getColor( red, green, blue, alpha );
        Require( red == 255 && alpha == 135, "the talking icon lost its translucency" );
    }

    loads = 0;
    missingIcon = 0;
    status.button.image = status.m_pScoreboardSpeaking;
    status.VidInit();
    Require( !status.m_pLocalBitmap && !status.label.image, "a missing icon is still shown" );
    Require( !status.button.image, "a scoreboard button still shows an icon of the last map" );
    Require( liveArrays == ICON_COUNT - 1 && liveObjects == ICON_COUNT - 1, "a missing icon kept memory" );
    status.FreeBitmaps();
    Require( liveArrays == 0 && liveObjects == 0, "the icons stayed in memory at exit" );
    return EXIT_SUCCESS;
}
