#include "blob.h"
#include "common.h"
#include "filesystem.h"

#if !defined( _WIN32 )
#include <dlfcn.h>
#else
#include <assert.h>

#if defined( NDEBUG )
extern "C" _ACRTIMP void __cdecl _wassert( const wchar_t* message, const wchar_t* file, unsigned int line );
#endif

#define LOADBLOB_SOURCE_PATH L"c:\\buildslave\\goldsrc_win32\\build\\GoldSrc\\engine\\LoadBlob.cpp"
#endif

#include <cstdlib>
#include <cstring>

void FreeBlob( BlobFootprint_t* pblobfootprint )
{
#if !defined( _WIN32 )
	if ( !pblobfootprint->m_hDll )
		return;

	dlclose( pblobfootprint->m_hDll );
#else
	FreeLibrary( pblobfootprint->m_hDll );
#endif
}

void* NLoadBlobFile( const char* filename, BlobFootprint_t* pblobfootprint, void* pv, BlobLoadMode_t fLoadAsDll )
{
	char path[2048];
	char localPath[2048];
	void ( *pfnEntry )( void* );

	if ( !fLoadAsDll )
	{
		// Legacy executable blobs contain x86 code and absolute 32-bit addresses.
		// The runtime requires rebuilt DLL modules and rejects blobs before any file access or mapping.
		return nullptr;
	}

#if !defined( _WIN32 )
	if ( strlen( filename ) >= sizeof( path ) )
		abort();
#endif
	strcpy( path, filename );
    if (!g_pFileSystem->GetLocalPath(path, localPath, sizeof(localPath))) {
        pblobfootprint->m_hDll = nullptr;
        return nullptr;
    }

#if !defined( _WIN32 )
	void* hmoduleT = FS_LoadLibrary( localPath );
#else
	HMODULE hmoduleT = LoadLibraryA( localPath );
#endif
	pblobfootprint->m_hDll = hmoduleT;
#if defined( _WIN32 )
	if ( !hmoduleT )
		_wassert( L"NULL != hmoduleT", LOADBLOB_SOURCE_PATH, 90 );
#else
	if ( !hmoduleT )
		return NULL;
#endif

#if !defined( _WIN32 )
	pfnEntry = (void ( * )( void* ))dlsym( hmoduleT, "F" );
#else
	pfnEntry = (void ( * )( void* ))GetProcAddress( hmoduleT, "F" );
#endif
	if ( !pfnEntry )
	{
#if !defined( _WIN32 )
		FreeBlob( pblobfootprint );
#else
		FreeLibrary( hmoduleT );
#endif
		return NULL;
	}

	pfnEntry( pv );
	return hmoduleT;
}

char FIsBlob( const char* )
{
	return 0;
}
