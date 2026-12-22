#include "hashpak.h"
#include "common.h"
#include "conprint.h"
#include "crc.h"
#include "mem.h"
#include "sys.h"
#include "cmd.h"
#include "cvar.h"

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>

#define HASHPAK_VERSION 1

#define MAX_HASHPAK_FILE_ENTRIES 32768
#define MAX_HASHPAK_LUMP_SIZE ( 128 * 1024 )

typedef struct hash_pack_entry_s
{
	resource_t resource;
	int nOffset;
	int nFileLength;
} hash_pack_entry_t;

typedef struct hash_pack_directory_s
{
	int nEntries;
	hash_pack_entry_t* p_rgEntries;
} hash_pack_directory_t;

typedef struct hash_pack_header_s
{
	char szFileStamp[4];
	int version;
	int nDirectoryOffset;
} hash_pack_header_t;

typedef struct hash_pack_queue_s
{
	char* pakname;
	resource_t resource;
	int datasize;
	void* data;
	hash_pack_queue_s* next;
} hash_pack_queue_t;

hash_pack_queue_t* gp_hpak_queue;
hash_pack_directory_t hash_pack_dir;
hash_pack_header_t hash_pack_header;

extern cvar_t hpk_maxsize;

namespace {
// HPAK v1 stores the Win32 resource record, including two unused 32-bit pointer
// slots. Native resource_t and hash_pack_entry_t are only in-memory storage.
constexpr int HpakDiskIntegerBytes = 4;
constexpr int HpakDiskHeaderBytes = 12;
constexpr int HpakDiskEntryBytes = 144;
constexpr int HpakDiskTypeOffset = 64;
constexpr int HpakDiskIndexOffset = 68;
constexpr int HpakDiskDownloadSizeOffset = 72;
constexpr int HpakDiskFlagsOffset = 76;
constexpr int HpakDiskDigestOffset = 77;
constexpr int HpakDiskPlayerOffset = 93;
constexpr int HpakDiskReservedOffset = 94;
constexpr int HpakDiskLumpOffset = 136;
constexpr int HpakDiskLumpSizeOffset = 140;

static_assert(sizeof(int) == HpakDiskIntegerBytes, "HPAK native integers must hold signed 32-bit values");
static_assert(sizeof(resource_t::szFileName) == HpakDiskTypeOffset, "HPAK v1 filename width changed");
static_assert(sizeof(resource_t::rgucMD5_hash) == MD5_DIGEST_BYTES, "HPAK v1 digest width changed");
static_assert(sizeof(resource_t::rguc_reserved) == 32, "HPAK v1 reserved width changed");

std::int32_t HPAK_DecodeInteger(const byte* input) {
    const std::uint32_t bits = static_cast<std::uint32_t>(input[0])
        | (static_cast<std::uint32_t>(input[1]) << 8)
        | (static_cast<std::uint32_t>(input[2]) << 16)
        | (static_cast<std::uint32_t>(input[3]) << 24);
    std::int32_t value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void HPAK_EncodeInteger(byte* output, std::int32_t value) {
    const std::uint32_t bits = static_cast<std::uint32_t>(value);
    for (int index = 0; index < HpakDiskIntegerBytes; ++index) {
        output[index] = static_cast<byte>(bits >> (index * 8));
    }
}

bool HPAK_ReadHeader(FileHandle_t file, hash_pack_header_t* header) {
    byte record[HpakDiskHeaderBytes];
    if (FS_Read(record, HpakDiskHeaderBytes, 1, file) != HpakDiskHeaderBytes) {
        return false;
    }
    std::memcpy(header->szFileStamp, record, sizeof(header->szFileStamp));
    header->version = HPAK_DecodeInteger(record + HpakDiskIntegerBytes);
    header->nDirectoryOffset = HPAK_DecodeInteger(record + HpakDiskIntegerBytes * 2);
    return true;
}

bool HPAK_WriteHeader(FileHandle_t file, const hash_pack_header_t& header) {
    byte record[HpakDiskHeaderBytes] = {};
    std::memcpy(record, header.szFileStamp, sizeof(header.szFileStamp));
    HPAK_EncodeInteger(record + HpakDiskIntegerBytes, header.version);
    HPAK_EncodeInteger(record + HpakDiskIntegerBytes * 2, header.nDirectoryOffset);
    return FS_Write(record, HpakDiskHeaderBytes, 1, file) == HpakDiskHeaderBytes;
}

bool HPAK_WriteCount(FileHandle_t file, int count) {
    byte record[HpakDiskIntegerBytes];
    HPAK_EncodeInteger(record, count);
    return FS_Write(record, HpakDiskIntegerBytes, 1, file) == HpakDiskIntegerBytes;
}

bool HPAK_ReadCount(FileHandle_t file, const hash_pack_header_t& header, int* count, bool allowEmpty = false) {
    const unsigned int fileBytes = FS_Size(file);
    if (header.nDirectoryOffset < HpakDiskHeaderBytes
        || static_cast<unsigned int>(header.nDirectoryOffset) > fileBytes
        || fileBytes - header.nDirectoryOffset < HpakDiskIntegerBytes) {
        return false;
    }
    FS_Seek(file, header.nDirectoryOffset, FILESYSTEM_SEEK_HEAD);
    byte record[HpakDiskIntegerBytes];
    if (FS_Read(record, HpakDiskIntegerBytes, 1, file) != HpakDiskIntegerBytes) {
        return false;
    }
    *count = HPAK_DecodeInteger(record);
    const int minimumCount = allowEmpty ? 0 : 1;
    if (*count < minimumCount || *count > MAX_HASHPAK_FILE_ENTRIES) {
        return false;
    }
    const unsigned int remainingBytes = fileBytes - header.nDirectoryOffset - HpakDiskIntegerBytes;
    return static_cast<unsigned int>(*count) <= remainingBytes / HpakDiskEntryBytes;
}

bool HPAK_ReadEntries(FileHandle_t file, hash_pack_directory_t* directory) {
    const unsigned int afterCount = FS_Tell(file);
    if (afterCount < HpakDiskHeaderBytes + HpakDiskIntegerBytes) {
        return false;
    }
    const unsigned int dataEnd = afterCount - HpakDiskIntegerBytes;
    for (int index = 0; index < directory->nEntries; ++index) {
        byte record[HpakDiskEntryBytes];
        if (FS_Read(record, HpakDiskEntryBytes, 1, file) != HpakDiskEntryBytes) {
            return false;
        }
        const int type = HPAK_DecodeInteger(record + HpakDiskTypeOffset);
        const int offset = HPAK_DecodeInteger(record + HpakDiskLumpOffset);
        const int length = HPAK_DecodeInteger(record + HpakDiskLumpSizeOffset);
        if (type < t_sound || type > t_world || offset < HpakDiskHeaderBytes
            || length < 0 || length > MAX_HASHPAK_LUMP_SIZE
            || static_cast<unsigned int>(offset) > dataEnd
            || static_cast<unsigned int>(length) > dataEnd - offset) {
            return false;
        }
        hash_pack_entry_t& entry = directory->p_rgEntries[index];
        resource_t& resource = entry.resource;
        std::memset(&entry, 0, sizeof(entry));
        std::memcpy(resource.szFileName, record, sizeof(resource.szFileName));
        resource.type = static_cast<resourcetype_t>(type);
        resource.nIndex = HPAK_DecodeInteger(record + HpakDiskIndexOffset);
        resource.nDownloadSize = HPAK_DecodeInteger(record + HpakDiskDownloadSizeOffset);
        resource.ucFlags = record[HpakDiskFlagsOffset];
        std::memcpy(resource.rgucMD5_hash, record + HpakDiskDigestOffset, sizeof(resource.rgucMD5_hash));
        resource.playernum = record[HpakDiskPlayerOffset];
        std::memcpy(resource.rguc_reserved, record + HpakDiskReservedOffset, sizeof(resource.rguc_reserved));
        // Serialized linked-list pointers and padding have no lifetime in this process.
        entry.nOffset = offset;
        entry.nFileLength = length;
    }
    return true;
}

bool HPAK_WriteEntries(FileHandle_t file, const hash_pack_directory_t& directory) {
    if (!HPAK_WriteCount(file, directory.nEntries)) {
        return false;
    }
    for (int index = 0; index < directory.nEntries; ++index) {
        const hash_pack_entry_t& entry = directory.p_rgEntries[index];
        const resource_t& resource = entry.resource;
        byte record[HpakDiskEntryBytes] = {};
        std::memcpy(record, resource.szFileName, sizeof(resource.szFileName));
        HPAK_EncodeInteger(record + HpakDiskTypeOffset, resource.type);
        HPAK_EncodeInteger(record + HpakDiskIndexOffset, resource.nIndex);
        HPAK_EncodeInteger(record + HpakDiskDownloadSizeOffset, resource.nDownloadSize);
        record[HpakDiskFlagsOffset] = resource.ucFlags;
        std::memcpy(record + HpakDiskDigestOffset, resource.rgucMD5_hash, sizeof(resource.rgucMD5_hash));
        record[HpakDiskPlayerOffset] = resource.playernum;
        std::memcpy(record + HpakDiskReservedOffset, resource.rguc_reserved, sizeof(resource.rguc_reserved));
        HPAK_EncodeInteger(record + HpakDiskLumpOffset, entry.nOffset);
        HPAK_EncodeInteger(record + HpakDiskLumpSizeOffset, entry.nFileLength);
        if (FS_Write(record, HpakDiskEntryBytes, 1, file) != HpakDiskEntryBytes) {
            return false;
        }
    }
    return true;
}

bool HPAK_CopyFileChunk(FileHandle_t destination, FileHandle_t source, unsigned int bytes) {
    constexpr int CopyBufferBytes = 1024;
    byte buffer[CopyBufferBytes];
    while (bytes > 0) {
        const int chunkBytes = bytes < CopyBufferBytes ? static_cast<int>(bytes) : CopyBufferBytes;
        if (FS_Read(buffer, chunkBytes, 1, source) != chunkBytes
            || FS_Write(buffer, chunkBytes, 1, destination) != chunkBytes) {
            return false;
        }
        bytes -= chunkBytes;
    }
    FS_Flush(source);
    FS_Flush(destination);
    return true;
}
}

static const char* HPAK_ResourceTypeName( resourcetype_t type )
{
	switch ( type )
	{
	case t_sound:
		return "sound";
	case t_skin:
		return "skin";
	case t_model:
		return "model";
	case t_decal:
		return "decal";
	case t_generic:
		return "generic";
	case t_eventscript:
		return "event";
	default:
		return "?";
	}
}

static bool HPAK_HashLump(resource_t* resource, void* data, FileHandle_t source, byte* digest) {
    if (!resource || resource->nDownloadSize < 0 || resource->nDownloadSize > MAX_HASHPAK_LUMP_SIZE) {
        return false;
    }
    MD5Context_t context = {};
    MD5Init(&context);
    if (data) {
        MD5Update(&context, static_cast<byte*>(data), resource->nDownloadSize);
    } else {
        const unsigned int position = FS_Tell(source);
        if (position > static_cast<unsigned int>((std::numeric_limits<int>::max)())) {
            return false;
        }
        byte* buffer = static_cast<byte*>(Mem_Malloc(resource->nDownloadSize + 1));
        const bool complete = FS_Read(buffer, resource->nDownloadSize, 1, source) == resource->nDownloadSize;
        FS_Seek(source, static_cast<int>(position), FILESYSTEM_SEEK_HEAD);
        if (complete) {
            MD5Update(&context, buffer, resource->nDownloadSize);
        }
        Mem_Free(buffer);
        if (!complete) {
            return false;
        }
    }
    MD5Final(digest, &context);
    return true;
}

static bool HPAK_ReadDirectoryHeader(
	FileHandle_t fp, const char* name, const char* versionError, hash_pack_directory_t* directory )
{
    hash_pack_header_t header = {};
    directory->nEntries = 0;
    directory->p_rgEntries = nullptr;
    if (!HPAK_ReadHeader(fp, &header)) {
        Con_Printf("ERROR: truncated HPAK header in %s\n", name);
        return false;
    }

	if ( Q_strncmp( header.szFileStamp, "HPAK", sizeof( header.szFileStamp ) ) )
	{
		Con_Printf( "%s is not an HPAK file\n", name );
		return false;
	}

	if ( header.version != HASHPAK_VERSION )
	{
		Con_Printf( "%s", versionError );
		return false;
	}

    if (!HPAK_ReadCount(fp, header, &directory->nEntries)) {
        Con_Printf("ERROR: invalid HPAK directory in %s\n", name);
        return false;
    }
    return true;
}

qboolean HPAK_FindResource( hash_pack_directory_t* pDir, byte* hash, resource_t* pResourceEntry )
{
	int i;

	for ( i = 0; i < pDir->nEntries; i++ )
	{
		if ( !Q_memcmp( hash, pDir->p_rgEntries[i].resource.rgucMD5_hash, MD5_DIGEST_BYTES ) )
		{
			if ( pResourceEntry )
				memcpy( pResourceEntry, &pDir->p_rgEntries[i].resource, sizeof( resource_t ) );
			return TRUE;
		}
	}

	return FALSE;
}

void HPAK_AddToQueue( const char* pakname, resource_t* pResource, void* pData, FileHandle_t fpSource )
{
	hash_pack_queue_t* n;

	n = (hash_pack_queue_t*)Mem_Malloc( sizeof( hash_pack_queue_t ) );
	if ( !n )
		Sys_Error( "Unable to allocate %i bytes for hpak queue!", (int)sizeof( hash_pack_queue_t ) );

	Q_memset( n, 0, sizeof( hash_pack_queue_t ) );
	n->pakname = Mem_Strdup( pakname );
	memcpy( &n->resource, pResource, sizeof( resource_t ) );
	n->datasize = pResource->nDownloadSize;
	n->data = Mem_Malloc( n->datasize );
	if ( !n->data )
		Sys_Error( "Unable to allocate %i bytes for hpak queue!", n->datasize );

	if ( pData )
	{
		Q_memcpy( n->data, pData, n->datasize );
	}
	else
	{
		if ( !fpSource )
			Sys_Error( "Add to Queue called without data or file pointer!" );
        if (FS_Read(n->data, n->datasize, 1, fpSource) != n->datasize) {
            Mem_Free(n->data);
            Mem_Free(n->pakname);
            Mem_Free(n);
            return;
        }
	}

	n->next = gp_hpak_queue;
	gp_hpak_queue = n;
}

void HPAK_CreatePak( const char* pakname, resource_t* pResource, void* pData, FileHandle_t fpSource )
{
	char name[MAX_PATH];
	byte md5[MD5_DIGEST_BYTES];
	int curpos;
	FileHandle_t fp;
	hash_pack_entry_t* pCurrentEntry;

	if ( ( pData && fpSource ) || ( !pData && !fpSource ) )
	{
		Con_Printf( "HPAK_CreatePak, must specify one of pData or fpSource\n" );
		return;
	}

	snprintf( name, 256, "%s", pakname );
	COM_DefaultExtension( name, ".hpk" );

	Con_Printf( "Creating HPAK %s.\n", name );
	fp = FS_Open( name, "wb" );
	if ( !fp )
	{
		Con_Printf( "ERROR: couldn't open new .hpk, check access rights to %s.\n", name );
		return;
	}

    if (!HPAK_HashLump(pResource, pData, fpSource, md5)) {
        FS_Close(fp);
        FS_Unlink(name);
        return;
    }
	if ( Q_memcmp( pResource->rgucMD5_hash, md5, sizeof( md5 ) ) )
	{
		Con_Printf( "HPAK_CreatePak called with bogus lump, md5 mismatch\n" );
		Con_Printf( "Purported:  %s\n", MD5_Print( pResource->rgucMD5_hash ) );
		Con_Printf( "Actual   :  %s\n", MD5_Print( md5 ) );
		Con_Printf( "Ignoring lump addition\n" );
		FS_Close( fp );
		return;
	}

	Q_memset( &hash_pack_header, 0, sizeof( hash_pack_header ) );
	Q_strncpy( hash_pack_header.szFileStamp, "HPAK", sizeof( hash_pack_header.szFileStamp ) );
	hash_pack_header.version = HASHPAK_VERSION;
	hash_pack_header.nDirectoryOffset = 0; // Temporary.  We rewrite the structure at the end.

    if (!HPAK_WriteHeader(fp, hash_pack_header)) {
        FS_Close(fp);
        FS_Unlink(name);
        return;
    }

	Q_memset( &hash_pack_dir, 0, sizeof( hash_pack_dir ) );
	hash_pack_dir.nEntries = 1;
	hash_pack_dir.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) );
	Q_memset( hash_pack_dir.p_rgEntries, 0, sizeof( hash_pack_entry_t ) * hash_pack_dir.nEntries );

	pCurrentEntry = hash_pack_dir.p_rgEntries;
	memcpy( &pCurrentEntry->resource, pResource, sizeof( resource_t ) );
	pCurrentEntry->nOffset = FS_Tell( fp );
	pCurrentEntry->nFileLength = pResource->nDownloadSize;

    const bool payloadWritten = pData
        ? FS_Write(pData, pResource->nDownloadSize, 1, fp) == pResource->nDownloadSize
        : HPAK_CopyFileChunk(fp, fpSource, pResource->nDownloadSize);
    if (!payloadWritten) {
        Mem_Free(hash_pack_dir.p_rgEntries);
        hash_pack_dir.p_rgEntries = nullptr;
        hash_pack_dir.nEntries = 0;
        FS_Close(fp);
        FS_Unlink(name);
        return;
    }

	curpos = FS_Tell( fp );

    const bool directoryWritten = HPAK_WriteEntries(fp, hash_pack_dir);

	if ( hash_pack_dir.p_rgEntries )
		Mem_Free( hash_pack_dir.p_rgEntries );
	hash_pack_dir.p_rgEntries = NULL;
	hash_pack_dir.nEntries = 0;

	hash_pack_header.nDirectoryOffset = curpos;

	FS_Seek( fp, 0, FILESYSTEM_SEEK_HEAD );
    if (!directoryWritten || !HPAK_WriteHeader(fp, hash_pack_header)) {
        FS_Close(fp);
        FS_Unlink(name);
        return;
    }
	FS_Close( fp );
}

void HPAK_AddLump( qboolean bUseQueue, const char* pakname, resource_t* pResource, void* pData, FileHandle_t fpSource )
{
	int i, j;
	FileHandle_t iRead, iWrite;
	char name[MAX_PATH];
	char szTempName[MAX_PATH];
	char szOriginalName[256];
	byte md5[MD5_DIGEST_BYTES];
	byte* hash;
	hash_pack_directory_t olddirectory, newdirectory;
	hash_pack_entry_t* pNewEntry;

	if ( !pakname )
	{
		Con_Printf( "HPAK_AddLump called with invalid arguments:  no .pak filename\n" );
		return;
	}

	if ( !pResource )
	{
		Con_Printf( "HPAK_AddLump called with invalid arguments:  no lump to add\n" );
		return;
	}

	if ( !pData && !fpSource )
	{
		Con_Printf( "HPAK_AddLump called with invalid arguments:  no file handle\n" );
		return;
	}

	if ( pResource->nDownloadSize < 1024 || pResource->nDownloadSize > MAX_HASHPAK_LUMP_SIZE )
	{
		Con_Printf( "HPAK_AddLump called with bogus lump, size:  %i\n", pResource->nDownloadSize );
		return;
	}

    if (!HPAK_HashLump(pResource, pData, fpSource, md5)) {
        return;
    }
	hash = pResource->rgucMD5_hash;
	if ( Q_memcmp( hash, md5, sizeof( md5 ) ) )
	{
		Con_Printf( "HPAK_AddLump called with bogus lump, md5 mismatch\n" );
		Con_Printf( "Purported:  %s\n", MD5_Print( hash ) );
		Con_Printf( "Actual   :  %s\n", MD5_Print( md5 ) );
		Con_Printf( "Ignoring lump addition\n" );
		return;
	}

	if ( bUseQueue )
	{
		HPAK_AddToQueue( pakname, pResource, pData, fpSource );
		return;
	}

	snprintf( name, 256, "%s", pakname );
	COM_DefaultExtension( name, ".hpk" );
	COM_FixSlashes( name );

	Q_strncpy( szOriginalName, name, sizeof( szOriginalName ) - 1 );
	szOriginalName[sizeof( szOriginalName ) - 1] = 0;

	iRead = FS_Open( name, "rb" );
	if ( !iRead )
	{
		HPAK_CreatePak( pakname, pResource, pData, fpSource );
		return;
	}

	COM_StripExtension( name, szTempName );
	COM_DefaultExtension( szTempName, ".hp2" );

	iWrite = FS_Open( szTempName, "w+b" );
	if ( !iWrite )
	{
		FS_Close( iRead );
		Con_Printf( "ERROR: couldn't open %s.\n", name );
		return;
	}

	const bool headerRead = HPAK_ReadHeader(iRead, &hash_pack_header);

	if ( !headerRead || hash_pack_header.version != HASHPAK_VERSION
        || Q_strncmp(hash_pack_header.szFileStamp, "HPAK", sizeof(hash_pack_header.szFileStamp)) )
	{
		FS_Close( iRead );
		FS_Close( iWrite );
		FS_Unlink( szTempName );
		Con_Printf( "Invalid .hpk version in HPAK_AddLump\n" );
		return;
	}

	// Now read in the directory structure.
    olddirectory.nEntries = 0;
    if (!HPAK_ReadCount(iRead, hash_pack_header, &olddirectory.nEntries, true))
	{
		Con_Printf( "ERROR: .hpk had bogus # of directory entries:  %i\n", olddirectory.nEntries );
		FS_Close( iRead );
		FS_Close( iWrite );
		FS_Unlink( szTempName );
		return;
	}

	olddirectory.p_rgEntries =
		(hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * ( olddirectory.nEntries + 1 ) );
    if (!HPAK_ReadEntries(iRead, &olddirectory)) {
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(iRead);
        FS_Close(iWrite);
        FS_Unlink(szTempName);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return;
    }

    if (olddirectory.nEntries == MAX_HASHPAK_FILE_ENTRIES) {
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(iRead);
        FS_Close(iWrite);
        FS_Unlink(szTempName);
        Con_Printf("ERROR: HPAK directory is full\n");
        return;
    }

    const std::uint64_t newDirectoryOffset = static_cast<std::uint64_t>(hash_pack_header.nDirectoryOffset)
        + static_cast<unsigned int>(pResource->nDownloadSize);
    // Directory and lump offsets are signed32. The count/table may end above
    // INT_MAX, within the existing unsigned filesystem size envelope.
    if (newDirectoryOffset > static_cast<std::uint64_t>((std::numeric_limits<int>::max)())) {
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(iRead);
        FS_Close(iWrite);
        FS_Unlink(szTempName);
        return;
    }
    FS_Seek(iRead, 0, FILESYSTEM_SEEK_HEAD);
    if (!HPAK_CopyFileChunk(iWrite, iRead, FS_Size(iRead))) {
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(iRead);
        FS_Close(iWrite);
        FS_Unlink(szTempName);
        return;
    }
	FS_Close( iRead );

	if ( HPAK_FindResource( &olddirectory, hash, NULL ) )
	{
		FS_Close( iWrite );
		FS_Unlink( szTempName );
		Mem_Free( olddirectory.p_rgEntries );
		return;
	}

	newdirectory.nEntries = olddirectory.nEntries + 1;
	newdirectory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * newdirectory.nEntries );

	Q_memset( newdirectory.p_rgEntries, 0, sizeof( hash_pack_entry_t ) * newdirectory.nEntries );
	Q_memcpy( newdirectory.p_rgEntries, olddirectory.p_rgEntries, sizeof( hash_pack_entry_t ) * olddirectory.nEntries );

	for ( i = 0; i < olddirectory.nEntries; i++ )
	{
		if ( Q_memcmp( hash, olddirectory.p_rgEntries[i].resource.rgucMD5_hash, MD5_DIGEST_BYTES ) < 0 )
			break;
	}

	for ( j = i; j < olddirectory.nEntries; j++ )
		memcpy( &newdirectory.p_rgEntries[j + 1], &olddirectory.p_rgEntries[j], sizeof( hash_pack_entry_t ) );

	pNewEntry = &newdirectory.p_rgEntries[i];
	Q_memset( pNewEntry, 0, sizeof( hash_pack_entry_t ) );

	FS_Seek( iWrite, hash_pack_header.nDirectoryOffset, FILESYSTEM_SEEK_HEAD );

	memcpy( &pNewEntry->resource, pResource, sizeof( resource_t ) );
	pNewEntry->nOffset = FS_Tell( iWrite );
	pNewEntry->nFileLength = pResource->nDownloadSize;

    const bool payloadWritten = pData
        ? FS_Write(pData, pResource->nDownloadSize, 1, iWrite) == pResource->nDownloadSize
        : HPAK_CopyFileChunk(iWrite, fpSource, pResource->nDownloadSize);
    if (!payloadWritten) {
        Mem_Free(newdirectory.p_rgEntries);
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(iWrite);
        FS_Unlink(szTempName);
        return;
    }

	hash_pack_header.nDirectoryOffset = FS_Tell( iWrite );

    const bool directoryWritten = HPAK_WriteEntries(iWrite, newdirectory);

	if ( newdirectory.p_rgEntries )
		Mem_Free( newdirectory.p_rgEntries );
	if ( olddirectory.p_rgEntries )
		Mem_Free( olddirectory.p_rgEntries );

	FS_Seek( iWrite, 0, FILESYSTEM_SEEK_HEAD );
    if (!directoryWritten || !HPAK_WriteHeader(iWrite, hash_pack_header)) {
        FS_Close(iWrite);
        FS_Unlink(szTempName);
        return;
    }
	FS_Close( iWrite );

	FS_Unlink( szOriginalName );
	FS_Rename( szTempName, szOriginalName );
}

void HPAK_FlushHostQueue()
{
	hash_pack_queue_t* p;

	while ( gp_hpak_queue )
	{
		p = gp_hpak_queue;
		gp_hpak_queue = p->next;

		HPAK_AddLump( FALSE, p->pakname, &p->resource, p->data, NULL );

		Mem_Free( p->pakname );
		Mem_Free( p->data );
		Mem_Free( p );
	}
}

qboolean HPAK_GetDataPointer( const char* pakname, resource_t* pResource, byte** pbuffer, int* bufsize )
{
	qboolean retval = FALSE;
	FileHandle_t fp;
	hash_pack_directory_t directory;
	hash_pack_entry_t* entry;
	hash_pack_queue_t* p;
	char name[MAX_PATH];
	byte* pbuf;
	int i;

	if ( pbuffer )
		*pbuffer = NULL;
	if ( bufsize )
		*bufsize = 0;

	for ( p = gp_hpak_queue; p; p = p->next )
	{
		if ( Q_strcasecmp( p->pakname, pakname )
			 || Q_memcmp( p->resource.rgucMD5_hash, pResource->rgucMD5_hash, MD5_DIGEST_BYTES ) )
			continue;

		if ( pbuffer )
		{
			pbuf = (byte*)Mem_Malloc( p->datasize );
			if ( !pbuf )
				Sys_Error( "Error allocating %i bytes for hpak!", p->datasize );
			Q_memcpy( pbuf, p->data, p->datasize );
			*pbuffer = pbuf;
		}

		if ( bufsize )
			*bufsize = p->datasize;

		return TRUE;
	}

	snprintf( name, 256, "%s", pakname );
	COM_DefaultExtension( name, ".hpk" );

	fp = FS_Open( name, "rb" );
	if ( !fp )
		return FALSE;

	if ( !HPAK_ReadDirectoryHeader( fp, name, "HPAK_List:  version mismatch\n", &directory ) )
	{
		FS_Close( fp );
		return FALSE;
	}

	directory.p_rgEntries = (hash_pack_entry_t*)Mem_ZeroMalloc( sizeof( hash_pack_entry_t ) * directory.nEntries );
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return FALSE;
    }

	for ( i = 0; i < directory.nEntries; i++ )
	{
		entry = &directory.p_rgEntries[i];

		if ( Q_memcmp( entry->resource.rgucMD5_hash, pResource->rgucMD5_hash, MD5_DIGEST_BYTES ) )
			continue;

		FS_Seek( fp, entry->nOffset, FILESYSTEM_SEEK_HEAD );
		retval = TRUE;

		if ( pbuffer && entry->nFileLength > 0 )
		{
			if ( bufsize )
				*bufsize = entry->nFileLength;

			pbuf = (byte*)Mem_Malloc( entry->nFileLength );
			if ( pbuf )
			{
                if (FS_Read(pbuf, entry->nFileLength, 1, fp) == entry->nFileLength) {
                    *pbuffer = pbuf;
                } else {
                    Mem_Free(pbuf);
                    if (bufsize) {
                        *bufsize = 0;
                    }
                    retval = FALSE;
                }
			}
			else
			{
				Con_Printf( "Couln't allocate %i bytes for HPAK entry\n", entry->nFileLength );
				if ( bufsize )
					*bufsize = 0;
				retval = FALSE;
			}
		}
		break;
	}

	Mem_Free( directory.p_rgEntries );
	FS_Close( fp );
	return retval;
}

qboolean HPAK_ResourceForHash( const char* pakname, byte* hash, resource_t* pResourceEntry )
{
	qboolean bFound;
	FileHandle_t fp;
	hash_pack_directory_t directory;
	hash_pack_queue_t* p;
	char name[MAX_PATH];

	for ( p = gp_hpak_queue; p; p = p->next )
	{
		if ( !Q_strcasecmp( p->pakname, pakname ) && !Q_memcmp( p->resource.rgucMD5_hash, hash, MD5_DIGEST_BYTES ) )
		{
			if ( pResourceEntry )
				memcpy( pResourceEntry, &p->resource, sizeof( resource_t ) );
			return TRUE;
		}
	}

	snprintf( name, 256, "%s", pakname );
	COM_DefaultExtension( name, ".hpk" );

	fp = FS_Open( name, "rb" );
	if ( !fp )
	{
		Con_Printf( "ERROR: couldn't open %s.\n", name );
		return FALSE;
	}

	if ( !HPAK_ReadDirectoryHeader( fp, name, "HPAK_List:  version mismatch\n", &directory ) )
	{
		FS_Close( fp );
		return FALSE;
	}

	directory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * directory.nEntries );
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return FALSE;
    }

	bFound = HPAK_FindResource( &directory, hash, pResourceEntry );

	FS_Close( fp );
	Mem_Free( directory.p_rgEntries );
	return bFound;
}

void HPAK_CheckSize( const char* pakname )
{
	char name[MAX_PATH];
	float maxsize, actualsize;
	FileHandle_t fp;

	if ( !hpk_maxsize.value || !pakname )
		return;

	if ( hpk_maxsize.value < 0.0f )
	{
		Con_Printf( "hpk_maxsize < 0, setting to 0\n" );
#if defined( _WIN32 ) && !defined( SWDS_DLL )
		Cvar_DirectSet( &hpk_maxsize, "0" );
#else
		Cvar_Set( hpk_maxsize.name, "0" );
#endif
		return;
	}

	snprintf( name, 256, "%s", pakname );
	COM_DefaultExtension( name, ".hpk" );
	COM_FixSlashes( name );

	maxsize = hpk_maxsize.value * 1000000.0f;
	actualsize = 0.0f;

	fp = FS_Open( name, "rb" );
	if ( fp )
	{
		actualsize = (float)FS_Size( fp );
		FS_Close( fp );
	}

	if ( actualsize >= maxsize )
	{
		Con_Printf( "Server: Size of %s > %f MB, deleting.\n", name, hpk_maxsize.value );
		Log_Printf( "Server: Size of %s > %f MB, deleting.\n", name, hpk_maxsize.value );
		FS_RemoveFile( name, NULL );
	}
}

void HPAK_Init()
{
	Cmd_AddCommand( "hpklist", HPAK_List_f );
	Cmd_AddCommand( "hpkremove", HPAK_Remove_f );
	Cmd_AddCommand( "hpkval", HPAK_Validate_f );
	Cmd_AddCommand( "hpkextract", HPAK_Extract_f );

	gp_hpak_queue = NULL;
}

qboolean HPAK_ResourceForIndex( const char* pakname, int nIndex, resource_t* pResource )
{
	hash_pack_directory_t directory;
	char name[MAX_PATH];
	FileHandle_t fp;

	if ( cmd_source != src_command )
		return FALSE;

	snprintf( name, 256, "%s", pakname );
	COM_DefaultExtension( name, ".hpk" );

	fp = FS_Open( name, "rb" );
	if ( !fp )
	{
		Con_Printf( "ERROR: couldn't open %s.\n", name );
		return FALSE;
	}

	if ( !HPAK_ReadDirectoryHeader( fp, name, "HPAK_List:  version mismatch\n", &directory ) )
	{
		FS_Close( fp );
		return FALSE;
	}

	if ( nIndex < 1 || nIndex > directory.nEntries )
	{
		Con_Printf( "ERROR: HPAK bogus directory entry request:  %i\n", nIndex );
		FS_Close( fp );
		return FALSE;
	}

    directory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc(sizeof(hash_pack_entry_t) * directory.nEntries);
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return FALSE;
    }

	Q_memcpy( pResource, &directory.p_rgEntries[nIndex - 1].resource, sizeof( resource_t ) );

	FS_Close( fp );
	Mem_Free( directory.p_rgEntries );
	return TRUE;
}

void HPAK_RemoveLump( const char* pakname, resource_t* pResource )
{
	char name[MAX_PATH];
	char szTempName[MAX_PATH];
	char szOriginalName[256];
	FileHandle_t fp, tmp;
	hash_pack_directory_t olddirectory, newdirectory;
	hash_pack_entry_t *oldentry, *newentry;
	int n, i;

	if ( !pakname || !pakname[0] || !pResource )
	{
		Con_Printf( "HPAK_RemoveLump:  Invalid arguments\n" );
		return;
	}

	HPAK_FlushHostQueue();

    snprintf(name, sizeof(szOriginalName), "%s", pakname);
	COM_DefaultExtension( name, ".hpk" );

	Q_strncpy( szOriginalName, name, sizeof( szOriginalName ) - 1 );
	szOriginalName[sizeof( szOriginalName ) - 1] = '\0';

	fp = FS_Open( szOriginalName, "rb" );
	if ( !fp )
	{
		Con_Printf( "Error:  couldn't open HPAK file %s for removal.\n", name );
		return;
	}

	COM_StripExtension( name, szTempName );
	COM_DefaultExtension( szTempName, ".hp2" );

	tmp = FS_Open( szTempName, "w+b" );
	if ( !tmp )
	{
		FS_Close( fp );
		Con_Printf( "ERROR: couldn't create %s.\n", szTempName );
		return;
	}

	FS_Seek( fp, 0, FILESYSTEM_SEEK_HEAD );
	FS_Seek( tmp, 0, FILESYSTEM_SEEK_HEAD );

    if (!HPAK_ReadHeader(fp, &hash_pack_header) || !HPAK_WriteHeader(tmp, hash_pack_header)) {
        FS_Close(tmp);
        FS_Close(fp);
        FS_Unlink(szTempName);
        return;
    }

	if ( Q_strncmp( hash_pack_header.szFileStamp, "HPAK", sizeof( hash_pack_header.szFileStamp ) ) )
	{
		Con_Printf( "%s is not an HPAK file\n", name );
		FS_Close( tmp );
		FS_Close( fp );
		FS_Unlink( szTempName );
		return;
	}

	if ( hash_pack_header.version != HASHPAK_VERSION )
	{
		Con_Printf( "ERROR: HPAK version outdated\n" );
		FS_Close( tmp );
		FS_Close( fp );
		FS_Unlink( szTempName );
		return;
	}

	// Now read in the directory structure.
    olddirectory.nEntries = 0;
    if (!HPAK_ReadCount(fp, hash_pack_header, &olddirectory.nEntries))
	{
		Con_Printf( "ERROR: HPAK had bogus # of directory entries:  %i\n", olddirectory.nEntries );
		FS_Close( tmp );
		FS_Close( fp );
		FS_Unlink( szTempName );
		return;
	}

	olddirectory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * olddirectory.nEntries );
    if (!HPAK_ReadEntries(fp, &olddirectory)) {
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(tmp);
        FS_Close(fp);
        FS_Unlink(szTempName);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return;
    }

    if (!HPAK_FindResource(&olddirectory, pResource->rgucMD5_hash, nullptr)) {
        Con_Printf("ERROR: HPAK doesn't contain specified lump:  %s\n", pResource->szFileName);
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(tmp);
        FS_Close(fp);
        FS_Unlink(szTempName);
        return;
    }

    if (olddirectory.nEntries == 1) {
        Con_Printf("Removing final lump from HPAK, deleting HPAK:\n  %s\n", szOriginalName);
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(tmp);
        FS_Close(fp);
        FS_Unlink(szTempName);
        FS_Unlink(szOriginalName);
        return;
    }

    newdirectory.nEntries = olddirectory.nEntries - 1;
    newdirectory.p_rgEntries = static_cast<hash_pack_entry_t*>(
        Mem_Malloc(sizeof(hash_pack_entry_t) * newdirectory.nEntries));

    int retainedEntries = 0;
    std::uint64_t compactedDirectoryOffset = HpakDiskHeaderBytes;
    for (int index = 0; index < olddirectory.nEntries; ++index) {
        const hash_pack_entry_t& entry = olddirectory.p_rgEntries[index];
        if (Q_memcmp(entry.resource.rgucMD5_hash, pResource->rgucMD5_hash, MD5_DIGEST_BYTES)) {
            ++retainedEntries;
            compactedDirectoryOffset += static_cast<unsigned int>(entry.nFileLength);
        }
    }
    // A malformed duplicate hash must not leave unwritten native entries; shared
    // source ranges must not overflow signed offsets when compacted into output.
    if (retainedEntries != newdirectory.nEntries
        || compactedDirectoryOffset > static_cast<std::uint64_t>((std::numeric_limits<int>::max)())) {
        Mem_Free(newdirectory.p_rgEntries);
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(tmp);
        FS_Close(fp);
        FS_Unlink(szTempName);
        Con_Printf("ERROR: invalid HPAK removal directory\n");
        return;
    }

	Con_Printf( "Removing %s from HPAK %s.\n", pResource->szFileName, name );

	for ( i = 0, n = 0; i < olddirectory.nEntries; i++ )
	{
		oldentry = &olddirectory.p_rgEntries[i];

		if ( !Q_memcmp( oldentry->resource.rgucMD5_hash, pResource->rgucMD5_hash, MD5_DIGEST_BYTES ) )
			continue;

		newentry = &newdirectory.p_rgEntries[n++];
		Q_memcpy( newentry, oldentry, sizeof( hash_pack_entry_t ) );
		newentry->nOffset = FS_Tell( tmp );

		FS_Seek( fp, oldentry->nOffset, FILESYSTEM_SEEK_HEAD );
        if (!HPAK_CopyFileChunk(tmp, fp, newentry->nFileLength)) {
            Mem_Free(newdirectory.p_rgEntries);
            Mem_Free(olddirectory.p_rgEntries);
            FS_Close(tmp);
            FS_Close(fp);
            FS_Unlink(szTempName);
            return;
        }
	}

	hash_pack_header.nDirectoryOffset = FS_Tell( tmp );

    const bool directoryWritten = HPAK_WriteEntries(tmp, newdirectory);

	FS_Seek( tmp, 0, FILESYSTEM_SEEK_HEAD );
    if (!directoryWritten || !HPAK_WriteHeader(tmp, hash_pack_header)) {
        Mem_Free(newdirectory.p_rgEntries);
        Mem_Free(olddirectory.p_rgEntries);
        FS_Close(tmp);
        FS_Close(fp);
        FS_Unlink(szTempName);
        return;
    }

	FS_Close( tmp );
	FS_Close( fp );

	FS_Unlink( szOriginalName );
	FS_Rename( szTempName, szOriginalName );

	Mem_Free( newdirectory.p_rgEntries );
	Mem_Free( olddirectory.p_rgEntries );
}

void HPAK_Remove_f()
{
	int nIndex;
	resource_t resource;

	if ( cmd_source != src_command )
		return;

	HPAK_FlushHostQueue();

	if ( Cmd_Argc() != 3 )
	{
		Con_Printf( "Usage:  hpkremove <hpk> <index>\n" );
		return;
	}

	nIndex = Q_atoi( Cmd_Argv( 2 ) );
	if ( !HPAK_ResourceForIndex( Cmd_Argv( 1 ), nIndex, &resource ) )
	{
		Con_Printf( "Could not locate resource %i in %s\n", nIndex, Cmd_Argv( 1 ) );
		return;
	}

	HPAK_RemoveLump( Cmd_Argv( 1 ), &resource );
}

void HPAK_List_f()
{
	int nCurrent;
	hash_pack_directory_t directory;
	hash_pack_entry_t* entry;
	char name[MAX_PATH];
	char szFileName[MAX_PATH];
	FileHandle_t fp;

	if ( cmd_source != src_command )
		return;

	HPAK_FlushHostQueue();

	snprintf( name, 256, "%s", Cmd_Argv( 1 ) );
	COM_DefaultExtension( name, ".hpk" );

	Con_Printf( "Contents for %s.\n", name );

	fp = FS_Open( name, "rb" );
	if ( !fp )
	{
		Con_Printf( "ERROR: couldn't open %s.\n", name );
		return;
	}

	if ( !HPAK_ReadDirectoryHeader( fp, name, "HPAK_List:  version mismatch\n", &directory ) )
	{
		FS_Close( fp );
		return;
	}

	Con_Printf( "# of Entries:  %i\n", directory.nEntries );
	Con_Printf( "# Type Size FileName : MD5 Hash\n" );

	directory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * directory.nEntries );
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return;
    }

	for ( nCurrent = 0; nCurrent < directory.nEntries; nCurrent++ )
	{
		entry = &directory.p_rgEntries[nCurrent];
		COM_FileBase( entry->resource.szFileName, szFileName );

		Con_Printf( "%i: %10s %.2fK %s\n  :  %s\n", nCurrent + 1, HPAK_ResourceTypeName( entry->resource.type ),
			entry->resource.nDownloadSize / 1024.0f, szFileName, MD5_Print( entry->resource.rgucMD5_hash ) );
	}

	FS_Close( fp );
	Mem_Free( directory.p_rgEntries );
}

void HPAK_Validate_f()
{
	int nCurrent;
	int nDataSize;
	hash_pack_directory_t directory;
	hash_pack_entry_t* entry;
	char name[MAX_PATH];
	char szFileName[MAX_PATH];
	byte* pData;
	byte md5[MD5_DIGEST_BYTES];
	MD5Context_t ctx;
	FileHandle_t fp;

	if ( cmd_source != src_command )
		return;

	HPAK_FlushHostQueue();

	if ( Cmd_Argc() != 2 )
	{
		Con_Printf( "Usage:  hpkval hpkname\n" );
		return;
	}

	snprintf( name, 256, "%s", Cmd_Argv( 1 ) );
	COM_DefaultExtension( name, ".hpk" );

	Con_Printf( "Validating %s.\n", name );

	fp = FS_Open( name, "rb" );
	if ( !fp )
	{
		Con_Printf( "ERROR: couldn't open %s.\n", name );
		return;
	}

	if ( !HPAK_ReadDirectoryHeader( fp, name, "hpkval:  version mismatch\n", &directory ) )
	{
		FS_Close( fp );
		return;
	}

	Con_Printf( "# of Entries:  %i\n", directory.nEntries );
	Con_Printf( "# Type Size FileName : MD5 Hash\n" );

	directory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * directory.nEntries );
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return;
    }

	for ( nCurrent = 0; nCurrent < directory.nEntries; nCurrent++ )
	{
		entry = &directory.p_rgEntries[nCurrent];
		COM_FileBase( entry->resource.szFileName, szFileName );

		Con_Printf( "%i: %10s %.2fK %s:  ", nCurrent + 1, HPAK_ResourceTypeName( entry->resource.type ),
			entry->resource.nDownloadSize / 1024.0f, szFileName );

		nDataSize = entry->nFileLength;
		if ( nDataSize < 1 || nDataSize > MAX_HASHPAK_LUMP_SIZE )
		{
			Con_Printf( "Unable to MD5 hash data, size invalid:  %i\n", nDataSize );
			continue;
		}

		pData = (byte*)Mem_Malloc( nDataSize + 1 );
		Q_memset( pData, 0, nDataSize );
		FS_Seek( fp, entry->nOffset, FILESYSTEM_SEEK_HEAD );
		FS_Read( pData, nDataSize, 1, fp );

		Q_memset( &ctx, 0, sizeof( ctx ) );
		MD5Init( &ctx );
		MD5Update( &ctx, pData, nDataSize );
		MD5Final( md5, &ctx );

		if ( Q_memcmp( entry->resource.rgucMD5_hash, md5, sizeof( md5 ) ) )
		{
			Con_Printf( " MISMATCHED\n" );
			Con_Printf( "--------------------\n" );
			Con_Printf( " File  :  %s\n", MD5_Print( entry->resource.rgucMD5_hash ) );
			Con_Printf( " Actual:  %s\n", MD5_Print( md5 ) );
			Con_Printf( "--------------------\n" );
		}
		else
		{
			Con_Printf( " OK\n" );
		}

		Mem_Free( pData );
	}

	FS_Close( fp );
	Mem_Free( directory.p_rgEntries );
}

void HPAK_Extract_f()
{
	int nCurrent;
	int nIndex = -1;
	int nDataSize;
	hash_pack_directory_t directory;
	hash_pack_entry_t* entry;
	char name[MAX_PATH];
	char szFileName[MAX_PATH];
	char szFileOut[MAX_PATH];
	byte* pData;
	FileHandle_t fp, fpOut;

	if ( cmd_source != src_command )
		return;

	HPAK_FlushHostQueue();

	if ( Cmd_Argc() != 3 )
	{
		Con_Printf( "Usage:  hpkextract hpkname [all | single index]\n" );
		return;
	}

	if ( Q_strcasecmp( Cmd_Argv( 2 ), "all" ) )
		nIndex = Q_atoi( Cmd_Argv( 2 ) );

	snprintf( name, 256, "%s", Cmd_Argv( 1 ) );
	COM_DefaultExtension( name, ".hpk" );

	if ( nIndex == -1 )
		Con_Printf( "Extracting all lumps from %s.\n", name );
	else
		Con_Printf( "Extracting lump %i from %s\n", nIndex, name );

	fp = FS_Open( name, "rb" );
	if ( !fp )
	{
		Con_Printf( "ERROR: couldn't open %s.\n", name );
		return;
	}

	if ( !HPAK_ReadDirectoryHeader( fp, name, "hpkextract:  version mismatch\n", &directory ) )
	{
		FS_Close( fp );
		return;
	}

	Con_Printf( "# of Entries:  %i\n", directory.nEntries );
	Con_Printf( "# Type Size FileName : MD5 Hash\n" );

	directory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * directory.nEntries );
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return;
    }

	for ( nCurrent = 0; nCurrent < directory.nEntries; nCurrent++ )
	{
		if ( nIndex != -1 && nIndex != nCurrent )
			continue;

		entry = &directory.p_rgEntries[nCurrent];
		COM_FileBase( entry->resource.szFileName, szFileName );

		Con_Printf( "Extracting %i: %10s %.2fK %s\n", nCurrent + 1, HPAK_ResourceTypeName( entry->resource.type ),
			entry->resource.nDownloadSize / 1024.0f, szFileName );

		nDataSize = entry->nFileLength;
		if ( nDataSize < 1 || nDataSize > MAX_HASHPAK_LUMP_SIZE )
		{
			Con_Printf( "Unable to extract data, size invalid:  %i\n", nDataSize );
			continue;
		}

		pData = (byte*)Mem_Malloc( nDataSize + 1 );
		Q_memset( pData, 0, nDataSize );
		FS_Seek( fp, entry->nOffset, FILESYSTEM_SEEK_HEAD );
		FS_Read( pData, nDataSize, 1, fp );

		snprintf( szFileOut, sizeof( szFileOut ), "hpklmps\\lmp%04i.wad", nCurrent );
		COM_FixSlashes( szFileOut );
		COM_CreatePath( szFileOut );

		fpOut = FS_Open( szFileOut, "wb" );
		if ( fpOut )
		{
			FS_Write( pData, nDataSize, 1, fpOut );
			FS_Close( fpOut );
		}
		else
		{
			Con_Printf( "Error creating lump file %s\n", szFileOut );
		}

		Mem_Free( pData );
	}

	FS_Close( fp );
	Mem_Free( directory.p_rgEntries );
}

void HPAK_CheckIntegrity( const char* pakname )
{
	char name[MAX_PATH];

	snprintf( name, 256, "%s", pakname );
	COM_DefaultExtension( name, ".hpk" );
	COM_FixSlashes( name );

	HPAK_ValidatePak( name );
}

char* HPAK_GetItem( int item )
{
	static char name[MAX_PATH];
	int i;
	hash_pack_directory_t directory;
	hash_pack_entry_t* entry;
	FileHandle_t fp;

	HPAK_FlushHostQueue();

	Q_strcpy( name, "custom" );
	COM_DefaultExtension( name, ".hpk" );

	fp = FS_Open( name, "rb" );
	if ( !fp )
		return (char*)com_empty_string;

	if ( !HPAK_ReadDirectoryHeader( fp, name, "HPAK_List:  version mismatch\n", &directory ) )
	{
		FS_Close( fp );
		return (char*)com_empty_string;
	}

	directory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * directory.nEntries );
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        Con_Printf("ERROR: invalid HPAK directory records\n");
        return (char*)com_empty_string;
    }

	i = directory.nEntries - 1;
	if ( i > item )
		i = item;

	entry = &directory.p_rgEntries[i];
	snprintf( name, sizeof( name ), "!MD5%s", MD5_Print( entry->resource.rgucMD5_hash ) );

	FS_Close( fp );
	Mem_Free( directory.p_rgEntries );
	return name;
}

void HPAK_ValidatePak( const char* fullpakname )
{
	int i;
	int nDataSize;
	hash_pack_header_t header;
	hash_pack_directory_t directory;
	hash_pack_entry_t* entry;
	byte* pData;
	byte md5[MD5_DIGEST_BYTES];
	MD5Context_t ctx;
	FileHandle_t fp;

	HPAK_FlushHostQueue();

	fp = FS_Open( fullpakname, "rb" );
	if ( !fp )
		return;

    header = {};
    if (!HPAK_ReadHeader(fp, &header) || header.version != HASHPAK_VERSION
        || Q_strncmp(header.szFileStamp, "HPAK", sizeof(header.szFileStamp)))
	{
		Con_Printf( "%s is not a PAK file, deleting\n", fullpakname );
		FS_Close( fp );
		FS_RemoveFile( fullpakname, NULL );
		return;
	}

    directory.nEntries = 0;
    if (!HPAK_ReadCount(fp, header, &directory.nEntries))
	{
		Con_Printf( "ERROR: HPAK %s had bogus # of directory entries:  %i, deleting\n", fullpakname, directory.nEntries );
		FS_Close( fp );
		FS_RemoveFile( fullpakname, NULL );
		return;
	}

	directory.p_rgEntries = (hash_pack_entry_t*)Mem_Malloc( sizeof( hash_pack_entry_t ) * directory.nEntries );
    if (!HPAK_ReadEntries(fp, &directory)) {
        Mem_Free(directory.p_rgEntries);
        FS_Close(fp);
        FS_RemoveFile(fullpakname, nullptr);
        Con_Printf("ERROR: invalid HPAK directory records, deleting\n");
        return;
    }

	for ( i = 0; i < directory.nEntries; i++ )
	{
		entry = &directory.p_rgEntries[i];

		nDataSize = entry->nFileLength;
		if ( nDataSize < 1 || nDataSize > MAX_HASHPAK_LUMP_SIZE )
		{
			Mem_Free( directory.p_rgEntries );
			Con_Printf( "Mismatched data in HPAK file %s, deleting\n", fullpakname );
			Con_Printf( "Unable to MD5 hash data lump %i, size invalid:  %i\n", i + 1, nDataSize );
			FS_Close( fp );
			FS_RemoveFile( fullpakname, NULL );
			return;
		}

		pData = (byte*)Mem_Malloc( nDataSize + 1 );
		Q_memset( pData, 0, nDataSize );
		FS_Seek( fp, entry->nOffset, FILESYSTEM_SEEK_HEAD );
		FS_Read( pData, nDataSize, 1, fp );

		Q_memset( &ctx, 0, sizeof( ctx ) );
		MD5Init( &ctx );
		MD5Update( &ctx, pData, nDataSize );
		MD5Final( md5, &ctx );

		if ( Q_memcmp( entry->resource.rgucMD5_hash, md5, sizeof( md5 ) ) )
		{
			Con_Printf( "Mismatched data in HPAK file %s, deleting\n", fullpakname );
			Mem_Free( pData );
			Mem_Free( directory.p_rgEntries );
			FS_Close( fp );
			FS_RemoveFile( fullpakname, NULL );
			return;
		}

		Mem_Free( pData );
	}

	FS_Close( fp );
	Mem_Free( directory.p_rgEntries );
}
