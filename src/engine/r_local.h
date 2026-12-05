#pragma once

// Render declarations for the dedicated engine and its model loader. The software rasterizer that owned most of
// this header has been removed; src/engine/dedicated_render.cpp defines what remains.

#include "model.h"
#include "render.h"
#include "r_shared.h"
#include "d_iface.h"
#include "engine_color.h"
#include "water.h"

#include "../common/dlight.h"

typedef struct
{
	float	fv[3];		// viewspace x, y
} auxvert_t;

extern cvar_t		r_decals;
extern cvar_t		r_wadtextures;

extern qboolean		filterMode;
extern float		filterColorRed;
extern float		filterColorGreen;
extern float		filterColorBlue;
extern float		filterBrightness;

extern int			r_visframecount;
extern mleaf_t*		r_oldviewleaf;
extern int			lightgammatable[1024];

extern int			r_dlightchanged; // which ones changed
extern int			r_dlightactive; // which ones are active

void		R_InitTextures();
void		R_Init();
void		R_MarkLeaves();
void		R_RenderView();
model_t*	R_LoadMapSprite( const char* filename );
void		AllowFog( int allowed );

void		R_PushDlights();
void		R_InitSky();
