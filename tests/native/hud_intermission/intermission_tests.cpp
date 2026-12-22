// Starts a map while the previous map's intermission is still shown, with the production CHud::VidInit.
#include <cstdio>
#include <cstdlib>
#include <cstring>

using HSPRITE = int;
constexpr int MAX_SPRITE_NAME_LENGTH = 24;
constexpr int ScreenWidth = 1280;
constexpr int ScreenHeight = 720;

struct wrect_t {
    int left;
    int right;
    int top;
    int bottom;
};
struct client_sprite_t {
    char szName[64];
    char szSprite[64];
    int hspr;
    int iRes;
    wrect_t rc;
};
struct SCREENINFO {
    int iSize;
};

client_sprite_t* SPR_GetList( const char*, int* count )
{
    *count = 0;
    return nullptr;
}
HSPRITE SPR_Load( const char* ) { return 1; }
void GetScreenInfo( SCREENINFO* ) {}

struct {
    client_sprite_t* ( *pfnSPR_GetList )( const char*, int* ) = SPR_GetList;
} gEngfuncs;

struct Viewport {
    int menusHidden = 0;
    int scoreboardsHidden = 0;
    int spectatorUpdates = 0;

    void HideCommandMenu() { ++menusHidden; }
    void HideAllVGUIMenu() { ++menusHidden; }
    void HideScoreBoard() { ++scoreboardsHidden; }
    void UpdateSpectatorPanel() { ++spectatorUpdates; }
};
Viewport* gViewPort;
Viewport* gViewPortInterface;

struct Element {
    void VidInit() {}
};
Element* GetClientVoiceMgr()
{
    static Element element;
    return &element;
}
Element* GetClientVoiceHud() { return GetClientVoiceMgr(); }
void NativeRadar_VidInit() {}
struct ParticleMan {
    void ResetParticles() {}
};
ParticleMan* g_pParticleMan;
constexpr int _font = 0;
int HudTextFont( int font ) { return font; }
namespace vgui2 {
struct Surface {
    int GetFontTall( int ) { return 10; }
};
Surface* surface()
{
    static Surface instance;
    return &instance;
}
}

struct CHud {
    SCREENINFO m_scrinfo;
    HSPRITE m_hsprLogo;
    HSPRITE m_hsprCursor;
    int m_iRes;
    client_sprite_t* m_pSpriteList;
    int m_iSpriteCount;
    int m_iSpriteCountAllRes;
    HSPRITE* m_rghSprites;
    wrect_t* m_rgrcRects;
    char* m_rgszSpriteNames;
    int m_HUD_number_0;
    int m_iFontHeight;
    int m_iFontEngineHeight;
    float m_flCheatCheckTime;
    float m_flExpensiveCheckTime;
    int m_iIntermission;
    Element m_Ammo, m_Health, m_Spectator, m_Geiger, m_Train, m_Battery, m_Flash, m_Message, m_StatusBar;
    Element m_DeathNotice, m_SayText, m_Menu, m_AmmoSecondary, m_TextMessage, m_StatusIcons, m_NightVision;
    Element m_sniperScope, m_accountBalance, m_roundTimer, m_progressBar, m_careerTaskTimer, m_scenarioStatus;
    Element m_matchBar, m_serverElements, m_VGUI2Print;

    int GetSpriteIndex( const char* ) { return 0; }
    wrect_t GetSpriteRect( int ) { return {}; }
    void UpdateScreenInfo() {}
    void VidInit();
    void LeaveIntermission();
};

#include "hud.inc"

namespace {
void Require( bool condition, const char* message )
{
    if ( !condition ) {
        std::fprintf( stderr, "%s\n", message );
        std::exit( EXIT_FAILURE );
    }
}
}

int main()
{
    static CHud hud;

    // The first map starts before the menus exist.
    hud.m_iIntermission = 1;
    hud.VidInit();
    Require( !hud.m_iIntermission, "an intermission without menus did not end" );

    Viewport viewport;
    gViewPort = &viewport;
    gViewPortInterface = &viewport;
    hud.VidInit();
    Require( !viewport.menusHidden && !viewport.scoreboardsHidden, "a map start without an intermission hid menus" );

    hud.m_iIntermission = 1;
    hud.VidInit();
    Require( !hud.m_iIntermission, "the intermission of the previous map did not end" );
    Require( viewport.menusHidden == 1 && viewport.scoreboardsHidden == 1, "the previous map's scoreboard stayed" );
    return EXIT_SUCCESS;
}
