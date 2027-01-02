// Runs a whole join with the production functions: what a server sends first, what the client answers when the map is
// loaded, and the extension messages that follow. Uses the invented features of tests/native/cse_features.
#include "fixture.h"
#include "cse_client_features.h"
#include "cse_client_messages.h"
#include "cse_server_forms.h"
#include "effect_safety.h"
#include "image_consistency.h"
#include "view.h"

// What the functions call outside of client.inc.
extern cvar_t cl_showmessages;
extern cvar_t cl_weaponlistfix;
extern qboolean noclip_anglehack;
extern cl_entity_t* cl_entities;
void AmbientOcclusion_ClearMap();
void Bloom_ClearMap();
void VolumetricFog_ClearMap();
void CL_ClearCaches();
void CL_CreateResourceList();
void CL_InitSpectator();
void CL_PrecacheBSPModels( const char* mapName );
void R_NewMap();
int GetGameAppID();

#include "messages.inc"
#include "client.inc"
#include "join.inc"

cvar_t cl_showmessages = { "cl_showmessages", "0" };
cvar_t cl_weaponlistfix = { "cl_weaponlistfix", "0" };
qboolean noclip_anglehack;
char com_gamedir[GAME_DIRECTORY_BYTES] = "cstrike";

namespace {
constexpr int kClients = 32;
constexpr int kSpawnCount = 7;
constexpr int kMessageBytes = 65536;
constexpr int kReplyBytes = 1024;
constexpr int kNotRegistered = 0;
constexpr int kFirstUserMessage = 64;
constexpr char kSmoke[] = "example_smoke";
constexpr char kMap[] = "maps/de_dust2.bsp";
constexpr char kServerinfo[] = "\\*gamedir\\cstrike";
constexpr char kCaps[] = "csecaps \"1,21\"";

// What a server does while a client joins.
struct Server {
    // The argument of the policy command. Our servers send none when nothing is allowed.
    std::string policy;
    int cseExtSize = USER_MESSAGE_VARIABLE_SIZE;
    std::string serverinfo = kServerinfo;
    int maxClients = kClients;
    // Registered first, so the number of CseExt is different on another server.
    std::vector<std::string> otherMessages = { "ResetHUD" };

    byte NumberOf( const char* name ) const {
        const auto found = std::find( otherMessages.begin(), otherMessages.end(), name );
        return static_cast<byte>( kFirstUserMessage + ( found - otherMessages.begin() ) );
    }
};

byte output[kMessageBytes];
sizebuf_t outgoing;
std::vector<cse::messages::Message> received;
std::vector<std::string> otherReceived;
bool worldLoads = true;
model_t world;

[[noreturn]] void Fail( const char* what ) {
    std::fprintf( stderr, "failed: %s\n", what );
    std::exit( 1 );
}

void Require( bool condition, const char* what ) {
    if ( !condition ) {
        Fail( what );
    }
}

void Begin() {
    outgoing = {};
    outgoing.buffername = "test";
    outgoing.data = output;
    outgoing.maxsize = sizeof( output );
}

// A copy of the exact size, so the sanitizer sees reads past the end.
void ReceiveAll() {
    std::vector<byte> packet( output, output + outgoing.cursize );
    net_message = {};
    net_message.data = packet.data();
    net_message.cursize = outgoing.cursize;
    net_message.maxsize = outgoing.cursize;
    msg_readcount = 0;
    msg_badread = 0;
    while ( msg_readcount < net_message.cursize ) {
        const int type = MSG_ReadByte();
        if ( type == svc_serverinfo ) {
            CL_ParseServerInfo();
        } else if ( type == svc_stufftext ) {
            CL_Parse_StuffText();
        } else if ( type == svc_newusermsg ) {
            AddNewUserMsg();
        } else {
            Require( type >= kFirstUserMessage, "a known message" );
            DispatchUserMsg( type );
        }
        Require( !msg_badread, "a whole message" );
    }
    net_message = {};
}

void WriteStuffText( const std::string& text ) {
    MSG_WriteByte( &outgoing, svc_stufftext );
    MSG_WriteString( &outgoing, text.c_str() );
}

void WriteRegistration( int number, int size, const std::string& name ) {
    char padded[USER_MESSAGE_NAME_BYTES] = {};
    std::strncpy( padded, name.c_str(), sizeof( padded ) - 1 );
    MSG_WriteByte( &outgoing, svc_newusermsg );
    MSG_WriteByte( &outgoing, number );
    MSG_WriteByte( &outgoing, size );
    MSG_WriteBuf( &outgoing, sizeof( padded ), padded );
}

// The answer to "new", in the order of ReHLDS with the module.
void ReceiveNew( const Server& server ) {
    Begin();
    MSG_WriteByte( &outgoing, svc_serverinfo );
    MSG_WriteLong( &outgoing, PROTOCOL_VERSION );
    MSG_WriteLong( &outgoing, kSpawnCount );
    MSG_WriteLong( &outgoing, 0 );
    const byte digest[sizeof( cl.clientdllmd5 )] = {};
    MSG_WriteBuf( &outgoing, sizeof( digest ), digest );
    MSG_WriteByte( &outgoing, server.maxClients );
    MSG_WriteByte( &outgoing, 0 );
    MSG_WriteByte( &outgoing, 0 );
    for ( const char* text : { "cstrike", "host", kMap, "" } ) {
        MSG_WriteString( &outgoing, text );
    }
    MSG_WriteByte( &outgoing, 0 );
    if ( !server.policy.empty() ) {
        WriteStuffText( std::string( "cse_features \"" ) + server.policy + "\"\n" );
    }
    for ( const std::string& name : server.otherMessages ) {
        WriteRegistration( server.NumberOf( name.c_str() ), 1, name );
    }
    if ( server.cseExtSize != kNotRegistered ) {
        WriteRegistration( server.NumberOf( cse::messages::kUserMessage ), server.cseExtSize,
            cse::messages::kUserMessage );
    }
    WriteStuffText( "fullserverinfo \"" + server.serverinfo + "\"\n" );
    ReceiveAll();
}

void Need( const char* file ) {
    auto* resource = static_cast<resource_t*>( Mem_ZeroMalloc( sizeof( resource_t ) ) );
    std::strcpy( resource->szFileName, file );
    resource->type = t_generic;
    resource->ucFlags = RES_WASMISSING;
    CL_AddToResourceList( resource, &cl.resourcesneeded );
}

void Connect() {
    static byte replies[kReplyBytes];
    CL_Disconnect();
    cls.state = ca_connected;
    cls.netchan.message = {};
    cls.netchan.message.data = replies;
    cls.netchan.message.maxsize = sizeof( replies );
    cls.netchan.message.buffername = "replies";
    fixture::requests.clear();
    fixture::fragments.clear();
}

// Everything from the connection to "spawn". Returns the commands of the client.
std::vector<std::string> Join( const Server& server ) {
    Connect();
    ReceiveNew( server );
    CL_BatchResourceRequest();
    return fixture::requests;
}

bool IsSpawn( const std::string& command ) {
    return command.rfind( "spawn ", 0 ) == 0;
}

void RequireReport( const std::vector<std::string>& commands, const char* what ) {
    Require( commands.size() == 2 && commands[0] == kCaps && IsSpawn( commands[1] ), what );
    Require( fixture::fragments.size() == 1, "both are one transfer" );
}

void RequireOnlySpawn( const std::vector<std::string>& commands, const char* what ) {
    Require( commands.size() == 1 && IsSpawn( commands[0] ), what );
}

std::vector<cse::messages::Part> PartsOf( std::size_t bytes ) {
    cse::messages::Message message;
    message.feature = 1;
    message.version = 2;
    message.data.assign( bytes, 7 );
    std::vector<cse::messages::Part> parts;
    cse::messages::PartWriter writer( cse::messages::Share( message ), 0 );
    while ( !writer.Done() ) {
        parts.push_back( writer.Next() );
    }
    return parts;
}

void Send( const Server& server, const cse::messages::Part& part ) {
    Begin();
    MSG_WriteByte( &outgoing, server.NumberOf( cse::messages::kUserMessage ) );
    MSG_WriteByte( &outgoing, static_cast<int>( part.size ) );
    MSG_WriteBuf( &outgoing, static_cast<int>( part.size ), part.bytes.data() );
    ReceiveAll();
}

// Whether a message in two parts arrives.
bool Receives( const Server& server ) {
    received.clear();
    for ( const cse::messages::Part& part : PartsOf( 300 ) ) {
        Send( server, part );
    }
    return received.size() == 1 && received[0].data.size() == 300;
}

Server Extended() {
    Server server;
    server.policy = "1,21";
    return server;
}

void Report() {
    RequireReport( Join( Extended() ), "the features before spawn" );
    Require( Receives( Extended() ), "messages arrive" );

    // Files that the server itself sends come first.
    Connect();
    ReceiveNew( Extended() );
    Need( "a.txt" );
    CL_BatchResourceRequest();
    Require( fixture::requests == std::vector<std::string>{ "dlfile a.txt" }, "no features while a file is missing" );
    fixture::files["a.txt"] = { 1 };
    fixture::requests.clear();
    fixture::fragments.clear();
    CL_ProcessFile( true, "a.txt" );
    RequireReport( fixture::requests, "the features after the last file" );

    // The world of the map is missing.
    worldLoads = false;
    Require( Join( Extended() ).empty() && cls.state == ca_disconnected, "no features without a map" );
    worldLoads = true;
}

void NoReport() {
    Server server;
    RequireOnlySpawn( Join( server ), "a server without a policy" );
    Require( !Receives( server ), "nothing is accepted without a policy" );
    server = Extended();
    server.cseExtSize = kNotRegistered;
    RequireOnlySpawn( Join( server ), "the module before this message, or our own server" );
    server.cseExtSize = 4;
    RequireOnlySpawn( Join( server ), "somebody else's message of the same name" );
    server = Extended();
    server.policy = "1,20";
    RequireOnlySpawn( Join( server ), "a broken policy" );

    // The host of a game on our own server.
    fixture::serverActive = true;
    server = Extended();
    server.cseExtSize = kNotRegistered;
    RequireOnlySpawn( Join( server ), "a listen server" );
    server.maxClients = 1;
    server.policy.clear();
    RequireOnlySpawn( Join( server ), "single-player" );
    fixture::serverActive = false;
}

// Viewers receive the messages, but there is nobody to tell.
void Viewers() {
    Connect();
    cls.demoplayback = true;
    ReceiveNew( Extended() );
    CL_BatchResourceRequest();
    RequireOnlySpawn( fixture::requests, "a demo" );
    Require( Receives( Extended() ), "messages of a demo" );

    Server relay;
    relay.serverinfo = std::string( kServerinfo ) + "\\proxy\\10.0.0.1:27015\\cse\\1,21";
    RequireOnlySpawn( Join( relay ), "HLTV" );
    Require( Receives( relay ), "messages through HLTV" );
    RequireReport( Join( Extended() ), "the next server" );
}

void Reconnect() {
    RequireReport( Join( Extended() ), "the first server" );
    // The client's list of user messages still has the name.
    Server other = Extended();
    other.cseExtSize = kNotRegistered;
    other.otherMessages = { "Other", "More" };
    RequireOnlySpawn( Join( other ), "a server without the message" );
    // The number that CseExt had belongs to another message now.
    otherReceived.clear();
    received.clear();
    Begin();
    MSG_WriteByte( &outgoing, Extended().NumberOf( cse::messages::kUserMessage ) );
    MSG_WriteByte( &outgoing, 1 );
    ReceiveAll();
    Require( received.empty() && otherReceived == std::vector<std::string>{ "More" }, "the number of another message" );

    Server moved = Extended();
    moved.otherMessages = { "Other", "More" };
    RequireReport( Join( moved ), "another number" );
    Require( Receives( moved ), "messages with another number" );
}

// A map change keeps the connection, and the server starts again with its answer to "new".
void MapChange() {
    Join( Extended() );
    Require( Receives( Extended() ), "the first map" );
    const std::vector<cse::messages::Part> parts = PartsOf( 300 );
    Require( parts.size() == 2, "a message in two parts" );
    received.clear();
    Send( Extended(), parts[0] );
    fixture::requests.clear();
    fixture::fragments.clear();
    cls.signon = 0;
    cls.state = ca_connected;
    ReceiveNew( Extended() );
    // Before the map is loaded nothing is accepted, and the connection goes on.
    Send( Extended(), parts[1] );
    Require( !Receives( Extended() ), "too early" );
    CL_BatchResourceRequest();
    RequireReport( fixture::requests, "the features once more" );
    Send( Extended(), parts[1] );
    Require( received.empty(), "half a message of the last map" );
    Require( Receives( Extended() ), "the second map" );
}

// The client leaves the server to download files and then joins it again.
void HttpDownload() {
    fixture::httpDownloads = true;
    Connect();
    ReceiveNew( Extended() );
    Need( "b.txt" );
    CL_BatchResourceRequest();
    Require( cls.state == ca_disconnected && fixture::requests.empty(), "the client leaves for the download" );
    Connect();
    ReceiveNew( Extended() );
    Need( "b.txt" );
    CL_BatchResourceRequest();
    RequireReport( fixture::requests, "one report after the download" );
    Require( Receives( Extended() ), "messages after the download" );
}
}

// The engine around the join.
void CL_ClearState( qboolean ) {
    CL_ClearClientState();
    SZ_Clear( &cls.netchan.message );
}

void CL_Disconnect() {
    cls.state = ca_disconnected;
    cls.signon = 0;
    cls.demoplayback = false;
    CL_ClearState( true );
}

qboolean CL_PrecacheResources() {
    cl.model_precache[1] = worldLoads ? &world : nullptr;
    return true;
}

const char* Info_ValueForKey( const char* info, const char* key ) {
    static std::string value;
    const std::string text = info;
    const std::string wanted = std::string( "\\" ) + key + "\\";
    const std::size_t start = text.find( wanted );
    value.clear();
    if ( start != std::string::npos ) {
        const std::size_t begin = start + wanted.size();
        value = text.substr( begin, text.find( '\\', begin ) - begin );
    }
    return value.c_str();
}

void* Mem_Malloc( size_t size ) {
    return std::malloc( size );
}

void Cvar_RegisterVariable( cvar_t* variable ) {
    variable->value = static_cast<float>( std::atof( variable->string ) );
}

int V_ScreenShake( const char*, int, void* ) {
    return 1;
}

int V_ScreenFade( const char*, int, void* ) {
    return 1;
}

int GetGameAppID() {
    return 10;
}

namespace cse::engine_image {
void RefreshFileTextures() {}
}
void AmbientOcclusion_ClearMap() {}
void Bloom_ClearMap() {}
void VolumetricFog_ClearMap() {}
void CL_ClearCaches() {}
void CL_CreateResourceList() {}
void CL_InitSpectator() {}
void CL_PrecacheBSPModels( const char* ) {}
void CL_ResetClock() {}
void CL_ResetInterpolationSmoothing() {}
void COM_Munge2( byte*, int, int ) {}
void Hunk_Check() {}
void R_NewMap() {}

int main( int argc, char** argv ) {
    const struct {
        const char* name;
        void ( *run )();
    } tests[] = { { "report", Report }, { "no-report", NoReport }, { "viewers", Viewers },
        { "reconnect", Reconnect }, { "map-change", MapChange }, { "http-download", HttpDownload } };
    if ( argc != 2 ) {
        Fail( "expected a case name" );
    }
    for ( const auto& test : tests ) {
        if ( !std::strcmp( test.name, argv[1] ) ) {
            cl.resourcesneeded.pPrev = cl.resourcesneeded.pNext = &cl.resourcesneeded;
            cl.resourcesonhand.pPrev = cl.resourcesonhand.pNext = &cl.resourcesonhand;
            CL_InitCseFeatures();
            CL_InitCseMessages();
            CL_SetCseMessageHandler( kSmoke, []( const cse::messages::Message& message ) {
                received.push_back( message );
            } );
            HookEngineMessages();
            for ( const char* name : { "Other", "More" } ) {
                HookServerMsg( name, []( const char* message, int, void* ) {
                    otherReceived.emplace_back( message );
                    return 1;
                } );
            }
            test.run();
            return 0;
        }
    }
    Fail( "unknown case" );
}
