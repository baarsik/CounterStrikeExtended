#include "wad.h"
#include "common.h"
#include "conprint.h"
#include "sys.h"

#include <cstddef>
#include <cstring>

#define MAX_WADS 2

constexpr int WAD_LOAD_ON_HUNK = 1;
constexpr int QPIC_HEADER_BYTES = offsetof( qpic_t, data );
constexpr int QPIC_PALETTE_BYTES = sizeof( short ) + 256 * 3; // color count, then RGB entries

typedef struct
{
	qboolean loaded;
	char wadname[32];
	int wad_numlumps;
	lumpinfo_t* wad_lumps;
	byte* wad_base;
} wadlist_t;

static wadlist_t wads[MAX_WADS];

/*
==================
W_CleanupName

Lowercases name and pads with spaces and a terminating 0 to the length of
lumpinfo_t->name.
Used so lumpname lookups can proceed rapidly by comparing 4 chars at a time
Space padding is so names can be printed nicely in tables.
Can safely be performed in place.
==================
*/
void W_CleanupName( char* in, char* out )
{
	int i;
	char c;

	for ( i = 0; i < WAD_LUMP_NAME_BYTES; i++ )
	{
		c = in[i];
		if ( !c )
			break;

		if ( c >= 'A' && c <= 'Z' )
			c += 'a' - 'A';
		out[i] = c;
	}

	for ( ; i < WAD_LUMP_NAME_BYTES; i++ )
		out[i] = 0;
}

/*
=============================================================================

automatic byte swapping

=============================================================================
*/

void SwapPic( qpic_t* pic )
{
	pic->width = LittleLong( pic->width );
	pic->height = LittleLong( pic->height );
}

// Pictures are drawn from their pixels and the palette after them, so both must be inside the file.
// Loading rewrites the directory in place, so the size of a picture must not be inside the directory.
static bool W_IsLumpInFile(const lumpinfo_t* lump, const wadlist_t* wad, int directoryStart, int fileLength) {
    if (lump->filepos < 0 || lump->filepos > fileLength) {
        return false;
    }
    if (lump->type != TYP_QPIC) {
        return true;
    }

    const int available = fileLength - lump->filepos;
    if (available < QPIC_HEADER_BYTES + QPIC_PALETTE_BYTES) {
        return false;
    }
    const int directoryEnd = directoryStart + wad->wad_numlumps * static_cast<int>(sizeof(lumpinfo_t));
    if (lump->filepos < directoryEnd && lump->filepos + QPIC_HEADER_BYTES > directoryStart) {
        return false;
    }
    int size[2];
    memcpy(size, wad->wad_base + lump->filepos, sizeof(size));
    const int width = LittleLong(size[0]);
    const int height = LittleLong(size[1]);
    const int pixelBytes = available - QPIC_HEADER_BYTES - QPIC_PALETTE_BYTES;
    return width >= 0 && height >= 0 && static_cast<long long>(width) * height <= pixelBytes;
}

int W_LoadWadFile( char* filename )
{
	int i, slot;
	int fileLength;
	int validLumps;
	int infotableofs;
	wadlist_t* wad;
	wadinfo_t* header;
	lumpinfo_t* lump_p;

	for ( slot = 0; slot < MAX_WADS; slot++ )
	{
		if ( !wads[slot].loaded )
			break;
	}

	if ( slot == MAX_WADS )
	{
		Con_Printf( "No room for wad %s\n", filename );
		return -1;
	}

	wad = &wads[slot];
	wad->wad_base = COM_LoadFile( filename, WAD_LOAD_ON_HUNK, &fileLength );
	if ( !wad->wad_base )
	{
		if ( slot == 0 )
			Sys_Error( "W_LoadWadFile: couldn't load %s", filename );
		Con_Printf( "WARNING:  W_LoadWadFile, couldn't load %s\n", filename );
		return -1;
	}

	Q_strncpy( wad->wadname, filename, sizeof( wad->wadname ) - 1 );
	wad->wadname[sizeof( wad->wadname ) - 1] = 0;
	wad->loaded = true;

	header = (wadinfo_t*)wad->wad_base;
	if ( fileLength < (int)sizeof( *header )
		|| header->identification[0] != 'W' || header->identification[1] != 'A' || header->identification[2] != 'D'
		|| header->identification[3] != '3' )
		Sys_Error( "Wad file %s doesn't have WAD3 id\n", filename );

	wad->wad_numlumps = LittleLong( header->numlumps );
	infotableofs = LittleLong( header->infotableofs );
    if (infotableofs < 0 || infotableofs > fileLength || wad->wad_numlumps < 0) {
        wad->wad_numlumps = 0;
        infotableofs = 0;
    }
    const int directoryLumps = (fileLength - infotableofs) / static_cast<int>(sizeof(lumpinfo_t));
    if (wad->wad_numlumps > directoryLumps) {
        wad->wad_numlumps = directoryLumps;
    }
	wad->wad_lumps = (lumpinfo_t*)( wad->wad_base + infotableofs );

	validLumps = 0;
	for ( i = 0, lump_p = wad->wad_lumps; i < wad->wad_numlumps; i++, lump_p++ )
	{
		lump_p->filepos = LittleLong( lump_p->filepos );
		lump_p->size = LittleLong( lump_p->size );
		W_CleanupName( lump_p->name, lump_p->name );
        if (!W_IsLumpInFile(lump_p, wad, infotableofs, fileLength)) {
            Con_Printf("WARNING: %s has a damaged lump %.*s\n", filename, WAD_LUMP_NAME_BYTES, lump_p->name);
            continue;
        }
		if ( lump_p->type == TYP_QPIC )
			SwapPic( (qpic_t*)( wad->wad_base + lump_p->filepos ) );
        if (validLumps != i) {
            wad->wad_lumps[validLumps] = *lump_p;
        }
        ++validLumps;
	}
	wad->wad_numlumps = validLumps;

	return slot;
}

void* W_GetLumpName( int wad, char* name )
{
	lumpinfo_t* lump;

	lump = W_GetLumpinfo( wad, name, true );

	return wads[wad].wad_base + lump->filepos;
}

/*
=============
W_GetLumpinfo
=============
*/
lumpinfo_t* W_GetLumpinfo( int wad, char* name, qboolean doerror )
{
	int i;
	lumpinfo_t* lump_p;
	char clean[WAD_LUMP_NAME_BYTES];

	W_CleanupName( name, clean );

	for ( i = 0, lump_p = wads[wad].wad_lumps; i < wads[wad].wad_numlumps; i++, lump_p++ )
	{
		if ( !Q_strncmp( clean, lump_p->name, WAD_LUMP_NAME_BYTES ) )
			return lump_p;
	}

	if ( doerror )
		Sys_Error( "W_GetLumpinfo: %s not found", name );

	return NULL;
}

void* W_GetLumpNum( int wad, int num )
{
	if ( num < 0 || num >= wads[wad].wad_numlumps )
		Sys_Error( "W_GetLumpNum: bad number: %i", num );

	return wads[wad].wad_base + wads[wad].wad_lumps[num].filepos;
}

void W_Shutdown()
{
	int slot;

	for ( slot = 0; slot < MAX_WADS; slot++ )
	{
		if ( !wads[slot].loaded )
			break;
		memset( &wads[slot], 0, sizeof( wads[slot] ) );
	}
}
