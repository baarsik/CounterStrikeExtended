// Production connect, disconnect and redirect code on top of stand-ins for the network, sound, menu and server.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

using qboolean = int;
using byte = unsigned char;
enum cactive_t { ca_dedicated, ca_disconnected, ca_connecting, ca_connected, ca_uninitialized, ca_active };
enum CareerStateType { CAREER_NONE, CAREER_LOADING };
constexpr int FALSE = 0;
constexpr int TRUE = 1;
constexpr int MAX_PATH = 260;
constexpr int src_command = 1;
constexpr int NA_UNUSED = 0;
constexpr int clc_stringcmd = 3;
constexpr char S2C_REDIRECT = 'L';

struct netadr_t {
    int type;
};
struct netchan_t {
    int sock;
    netadr_t remote_address;
};
struct cvar_t {
    float value;
};
struct cached_server_t {
    netadr_t adr;
};
struct {
    cactive_t state;
    char servername[MAX_PATH];
    double connect_time;
    int connect_retry;
    int passive;
    int spectator;
    int isVAC2Secure;
    std::uint64_t GameServerSteamID;
    int build_num;
    int challenge;
    int demoplayback;
    int demorecording;
    int timedemo;
    int signon;
    int connect_stream;
    int game_stream;
    netchan_t netchan;
} cls;

int g_bRedirectedToProxy;
CareerStateType g_careerState;
netadr_t g_GameServerAddress;
netadr_t net_from;
cached_server_t cached_servers[1];
cvar_t scr_downloading;
cvar_t sys_timescale;
cvar_t sv_allow_autoaim;
cvar_t sv_allow_shaders;
int num_servers;
int msg_buckets[1];
int total_data[1];
int cmd_source = src_command;
qboolean g_bIsCStrike;
qboolean g_bIsCZero;
qboolean gfExtendedError;
float g_LastScreenUpdateTime;
const char* preparingConnectionAddress = nullptr;

namespace {
std::string arguments;
std::string queued;
}

#define Q_strncpy std::strncpy
#define Q_strcpy std::strcpy
#define Q_strcmp std::strcmp
#define Q_strstr std::strstr
#define Q_strnicmp std::strncmp
#define Q_atoi std::atoi
#define Q_memset std::memset

namespace cse::server_dns {
struct ServerSrv {};
bool IsSrvCandidate( const char* ) { return false; }
std::optional<ServerSrv> LookupServerSrv( const char* ) { return {}; }
std::string FormatSrvEndpoint( const ServerSrv& ) { return {}; }
}

int Cmd_Argc() { return arguments.empty() ? 1 : 2; }
const char* Cmd_Args() { return arguments.c_str(); }
void Cbuf_AddText( const char* text ) { queued += text; }
void Con_Printf( const char*, ... ) {}
void COM_ExplainDisconnection( qboolean, const char*, ... ) {}
const char* NET_AdrToString( netadr_t ) { return ""; }
bool IsFromConnectedServer( netadr_t ) { return true; }
void SetCStrikeFlags() {}
void SetCareerAudioState( qboolean ) {}
void SPR_Shutdown_NoModelFree() {}
void S_StopAllSounds( qboolean ) {}
void CL_StopPlayback() {}
void CL_Stop_f() {}
void CL_HTTPStop_f() {}
void FS_LogLevelLoadStarted( const char* ) {}
void NET_LeaveGroup( int, int ) {}
void NET_Config( qboolean ) {}
void Netchan_Transmit( netchan_t*, int, byte* ) {}
void Netchan_Clear( netchan_t* ) {}
void Steam_GSTerminateGameConnection() {}
bool Host_IsServerActive() { return false; }
bool Host_IsShuttingDown() { return false; }
void Host_ShutdownServer( qboolean ) {}
void CloseSecurityModule() {}
void CL_ClearState( qboolean ) {}
void NET_CheckCleanupFakeIPConnection( int, netadr_t* ) {}
void CL_DeallocateDynamicData() {}
void Cvar_DirectSet( cvar_t*, const char* ) {}
void VGuiWrap2_NotifyOfServerDisconnect() {}
void StopLoadingProgressBar() {}
void StartLoadingProgressBar( const char*, int ) {}
void SetLoadingProgressBarStatusText( const char* ) {}

#include "redirect.inc"

namespace {
constexpr char PLAIN_SERVER[] = "10.0.0.1:27015";
constexpr char PROXY[] = "10.0.0.2:27020";

void Require( bool condition, const char* message )
{
    if ( !condition ) {
        std::fprintf( stderr, "%s\n", message );
        std::exit( EXIT_FAILURE );
    }
}

void Connect( const std::string& server )
{
    arguments = server;
    CL_Connect_f();
    Require( cls.state == ca_connecting && server == cls.servername, "the client does not connect" );
}

// Receives a redirect to the proxy and runs the connect command that it queues.
void FollowRedirect()
{
    char message[] = "L10.0.0.2:27020";
    queued.clear();
    ReceiveRedirect( message );
    Require( queued == std::string( "connect " ) + PROXY + "\n", "the redirect did not queue its connect command" );
    Connect( PROXY );
}
}

int main()
{
    Connect( PLAIN_SERVER );
    Require( !g_bRedirectedToProxy, "a chosen server must be a proxy" );

    FollowRedirect();
    Require( g_bRedirectedToProxy, "the redirect's own connect lost the check for a proxy" );
    Connect( PROXY );
    Require( g_bRedirectedToProxy, "a retry of the redirect lost the check for a proxy" );

    // The proxy never answers, and the player chooses another server.
    Connect( PLAIN_SERVER );
    Require( !g_bRedirectedToProxy, "a server chosen after a failed redirect must be a proxy" );

    FollowRedirect();
    CL_Disconnect();
    Require( !g_bRedirectedToProxy, "disconnecting kept the redirect" );
    Connect( PROXY );
    Require( !g_bRedirectedToProxy, "a server chosen after disconnecting must be a proxy" );

    // An attempt that ends before the queued command runs leaves nothing to follow.
    char message[] = "L10.0.0.2:27020";
    ReceiveRedirect( message );
    CL_Disconnect();
    Connect( PROXY );
    Require( !g_bRedirectedToProxy, "a redirect outlived its attempt" );
    Connect( PLAIN_SERVER );
    Require( !g_bRedirectedToProxy, "a redirect came back" );
    return EXIT_SUCCESS;
}
