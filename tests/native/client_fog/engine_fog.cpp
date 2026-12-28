// The engine's part of the fog: what the client library sets, and whether it is drawn.
#include "cse_client_features.h"

#include "client.h"
#include "cvar.h"

extern cvar_t gl_fog;
qboolean g_bFogSkybox = TRUE;
qboolean g_bUserFogOn;
float flFogStart;
float flFogEnd;
float flFogDensity;
float flFinalFogColor[4];

#include "engine_fog.inc"
