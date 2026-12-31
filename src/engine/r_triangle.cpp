#include "bloom.h"
#include "client.h"
#include "cse_client_features.h"
#include "engine_apiproxy.h"
#include "cvar.h"
#include "gl_model.h"
#include "glquake.h"
#include "vgui_intwrap2.h"

#include "../common/triangleapi.h"

extern cvar_t gl_fog;
extern int gD3DMode;

void GL_Bind( int texture );
int ScreenTransform( vec_t* point, vec_t* screen );
void WorldTransform( vec_t* screen, vec_t* point );
colorVec R_LightPoint( vec_t* point );
void R_SetFogEnabled( qboolean enabled );
void R_SetFogMode( int mode );

int g_GL_Modes[7] = { GL_TRIANGLES, GL_TRIANGLE_FAN, GL_QUADS, GL_POLYGON, GL_LINES, GL_TRIANGLE_STRIP, GL_QUAD_STRIP };

qboolean g_bFogSkybox = TRUE;
float gGlB;
float gGlR;
float flFogStart;
float flFogDensity;
qboolean g_bUserFogOn;
float flFogEnd;
float flFinalFogColor[4];
float gGlG;
float gGlW;
int gRenderMode;

void R_FogParams( float flDensity, int iFogSkybox )
{
	g_bFogSkybox = iFogSkybox;
	flFogDensity = flDensity;
}

void tri_GL_End()
{
	qglEnd();
}

void tri_GL_TexCoord2f( float u, float v )
{
	qglTexCoord2f( u, v );
}

void tri_GL_Vertex3fv( float* worldPnt )
{
	qglVertex3fv( worldPnt );
}

void tri_GL_Vertex3f( float x, float y, float z )
{
	qglVertex3f( x, y, z );
}

void tri_GL_Color4f( float x, float y, float z, float w )
{
	if ( gRenderMode == kRenderTransAlpha )
		qglColor4ub( (GLubyte)(int)( x * 255.9f ), (GLubyte)(int)( y * 255.9f ), (GLubyte)(int)( z * 255.9f ),
			(GLubyte)(int)( w * 255.0f ) );
	else
		qglColor4f( x * w, y * w, z * w, 1.0f );

	gGlR = x;
	gGlG = y;
	gGlB = z;
	gGlW = w;
}

void tri_GL_Color4ub( byte r, byte g, byte b, byte a )
{
	gGlR = (float)( r * ( 1.0 / 255.0 ) );
	gGlG = (float)( g * ( 1.0 / 255.0 ) );
	gGlB = (float)( b * ( 1.0 / 255.0 ) );
	gGlW = (float)( a * ( 1.0 / 255.0 ) );
	qglColor4f( gGlR, gGlG, gGlB, 1.0f );
}

void tri_GL_Brightness( float x )
{
	qglColor4f( x * gGlR * gGlW, x * gGlG * gGlW, x * gGlB * gGlW, 1.0f );
}

void tri_GL_RenderMode( int mode )
{
	switch ( mode )
	{
	case kRenderNormal:
		qglDisable( GL_BLEND );
		qglDepthMask( GL_TRUE );
		qglShadeModel( GL_FLAT );
		break;
	case kRenderTransColor:
	case kRenderTransTexture:
		qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		qglEnable( GL_BLEND );
		qglShadeModel( GL_SMOOTH );
		break;
	case kRenderTransAlpha:
		qglEnable( GL_BLEND );
		qglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );
		qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		qglShadeModel( GL_SMOOTH );
		qglDepthMask( GL_FALSE );
		break;
	case kRenderTransAdd:
		qglBlendFunc( GL_ONE, GL_ONE );
		qglEnable( GL_BLEND );
		qglDepthMask( GL_FALSE );
		qglShadeModel( GL_SMOOTH );
		break;
	default:
		break;
	}

	gRenderMode = mode;
}

void tri_GetMatrix( const int pname, float* matrix )
{
	qglGetFloatv( pname, matrix );
}

void tri_GL_Begin( int primitiveCode )
{
	VGUI2_ResetCurrentTexture();
	qglBegin( g_GL_Modes[primitiveCode] );
}

int R_TriangleSpriteTexture( model_t* pSpriteModel, int frame )
{
	mspriteframe_t* pSpriteFrame;

	VGUI2_ResetCurrentTexture();

    // The model often comes from an index in a server message.
    if ( !pSpriteModel || pSpriteModel->type != mod_sprite || !pSpriteModel->cache.data )
    {
        return FALSE;
    }

	pSpriteFrame = R_GetSpriteFrame( (msprite_t*)pSpriteModel->cache.data, frame );
	if ( !pSpriteFrame )
		return FALSE;

	GL_Bind( pSpriteFrame->gl_texturenum );
    Bloom_MarkSmoke(Bloom_IsSmoke(*pSpriteModel));
	return TRUE;
}

int tri_ScreenTransform( float* world, float* screen )
{
	return ScreenTransform( world, screen );
}

void tri_WorldTransform( float* screen, float* world )
{
	WorldTransform( screen, world );
}

int tri_BoxinPVS( float* mins, float* maxs )
{
	return PVSNode( cl.worldmodel->nodes, mins, maxs ) != NULL;
}

void tri_LightAtPoint( float* vPos, float* value )
{
	colorVec vLightColor;

	vLightColor = R_LightPoint( vPos );
	value[0] = (float)vLightColor.r;
	value[1] = (float)vLightColor.g;
	value[2] = (float)vLightColor.b;
}

void R_RenderFog( float* flFogColor, float flStart, float flEnd, qboolean bOn )
{
	int i;

	if ( bOn && ( gl_fog.value > 0.0f || CL_IsCseFogLocked() ) )
	{
		g_bUserFogOn = TRUE;
		flFogStart = flStart;
		flFogEnd = flEnd;
		for ( i = 0; i < 3; i++ )
			flFinalFogColor[i] = flFogColor[i] / 255.0f;
		flFinalFogColor[3] = 1.0f;
	}
	else
	{
		g_bUserFogOn = FALSE;
	}
}

void tri_GL_Color4fRendermode( float x, float y, float z, float w, int rendermode )
{
	if ( rendermode == kRenderTransAlpha )
	{
		gGlW = (float)( w * ( 1.0 / 255.0 ) );
		qglColor4f( x, y, z, w );
	}
	else
	{
		qglColor4f( x * w, y * w, z * w, 1.0f );
	}
}

void tri_GL_CullFace( TRICULLSTYLE style )
{
	switch ( style )
	{
	case TRI_FRONT:
		qglEnable( GL_CULL_FACE );
		qglCullFace( GL_FRONT );
		break;
	case TRI_NONE:
		qglDisable( GL_CULL_FACE );
		break;
	}
}

void R_RenderFinalFog()
{
	if ( gD3DMode == 1 )
		return;

	R_SetFogEnabled( TRUE );
	R_SetFogMode( GL_EXP2 );
	qglFogf( GL_FOG_DENSITY, flFogDensity );
	qglHint( GL_FOG_HINT, GL_NICEST );
	qglFogfv( GL_FOG_COLOR, flFinalFogColor );
	qglFogf( GL_FOG_START, flFogStart );
	qglFogf( GL_FOG_END, flFogEnd );
}

triangleapi_t tri = { TRI_API_VERSION, tri_GL_RenderMode, tri_GL_Begin, tri_GL_End, tri_GL_Color4f, tri_GL_Color4ub,
	tri_GL_TexCoord2f, tri_GL_Vertex3fv, tri_GL_Vertex3f, tri_GL_Brightness, tri_GL_CullFace, R_TriangleSpriteTexture,
	tri_ScreenTransform, R_RenderFog, tri_WorldTransform, tri_GetMatrix, tri_BoxinPVS, tri_LightAtPoint,
	tri_GL_Color4fRendermode, R_FogParams };

