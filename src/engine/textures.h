#pragma once

#include "const.h"

// Opens the WADs of a map. Returns false when one can't be used, which TEX_GetError explains.
qboolean	TEX_InitFromWad( char* path );
void		TEX_AddAnimatingTextures();
// Returns the size of the texture, 0 when no WAD has it, or -1 when it can't be read, which TEX_GetError explains.
int			TEX_LoadLump( char* name, byte* destination, int destinationSize );
// Reports the texture that was loaded last as damaged.
void		TEX_RejectLump( const char* name );
void		TEX_CleanupWadInfo();

// Sets what TEX_GetError explains, and returns false.
qboolean	TEX_Fail( const char* format, ... );
const char*	TEX_GetError();
// The WAD that the last error found damaged, or an empty string when the file itself is not at fault.
const char*	TEX_GetDamagedWad();
