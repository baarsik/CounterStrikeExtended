// refresh.h -- public interface to refresh functions
#pragma once

#include "const.h"
#include "mathlib.h"
#include "../common/const.h"

#define NUMVERTEXNORMALS 162

#define STUDIO_RENDER 1
#define STUDIO_EVENTS 2

typedef struct vrect_s
{
	int x, y, width, height;
	vrect_s* pnext;
//  that splits bmodel, or NULL if
//  not split
} vrect_t;

typedef struct
{
	vrect_t vrect;		// subwindow in video for refresh
	// FIXME: not need vrect next field here?
	vrect_t aliasvrect; // scaled Alias version
	int vrectright, vrectbottom; // right & bottom screen coords
	int aliasvrectright, aliasvrectbottom; // scaled Alias versions
	float vrectrightedge; // rightmost right edge we care about,
	//  for use in edge list
	float fvrectx, fvrecty; // for floating-point compares
	float fvrectx_adj, fvrecty_adj; // left and top edges, for clamping
	int vrect_x_adj_shift20; // (vrect.x + 0.5 - epsilon) in the software edge format
	int vrectright_adj_shift20; // (vrectright + 0.5 - epsilon) in the software edge format
	float fvrectright_adj, fvrectbottom_adj; // right and bottom edges, for clamping
	float fvrectright; // rightmost edge, for Alias clamping
	float fvrectbottom; // bottommost edge, for Alias clamping
	float horizontalFieldOfView; // at Z = 1.0, this many X is visible 
	// 2.0 = 90 degrees
	float xOrigin; // should probably allways be 0.5
	float yOrigin; // between be around 0.3 to 0.5

	vec3_t vieworg;
	vec3_t viewangles;

	color24 ambientlight;
	qboolean onlyClientDraws;
} refdef_t;

extern refdef_t r_refdef;

// Where the current view is drawn, as glViewport takes it.
struct ViewRectangle {
    int x;
    int y;
    int width;
    int height;
};

// How far the current view reaches to each side at distance 1.
struct ViewSpread {
    double halfWidth;
    double halfHeight;
};

ViewRectangle R_ViewRectangle();
ViewSpread R_ViewSpread();

#if !defined( CSE_DEDICATED_ENGINE )
// Marks whether R_RenderView is drawing the first (main) view of the frame. The others are insets and views for the
// client library.
void R_SetMainView(bool isMainView);
bool R_IsMainView();

// Whether the view that is being drawn shows the solid world, for the effects that read it, before sky, water and
// everything else.
bool R_DrawsSolidWorldFirst();

// The place and the angles that the view gives an entity with this origin.
void R_PlaceEntity(const vec_t* origin, const struct cl_entity_s& entity, vec_t* place, vec_t* angles);
#endif

extern int r_dointerp;
extern int r_visframecount;

#if defined( CSE_DEDICATED_ENGINE )
struct texture_s;

extern int					r_blend; // Global blending factor for the current entity
extern vec3_t				r_origin;
extern qboolean				r_cache_thrash; // set if thrashing the surface cache
extern struct texture_s*	r_notexture_mip;
extern int					( *D_SurfaceCacheForRes )( int width, int height );
#endif

void		R_ForceCVars( qboolean multiplayer );
void		R_NewMap();

void		R_AllocObjects( int count );
void		R_DestroyObjects();

int			R_GetStudioBounds( const char* name, float* mins, float* maxs );

#if defined( CSE_DEDICATED_ENGINE )
void		R_ParseParticleEffect();
#endif

void		CL_SetDevOverView( refdef_t* view );
