#include "bloom.h"
#include "glquake.h"
#include "client.h"
#include "gl_model.h"
#include "render.h"
#include "pm_defs.h"
#include "cvar.h"
#include "common.h"
#include "conprint.h"
#include "mem.h"
#include "soft_smoke.h"
#include "sys.h"
#include "../common/r_studioint.h"
#include <cmath>

typedef struct
{
	cl_entity_t* pEnt;
	float distance;
} transObjRef;

int maxTransObjs;
transObjRef* transObjects;
int numTransObjs;
float r_blend;
extern cl_entity_t* currententity;
extern vec3_t r_entorigin, r_origin;
extern cvar_t r_drawentities, r_traceglow;
extern qboolean g_bUserFogOn;

float* R_GetAttachmentPoint( int entity, int attachment );
void R_DrawBrushModel( cl_entity_t* entity );
void R_DrawSpriteModel( cl_entity_t* entity );
void R_DrawAliasModel( cl_entity_t* entity );
void GL_DisableMultitexture();
void R_SetFogEnabled( qboolean enabled );

void R_AllocObjects( int nMax )
{
	if ( transObjects )
		Con_Printf( "Transparent objects reallocate\n" );

	transObjects = (transObjRef*)Mem_Malloc( sizeof( transObjRef ) * nMax );
	Q_memset( transObjects, 0, sizeof( transObjRef ) * nMax );

	maxTransObjs = nMax;
}

void R_DestroyObjects()
{
	if ( transObjects )
	{
		Mem_Free( transObjects );
		transObjects = NULL;
	}

	maxTransObjs = 0;
}

void AddTEntity( cl_entity_t* pEnt )
{
	int i;
	float dist;
	vec3_t v;

	if ( numTransObjs >= maxTransObjs )
		Sys_Error( "AddTentity: Too many objects" );

	if ( pEnt->model && pEnt->model->type == mod_brush && pEnt->curstate.rendermode == kRenderTransAlpha )
	{
		dist = 1E9F;
	}
	else
	{
		VectorAdd( pEnt->model->maxs, pEnt->model->mins, v );
		VectorScale( v, 0.5f, v );
		VectorAdd( v, pEnt->origin, v );
		VectorSubtract( r_origin, v, v );

		dist = DotProduct( v, v );
	}

	i = numTransObjs;
	while ( i > 0 && dist > transObjects[i - 1].distance )
	{
		transObjects[i].pEnt = transObjects[i - 1].pEnt;
		transObjects[i].distance = transObjects[i - 1].distance;
		i--;
	}

	transObjects[i].pEnt = pEnt;
	transObjects[i].distance = dist;
	numTransObjs++;
}

void AppendTEntity( cl_entity_t* pEnt )
{
	vec3_t v;

	if ( numTransObjs >= maxTransObjs )
		Sys_Error( "AddTentity: Too many objects" );

	VectorAdd( pEnt->model->maxs, pEnt->model->mins, v );
	VectorScale( v, 0.5f, v );
	VectorAdd( v, pEnt->origin, v );
	VectorSubtract( r_origin, v, v );

	transObjects[numTransObjs].pEnt = pEnt;
	transObjects[numTransObjs].distance = DotProduct( v, v );
	numTransObjs++;
}

float GlowBlend( cl_entity_t* pEntity )
{
	vec3_t tmp;
	float dist, brightness;
	pmtrace_t trace;

	VectorSubtract( r_entorigin, r_origin, tmp );
	dist = Length( tmp );

	pmove->usehull = 2;
	if ( r_traceglow.value )
		trace = PM_PlayerTrace( r_origin, r_entorigin, PM_GLASS_IGNORE, -1 );
	else
		trace = PM_PlayerTrace( r_origin, r_entorigin, PM_GLASS_IGNORE | PM_STUDIO_IGNORE, -1 );

	if ( ( 1.0 - trace.fraction ) * dist > 8.0 )
		return 0.0f;

	if ( pEntity->curstate.renderfx == kRenderFxNoDissipation )
	{
		// renderamt is a full int on the client; keep the glow blend in the 0..1 range.
		constexpr int fullRenderAmount = 255;
		int renderAmount = pEntity->curstate.renderamt;
		if ( renderAmount < 0 )
		{
			renderAmount = 0;
		}
		else if ( renderAmount > fullRenderAmount )
		{
			renderAmount = fullRenderAmount;
		}
		return (float)( renderAmount * ( 1.0 / fullRenderAmount ) );
	}

	// UNDONE: Tweak these magic numbers (19000 - falloff & 200 - sprite size)
	brightness = (float)( 19000.0 / ( dist * dist ) );
	if ( brightness < 0.05 )
		brightness = 0.05f;

	pEntity->curstate.scale = (float)( dist * 0.005 );

	if ( brightness > 1.0f )
		return 1.0f;
	return brightness;
}

void RotatedBBox( vec_t* mins, vec_t* maxs, vec_t* angles, vec_t* tmins, vec_t* tmaxs )
{
	int i;
	float v, max;

	if ( !angles[0] && !angles[1] && !angles[2] )
	{
		VectorCopy( mins, tmins );
		VectorCopy( maxs, tmaxs );
		return;
	}

	max = 0.0f;
	for ( i = 0; i < 3; i++ )
	{
		v = fabsf( mins[i] );
		if ( v > max )
			max = v;
		v = fabsf( maxs[i] );
		if ( v > max )
			max = v;
	}

	for ( i = 0; i < 3; i++ )
	{
		tmins[i] = -max;
		tmaxs[i] = max;
	}
}

void R_DrawTEntitiesOnList( qboolean clientOnly )
{
	int i, j;
	float* pAttachment;

	if ( !r_drawentities.value )
		return;

	if ( !clientOnly )
	{
		for ( i = 0; i < numTransObjs; i++ )
		{
			R_SetFogEnabled( FALSE );

			currententity = transObjects[i].pEnt;

			r_blend = (float)CL_FxBlend( currententity );
			if ( r_blend <= 0.0f )
				continue;

			r_blend = (float)( r_blend * ( 1.0 / 255.0 ) );

			if ( currententity->curstate.rendermode == kRenderGlow && currententity->model->type != mod_sprite )
				Con_DPrintf( "Non-sprite set to glow!\n" );

			switch ( currententity->model->type )
			{
			case mod_brush:
				if ( g_bUserFogOn && currententity->curstate.rendermode != kRenderGlow
					 && currententity->curstate.rendermode != kRenderTransAdd )
					R_SetFogEnabled( TRUE );

				R_DrawBrushModel( currententity );
				break;

			case mod_sprite:
				if ( currententity->curstate.body )
				{
					pAttachment = R_GetAttachmentPoint( currententity->curstate.skin, currententity->curstate.body );
                    VectorCopy(pAttachment ? pAttachment : currententity->origin, r_entorigin);
				}
				else
				{
					VectorCopy( currententity->origin, r_entorigin );
				}

				if ( currententity->curstate.rendermode == kRenderGlow )
					r_blend = GlowBlend( currententity ) * r_blend;

                if (r_blend != 0.0f) {
                    // Of explosions, for example.
                    Bloom_MarkSmoke(currententity->curstate.rendermode == kRenderTransAlpha);
                    R_DrawSpriteModel(currententity);
                    Bloom_MarkSmoke(false);
                }
				break;

			case mod_alias:
				R_DrawAliasModel( currententity );
				break;

			case mod_studio:
				if ( !currententity->curstate.renderamt )
					break;

				if ( currententity->player )
				{
					pStudioAPI->StudioDrawPlayer( STUDIO_RENDER | STUDIO_EVENTS,
						&cl.frames[cl.parsecount & CL_UPDATE_MASK].playerstate[currententity->index - 1] );
					break;
				}

				if ( currententity->curstate.movetype == MOVETYPE_FOLLOW )
				{
					for ( j = 0; j < numTransObjs; j++ )
					{
						if ( transObjects[j].pEnt->index == currententity->curstate.aiment )
							break;
					}

					if ( j == numTransObjs )
						break;

					currententity = transObjects[j].pEnt;
					if ( currententity->player )
						pStudioAPI->StudioDrawPlayer(
							0, &cl.frames[cl.parsecount & CL_UPDATE_MASK].playerstate[currententity->index - 1] );
					else
						pStudioAPI->StudioDrawModel( 0 );
					currententity = transObjects[i].pEnt;
				}

				pStudioAPI->StudioDrawModel( STUDIO_RENDER | STUDIO_EVENTS );
				break;

			default:
				break;
			}
		}
	}

	GL_DisableMultitexture();
	qglEnable( GL_ALPHA_TEST );
	qglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );

	if ( g_bUserFogOn )
		R_SetFogEnabled( FALSE );
	SoftSmoke_BeginView();
	ClientDLL_DrawTransparentTriangles();
    Bloom_MarkSmoke(false);
	SoftSmoke_DrawView();
	if ( g_bUserFogOn )
		R_SetFogEnabled( TRUE );

	numTransObjs = 0;
	r_blend = 1.0f;
}

