// Production client functions on top of small stand-ins for the renderer, sound, network and file services.
#include "fixture.h"

#if defined(_WIN32)
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif

constexpr int CLIENT_FRAME_COUNT = 64; // frames kept for each client
constexpr int FORMATTED_TEXT_BYTES = 1024;

// State that the engine owns.
client_state_t cl;
client_static_t cls;
server_t sv;
sizebuf_t net_message;
cl_entity_t* cl_entities;
playermove_t g_clmove;
playermove_t* pmove = &g_clmove;
local_state_t spectatorState;
movevars_t movevars;
double parsecounttime;
double g_flLatency;
double realtime = 100.0;
int CL_UPDATE_BACKUP = CLIENT_FRAME_COUNT;
int CL_UPDATE_MASK = CLIENT_FRAME_COUNT - 1;
int gHostSpawnCount;
int cszrawsentences;
char* rgpszrawsentence[MAX_SENTENCES];
char com_token[COM_TOKEN_SIZE];
qboolean com_ignorecolons;
char** com_argv;
modinfo_t gmodinfo;
vec3_t player_mins[4] = {};
vec3_t player_maxs[4] = {};
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
cvar_t cl_solid_players = { "cl_solid_players", "1", 0, 1.0f };
cvar_t cl_needinstanced = { "cl_needinstanced", "0" };
cvar_t cl_allow_download = { "cl_allowdownload", "1", 0, 1.0f };
cvar_t cl_download_ingame = { "cl_download_ingame", "1", 0, 1.0f };
cvar_t fs_startup_timings = { "fs_startup_timings", "0" };
cvar_t mp_decals = { "mp_decals", "300", 0, 300.0f };
cvar_t sp_decals = { "sp_decals", "4096", 0, 4096.0f };
cvar_t cl_filterstuffcmd = { "cl_filterstuffcmd", "1", 0, 1.0f };
cvar_t sv_cheats = { "sv_cheats", "0" };
cvar_t sv_allow_autoaim = { "sv_allow_autoaim", "0" };
cvar_t sv_allow_shaders = { "sv_allow_shaders", "0" };
const char* command_argv_empty = "";

int g_bIsTFC;

namespace fixture {
std::vector<std::string> sounds;
vec3_t soundOrigin;
std::vector<std::string> requests;
std::vector<int> fragments;
std::vector<std::string> gameDirectories;
std::map<std::string, std::vector<byte>> files;
int directorBytes;
int registrations;
CRC32_t mapChecksum;
std::map<std::string, std::vector<byte>> reservedFiles;
std::vector<std::string> unmarkedMaps;
int packets;
int movePlayer;
int moveHull;
bool serverActive;
std::vector<std::string> serverinfos;
std::vector<std::string> policies;
std::vector<std::string> fogLines;
std::string leaveReason;
std::string disconnectTitle;
std::vector<std::string> disconnectTexts;
int allowAllCalls;
std::string gameDirectory = "cstrike";
std::vector<std::string> serverCommands;
}

// Host and console.
static std::string Format( const char* format, va_list arguments ) {
    char text[FORMATTED_TEXT_BYTES];
    vsnprintf( text, sizeof( text ), format, arguments );
    return text;
}

void Host_Error( const char* format, ... ) {
    va_list arguments;
    va_start( arguments, format );
    const std::string text = Format( format, arguments );
    va_end( arguments );
    throw fixture::HostError( text );
}

void Host_EndGame( const char* format, ... ) {
    va_list arguments;
    va_start( arguments, format );
    const std::string text = Format( format, arguments );
    va_end( arguments );
    throw fixture::HostEndGame( text );
}

void Sys_Error( const char* format, ... ) {
    std::fprintf( stderr, "engine error: %s\n", format );
    std::abort();
}

void Con_Printf( const char*, ... ) {}
void Con_DPrintf( const char*, ... ) {}
void Con_NXPrintf( con_nprint_s*, char*, ... ) {}
void Cmd_AddCommand( char*, xcommand_t ) {}
void Cvar_SetValue( char*, float ) {}

void Cvar_DirectSet( cvar_t* variable, const char* value ) {
    variable->value = static_cast<float>( std::atof( value ) );
}

// Strings and memory.
int Q_strlen( const char* text ) {
    return static_cast<int>( std::strlen( text ) );
}

int Q_strcasecmp( const char* first, const char* second ) {
    return strcasecmp( first, second );
}

int Q_strnicmp( const char* first, const char* second, int count ) {
    return strncasecmp( first, second, static_cast<size_t>( count ) );
}

int Q_stricmp( const char* first, const char* second ) {
    return strcasecmp( first, second );
}

void Q_strncpy( char* destination, const char* source, int count ) {
    std::strncpy( destination, source, static_cast<size_t>( count ) );
}

// Only older reference sources use this one.
void Q_strcpy( char* destination, const char* source ) {
    std::strcpy( destination, source );
}

int Q_atoi( const char* text ) {
    return std::atoi( text );
}

float Q_atof( const char* text ) {
    return static_cast<float>( std::atof( text ) );
}

void Q_memset( void* destination, int value, int count ) {
    std::memset( destination, value, static_cast<size_t>( count ) );
}

void Q_memcpy( void* destination, const void* source, int count ) {
    std::memcpy( destination, source, static_cast<size_t>( count ) );
}

int Q_memcmp( const void* first, const void* second, int count ) {
    return std::memcmp( first, second, static_cast<size_t>( count ) );
}

void* Mem_ZeroMalloc( size_t size ) {
    return std::calloc( 1, size );
}

char* Mem_Strdup( const char* text ) {
    return strdup( text );
}

void Mem_Free( void* memory ) {
    std::free( memory );
}

void* Z_Malloc( int size ) {
    return Mem_ZeroMalloc( static_cast<size_t>( size ) );
}

void Z_Free( void* memory ) {
    Mem_Free( memory );
}

static int KeepLong( int value ) {
    return value;
}
int ( *LittleLong )( int ) = KeepLong;

char* va( const char* format, ... ) {
    static char text[FORMATTED_TEXT_BYTES];
    va_list arguments;
    va_start( arguments, format );
    vsnprintf( text, sizeof( text ), format, arguments );
    va_end( arguments );
    return text;
}

const char* Info_ValueForKey( const char*, const char* ) {
    return "";
}

char* COM_BinPrintf( byte*, int ) {
    static char text[] = "00";
    return text;
}

int COM_CheckParm( const char* ) {
    return 0;
}

void COM_FixSlashes( char* ) {}

char* COM_FileBase( const char*, char* base ) {
    return base;
}

void COM_Munge( byte*, int, int ) {}
void COM_UnMunge( byte*, int, int ) {}
void COM_UnMunge3( byte*, int, int ) {}

void COM_AddDefaultDir( char* directory ) {
    fixture::gameDirectories.emplace_back( directory );
}

// Files. The demo functions work on ordinary files.
byte* COM_LoadFile( char* name, int, int* ) {
    const auto file = fixture::files.find( name );
    if ( file == fixture::files.end() ) {
        return nullptr;
    }
    byte* text = static_cast<byte*>( std::calloc( file->second.size() + 1, 1 ) );
    std::copy( file->second.begin(), file->second.end(), text );
    return text;
}

int FS_FileExists( const char* name ) {
    return fixture::files.count( name ) != 0;
}

int FS_Read( void* output, int size, int count, FileHandle_t file ) {
    const size_t bytes = static_cast<size_t>( size ) * static_cast<size_t>( count );
    return static_cast<int>( std::fread( output, 1, bytes, static_cast<FILE*>( file ) ) );
}

int FS_Write( const void* input, int size, int count, FileHandle_t file ) {
    const size_t bytes = static_cast<size_t>( size ) * static_cast<size_t>( count );
    return static_cast<int>( std::fwrite( input, 1, bytes, static_cast<FILE*>( file ) ) );
}

void FS_Flush( FileHandle_t file ) {
    std::fflush( static_cast<FILE*>( file ) );
}

void FS_LogLevelLoadStarted( const char* ) {}

int MD5_Hash_File( byte* digest, char* name, int, int, uint32_t* ) {
    const auto file = fixture::files.find( name );
    if ( file == fixture::files.end() ) {
        return 0;
    }
    std::memcpy( digest, file->second.data(), std::min<size_t>( file->second.size(), MD5_DIGEST_BYTES ) );
    return 1;
}

void CRC32_Init( CRC32_t* ) {}

CRC32_t CRC32_Final( CRC32_t crc ) {
    return crc;
}

int CRC_File( CRC32_t*, char* ) {
    return 1;
}

qboolean HPAK_GetDataPointer( const char*, resource_t*, byte**, int* ) {
    return false;
}

void HPAK_CheckSize( const char* ) {}

// Models, sound and drawing.
model_t* fixture::model = nullptr;

model_t* CL_GetModelByIndex( int ) {
    return fixture::model;
}

qboolean Mod_ValidateCRC( const char*, CRC32_t ) {
    return true;
}

int R_GetStudioBounds( const char*, float*, float* ) {
    return 1;
}

void Mod_NeedCRC( const char*, qboolean ) {}
void R_AllocObjects( int ) {}
void R_DestroyObjects() {}
void R_ForceCVars( qboolean ) {}
void R_KillDeadBeams( int ) {}

static void RecordSound( const sfx_t* sound, const vec_t* origin ) {
    fixture::sounds.emplace_back( sound ? sound->name : "none" );
    VectorCopy( origin, fixture::soundOrigin );
}

void S_StartStaticSound( int, int, sfx_t* sound, vec_t* origin, float, float, int, int ) {
    RecordSound( sound, origin );
}

void S_StartDynamicSound( int, int, sfx_t* sound, vec_t* origin, float, float, int, int ) {
    RecordSound( sound, origin );
}

void ContinueLoadingProgressBar( const char*, int, float ) {}
void SetLoadingProgressBarStatusText( const char* ) {}
void SetSecondaryProgressBar( float ) {}
void VGuiWrap2_LoadingStarted( const char*, const char* ) {}
double Sys_FloatTime() {
    return realtime;
}

// Client services around the extracted functions.
static void ParseFileNotification( char**, char** ) {}
static void ArgumentCountNotification() {}
static void ArgumentNotification( int* ) {}
cl_enginefunc_dst_t g_engdstAddrs = [] {
    cl_enginefunc_dst_t table{};
    table.COM_ParseFile = ParseFileNotification;
    table.Cmd_Argc = ArgumentCountNotification;
    table.Cmd_Argv = ArgumentNotification;
    return table;
}();

void ClientDLL_DirectorMessage( int size, void* ) {
    fixture::directorBytes = size;
}

void ClientDLL_MoveClient( playermove_s* move ) {
    fixture::movePlayer = move->player_index;
    fixture::moveHull = move->usehull;
}

void ClientDLL_HudVidInit() {}
void ClientDLL_PostRunCmd( local_state_s*, local_state_s*, usercmd_s*, int, double, unsigned int ) {}
void ClientDLL_TxferPredictionData( entity_state_s*, const entity_state_s*, clientdata_s*, const clientdata_s*,
    weapon_data_s*, const weapon_data_s* ) {}
void PM_CL_PlaySound( int, const char*, float, float, int, int ) {}
const char* PM_CL_TraceTexture( int, float*, float* ) {
    return nullptr;
}
void PM_CL_PlaybackEventFull( int, int, unsigned short, float, float*, float*, float, float, int, int, int, int ) {}
const char* CL_PredictionPhysicsInfo( const char*, const char* ) {
    return "";
}

void CL_ProcessPacket( frame_t* ) {
    ++fixture::packets;
}

void CL_RegisterResources( sizebuf_t* ) {
    ++fixture::registrations;
}

qboolean CL_PrecacheResources() {
    return true;
}

qboolean CL_CheckGameDirectory( char* ) {
    return true;
}

qboolean IsSafeFileToDownload( const char* ) {
    return true;
}

qboolean COM_CreateCustomization( customization_t*, resource_t*, int, int, customization_t**, int* ) {
    return true;
}

DownloadManagerFixture TheDownloadManager;

static std::map<std::string, std::vector<byte>>::iterator FindReserve( const std::string& name ) {
    return std::find_if( fixture::reservedFiles.begin(), fixture::reservedFiles.end(),
        [&name]( const auto& file ) { return http_download::SameFile( file.first, name ); } );
}

int CL_HasReservedHTTPDownload( const char* name ) {
    return FindReserve( name ) != fixture::reservedFiles.end();
}

// The order of the production client: a file that is there wins, and a damaged copy is not judged.
http_download::ReserveResult DownloadManagerFixture::SettleReserve( const std::string& name ) {
    const auto found = FindReserve( name );
    if ( found == fixture::reservedFiles.end() ) {
        return http_download::ReserveResult::kNone;
    }
    const auto [gamePath, content] = *found;
    fixture::reservedFiles.erase( found );
    if ( FS_FileExists( gamePath.c_str() ) ) {
        return http_download::ReserveResult::kNone;
    }
    if ( content.empty() ) {
        return http_download::ReserveResult::kLost;
    }
    const std::string data = gamePath + ".http.part";
    fixture::files[data] = content;
    const bool usable = IsReservedFileUsable( gamePath, data );
    fixture::files.erase( data );
    if ( !usable ) {
        return http_download::ReserveResult::kRefused;
    }
    fixture::files[gamePath] = content;
    return http_download::ReserveResult::kPlaced;
}

void DownloadManagerFixture::UnmarkMap( const std::string& serverMapName ) {
    fixture::unmarkedMaps.push_back( serverMapName );
}

std::string CurrentServerMapName() {
    return cl.levelname;
}

int CRC_MapFile( CRC32_t* checksum, char* name ) {
    *checksum = fixture::mapChecksum;
    return FS_FileExists( name );
}

int CL_CanUseHTTPDownload() {
    return false;
}

int CL_GetDownloadQueueSize() {
    return 0;
}

void CL_QueueHTTPDownload( const char*, int ) {}
void CL_BeginHTTPDownloads() {}
void COM_ExplainDisconnection( qboolean, const char* format, ... ) {
    fixture::disconnectTitle = format;
}
void COM_HexConvert( const char*, int, byte* ) {}
void HPAK_AddLump( qboolean, const char*, resource_t*, void*, FileHandle_t ) {}
qboolean Host_IsServerActive() {
    return fixture::serverActive;
}

void CL_SetCsePolicy( const char* text, const char* fogLine ) {
    fixture::policies.emplace_back( text );
    fixture::fogLines.emplace_back( fogLine );
}

const char* CL_CseLeaveReason() {
    return fixture::leaveReason.empty() ? nullptr : fixture::leaveReason.c_str();
}

void SCR_EndLoadingPlaque() {}
void VGUI2_OnDisconnectFromServer( int ) {}

void COM_ExtendedExplainDisconnection( qboolean, const char* format, ... ) {
    char text[FORMATTED_TEXT_BYTES];
    va_list values;
    va_start( values, format );
    std::vsnprintf( text, sizeof( text ), format, values );
    va_end( values );
    fixture::disconnectTexts.emplace_back( text );
}

void CL_SetCseServerinfo( const char* info ) {
    fixture::serverinfos.emplace_back( info );
}

void CL_AllowAllCseFeatures() {
    ++fixture::allowAllCalls;
}

int g_bIsCStrike;
int g_bIsCZero;

// The production function decides only once, because the folder never changes while the game runs.
void SetCStrikeFlags() {
    g_bIsCStrike = fixture::gameDirectory == "cstrike";
    g_bIsCZero = fixture::gameDirectory == "czero";
}

bool CL_ConsumeReGameDLLMovementReply( const char* ) {
    return false;
}

qboolean Host_IsSinglePlayerGame() {
    return cl.maxclients == 1;
}

void Cbuf_AddTextToUntrustedBuffer( const char* text ) {
    fixture::serverCommands.emplace_back( text );
}

void CL_RegisterCustomization( resource_t* ) {}
void CL_MarkMapAsUsingHTTPDownload() {}
void CL_HTTPStop_f() {}
void COM_ClearCustomizationList( customization_t*, qboolean ) {}
void CL_ServerStatusPlayerUpdated( int ) {}
void CL_ComputePlayerOrigin( cl_entity_t* ) {}
void CL_ResetFrameStats( frame_t* ) {}
void CL_HudMessage( const char* ) {}
void CL_SignonReply() {}
void CL_BeginDemoStartup() {}
void CL_ClearState( qboolean ) {
    // The production function also resets what is allowed.
    fixture::allowAllCalls = 0;
}
void CL_Disconnect() {}
void Steam_UpdateRichPresence() {}

qboolean NET_LeaveGroup( netsrc_t, netadr_t ) {
    return true;
}

// Each queued fragment list is one transfer. Record its size and its text commands.
void Netchan_CreateFragments( qboolean, netchan_t*, sizebuf_t* message ) {
    if ( !message->cursize ) {
        return;
    }
    fixture::fragments.push_back( message->cursize );
    for ( int position = 0; position < message->cursize; ) {
        const std::string request = reinterpret_cast<const char*>( message->data ) + position + 1;
        fixture::requests.push_back( request );
        position += static_cast<int>( request.size() ) + 2;
    }
}

void Netchan_FragSend( netchan_t* ) {}
