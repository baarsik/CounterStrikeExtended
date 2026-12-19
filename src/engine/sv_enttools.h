#pragma once

// Server entity tools: ent_list, ent_info, ent_getvars, ent_fire and ent_create.
// Off unless sv_enttools_enable is set; see docs/entity-tools.md.

#include "common.h"

void SV_EntTools_Init();

// Handles a clc_stringcmd from a connected player when the entity tools are enabled. Returns false to let
// the command continue to the game library exactly as a stock server would.
bool SV_EntTools_HandleClientCommand( const char* text );

// Called where a late precache or an unprecached SET_MODEL would end the server with Host_Error. While an
// entity tool runs game code it records the resource and returns true, and the caller returns without the
// error; the tool then reports and undoes what it can. Returns false at every other time.
bool SV_EntTools_RefuseLateResource( const char* kind, const char* name );
