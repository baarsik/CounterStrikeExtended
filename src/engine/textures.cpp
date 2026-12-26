#include "textures.h"
#include "wad.h"
#include "bspfile.h"
#include "common.h"
#include "filesystem.h"
#include "conprint.h"
#include "mem.h"
#include "sys.h"

#include <cctype>
#include <climits>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define TEX_MAX_WADS 128
#define TEX_MAX_MIPTEX_NAME 64

typedef struct
{
	lumpinfo_t lump;
	int iTexFile; // index of the wad this texture is located in
} texlumpinfo_t;

int nummiptex;
char miptex[MAX_MAP_TEXTURES][TEX_MAX_MIPTEX_NAME];

FileHandle_t texfiles[TEX_MAX_WADS];
int nTexFiles;

constexpr int WAD_NAME_BYTES = 260;
constexpr int WAD_ERROR_BYTES = 512;
static char s_wadNames[TEX_MAX_WADS][WAD_NAME_BYTES];
static int s_lastLumpWad;
static char s_wadError[WAD_ERROR_BYTES];
static char s_damagedWad[WAD_NAME_BYTES];
texlumpinfo_t* lumpinfo;
int nTexLumps;

void CleanupName( char* in, char* out )
{
	int i;

	for ( i = 0; i < WAD_LUMP_NAME_BYTES; i++ )
	{
		if ( !in[i] )
			break;

        out[i] = (char)toupper( static_cast<unsigned char>( in[i] ) );
	}

	for ( ; i < WAD_LUMP_NAME_BYTES; i++ )
		out[i] = 0;
}

/*
=================
lump_sorters
=================
*/
int lump_sorter( const void* lump1, const void* lump2 )
{
	const texlumpinfo_t* plump1 = (const texlumpinfo_t*)lump1;
	const texlumpinfo_t* plump2 = (const texlumpinfo_t*)lump2;
	int cmp;

    // A full-length lump name has no terminator inside the name field.
    cmp = strncmp( plump1->lump.name, plump2->lump.name, WAD_LUMP_NAME_BYTES );
	if ( cmp < 0 )
		return -1;
	if ( cmp > 0 )
		return 1;
	return 0;
}

qboolean TEX_Fail( const char* format, ... )
{
    va_list values;
    va_start( values, format );
    vsnprintf( s_wadError, sizeof( s_wadError ), format, values );
    va_end( values );
    s_damagedWad[0] = 0;
    return false;
}

static qboolean TEX_FailDamaged( int wad )
{
    TEX_Fail( "%s is damaged", s_wadNames[wad] );
    snprintf( s_damagedWad, sizeof( s_damagedWad ), "%s", s_wadNames[wad] );
    return false;
}

const char* TEX_GetError()
{
    return s_wadError;
}

const char* TEX_GetDamagedWad()
{
    return s_damagedWad;
}

static bool ReadAll( FileHandle_t f, void* buffer, int count )
{
    return FS_Read( buffer, count, 1, f ) == count;
}

void ForwardSlashes( char* pname )
{
	while ( *pname )
	{
		if ( *pname == '\\' )
			*pname = '/';
		pname++;
	}
}

/*
=================
TEX_InitFromWad
=================
*/
qboolean TEX_InitFromWad( char* path )
{
	int i;
	wadinfo_t wadinfo;
	char szTmpPath[1024];
	char* pszWadFile;
	FileHandle_t texfile;
	texlumpinfo_t* lump;
	char wadName[260];
	char wadPath[WAD_NAME_BYTES];

	Q_strncpy( szTmpPath, path, sizeof( szTmpPath ) - 2 );
	szTmpPath[sizeof( szTmpPath ) - 2] = 0;

	// temporary kludge so we don't have to deal with no occurances of a semicolon
	//  in the path name ..
	if ( !strchr( szTmpPath, ';' ) )
		Q_strcat( szTmpPath, ";" );

	for ( pszWadFile = strtok( szTmpPath, ";" ); pszWadFile; pszWadFile = strtok( NULL, ";" ) )
	{
		ForwardSlashes( pszWadFile );

		if ( !COM_FileBase_s( pszWadFile, wadName, sizeof( wadName ) ) )
			return TEX_Fail( "The map has an invalid WAD file name: %s", pszWadFile );

        // The name can have more dots, and without the extension it could be any other file of the player.
        const int pathBytes = snprintf( wadPath, sizeof( wadPath ), "%s.wad", wadName );
        if ( pathBytes < 0 || pathBytes >= static_cast<int>( sizeof( wadPath ) ) )
        {
            return TEX_Fail( "The map has an invalid WAD file name: %s", pszWadFile );
        }

		if ( Q_strstr( wadName, "pldecal" ) || Q_strstr( wadName, "tempdecal" ) )
			continue;

        if ( nTexFiles >= TEX_MAX_WADS )
        {
            return TEX_Fail( "The map uses more than %d WAD files", TEX_MAX_WADS );
        }
		texfiles[nTexFiles] = FS_Open( wadPath, "rb" );
		if ( !texfiles[nTexFiles] )
			return TEX_Fail( "Couldn't open %s, which the map needs", wadPath );

		texfile = texfiles[nTexFiles];
        const int wad = nTexFiles;
        snprintf( s_wadNames[wad], sizeof( s_wadNames[wad] ), "%s", wadPath );
		nTexFiles++;

		Con_DPrintf( "Using WAD File: %s\n", wadPath );

        if ( !ReadAll( texfile, &wadinfo, sizeof( wadinfo ) ) )
        {
            return TEX_FailDamaged( wad );
        }
		if ( Q_strncmp( wadinfo.identification, "WAD2", 4 ) && Q_strncmp( wadinfo.identification, "WAD3", 4 ) )
			return TEX_FailDamaged( wad );

		wadinfo.numlumps = LittleLong( wadinfo.numlumps );
		wadinfo.infotableofs = LittleLong( wadinfo.infotableofs );
        const std::size_t fileSize = FS_Size( texfile );
        if ( wadinfo.numlumps < 0 || wadinfo.infotableofs < 0
             || static_cast<std::size_t>( wadinfo.infotableofs ) > fileSize
             || static_cast<std::size_t>( wadinfo.numlumps ) > ( fileSize - wadinfo.infotableofs ) / sizeof( lumpinfo_t )
             || wadinfo.numlumps > INT_MAX - nTexLumps )
        {
            return TEX_FailDamaged( wad );
        }
        if ( wadinfo.numlumps == 0 )
        {
            continue;
        }

		FS_Seek( texfile, wadinfo.infotableofs, FILESYSTEM_SEEK_HEAD );
        texlumpinfo_t* expanded = (texlumpinfo_t*)Mem_Realloc(
            lumpinfo, sizeof( texlumpinfo_t ) * ( static_cast<std::size_t>( wadinfo.numlumps ) + nTexLumps ) );
        if ( !expanded )
        {
            return TEX_Fail( "Not enough memory to open %s", wadPath );
        }
        lumpinfo = expanded;

		for ( i = 0; i < wadinfo.numlumps; i++ )
		{
			lump = &lumpinfo[nTexLumps];
            if ( !ReadAll( texfile, lump, sizeof( lumpinfo_t ) ) )
            {
                return TEX_FailDamaged( wad );
            }
			CleanupName( lump->lump.name, lump->lump.name );

			lump->lump.filepos = LittleLong( lump->lump.filepos );
			lump->lump.disksize = LittleLong( lump->lump.disksize );
            if ( lump->lump.filepos < 0 || lump->lump.disksize < 0
                 || static_cast<std::size_t>( lump->lump.filepos ) > fileSize
                 || static_cast<std::size_t>( lump->lump.disksize ) > fileSize - lump->lump.filepos )
            {
                // Leave the entry out; its slot is reused by the next lump
                Con_DPrintf( "TEX_InitFromWad: skipping lump outside file in %s\n", wadPath );
                continue;
            }
			lump->iTexFile = wad;

			nTexLumps++;
		}
	}

	qsort( lumpinfo, nTexLumps, sizeof( texlumpinfo_t ), lump_sorter );

	return true;
}

void TEX_CleanupWadInfo()
{
	int i;

	if ( lumpinfo )
	{
		Mem_Free( lumpinfo );
		lumpinfo = NULL;
	}

	for ( i = 0; i < nTexFiles; i++ )
	{
		FS_Close( texfiles[i] );
		texfiles[i] = NULL;
	}

	nTexLumps = 0;
	nTexFiles = 0;
}

int TEX_LoadLump( char* name, byte* dest, int destSize )
{
	texlumpinfo_t key;
	texlumpinfo_t* found;

	CleanupName( name, key.lump.name );

	found = (texlumpinfo_t*)bsearch( &key, lumpinfo, nTexLumps, sizeof( key ), lump_sorter );
	if ( !found )
	{
		Con_SafePrintf( "WARNING: texture lump \"%s\" not found\n", name );
		return 0;
	}

    s_lastLumpWad = found->iTexFile;
	FS_Seek( texfiles[found->iTexFile], found->lump.filepos, FILESYSTEM_SEEK_HEAD );
    if ( found->lump.disksize > destSize
         || !ReadAll( texfiles[found->iTexFile], dest, found->lump.disksize ) )
    {
        TEX_RejectLump( name );
        return -1;
    }
	return found->lump.disksize;
}

void TEX_RejectLump( const char* name )
{
    TEX_FailDamaged( s_lastLumpWad );
    snprintf( s_wadError, sizeof( s_wadError ), "The texture %.*s in %s is damaged", WAD_LUMP_NAME_BYTES, name,
        s_wadNames[s_lastLumpWad] );
}

//==========================================================================


int FindMiptex( char* name )
{
	int i;

	for ( i = 0; i < nummiptex; i++ )
	{
		if ( !Q_strcasecmp( name, miptex[i] ) )
			return i;
	}

	if ( nummiptex == MAX_MAP_TEXTURES )
		Sys_Error( "Exceeded MAX_MAP_TEXTURES" );

	Q_strncpy( miptex[i], name, TEX_MAX_MIPTEX_NAME - 1 );
	miptex[i][TEX_MAX_MIPTEX_NAME - 1] = 0;
	nummiptex++;
	return i;
}

void TEX_AddAnimatingTextures()
{
	int base;
	int i, j, k;
	char name[32];

	base = nummiptex;

	for ( i = 0; i < base; i++ )
	{
		if ( miptex[i][0] != '+' && miptex[i][0] != '-' )
			continue;

		Q_strncpy( name, miptex[i], sizeof( name ) - 1 );
		name[sizeof( name ) - 1] = 0;

		for ( j = 0; j < 20; j++ )
		{
			if ( j < 10 )
				name[1] = (char)( '0' + j );
			else
				name[1] = (char)( 'A' + j - 10 ); // alternate animation

			// see if this name exists in the wadfile
			for ( k = 0; k < nTexLumps; k++ )
			{
				if ( !Q_strcmp( name, lumpinfo[k].lump.name ) )
				{
					FindMiptex( name ); // add to the miptex list
					break;
				}
			}
		}
	}

	if ( nummiptex != base )
		Con_DPrintf( "added %i texture frames\n", nummiptex - base );
}
