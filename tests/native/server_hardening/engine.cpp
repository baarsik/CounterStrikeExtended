// Production server functions on top of small stand-ins for the network, Steam, the file system and the game library.
#include "fixture.h"

#include "filter.h"
#include "checked_native_index.h"
#include "command_send_schedule.h"
#include "pm_defs.h"
#include "decals.h"
#include "hashpak.h"
#include "sound.h"
#include "const.h"
#include "legacy_float_to_int.h"

constexpr int CLIENT_FRAME_COUNT = 64; // frames kept for each client

// State that the engine owns.
server_t sv;
server_static_t svs;
client_static_t cls;
client_t* host_client;
edict_t* sv_player;
UserMsg* sv_gpUserMsgs;
UserMsg* sv_gpNewUserMsgs;
sizebuf_t net_message;
netadr_t net_from;
netadr_t net_local_adr;
globalvars_t gGlobalVariables;
DLL_FUNCTIONS gEntityInterface;
modfuncs_t g_modfuncs;
playermove_t* pmove;
playermove_t g_svmove;
char* pr_strings;
char com_token[COM_TOKEN_SIZE];
char com_gamedir[GAME_DIRECTORY_BYTES] = "cstrike";
extern const char com_empty_string[] = "";
char gpszVersionString[VERSION_STRING_BYTES] = "1.0";
vec3_t r_origin;
keydest_t key_dest;
decalname_t sv_decalnames[MAX_BASE_DECALS];
int sv_decalnamecount;
int SV_UPDATE_BACKUP = CLIENT_FRAME_COUNT;
int SV_UPDATE_MASK = CLIENT_FRAME_COUNT - 1;
int net_drop;
int msg_readcount;
int msg_badread;
double realtime = 100.0;
double host_frametime = 0.01;
int g_userid = 1;
qboolean noip;
redirect_t sv_redirected;
netadr_t sv_redirectto;
cmd_source_t cmd_source;
static int giNextUserMsg = 64;
static int g_balreadymoved;
cvar_t* cvar_vars;
char* keybindings[256];
int toggleconsole_key;

// The values that the engine registers these with.
cvar_t rcon_password = { "rcon_password", "secret" };
cvar_t sv_contact = { "sv_contact", "" };
cvar_t sv_lan = { "sv_lan", "0" };
cvar_t sv_allow_upload = { "sv_allowupload", "1", 0, 1.0f };
cvar_t sv_max_upload = { "sv_uploadmax", "0.5", 0, 0.5f };
cvar_t sv_max_upload_count = { "sv_uploadmaxcount", "10", 0, 10.0f };
cvar_t sv_rcon_minfailures = { "sv_rcon_minfailures", "5", 0, 5.0f };
cvar_t sv_rcon_maxfailures = { "sv_rcon_maxfailures", "10", 0, 10.0f };
cvar_t sv_rcon_minfailuretime = { "sv_rcon_minfailuretime", "30", 0, 30.0f };
cvar_t sv_rcon_banpenalty = { "sv_rcon_banpenalty", "0" };
cvar_t sv_allow_download = { "sv_allowdownload", "1", 0, 1.0f };
cvar_t sv_allow_dlfile = { "sv_allow_dlfile", "1", 0, 1.0f };
cvar_t sv_send_resources = { "sv_send_resources", "1", 0, 1.0f };
cvar_t sv_send_logos = { "sv_send_logos", "1", 0, 1.0f };
cvar_t sv_downloadurl = { "sv_downloadurl", "" };
cvar_t sv_minrate = { "sv_minrate", "0" };
cvar_t sv_maxrate = { "sv_maxrate", "0" };
cvar_t sv_voiceenable = { "sv_voiceenable", "1", 0, 1.0f };
cvar_t pausable = { "pausable", "1", 0, 1.0f };
cvar_t host_limitlocal = { "host_limitlocal", "0" };
cvar_t sv_failuretime = { "sv_failuretime", "0.5", 0, 0.5f };
cvar_t clockwindow = { "clockwindow", "0.5", 0, 0.5f };

namespace fixture {
std::string console;
std::string hostname = "server";
std::string said;
std::string logged;
std::string sent;
std::string commands;
std::string statusLog;
std::string resourceFile;
std::string configFile;
std::vector<int> fragments;
std::vector<usercmd_t> moves;
int drops;
int connects;
int disconnects;
int customizations;
int infoChanges;
std::string hltvServerinfo;
int newCommands;
int leaf;
int updates;
int commandMilliseconds;
bool steamAccepts = true;
bool logoQueued = true;

static std::vector<std::string> arguments;

void SetArguments( const std::vector<std::string>& values )
{
    arguments = values;
}

static std::string Format( const char* format, va_list values )
{
    char text[8192];
    std::vsnprintf( text, sizeof( text ), format, values );
    return text;
}
}

#define APPEND_FORMATTED( destination ) \
    va_list values; \
    va_start( values, format ); \
    destination += fixture::Format( format, values ); \
    va_end( values )

void Con_Printf( const char* format, ... )
{
    APPEND_FORMATTED( fixture::console );
}

void Con_DPrintf( const char*, ... )
{
}

void Log_Printf( const char* format, ... )
{
    APPEND_FORMATTED( fixture::logged );
}

void COM_Log( const char*, const char* format, ... )
{
    APPEND_FORMATTED( fixture::statusLog );
}

[[noreturn]] void Sys_Error( const char* format, ... )
{
    std::string text;
    APPEND_FORMATTED( text );
    std::fprintf( stderr, "Sys_Error: %s\n", text.c_str() );
    std::exit( EXIT_FAILURE );
}

[[noreturn]] void Host_Error( const char* format, ... )
{
    std::string text;
    APPEND_FORMATTED( text );
    std::fprintf( stderr, "Host_Error: %s\n", text.c_str() );
    std::exit( EXIT_FAILURE );
}

char* va( const char* format, ... )
{
    static char text[4096];
    va_list values;
    va_start( values, format );
    std::vsnprintf( text, sizeof( text ), format, values );
    va_end( values );
    return text;
}

void SV_DropClient( client_t* client, qboolean, const char*, ... )
{
    ++fixture::drops;
    client->active = 0;
    client->connected = 0;
    client->spawned = 0;
}

void SV_ClientPrintf( const char* format, ... )
{
    std::string text;
    APPEND_FORMATTED( text );
    MSG_WriteByte( &host_client->netchan.message, svc_print );
    MSG_WriteString( &host_client->netchan.message, text.c_str() );
}

void SV_BroadcastPrintf( const char*, ... )
{
}

int Cmd_Argc()
{
    return static_cast<int>( fixture::arguments.size() );
}

const char* Cmd_Argv( int index )
{
    return index < Cmd_Argc() ? fixture::arguments[index].c_str() : "";
}

void Cmd_ExecuteString( char* text, cmd_source_t )
{
    fixture::commands += text;
}

void Cbuf_AddText( const char* text )
{
    fixture::commands += text;
}

cvar_t* Cvar_FindVar( const char* )
{
    return nullptr;
}

char* CopyString( char* text )
{
    return std::strcpy( static_cast<char*>( std::malloc( std::strlen( text ) + 1 ) ), text );
}

void Cmd_ForwardToServer()
{
}

void Cvar_SetValue( char*, float )
{
}

byte* COM_LoadFile( char*, int, int* )
{
    if ( fixture::resourceFile.empty() ) {
        return nullptr;
    }
    byte* data = static_cast<byte*>( std::malloc( fixture::resourceFile.size() + 1 ) );
    std::memcpy( data, fixture::resourceFile.c_str(), fixture::resourceFile.size() + 1 );
    return data;
}

int FS_FPrintf( FileHandle_t, const char* format, ... )
{
    APPEND_FORMATTED( fixture::configFile );
    return 0;
}

void COM_FreeFile( void* data )
{
    std::free( data );
}

// As in the engine while a map loads: a known name returns its slot, and a full table is fatal.
int PF_precache_generic_I( char* name )
{
    for ( int index = 0; index < MAX_GENERIC; ++index ) {
        if ( index > 0 && !sv.generic_precache[index] ) {
            sv.generic_precache[index] = name;
            return index;
        }
        if ( sv.generic_precache[index] && !std::strcmp( sv.generic_precache[index], name ) ) {
            return index;
        }
    }
    Host_Error( "PF_precache_generic_I: overflow" );
}

void NET_SendPacket( netsrc_t, int length, void* data, netadr_t )
{
    fixture::sent.append( static_cast<const char*>( data ), length );
}

void Netchan_OutOfBandPrint( netsrc_t, netadr_t, char* format, ... )
{
    APPEND_FORMATTED( fixture::sent );
}

void Netchan_CreateFragments( qboolean, netchan_t*, sizebuf_t* message )
{
    fixture::fragments.push_back( message->cursize );
}

int Netchan_CreateFileFragmentsFromBuffer( qboolean, netchan_t*, char*, byte*, int size )
{
    if ( fixture::logoQueued ) {
        fixture::fragments.push_back( size );
    }
    return fixture::logoQueued;
}

qboolean HPAK_GetDataPointer( const char*, resource_t*, byte** data, int* size )
{
    constexpr int LOGO_BYTES = 64;
    *data = static_cast<byte*>( std::calloc( 1, LOGO_BYTES ) );
    *size = LOGO_BYTES;
    return TRUE;
}

void Netchan_Setup(
    netsrc_t, netchan_t* channel, netadr_t address, int slot, void* state, int ( *fragmentSize )( void* ) )
{
    std::memset( channel, 0, sizeof( *channel ) );
    channel->remote_address = address;
    channel->player_slot = slot + 1;
    channel->connection_status = state;
    channel->pfnNetchan_Blocksize = fragmentSize;
    channel->message.data = channel->message_buf;
    channel->message.maxsize = sizeof( channel->message_buf );
    channel->message.flags = FSB_ALLOWOVERFLOW;
}

char* NET_AdrToString( netadr_t address )
{
    return va( "%d.%d.%d.%d:%d", address.ip[0], address.ip[1], address.ip[2], address.ip[3], address.port );
}

char* NET_BaseAdrToString( netadr_t address )
{
    return va( "%d.%d.%d.%d", address.ip[0], address.ip[1], address.ip[2], address.ip[3] );
}

qboolean Steam_NotifyClientConnect( client_t*, const void*, unsigned int )
{
    ++fixture::connects;
    return fixture::steamAccepts;
}

const char* SV_GetClientIDString( client_t* )
{
    return "STEAM_0:0:1";
}

void MSG_ReadUsercmd( usercmd_t* command, usercmd_t* previous )
{
    *command = *previous;
    command->viewangles[0] = static_cast<float>( MSG_ReadByte() );
    command->msec = static_cast<byte>( fixture::commandMilliseconds );
}

void SV_RunCmd( usercmd_t* command, int )
{
    constexpr double MILLISECONDS_PER_SECOND = 1000.0;
    fixture::moves.push_back( *command );
    host_client->cmdtime += command->msec / MILLISECONDS_PER_SECOND;
}

qboolean COM_CreateCustomization(
    customization_t* list, resource_t* resource, int, int, customization_t** created, int* )
{
    ++fixture::customizations;
    auto* item = static_cast<customization_t*>( std::calloc( 1, sizeof( customization_t ) ) );
    item->resource = *resource;
    item->pNext = list->pNext;
    list->pNext = item;
    *created = item;
    return TRUE;
}

void COM_ClearCustomizationList( customization_t* list, qboolean )
{
    while ( customization_t* item = list->pNext ) {
        list->pNext = item->pNext;
        std::free( item );
    }
}

int COM_SizeofResourceList( resource_t*, resourceinfo_t* )
{
    return 0;
}

int SV_PointLeafnum( vec_t* )
{
    return fixture::leaf;
}

static byte* AllLeaves()
{
    static byte leaves[64];
    std::memset( leaves, 0xff, sizeof( leaves ) );
    // The byte before the array decides a check of leaf 0, so keep it in bounds here and check the result.
    leaves[0] = 0xff;
    return leaves + 1;
}

byte* CM_LeafPVS( int )
{
    return AllLeaves();
}

byte* CM_LeafPAS( int )
{
    return AllLeaves();
}

void SV_New_f()
{
    ++fixture::newCommands;
}

void SV_ParseStringCommand( client_t* )
{
    MSG_ReadString();
    ++fixture::newCommands;
    MSG_WriteString( &host_client->netchan.message, std::string( 2000, 'x' ).c_str() );
}

// The string and memory helpers do what the C library does.
void Q_memset( void* destination, int value, int count ) { std::memset( destination, value, count ); }
void Q_memcpy( void* destination, const void* source, int count ) { std::memcpy( destination, source, count ); }
int Q_memcmp( const void* first, const void* second, int count ) { return std::memcmp( first, second, count ); }
void Q_strcpy( char* destination, const char* source ) { std::strcpy( destination, source ); }
void Q_strncpy( char* destination, const char* source, int count ) { std::strncpy( destination, source, count ); }
int Q_strlen( const char* text ) { return static_cast<int>( std::strlen( text ) ); }
int Q_strcmp( const char* first, const char* second ) { return std::strcmp( first, second ); }
int Q_strncmp( const char* first, const char* second, int count ) { return std::strncmp( first, second, count ); }
int Q_strnicmp( const char* first, const char* second, int count ) { return _strnicmp( first, second, count ); }
int Q_strcasecmp( const char* first, const char* second ) { return _stricmp( first, second ); }
int Q_stricmp( const char* first, const char* second ) { return _stricmp( first, second ); }
char* Q_strstr( const char* text, const char* part ) { return const_cast<char*>( std::strstr( text, part ) ); }
const char* Q_stristr( const char* text, const char* part ) { return std::strstr( text, part ); }
int Q_atoi( const char* text ) { return std::atoi( text ); }
float Q_atof( const char* text ) { return static_cast<float>( std::atof( text ) ); }

// Not reached with this input, or without an effect that the tests look at.
void COM_FixSlashes( char* ) {}
char* COM_FileExtension( const char* ) { return const_cast<char*>( "res" ); }
unsigned int FS_FileSize( const char* ) { return 0; }
int Draw_DecalSize( int ) { return 0; }
void Cvar_DirectSet( cvar_t*, const char* ) {}
std::string SV_CseHltvServerinfoCommand()
{
    return fixture::hltvServerinfo;
}
void Mem_Free( void* memory ) { std::free( memory ); }
void Z_Free( void* memory ) { std::free( memory ); }
void* Z_Malloc( int bytes ) { return std::calloc( 1, bytes ); }
void* Mem_ZeroMalloc( std::size_t bytes ) { return std::calloc( 1, bytes ); }
qboolean PR_IsEmptyString( const char* text ) { return !text[0]; }
qboolean Master_IsLanGame() { return FALSE; }
qboolean Steam_GSBSecure() { return FALSE; }
qboolean Steam_GSBSecurePreference() { return FALSE; }
qboolean Steam_GSBLoggedOn() { return FALSE; }
qboolean Steam_GSSteamIDIsValidOrLAN( uint64 ) { return TRUE; }
uint64 Steam_GSGetSteamID() { return 0; }
const char* Steam_GetGSUniverse() { return ""; }
qboolean Steam_NotifyBotConnect( client_t* ) { return TRUE; }
void Steam_NotifyClientDisconnect( client_t* ) {}
void Steam_UpdateRichPresence() {}
bool ISteamGameServer_BUpdateUserData( uint64, const char*, uint32 ) { return true; }
void NotifyDedicatedServerUI( const char* ) {}
void RemoveStatusLog() {}
void ReleaseEntityDLLFields( edict_t* ) {}
void InitEntityDLLFields( edict_t* ) {}
void SV_WriteClientdataToMessage( client_t*, sizebuf_t* ) {}
void SV_WriteEntitiesToClient( client_t*, sizebuf_t* ) {}
qboolean Netchan_CanPacket( netchan_t* ) { return TRUE; }
void Netchan_Transmit( netchan_t*, int, byte* ) { ++fixture::updates; }
char* Host_SaveGameDirectory() { return const_cast<char*>( "SAVE/" ); }
void SV_CheckUpdateRate( double* ) {}
void SV_CountPlayers( int* count ) { *count = 0; }
void SV_PropagateCustomizations() {}
int SV_GetFragmentSize( void* ) { return 1024; }
int build_number() { return 1; }
float SV_CalcClientTime( client_t* ) { return 0.0f; }
qboolean SV_CheckFile( sizebuf_t*, char* ) { return TRUE; }

qboolean SV_UploadComplete( client_t* client );
void SV_BatchUploadRequest( client_t* client );
void SV_ParseVoiceData( client_t* client );
void SV_ParseMove( client_t* client );
void SV_ParseResourceList( client_t* client );
void SV_ParseConsistencyResponse( client_t* ) {}
void SV_ParseDelta( client_t* ) {}
void SV_IgnoreHLTV( client_t* ) {}
void SV_ParseCvarValue( client_t* ) {}
void SV_ParseCvarValue2( client_t* ) {}
int SV_CalcPing( client_t* ) { return 0; }
int GetGameAppID() { return 10; }
void SV_ClearFrames( client_frame_t** frames )
{
    std::free( *frames );
    *frames = nullptr;
}
void SV_SendUserReg( sizebuf_t* ) {}
void SV_Multicast( edict_t*, vec_t*, int, qboolean ) {}
qboolean Host_IsSinglePlayerGame() { return svs.maxclients == 1; }
void Netchan_Clear( netchan_t* channel ) { SZ_Clear( &channel->message ); }
void Netchan_FragSend( netchan_t* ) {}
qboolean NET_IsConfigured() { return TRUE; }
qboolean NET_IsReservedAdr( netadr_t ) { return TRUE; }
qboolean NET_IsLocalAddress( netadr_t ) { return FALSE; }
qboolean NET_CompareClassBAdr( netadr_t, netadr_t ) { return TRUE; }
void NET_CheckCleanupFakeIPConnection( netsrc_t, netadr_t* ) {}
unsigned int NET_NetAdr_GetIPNetworkByteOrder( netadr_t* ) { return 0; }
void COM_StripExtension( const char* path, char* output ) { std::strcpy( output, path ); }
void COM_DefaultExtension( char*, char* ) {}
void COM_UnMunge( byte*, int, int ) {}
void COM_UnMunge2( byte*, int, int ) {}
byte COM_BlockSequenceCRCByte( byte*, int, int ) { return 0; }
const char* Cvar_VariableString( const char* ) { return fixture::hostname.c_str(); }
const char* Cmd_Args()
{
    static char text[1024];
    std::snprintf( text, sizeof( text ), "%s", Cmd_Argv( 1 ) );
    return text;
}
void PF_WriteByte_I( int ) {}
void Sys_Printf( const char*, ... ) {}
void Q_strcat( char* output, const char* text ) { std::strcat( output, text ); }
void PF_WriteString_I( const char* text ) { fixture::said = text; }
void CL_NoteStatusCommand() {}
qboolean HPAK_ResourceForHash( const char*, byte*, resource_t* ) { return TRUE; }

// Not MD5, but every byte changes the digest.
void MD5Init( MD5Context_t* context )
{
    constexpr unsigned int FNV_OFFSET = 2166136261u;
    for ( unsigned int index = 0; index < MD5_DIGEST_BYTES / sizeof( unsigned int ); ++index ) {
        context->buf[index] = FNV_OFFSET + index;
    }
}

void MD5Update( MD5Context_t* context, const byte* bytes, unsigned int size )
{
    constexpr unsigned int FNV_PRIME = 16777619u;
    for ( unsigned int offset = 0; offset < size; ++offset ) {
        for ( unsigned int index = 0; index < MD5_DIGEST_BYTES / sizeof( unsigned int ); ++index ) {
            context->buf[index] = ( context->buf[index] ^ bytes[offset] ) * FNV_PRIME;
        }
    }
}

void MD5Final( byte* digest, MD5Context_t* context ) { std::memcpy( digest, context->buf, MD5_DIGEST_BYTES ); }
char* MD5_Print( byte* ) { return const_cast<char*>( "" ); }
int32 RandomLong( int32 low, int32 ) { return low; }

qboolean IsSafeFileToDownload( const char* ) { return TRUE; }
int Netchan_CreateFileFragments( qboolean, netchan_t*, char* ) { return 0; }
void COM_HexConvert( const char*, int, byte* output ) { std::memset( output, 0, MD5_DIGEST_BYTES ); }

qboolean com_ignorecolons;
NEW_DLL_FUNCTIONS gNewDLLFunctions;
cvar_t sv_password = { "sv_password", "" };
cvar_t sv_proxies = { "sv_proxies", "1", 0, 1.0f };
vec3_t vec3_origin;
static int EngineEndianness( int value ) { return value; }
int ( *BigLong )( int ) = EngineEndianness;
int ( *LittleLong )( int ) = EngineEndianness;

edict_t* EDICT_NUM( int index )
{
    return &sv.edicts[index];
}

int NUM_FOR_EDICT( const edict_t* entity )
{
    return static_cast<int>( entity - sv.edicts );
}

#define MSG_FL_BROADCAST 1
#define MSG_FL_ONE 0x80
#define MAX_USER_MSG_DATA 192
#define SND_SPAWNING ( 1 << 8 )
#include "server.inc"

void PF_MessageBegin_I( int destination, int type, const float*, edict_t* entity )
{
    gMsgStarted = TRUE;
    gMsgDest = destination;
    gMsgType = type;
    gMsgEntity = entity;
    SZ_Clear( &gMsgBuffer );
}

void BeginTestMessage( int destination, int type, int bytes )
{
    gMsgStarted = TRUE;
    gMsgDest = destination;
    gMsgType = type;
    gMsgEntity = nullptr;
    SZ_Clear( &gMsgBuffer );
    MSG_WriteBuf( &gMsgBuffer, bytes, std::string( bytes, 'm' ).data() );
}
