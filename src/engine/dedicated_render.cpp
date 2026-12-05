// swds is the dedicated server engine. The software client renderer was removed, so this file provides the
// render-facing definitions that the retained shared engine code still links against.
//
// swds never initializes the client: CEngineAPI::Run refuses, and Host_Init skips video, drawing and rendering
// when cls.state is ca_dedicated. The client DLL, which receives the triangle, effects and sprite APIs, is never
// loaded. The definitions fall into three groups:
//
// - Retained: code a dedicated server runs. It is kept with its original behaviour.
// - Equivalent: entry points a dedicated server calls, reduced to what their original bodies did when
//   cls.state is ca_dedicated.
// - Unreachable: client-only entry points. They are no-ops that return empty results.

#if defined(__APPLE__)
#include "VGui1NativeRuntime.h"
#endif
#include "vgui_EngineSurface.h"
#include "vgui_int.h"

#include "r_local.h"
#include "draw.h"
#include "screen.h"
#include "client.h"
#include "common.h"
#include "decals.h"
#include "engine_apiproxy.h"
#include "triangleapi.h"
#include "sound.h"
#include "sys.h"
#include "vgui_intwrap2.h"
#include "view.h"
#include "zone.h"

#include <cstddef>
#include <cstring>

void Con_ClearNotify();

extern byte texgammatable[256];
extern qboolean gfCustomBuild;
extern char szCustName[10];

// Retained state. Model loading, PVS marking and status output read these on a dedicated server; the rest keep
// their original zero or default values for the client-only code that names them.

viddef_t vid;
refdef_t r_refdef;
vec3_t r_origin;
vec3_t vpn;
vec3_t vright;
vec3_t vup;
vec3_t modelorg;
cl_entity_t* currententity;

// Model loading reads the pixel size of texture data, which is one palette index per pixel.
int r_pixbytes = 1;
int r_visframecount;
mleaf_t* r_oldviewleaf;
texture_t* r_notexture_mip;
int r_dlightactive;
int r_dlightchanged;

particle_t* active_particles;
particle_t* free_particles;
cl_entity_t* cl_beamentities[MAX_BEAMENTS];
int cl_numbeamentities;

qboolean filterMode;
float filterColorRed = 1.0f;
float filterColorGreen = 1.0f;
float filterColorBlue = 1.0f;
float filterBrightness = 1.0f;

int window_center_x;
int window_center_y;

float scr_con_current;
float scr_fov_value = 90.0f;
float scr_centertime_off;
int scr_copytop;
int clearnotify;
qboolean scr_skipupdate;

// These cvars are never registered on a dedicated server, so their values stay zero; the definitions keep the
// original names, defaults and flags for the shared code that reads them.
cvar_t gl_vsync = { "gl_vsync", "1", 0 };
cvar_t scr_connectmsg = { "scr_connectmsg", "0", 0 };
cvar_t scr_downloading = { "scr_downloading", "-1.0", 0 };
cvar_t scr_graphheight = { "graphheight", "64.0", FCVAR_ARCHIVE };
cvar_t scr_viewsize = { "viewsize", "120", FCVAR_ARCHIVE };
cvar_t r_wadtextures = { "r_wadtextures", "0" };
cvar_t r_decals = { "r_decals", "4096" };
cvar_t sp_decals = { "sp_decals", "4096", FCVAR_ARCHIVE };
cvar_t mp_decals = { "mp_decals", "300", FCVAR_ARCHIVE };
cvar_t r_bmodelinterp = { "r_bmodelinterp", "1" };
cvar_t r_ambient_r = { "r_ambient_r", "0", FCVAR_SPONLY };
cvar_t r_ambient_g = { "r_ambient_g", "0", FCVAR_SPONLY };
cvar_t r_ambient_b = { "r_ambient_b", "0", FCVAR_SPONLY };

// The client DLL is the only consumer of the triangle API, and swds never loads it.
triangleapi_t tri = { TRI_API_VERSION };

// Retained: Host_Init creates the default texture for dedicated servers too, and brush models use it for
// missing textures.
void R_InitTextures() {
    constexpr int NoTextureSize = 16;
    constexpr int NoTextureMipLevels = 4;
    constexpr int NoTexturePixels = NoTextureSize * NoTextureSize;
    constexpr int NoTextureMipPixels = NoTexturePixels + NoTexturePixels / 4 + NoTexturePixels / 16
        + NoTexturePixels / 64;
    constexpr byte CheckerDark = 0;
    constexpr byte CheckerLight = 255;

    r_notexture_mip = (texture_t*)Hunk_AllocName( sizeof( texture_t ) + NoTextureMipPixels, "notexture" );
    r_notexture_mip->width = NoTextureSize;
    r_notexture_mip->height = NoTextureSize;
    r_notexture_mip->offsets[0] = sizeof( texture_t );
    for ( int level = 1; level < NoTextureMipLevels; level++ ) {
        const int previousSize = NoTextureSize >> ( level - 1 );
        r_notexture_mip->offsets[level] = r_notexture_mip->offsets[level - 1] + previousSize * previousSize;
    }

    for ( int level = 0; level < NoTextureMipLevels; level++ ) {
        byte* dest = (byte*)r_notexture_mip + r_notexture_mip->offsets[level];
        const int size = NoTextureSize >> level;
        const int half = size / 2;
        for ( int y = 0; y < size; y++ ) {
            for ( int x = 0; x < size; x++ ) {
                if ( ( y < half ) ^ ( x < half ) ) {
                    *dest++ = CheckerDark;
                } else {
                    *dest++ = CheckerLight;
                }
            }
        }
    }
}

// Retained: decals.wad and model wads are cached through this on a dedicated server.
void Draw_MiptexTexture( cachewad_t* wad, byte* data ) {
    // The last palette entry is pure blue in textures whose index 255 is transparent.
    constexpr int TransparentRedOffset = 765;
    constexpr int TransparentGreenOffset = 766;
    constexpr int TransparentBlueOffset = 767;
    constexpr byte TransparentBlue = 255;
    constexpr int PaletteComponents = 3;

    if ( wad->cacheExtra != sizeof( texture_t ) - sizeof( miptex_t ) ) {
        Sys_Error( "Draw_MiptexTexture: Bad cached wad %s\n", wad->name );
    }

    miptex_t mip;
    Q_memcpy( &mip, data + wad->cacheExtra, sizeof( mip ) );
    texture_t* texture = (texture_t*)data;
    Q_memcpy( texture->name, mip.name, sizeof( texture->name ) );
    texture->width = LittleLong( mip.width );
    texture->height = LittleLong( mip.height );
    texture->anim_total = 0;
    texture->anim_min = 0;
    texture->anim_max = 0;
    texture->anim_next = NULL;
    texture->alternate_anims = NULL;
    for ( int i = 0; i < MIPLEVELS; ++i ) {
        texture->offsets[i] = wad->cacheExtra + LittleLong( mip.offsets[i] );
    }

    int pixels = texture->width * texture->height;
    int mipPixels = pixels + ( pixels >> 4 ) + ( pixels >> 2 ) + ( pixels >> 6 );
#if defined(_WIN64) || defined(__LP64__)
    constexpr unsigned PaletteCountBytes = sizeof( word );
    texture->paloffset = mipPixels + texture->offsets[0] + PaletteCountBytes;
    word paletteColors;
    std::memcpy( &paletteColors, data + mipPixels + sizeof( texture_t ), sizeof( paletteColors ) );
    int colors = paletteColors;
#else
    texture->paloffset = mipPixels + texture->offsets[0] + sizeof( word );
    int colors = *(word*)( data + mipPixels + sizeof( texture_t ) );
#endif
    byte* palette = data + texture->paloffset;
    if ( gfCustomBuild ) {
        Q_strncpy( texture->name, szCustName, sizeof( texture->name ) - 1 );
        texture->name[sizeof( texture->name ) - 1] = 0;
    }
    const bool transparent = palette[TransparentRedOffset] == 0 && palette[TransparentGreenOffset] == 0
        && palette[TransparentBlueOffset] == TransparentBlue;
    texture->name[0] = transparent ? '{' : '}';
    for ( int i = 0; i < colors; ++i ) {
        byte* color = palette + i * PaletteComponents;
        color[0] = texgammatable[color[0]];
        color[1] = texgammatable[color[1]];
        color[2] = texgammatable[color[2]];
    }
}

// Equivalent: the original returned after updating the palette whenever cls.state was ca_dedicated. The palette
// update rebuilds texgammatable, which Draw_MiptexTexture and model loading use.
void SCR_UpdateScreen() {
    V_UpdatePalette();
}

// Equivalent: the original stopped all sounds and returned unless the client was connecting or active.
void SCR_BeginLoadingPlaque( qboolean ) {
    S_StopAllSounds( TRUE );
}

// Equivalent: the original also reset loading-screen flags that only the removed screen code read.
void SCR_EndLoadingPlaque() {
    Con_ClearNotify();
    VGuiWrap2_LoadingFinished( "transition", "" );
}

// Equivalent: the original returned at once when no surface cache was allocated, which is always the case here.
void D_FlushCaches() {
}

// Equivalent: the original returned at once on a dedicated server.
void R_ForceCVars( qboolean ) {
}

// Equivalent: the decal list holds client decals only, so a dedicated server saves none.
int DecalListCreate( DECALLIST* ) {
    return 0;
}

// Equivalent: the original only flagged the software sky for loading.
void R_InitSky() {
}

// Equivalent: the original only released buffers that VID_Init allocated for the client.
void VID_ReleaseBuffers() {
}

// Equivalent: the localization service only replaces text that the client printed in the centre of the screen.
bool SCR_ReplaceCenterText( const char*, const char* ) {
    return false;
}

// Unreachable: client video, drawing and rendering initialization.
extern "C" int VID_Init( unsigned short* ) {
    return 0;
}

extern "C" float GetXMouseAspectRatioAdjustment() {
    return 1.0f;
}

extern "C" float GetYMouseAspectRatioAdjustment() {
    return 1.0f;
}

void Draw_Init() {
}

void SCR_Init() {
}

void R_Init() {
}

void R_NewMap() {
}

void R_RenderView() {
}

void R_PushDlights() {
}

void R_MarkLeaves() {
}

void R_AllocObjects( int ) {
}

void R_DestroyObjects() {
}

void VID_TakeSnapshot( const char* ) {
}

void VID_WriteBuffer( const char* ) {
}

void SCR_CenterPrint( char* ) {
}

void AllowFog( int ) {
}

qboolean LoadTGA( char*, byte*, int, int*, int* ) {
    return FALSE;
}

// Unreachable: 2D drawing for the client HUD, console and net graph.
int Draw_Character( int, int, int, unsigned int ) {
    return 0;
}

int Draw_MessageCharacterAdd( int, int, int, int, int, int, unsigned int ) {
    return 0;
}

int Draw_String( int, int, char* ) {
    return 0;
}

int Draw_StringLen( const char*, unsigned int ) {
    return 0;
}

void Draw_SetTextColor( float, float, float ) {
}

void Draw_ResetTextColor() {
}

void Draw_FillRGBA( int, int, int, int, int, int, int, int ) {
}

void Draw_FillRGBABlend( int, int, int, int, int, int, int, int ) {
}

void Draw_SpriteFrame( mspriteframe_t*, word*, int, int, const wrect_t* ) {
}

void Draw_SpriteFrameHoles( mspriteframe_t*, word*, int, int, const wrect_t* ) {
}

void Draw_SpriteFrameAdditive( mspriteframe_t*, word*, int, int, const wrect_t* ) {
}

void Draw_SpriteFrameGeneric( mspriteframe_t*, word*, int, int, const wrect_t*, int, int, int, int ) {
}

void EnableScissorTest( int, int, int, int ) {
}

void DisableScissorTest() {
}

model_t* R_LoadMapSprite( const char* ) {
    return nullptr;
}

// Unreachable: client decals, temporary entities, particles and beams. The effects API that exposes most of
// these belongs to the client DLL.
void R_DecalShoot( int, int, int, vec_t*, int ) {
}

void R_CustomDecalShoot( texture_t*, int, int, int, vec_t*, int ) {
}

void R_FireCustomDecal( int, int, int, vec_t*, int, float ) {
}

void R_DecalRemoveAll( int ) {
}

void R_DecalRemoveNonPermanent( int ) {
}

void AppendTEntity( cl_entity_t* ) {
}

void R_ParseParticleEffect() {
}

short hlRGB( word*, int ) {
    return 0;
}

short R_LookupColor( unsigned char, unsigned char, unsigned char ) {
    return 0;
}

void R_GetPackedColor( short* packed, short ) {
    *packed = 0;
}

particle_t* R_AllocParticle( void ( * )( particle_t*, float ) ) {
    return nullptr;
}

particle_t* R_TracerParticles( vec_t*, vec_t*, float ) {
    return nullptr;
}

void R_UserTracerParticle( vec_t*, vec_t*, float, int, float, unsigned char, void ( * )( particle_t* ) ) {
}

void R_BlobExplosion( vec_t* ) {
}

void R_Blood( vec_t*, vec_t*, int, int ) {
}

void R_BloodStream( vec_t*, vec_t*, int, int ) {
}

void R_BulletImpactParticles( vec_t* ) {
}

void R_EntityParticles( cl_entity_t* ) {
}

void R_FlickerParticles( vec_t* ) {
}

void R_Implosion( vec_t*, float, int, float ) {
}

void R_LargeFunnel( vec_t*, int ) {
}

void R_LavaSplash( vec_t* ) {
}

void R_ParticleBurst( vec_t*, int, int, float ) {
}

void R_ParticleExplosion( vec_t* ) {
}

void R_ParticleExplosion2( vec_t*, int, int ) {
}

void R_RocketTrail( vec_t*, vec_t*, int ) {
}

void R_RunParticleEffect( vec_t*, vec_t*, int, int ) {
}

void R_ShowLine( vec_t*, vec_t* ) {
}

void R_SparkStreaks( vec_t*, int, int, int ) {
}

void R_StreakSplash( vec_t*, vec_t*, int, int, float, int, int ) {
}

void R_TeleportSplash( vec_t* ) {
}

BEAM* R_BeamCirclePoints( int, vec_t*, vec_t*, int, float, float, float, float, float, int, float, float, float,
    float ) {
    return nullptr;
}

BEAM* R_BeamEntPoint( int, vec_t*, int, float, float, float, float, float, int, float, float, float, float ) {
    return nullptr;
}

BEAM* R_BeamEnts( int, int, int, float, float, float, float, float, int, float, float, float, float ) {
    return nullptr;
}

BEAM* R_BeamFollow( int, int, float, float, float, float, float, float ) {
    return nullptr;
}

BEAM* R_BeamLightning( vec_t*, vec_t*, int, float, float, float, float, float ) {
    return nullptr;
}

BEAM* R_BeamPoints( vec_t*, vec_t*, int, float, float, float, float, float, int, float, float, float, float ) {
    return nullptr;
}

BEAM* R_BeamRing( int, int, int, float, float, float, float, float, int, float, float, float, float ) {
    return nullptr;
}

void R_BeamKill( int ) {
}

void R_KillDeadBeams( int ) {
}

// Unreachable: VGUI1 engine surface and native font pages. No EngineSurface instance exists in this image.
void EngineSurface::freeEngineSurface() {
}

void EngineSurface::refreshFileTextures() {
}

bool EngineSurface::deleteTexture( int ) {
    return false;
}

#if defined(__APPLE__)
namespace cse_vgui1_native {
bool UploadEngineFontPage( IEngineSurface*, int, const unsigned char*, std::size_t ) noexcept {
    return false;
}

bool RetireEngineFontPage( IEngineSurface*, int, bool ) noexcept {
    return false;
}
} // namespace cse_vgui1_native
#endif

void VGui_ViewportPaintBackground( int* ) {
}
