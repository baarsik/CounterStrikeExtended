// Each case sends one kind of malformed or repeated remote input through the production functions.
#include "fixture.h"

#include "filter.h"

#include <set>

void SV_ExecuteClientMessage( client_t* client );
void SV_ConnectClient();
void SV_Spawn_f();
void SV_BeginFileDownload_f();
void SVC_GetChallenge();
void SV_CreateResourceList();
void SV_CreateGenericResources();
void SV_RequestMissingResourcesFromClients();
void SV_BroadcastCommand( const char* format, ... );
void SV_BroadcastServerinfo();
void SV_Serverinfo_f();
void SV_SendClientMessages();
void SV_FullClientUpdate( client_t* client, sizebuf_t* sb );
int SV_CheckForDuplicateNames( char* userinfo, qboolean reconnecting, int excluded );
qboolean SV_CheckRconFailure( netadr_t* address );
qboolean SV_ValidClientMulticast( client_t* client, int soundLeaf, int destination );
int RegUserMsg( const char* name, int size );
int StringToFilter( char* address, ipfilter_t* filter );
void Host_TogglePause_f();
void Host_Say_f();
void Host_Status_f();
void PF_MessageEnd_I();
void PF_ambientsound_I(
    edict_t* entity, float* pos, const char* samp, float vol, float attenuation, int flags, int pitch );
void PF_setview_I( const edict_t* clientEntity, const edict_t* viewEntity );
void SV_WriteSpawn( sizebuf_t* message );
void PF_lightstyle_I( int style, char* value );
void QueryClientCvarValue( const edict_t* player, const char* name );
void QueryClientCvarValue2( const edict_t* player, const char* name, int request );
void BeginTestMessage( int destination, int type, int bytes );

extern char* keybindings[256];
extern int net_drop;
extern double realtime;
extern double host_frametime;

namespace {
constexpr int PLAYER_COUNT = 3;
constexpr int SERVER_SLOTS = 4;
constexpr int SPAWN_COUNT = 7;
client_t clients[MAX_CLIENTS];
edict_t edicts[MAX_CLIENTS + 1];
byte packet[16384];

void Require( bool condition, const char* message )
{
    if ( !condition ) {
        std::fprintf( stderr, "%s\n", message );
        std::exit( EXIT_FAILURE );
    }
}

netadr_t Address( int host, int port )
{
    netadr_t address = {};
    address.type = NA_IP;
    address.ip[0] = 10;
    address.ip[3] = static_cast<byte>( host );
    address.port = static_cast<unsigned short>( port );
    return address;
}

int AcceptGameConnection( edict_t*, const char*, const char*, char[128] )
{
    return 1;
}

void SetUp()
{
    svs.clients = clients;
    svs.maxclients = SERVER_SLOTS;
    svs.spawncount = SPAWN_COUNT;
    sv.active = 1;
    sv.time = 10.0;
    sv.edicts = edicts;
    sv.max_edicts = MAX_CLIENTS + 1;
    sv.num_edicts = MAX_CLIENTS + 1;
    static char style[] = "z";
    for ( char*& text : sv.lightstyles ) {
        text = style;
    }
    sv.reliable_datagram.data = sv.reliable_datagram_buf;
    sv.reliable_datagram.maxsize = sizeof( sv.reliable_datagram_buf );
    sv.datagram.data = sv.datagram_buf;
    sv.datagram.maxsize = sizeof( sv.datagram_buf );
    net_message.data = packet;
    net_message.maxsize = sizeof( packet );
    gEntityInterface.pfnClientConnect = AcceptGameConnection;
    gEntityInterface.pfnClientDisconnect = []( edict_t* ) { ++fixture::disconnects; };
    gEntityInterface.pfnClientUserInfoChanged = []( edict_t*, char* ) { ++fixture::infoChanges; };
    gEntityInterface.pfnPlayerCustomization = []( edict_t*, customization_t* ) {};
    gEntityInterface.pfnClientPutInServer = []( edict_t* ) {};
    gEntityInterface.pfnParmsChangeLevel = [] {};
    for ( int index = 0; index < SERVER_SLOTS; ++index ) {
        client_t& client = clients[index];
        client.resourcesneeded.pNext = &client.resourcesneeded;
        client.resourcesneeded.pPrev = &client.resourcesneeded;
        client.resourcesonhand.pNext = &client.resourcesonhand;
        client.resourcesonhand.pPrev = &client.resourcesonhand;
        if ( index >= PLAYER_COUNT ) {
            continue;
        }
        client.edict = &edicts[index + 1];
        client.frames = static_cast<client_frame_t*>( std::calloc( SV_UPDATE_BACKUP, sizeof( client_frame_t ) ) );
        client.active = 1;
        client.spawned = 1;
        client.connected = 1;
        client.fully_connected = 1;
        client.hasusrmsgs = 1;
        client.m_bSentNewResponse = 1;
        client.netchan.remote_address = Address( index + 1, 27005 );
        client.netchan.message.data = client.netchan.message_buf;
        client.netchan.message.maxsize = sizeof( client.netchan.message_buf );
        client.netchan.message.flags = FSB_ALLOWOVERFLOW;
        client.datagram.data = client.datagram_buf;
        client.datagram.maxsize = sizeof( client.datagram_buf );
        client.datagram.flags = FSB_ALLOWOVERFLOW;
        std::snprintf( client.name, sizeof( client.name ), "player%d", index );
        Info_SetValueForKey( client.userinfo, "name", client.name, MAX_INFO_STRING );
    }
    host_client = &clients[0];
    sv_player = clients[0].edict;
}

void Receive( const std::string& message )
{
    std::memcpy( packet, message.data(), message.size() );
    net_message.cursize = static_cast<int>( message.size() );
    msg_readcount = 0;
    msg_badread = 0;
}

void AppendNumber( std::string* message, int value, int bytes )
{
    for ( int index = 0; index < bytes; ++index ) {
        message->push_back( static_cast<char>( value >> ( 8 * index ) ) );
    }
}

void TestVoice()
{
    constexpr int SPOKEN_BYTES = 100;
    constexpr int VOICE_HEADER_BYTES = 4;
    client_t& speaker = clients[0];
    client_t& listener = clients[1];
    speaker.m_VoiceStreams[0] = 1u << 1;

    std::string message( 1, static_cast<char>( clc_voicedata ) );
    AppendNumber( &message, SPOKEN_BYTES, 2 );
    Receive( message + "abc" );
    SV_ExecuteClientMessage( &speaker );
    Require( listener.datagram.cursize == 0, "a truncated voice packet was sent to a listener" );
    Require( speaker.m_lastvoicetime == 0, "a truncated voice packet counted as speech" );

    Receive( message + std::string( SPOKEN_BYTES, 'v' ) );
    SV_ExecuteClientMessage( &speaker );
    Require( listener.datagram.cursize == VOICE_HEADER_BYTES + SPOKEN_BYTES, "a complete voice packet was not sent" );
    Require( listener.datagram_buf[VOICE_HEADER_BYTES] == 'v', "a voice packet changed" );
}

void TestReplyOverflow()
{
    std::string message;
    constexpr int COMMAND_COUNT = 10;
    for ( int index = 0; index < COMMAND_COUNT; ++index ) {
        message.push_back( static_cast<char>( clc_stringcmd ) );
        message += "status";
        message.push_back( '\0' );
    }
    // Each command queues a reply of about 2000 bytes, so the second one overflows the channel.
    constexpr int COMMANDS_THAT_FIT = 2;
    clients[0].netchan.message.maxsize = 3990;
    Receive( message );
    SV_ExecuteClientMessage( &clients[0] );
    Require( ( clients[0].netchan.message.flags & FSB_OVERFLOWED ) != 0, "the replies did not overflow the channel" );
    Require( fixture::newCommands == COMMANDS_THAT_FIT, "commands ran after the client's channel overflowed" );
}

// A game server ends when the entity of a player who has left is looked up.
void TestMessagesAfterDrop()
{
    constexpr int INVALID_VOICE_BYTES = 5000;
    std::string command( 1, static_cast<char>( clc_stringcmd ) );
    command += "new";
    command.push_back( '\0' );
    std::string invalidVoice( 1, static_cast<char>( clc_voicedata ) );
    AppendNumber( &invalidVoice, INVALID_VOICE_BYTES, 2 );
    Receive( command + invalidVoice + command );
    SV_ExecuteClientMessage( &clients[0] );
    Require( fixture::drops == 1, "a voice packet with an invalid length did not drop the client" );
    Require( fixture::newCommands == 1, "a command ran after the client had been dropped" );
}

void TestEmptyMove()
{
    std::string message( 1, static_cast<char>( clc_move ) );
    AppendNumber( &message, 3, 1 ); // payload length
    AppendNumber( &message, 0, 1 ); // checksum
    AppendNumber( &message, 0, 3 ); // packet loss, no backup commands and no new commands
    net_drop = 0;
    clients[0].edict->v.button = 1;
    Receive( message );
    SV_ExecuteClientMessage( &clients[0] );
    const entvars_t& view = clients[0].edict->v;
    Require( view.v_angle[0] == 0.0f && view.v_angle[1] == 0.0f && view.v_angle[2] == 0.0f && view.button == 0,
        "a move without commands used uninitialized memory" );
    Require( clients[0].lastcmd.msec == 0 && clients[0].lastcmd.forwardmove == 0.0f,
        "a move without commands stored uninitialized memory" );
}

// Runs server ticks and returns how many updates one player got.
int UpdatesInTicks( int ticks, double tickSeconds )
{
    host_frametime = tickSeconds;
    fixture::updates = 0;
    for ( int tick = 0; tick < ticks; ++tick ) {
        realtime += tickSeconds;
        clients[0].netchan.last_received = static_cast<float>( realtime );
        SV_SendClientMessages();
    }
    return fixture::updates;
}

void KeepOnePlayer( double updatesPerSecond )
{
    clients[1].active = clients[1].connected = clients[1].spawned = 0;
    clients[2].active = clients[2].connected = clients[2].spawned = 0;
    clients[0].next_messageinterval = 1.0 / updatesPerSecond;
    clients[0].next_messagetime = realtime + clients[0].next_messageinterval;
}

void TestUpdateRate()
{
    constexpr int SECONDS = 20;
    constexpr double TOLERANCE = 0.02;
    for ( int ticksPerSecond : { 100, 128, 300, 1000 } ) {
        for ( double asked : { 20.0, 60.0, 101.0 } ) {
            KeepOnePlayer( asked );
            const double sent = UpdatesInTicks( SECONDS * ticksPerSecond, 1.0 / ticksPerSecond )
                / static_cast<double>( SECONDS );
            const double possible = std::fmin( asked, ticksPerSecond );
            if ( sent < possible * ( 1.0 - TOLERANCE ) || sent > asked * ( 1.0 + TOLERANCE ) ) {
                std::fprintf(
                    stderr, "%d ticks, cl_updaterate %.0f: %.1f updates a second\n", ticksPerSecond, asked, sent );
                Require( false, "a player should get the update rate it asked for" );
            }
        }
    }
}

void TestUpdateRateAfterStall()
{
    constexpr double STALL_SECONDS = 5.0;
    constexpr double TICK_SECONDS = 0.001;
    constexpr double UPDATES_PER_SECOND = 20.0;
    constexpr int TICKS = 50; // one update interval
    KeepOnePlayer( UPDATES_PER_SECOND );
    realtime += STALL_SECONDS;
    Require( UpdatesInTicks( TICKS, TICK_SECONDS ) <= 2,
        "a server stall should not be followed by a burst of updates" );
}

// The command time a player used, and the time that passed since it connected.
void SetClock( double connectedSeconds, double usedSeconds )
{
    host_client->connecttime = realtime - connectedSeconds;
    host_client->cmdtime = usedSeconds;
}

// Delivers a move with one new command after skipped sequence numbers.
void ReceiveMove( int skipped, int backups )
{
    constexpr int MOVE_HEADER_BYTES = 3;
    const int payload = MOVE_HEADER_BYTES + backups + 1;
    std::string message( 1, static_cast<char>( clc_move ) );
    AppendNumber( &message, payload, 1 );
    AppendNumber( &message, 0, 2 ); // checksum and packet loss
    AppendNumber( &message, backups, 1 );
    AppendNumber( &message, 1, 1 );
    message.append( backups + 1, '\0' );
    net_drop = skipped;
    fixture::moves.clear();
    Receive( message );
    SV_ExecuteClientMessage( &clients[0] );
}

void SetCommandLength( int milliseconds )
{
    fixture::commandMilliseconds = milliseconds;
    clients[0].lastcmd.msec = static_cast<byte>( milliseconds );
}

void TestLostMoves()
{
    constexpr double CONNECTED_SECONDS = 30.0;
    constexpr double TIME_TOLERANCE = 0.0001;
    SetCommandLength( 10 );
    for ( int lost : { 1, 5, 23 } ) {
        for ( int backups : { 0, 2 } ) {
            // The lost commands are the time that the player is behind by.
            SetClock( CONNECTED_SECONDS, CONNECTED_SECONDS - ( lost + 1 ) * 0.01 );
            ReceiveMove( lost, backups );
            Require( static_cast<int>( fixture::moves.size() ) == lost + 1, "a lost move was not made up for" );
            // Packets that arrive early put the player ahead of the server.
            SetClock( CONNECTED_SECONDS, CONNECTED_SECONDS + 0.2 );
            ReceiveMove( lost, backups );
            Require( static_cast<int>( fixture::moves.size() ) == lost + 1,
                "jitter kept a lost move from being made up for" );
            const double timeBase = sv.time + host_frametime - ( lost + 1 ) * 0.01;
            Require( std::fabs( timeBase - clients[0].svtimebase ) < TIME_TOLERANCE,
                "the time base does not match the replayed moves" );
        }
    }
}

// Plays for a while with sequence numbers that were skipped on purpose, and returns the time that was moved.
double SkipMoves( int skipped, int backups, int commandMilliseconds, double seconds )
{
    constexpr double PACKET_SECONDS = 0.01;
    constexpr double TIME_TOLERANCE = 0.0001;
    double moved = 0.0;
    SetCommandLength( commandMilliseconds );
    SetClock( 0.001, 0.0 );
    for ( double elapsed = 0.0; elapsed < seconds; elapsed += PACKET_SECONDS ) {
        realtime += PACKET_SECONDS;
        ReceiveMove( skipped, backups );
        double packetMoved = 0.0;
        for ( const usercmd_t& command : fixture::moves ) {
            packetMoved += command.msec / 1000.0;
        }
        Require( std::fabs( sv.time + host_frametime - packetMoved - clients[0].svtimebase ) < TIME_TOLERANCE,
            "the time base does not match the replayed moves" );
        moved += packetMoved;
    }
    return moved;
}

void RequireNoSpeedup( int backups )
{
    constexpr double SECONDS = 10.0;
    constexpr double ALLOWED_LEAD = 0.55; // clockwindow and a few commands
    for ( int skipped : { 5, 20, 23 } ) {
        const double moved = SkipMoves( skipped, backups, 10, SECONDS );
        if ( moved > SECONDS + ALLOWED_LEAD ) {
            std::fprintf( stderr, "%d skipped: moved %.1f s in %.0f s\n", skipped, moved, SECONDS );
            Require( false, "skipped sequence numbers moved the player faster than time" );
        }
    }
    constexpr int LONGEST_COMMAND = 255;
    SetCommandLength( LONGEST_COMMAND );
    SetClock( SECONDS, SECONDS );
    ReceiveMove( 15, backups );
    Require( fixture::moves.size() <= 3, "one packet teleported the player" );
}

void TestSkippedMoves()
{
    RequireNoSpeedup( 0 );
}

void TestSkippedMovesWithBackups()
{
    constexpr int BACKUPS = 20;
    RequireNoSpeedup( BACKUPS );
}

void TestLongGap()
{
    constexpr double CONNECTED_SECONDS = 30.0;
    constexpr int REPLAY_LIMIT = 24;
    SetCommandLength( 10 );
    for ( int skipped : { REPLAY_LIMIT, 1000 } ) {
        SetClock( CONNECTED_SECONDS, CONNECTED_SECONDS );
        ReceiveMove( skipped, 0 );
        Require( fixture::moves.size() == 1, "a gap too long to replay was replayed" );
    }
}

void TestSinglePlayerMoves()
{
    // Nothing keeps these clocks in single player.
    constexpr int LOST = 5;
    SetCommandLength( 10 );
    clients[0].connecttime = 0.0;
    clients[0].cmdtime = realtime * 2.0;
    ReceiveMove( LOST, 0 );
    Require( fixture::moves.size() == LOST + 1, "a move was limited without a clock" );
}

void Rcon( const std::string& text, const std::vector<std::string>& arguments, const netadr_t& address )
{
    net_from = address;
    Receive( "\xff\xff\xff\xff" + text ); // connectionless packet marker
    fixture::SetArguments( arguments );
    fixture::logged.clear();
    fixture::commands.clear();
    netadr_t from = address;
    SV_Rcon( &from );
}

int Challenge( const netadr_t& address )
{
    net_from = address;
    fixture::sent.clear();
    SVC_GetChallenge();
    // Four 0xFF bytes and the reply marker come first.
    return static_cast<int>( std::strtoul( fixture::sent.c_str() + fixture::sent.find( ' ' ), nullptr, 10 ) );
}

void TestRcon()
{
    const netadr_t admin = Address( 20, 27005 );
    const std::string challenge = std::to_string( Challenge( admin ) );
    Rcon( "rcon " + challenge + " \"secret\" say hi\nL 12/22/2026 - 10:00:00: forged\x7f",
        { "rcon", challenge, "secret", "say", "hi" }, admin );
    Require( fixture::logged.find( '\n' ) == fixture::logged.size() - 1, "rcon text started a second log line" );
    Require( fixture::logged.find( '\x7f' ) == std::string::npos, "rcon text put a control character in the log" );
    Require( fixture::commands.find( "say hi\n" ) != std::string::npos, "an rcon command changed" );
    Require( sv_redirected == RD_NONE, "console output stayed redirected" );

    Rcon( "rcon " + challenge + " \"secret\" caf\xc3\xa9", { "rcon", challenge, "secret", "caf\xc3\xa9" }, admin );
    Require( fixture::logged.find( "caf\xc3\xa9" ) != std::string::npos, "rcon text lost its UTF-8 characters" );

    Rcon( "rcon " + challenge + " \"secret\"", { "rcon", challenge, "secret" }, admin );
    Require( sv_redirected == RD_NONE, "console output stayed redirected after an empty rcon command" );
}

void TestRconFailures()
{
    constexpr int ATTEMPTS = 5; // sv_rcon_minfailures
    for ( int attempt = 0; attempt < ATTEMPTS; ++attempt ) {
        netadr_t address = Address( 30, 1000 + attempt );
        SV_AddFailedRcon( &address );
    }
    netadr_t samePerson = Address( 30, 5000 );
    netadr_t other = Address( 31, 1000 );
    Require( SV_CheckRconFailure( &samePerson ), "changing the port avoided the ban for bad rcon passwords" );
    Require( !SV_CheckRconFailure( &other ), "another address was banned" );
}

void TestChallenge()
{
    constexpr int SAMPLES = 200;
    std::set<int> values;
    for ( int index = 0; index < SAMPLES; ++index ) {
        const int value = Challenge( Address( index + 1, 27005 ) );
        Require( value > 0, "a challenge is outside the range that every client can return" );
        values.insert( value );
    }
    Require( values.size() >= SAMPLES - 1, "challenges repeat" );
    const netadr_t known = Address( 50, 27005 );
    Require( Challenge( known ) == Challenge( known ), "an address lost its challenge" );
}

void Connect( const netadr_t& address, bool withTicket )
{
    const std::string challenge = std::to_string( Challenge( address ) );
    fixture::SetArguments( { "connect", "48", challenge,
        "\\prot\\3\\unique\\-1\\raw\\steam\\cdkey\\0123456789abcdef0123456789abcdef", "\\name\\joining" } );
    fixture::sent.clear();
    Receive( withTicket ? "ticket" : "" );
    SV_ConnectClient();
}

void TestConnect( const std::string& mode )
{
    client_t& client = clients[1];
    const netadr_t address = client.netchan.remote_address;
    client.uploaddoneregistering = 1;
    if ( mode == "connect-bad-ticket" || mode == "connect-many-unfinished" ) {
        constexpr int UNFINISHED_CLIENTS = 6;
        const bool tooMany = mode == "connect-many-unfinished";
        if ( tooMany ) {
            svs.maxclients = PLAYER_COUNT + UNFINISHED_CLIENTS;
            for ( int index = PLAYER_COUNT; index < svs.maxclients; ++index ) {
                clients[index].connected = 1;
                clients[index].netchan.remote_address = address;
                clients[index].netchan.remote_address.port = static_cast<unsigned short>( index );
            }
        }
        Connect( address, tooMany );
        Require( client.active && client.spawned && client.connected && client.fully_connected,
            "a refused connect packet ended the session of the client" );
        Require( fixture::disconnects == 0, "the game was told that a playing client left" );
        Require( fixture::connects == 0, "Steam was asked about a refused client" );
        return;
    }
    if ( mode == "connect-steam-refuses" ) {
        fixture::steamAccepts = false;
        Connect( address, true );
        Require( fixture::disconnects == 1, "the game was not told once that the client left" );
        Require( !client.active && !client.spawned && !client.connected && !client.fully_connected,
            "a refused client kept its slot" );
        Require( client.name[0] == '\0' && client.userinfo[0] == '\0', "a refused client is still listed" );
        Require( sv.reliable_datagram.cursize > 0, "the other clients were not told that the client left" );
        return;
    }
    Connect( address, true );
    Require( client.connected && !client.active && !client.spawned, "a valid connect packet was refused" );
    Require( fixture::disconnects == 1, "the game was not told once that the old session ended" );
    Require( !client.hasusrmsgs && !client.m_bSentNewResponse && !client.uploaddoneregistering,
        "a new session started with the progress of the old one" );
    Require( !std::strcmp( client.name, "joining" ), "a valid name changed" );
}

using PlayerHash = std::array<byte, MD5_DIGEST_BYTES>;

PlayerHash Digest( const void* bytes, unsigned int size )
{
    MD5Context_t context;
    PlayerHash digest;
    MD5Init( &context );
    MD5Update( &context, static_cast<const byte*>( bytes ), size );
    MD5Final( digest.data(), &context );
    return digest;
}

// Returns the hash that other players get, by which original clients mute a player.
PlayerHash SentHash( client_t& client )
{
    constexpr int HEADER_BYTES = 6; // message type, client index and user id
    byte buffer[1024];
    sizebuf_t message = {};
    message.data = buffer;
    message.maxsize = sizeof( buffer );
    SV_FullClientUpdate( &client, &message );
    const int infoBytes = static_cast<int>( std::strlen( client.userinfo ) ) + 1;
    Require( message.cursize == HEADER_BYTES + infoBytes + MD5_DIGEST_BYTES, "the size of the player update changed" );
    PlayerHash hash;
    std::memcpy( hash.data(), buffer + HEADER_BYTES + infoBytes, hash.size() );
    return hash;
}

void TestPlayerHash()
{
    constexpr int STEAM_ID_TYPE = 1;
    constexpr int HLTV_ID_TYPE = 3;
    constexpr uint64 INDIVIDUAL_ACCOUNT = 0x0110000100000000ull;
    constexpr uint64 ANONYMOUS_ACCOUNT = 0x01A0000100000000ull; // a new one for every connection
    constexpr uint64 LAN_PLACEHOLDER = 1;
    constexpr unsigned int FIRST_ADDRESS = 0x0100000A;
    constexpr unsigned int SECOND_ADDRESS = 0x0200000A;
    const auto identify = []( client_t& client, int type, uint64 steamId, unsigned int address, const char* key ) {
        client.network_userid.idtype = type;
        client.network_userid.m_SteamID = steamId;
        client.network_userid.clientip = address;
        std::memset( client.hashedcdkey, 0, sizeof( client.hashedcdkey ) );
        std::strcpy( client.hashedcdkey, key );
    };
    const char* const sharedKey = "0123456789abcdef0123456789abcdef";
    const char* const otherKey = "fedcba9876543210fedcba9876543210";
    client_t& first = clients[0];
    client_t& second = clients[1];

    // Players in one household share an address, and many players send the same key.
    identify( first, STEAM_ID_TYPE, INDIVIDUAL_ACCOUNT + 1000, FIRST_ADDRESS, sharedKey );
    identify( second, STEAM_ID_TYPE, INDIVIDUAL_ACCOUNT + 1001, FIRST_ADDRESS, sharedKey );
    const PlayerHash account = SentHash( first );
    Require( account != SentHash( second ), "two Steam accounts have the same hash" );
    identify( second, STEAM_ID_TYPE, INDIVIDUAL_ACCOUNT + 1000, SECOND_ADDRESS, otherKey );
    Require( account == SentHash( second ), "the hash of a Steam account changed with its address or key" );

    // Without an account the address counts, and not the key that the player sends.
    const std::pair<int, uint64> withoutAccount[] = { { STEAM_ID_TYPE, 0 }, { STEAM_ID_TYPE, LAN_PLACEHOLDER },
        { STEAM_ID_TYPE, ANONYMOUS_ACCOUNT + 5 }, { HLTV_ID_TYPE, ANONYMOUS_ACCOUNT + 6 } };
    identify( first, STEAM_ID_TYPE, 0, FIRST_ADDRESS, sharedKey );
    const PlayerHash address = SentHash( first );
    Require( address != account, "a player without a Steam account has the hash of an account" );
    for ( const auto& [type, steamId] : withoutAccount ) {
        identify( second, type, steamId, FIRST_ADDRESS, otherKey );
        Require( address == SentHash( second ), "the hash of a player without a Steam account changed" );
        identify( second, type, steamId, SECOND_ADDRESS, sharedKey );
        Require( address != SentHash( second ), "players with different addresses have the same hash" );
    }
    // Everyone gets the hash, and there are few enough addresses to try them all.
    Require( address != Digest( &FIRST_ADDRESS, sizeof( FIRST_ADDRESS ) ), "the hash gives the address away" );

    // A bot can take the slot of a player who left.
    first.fakeclient = 1;
    Require( address != SentHash( first ), "a bot has the hash of the player who had its slot" );
}

void TestSpawn()
{
    client_t& client = clients[0];
    client.active = 0;
    client.spawned = 0;
    client.hasusrmsgs = 0;
    client.m_bSentNewResponse = 0;
    cmd_source = src_client;
    fixture::SetArguments( { "spawn", std::to_string( SPAWN_COUNT ), "0" } );
    SV_Spawn_f();
    Require( fixture::fragments.empty(), "a client entered the game without the connect check" );

    svs.maxclients = 1;
    SV_Spawn_f();
    Require( fixture::fragments.size() == 1, "a single-player client could not spawn" );

    svs.maxclients = SERVER_SLOTS;
    client.spawned = 0;
    client.hasusrmsgs = 1;
    client.m_bSentNewResponse = 1;
    SV_Spawn_f();
    Require( fixture::fragments.size() == 2, "a client could not spawn" );

    client.spawned = 0;
    client.hasusrmsgs = 0;
    client.m_bSentNewResponse = 0;
    fixture::SetArguments( { "spawn", std::to_string( SPAWN_COUNT - 1 ), "0" } );
    SV_Spawn_f();
    Require( fixture::newCommands == 1, "a spawn for the previous level did not restart the connection" );
}

std::string Rename( client_t* client, const std::string& name )
{
    client->userinfo[0] = '\0';
    // As from the network, without the checks of the client that sent it.
    std::snprintf( client->userinfo, sizeof( client->userinfo ), "\\name\\%s", name.c_str() );
    SV_ExtractFromUserinfo( client );
    return client->name;
}

void TestNames()
{
    client_t* client = &clients[0];
    Require( Rename( client, "bob\nL 12/22/2026" ) == "bob L 12/22/2026", "a line break reached a player name" );
    Require( Rename( client, "bob\rx" ) == "bob x", "a carriage return reached a player name" );
    Require( Rename( client, "100%n&x" ) == "100 n x", "a format character reached a player name" );
    Require( Rename( client, "J\xc3\xb6rg [clan]" ) == "J\xc3\xb6rg [clan]", "a valid name changed" );

    char userinfo[MAX_INFO_STRING] = "\\name\\joe\nx";
    char name[MAX_PLAYERNAME];
    netadr_t address = Address( 40, 1 );
    Require( SV_CheckUserInfo( &address, userinfo, 0, SERVER_SLOTS, name ), "a connecting client was refused" );
    Require( !std::strcmp( name, "joe x" ), "a line break reached the name of a connecting client" );

    // The number in front moves the end of the longest name into its last character.
    const std::string longest = std::string( MAX_PLAYERNAME - 5, 'a' ) + "\xe2\x82\xac";
    std::strcpy( clients[1].name, longest.c_str() );
    Require( Q_UnicodeValidate( Rename( client, longest ).c_str() ), "a duplicate name was cut inside a character" );
    std::snprintf( userinfo, sizeof( userinfo ), "\\name\\%s", longest.c_str() );
    SV_CheckForDuplicateNames( userinfo, 0, SERVER_SLOTS );
    Require( Q_UnicodeValidate( Info_ValueForKey( userinfo, "name" ) ), "a duplicate name was cut inside a character" );

    std::strcpy( clients[1].name, "twin" );
    Require( Rename( client, "twin" ) == "(1)twin", "a short duplicate name changed" );
}

std::string ResourceList( int count, char salt )
{
    constexpr int HASH_BYTES = 16;
    std::string message( 1, static_cast<char>( clc_resourcelist ) );
    AppendNumber( &message, count, 2 );
    for ( int index = 0; index < count; ++index ) {
        message += "tempdecal.wad";
        message.push_back( '\0' );
        AppendNumber( &message, t_decal, 1 );
        AppendNumber( &message, index, 2 );
        AppendNumber( &message, 0, 4 );
        AppendNumber( &message, RES_CUSTOM, 1 );
        message += std::string( HASH_BYTES - 1, salt );
        message.push_back( static_cast<char>( index ) );
    }
    return message;
}

void TestResourceLists()
{
    constexpr int LIST_COUNT = 5;
    constexpr int RESOURCE_COUNT = 2;
    int firstSize = 0;
    for ( int list = 0; list < LIST_COUNT; ++list ) {
        const std::string message = ResourceList( RESOURCE_COUNT, static_cast<char>( 'a' + list ) );
        Receive( message );
        SV_ExecuteClientMessage( &clients[0] );
        Require( msg_readcount == static_cast<int>( message.size() ) && fixture::drops == 0,
            "a resource list was not read to its end" );
        SV_RequestMissingResourcesFromClients();
        if ( list == 0 ) {
            firstSize = clients[1].netchan.message.cursize;
            Require( firstSize > 0, "a resource list was not sent to the other clients" );
        }
    }
    Require( clients[1].netchan.message.cursize == firstSize, "repeated resource lists filled the other channels" );
    Require( fixture::customizations == RESOURCE_COUNT, "customizations were created more than once" );
}

void TestGenericResources()
{
    std::strcpy( sv.name, "map" );
    std::strcpy( sv.modelname, "maps/map.bsp" );
    constexpr int DUPLICATES = 2000;
    for ( int index = 0; index < DUPLICATES; ++index ) {
        fixture::resourceFile += "sprites/same.spr\n";
    }
    fixture::resourceFile += "sprites/last.spr\n";
    SV_CreateGenericResources();
    Require( sv.num_generic_names == 2, "a repeated resource used another name slot" );
    Require( !std::strcmp( sv.generic_precache[1], "sprites/same.spr" )
                 && !std::strcmp( sv.generic_precache[2], "sprites/last.spr" ),
        "a resource name was overwritten" );

    std::memset( sv.generic_precache, 0, sizeof( sv.generic_precache ) );
    fixture::resourceFile.clear();
    constexpr int TOO_MANY = MAX_GENERIC + 100;
    for ( int index = 0; index < TOO_MANY; ++index ) {
        fixture::resourceFile += "sprites/" + std::to_string( index ) + ".spr\n";
    }
    SV_CreateGenericResources();
    Require( sv.num_generic_names == MAX_GENERIC - 1, "the resource file did not fill the table" );

    // The table has no empty entry at its end now.
    SV_CreateResourceList();
    Require( sv.num_resources == MAX_GENERIC - 1, "the resource list read past the generic resources" );
    static char text[] = "a";
    char* const name = text;
    std::memset( sv.generic_precache, 0, sizeof( sv.generic_precache ) );
    std::fill( std::begin( sv.sound_precache ), std::end( sv.sound_precache ), name );
    SV_CreateResourceList();
    Require( sv.num_resources == MAX_SOUNDS - 1, "the resource list read past the sounds" );
    std::memset( sv.sound_precache, 0, sizeof( sv.sound_precache ) );
    std::fill( std::begin( sv.model_precache ), std::end( sv.model_precache ), name );
    SV_CreateResourceList();
    Require( sv.num_resources == MAX_MODELS - 1, "the resource list read past the models" );
}

void TestBroadcastCommand()
{
    constexpr int LONG_COMMAND_BYTES = 500;
    const std::string command( LONG_COMMAND_BYTES, 'c' );
    SV_BroadcastCommand( "%s", command.c_str() );
    const client_t& client = clients[1];
    Require( client.netchan.message.cursize == LONG_COMMAND_BYTES + 2, "a long broadcast command was cut" );
    Require( command == reinterpret_cast<const char*>( client.netchan.message_buf ) + 1,
        "a broadcast command changed" );
    SV_BroadcastCommand( "%s", std::string( 5000, 'c' ).c_str() );
}

// The commands in a client's reliable buffer.
std::vector<std::string> QueuedCommands( const client_t& client )
{
    std::vector<std::string> commands;
    const char* text = reinterpret_cast<const char*>( client.netchan.message_buf );
    const char* const end = text + client.netchan.message.cursize;
    while ( text < end ) {
        Require( *text == svc_stufftext, "an unexpected message" );
        commands.emplace_back( text + 1 );
        text += commands.back().size() + 2;
    }
    return commands;
}

void TestBroadcastServerinfo()
{
    clients[1].proxy = 1;
    Q_strncpy( serverinfo, "\\a\\1", SERVERINFO_BUFFER_SIZE );
    SV_BroadcastServerinfo();
    const std::string plain = "fullserverinfo \"\\a\\1\"\n";
    Require( QueuedCommands( clients[0] ) == std::vector<std::string>{ plain }, "a player got something else" );
    Require( QueuedCommands( clients[1] ) == std::vector<std::string>{ plain }, "a proxy without a policy" );

    fixture::hltvServerinfo = "fullserverinfo \"\\a\\1\\cse\\1\"\n";
    SV_BroadcastServerinfo();
    Require( QueuedCommands( clients[0] ) == std::vector<std::string>{ plain, plain }, "a player got the policy" );
    Require( QueuedCommands( clients[1] ) == std::vector<std::string>{ plain, fixture::hltvServerinfo },
        "the proxy needs the policy, and only one serverinfo" );

    clients[1].active = clients[1].spawned = clients[1].connected = 0;
    const int bytes = clients[1].netchan.message.cursize;
    SV_BroadcastServerinfo();
    Require( clients[1].netchan.message.cursize == bytes, "an empty slot got a command" );
}

void TestFilter()
{
    ipfilter_t filter = {};
    std::string address( 1000, '1' );
    Require( !StringToFilter( address.data(), &filter ), "a filter with an endless number was accepted" );
    address = "10.0.0.255";
    Require( StringToFilter( address.data(), &filter ), "a valid filter was refused" );
    const byte expected[4] = { 10, 0, 0, 255 };
    Require( !std::memcmp( &filter.compare, expected, sizeof( expected ) ), "a valid filter changed" );
}

void TestReliableDatagram()
{
    constexpr int MESSAGE_COUNT = 200;
    constexpr int MESSAGE_BYTES = 100;
    clients[2].fakeclient = 1;
    UserMsg message = {};
    message.iMsg = 100;
    message.iSize = MESSAGE_BYTES;
    std::strcpy( message.szName, "Test" );
    sv_gpUserMsgs = &message;
    for ( int index = 0; index < MESSAGE_COUNT; ++index ) {
        BeginTestMessage( MSG_ALL, message.iMsg, MESSAGE_BYTES );
        PF_MessageEnd_I();
    }
    int delivered = sv.reliable_datagram.cursize + clients[0].netchan.message.cursize;
    // The stand-in records the fragments of both real clients.
    int fragmentBytes = 0;
    for ( const int bytes : fixture::fragments ) {
        fragmentBytes += bytes;
    }
    delivered += fragmentBytes / 2;
    Require( delivered == MESSAGE_COUNT * ( MESSAGE_BYTES + 1 ), "a message to all clients was lost" );
    Require( clients[2].netchan.message.cursize == 0, "a bot received messages" );
}

// Fills an unreliable server buffer to the last bytes. The buffer rejects an overflow with Sys_Error, as it would in the
// engine without FSB_ALLOWOVERFLOW, so a message that is written without room for its header ends the test.
void TestFullDatagram( int destination, sizebuf_t* buffer )
{
    constexpr int FIXED_BYTES = 10;
    constexpr int VARIABLE_BYTES = 10;
    constexpr int VARIABLE_SIZE = -1;
    UserMsg messages[2] = {};
    messages[0].iMsg = 100;
    messages[0].iSize = FIXED_BYTES;
    messages[0].next = &messages[1];
    messages[1].iMsg = 101;
    messages[1].iSize = VARIABLE_SIZE;
    std::strcpy( messages[0].szName, "Fixed" );
    std::strcpy( messages[1].szName, "Variable" );
    sv_gpUserMsgs = messages;

    const std::pair<int, int> sizes[] = { { 100, 1 + FIXED_BYTES }, { 101, 2 + VARIABLE_BYTES } };
    for ( const auto& [type, bytes] : sizes ) {
        for ( int room = 0; room < bytes; ++room ) {
            buffer->cursize = buffer->maxsize - room;
            BeginTestMessage( destination, type, FIXED_BYTES );
            PF_MessageEnd_I();
            Require( buffer->cursize == buffer->maxsize - room, "a message without room was written" );
        }
        buffer->cursize = buffer->maxsize - bytes;
        BeginTestMessage( destination, type, FIXED_BYTES );
        PF_MessageEnd_I();
        Require( buffer->cursize == buffer->maxsize, "a message that fits was dropped" );
    }
}

void TestFullBroadcast()
{
    sv.datagram.buffername = "Server Datagram";
    TestFullDatagram( MSG_BROADCAST, &sv.datagram );
}

void TestFullSpectatorDatagram()
{
    sv.spectator.data = sv.spectator_buf;
    sv.spectator.maxsize = sizeof( sv.spectator_buf );
    sv.spectator.buffername = "Server Spectator Buffer";
    TestFullDatagram( MSG_SPEC, &sv.spectator );
}

void TestAmbientSound()
{
    constexpr int SOUND_BYTES = 15;
    static char sound[] = "ambience/wind.wav";
    float position[3] = { 1.0f, 2.0f, 3.0f };
    sv.sound_precache[0] = sound;
    sv.datagram.buffername = "Server Datagram";
    for ( int room = 0; room < SOUND_BYTES; ++room ) {
        sv.datagram.cursize = sv.datagram.maxsize - room;
        PF_ambientsound_I( &edicts[1], position, sound, 1.0f, 1.0f, 0, PITCH_NORM );
        Require( sv.datagram.cursize == sv.datagram.maxsize - room, "a sound without room was written" );
    }
    sv.datagram.cursize = sv.datagram.maxsize - SOUND_BYTES;
    PF_ambientsound_I( &edicts[1], position, sound, 1.0f, 1.0f, 0, PITCH_NORM );
    Require( sv.datagram.cursize == sv.datagram.maxsize, "a sound that fits was dropped or has another size" );
}

void TestSetView()
{
    constexpr int SET_VIEW_BYTES = 3;
    client_t& client = clients[0];
    PF_setview_I( client.edict, &edicts[2] );
    Require( client.pViewEntity == &edicts[2], "the view of a connected client did not change" );
    Require( client.netchan.message.cursize == SET_VIEW_BYTES, "a connected client was not told about its view" );

    // The slot of a local client whose channel is not set up, as after a restore.
    client.active = 0;
    client.spawned = 0;
    client.connected = 0;
    client.netchan.message = {};
    PF_setview_I( client.edict, &edicts[3] );
    Require( client.pViewEntity == &edicts[3], "the view set before the connection was lost" );
    Require( client.netchan.message.cursize == 0, "a message was written before the connection" );
}

// The entity of the view change among the spawn messages, or 0 without one.
int SpawnView()
{
    constexpr int SPAWN_BYTES = 4096;
    static byte data[SPAWN_BYTES];
    sizebuf_t message = {};
    message.buffername = "Spawning";
    message.data = data;
    message.maxsize = sizeof( data );
    SV_WriteSpawn( &message );

    // The light styles end right before the view change, and the client's angles follow it.
    const byte lastStyle[] = { svc_lightstyle, MAX_LIGHTSTYLES - 1, 'z', '\0' };
    const byte* const begin = data;
    const byte* const end = begin + message.cursize;
    const byte* next = std::search( begin, end, std::begin( lastStyle ), std::end( lastStyle ) );
    Require( next != end, "the spawn messages have no light styles" );
    next += sizeof( lastStyle );
    if ( *next == svc_setangle ) {
        return 0;
    }
    Require( *next == svc_setview && next[3] == svc_setangle, "the view change is malformed" );
    return next[1] | next[2] << 8;
}

void TestSpawnView()
{
    client_t& client = clients[0];
    host_client = &client;

    // A camera of the restored game takes over before the client connects.
    client.active = 0;
    client.spawned = 0;
    client.connected = 0;
    PF_setview_I( client.edict, &edicts[3] );
    client.connected = 1;
    sv.loadgame = 1;
    Require( SpawnView() == 3, "the client was not told about the view of the restored game" );

    // A new player starts with its own view, unless the game changes it while it puts the player in the server.
    Require( SpawnView() == 0 && !client.pViewEntity, "a new player got an earlier view" );
    gEntityInterface.pfnClientPutInServer = []( edict_t* player ) { PF_setview_I( player, &edicts[2] ); };
    Require( SpawnView() == 2, "the view that the game chose for a new player was lost" );
}

void TestUserMessages()
{
    const int first = RegUserMsg( "Twice", 1 );
    Require( RegUserMsg( "Twice", 1 ) == first, "one message was registered under two numbers" );
    const int second = RegUserMsg( "Other", 1 );
    Require( second == first + 1, "a message number was skipped" );
    std::string name = "a";
    while ( RegUserMsg( name.c_str(), 1 ) ) {
        name = "m" + std::to_string( std::atoi( name.c_str() + 1 ) + 1 );
    }
    Require( RegUserMsg( "Other", 1 ) == second, "a known message was refused because the list is full" );
}

void TestLightStyles()
{
    static char value[] = "abc";
    PF_lightstyle_I( MAX_LIGHTSTYLES - 1, value );
    Require( sv.lightstyles[MAX_LIGHTSTYLES - 1] == value, "the last light style was refused" );
    static const server_t before = sv;
    for ( const int style : { -1, MAX_LIGHTSTYLES, 100000, INT_MIN } ) {
        PF_lightstyle_I( style, value );
    }
    Require( !std::memcmp( &before, &sv, sizeof( sv ) ), "a light style out of range changed the server" );
}

void TestBotQueries()
{
    client_t& bot = clients[2];
    bot.fakeclient = 1;
    bot.netchan.message = {};
    QueryClientCvarValue( bot.edict, "rate" );
    QueryClientCvarValue2( bot.edict, "rate", 1 );
    QueryClientCvarValue2( clients[0].edict, "rate", 1 );
    Require( clients[0].netchan.message.cursize > 0, "a client was not asked for a cvar" );
}

void TestMulticast()
{
    constexpr int SOUND_LEAF = 1;
    fixture::leaf = 0;
    Require( !SV_ValidClientMulticast( &clients[0], SOUND_LEAF, MSG_FL_PVS ), "a client outside the world can hear" );
    fixture::leaf = 1;
    Require( SV_ValidClientMulticast( &clients[0], SOUND_LEAF, MSG_FL_PVS ), "a client in the world cannot hear" );
}

int TogglePauses( int count )
{
    const int before = sv.reliable_datagram.cursize;
    for ( int index = 0; index < count; ++index ) {
        Host_TogglePause_f();
    }
    return ( sv.reliable_datagram.cursize - before ) / 2;
}

void TestPause()
{
    constexpr int REQUESTS = 100;
    constexpr int BURST = 4;
    cmd_source = src_client;
    Require( TogglePauses( 2 ) == 2 && !sv.paused, "a player could not pause and continue at once" );
    Require( TogglePauses( REQUESTS ) == BURST - 2, "a flood of pause commands was accepted" );
    host_client = &clients[1];
    Require( TogglePauses( REQUESTS ) == BURST, "one client blocked the pause command of another" );
    realtime += 1.0;
    Require( TogglePauses( REQUESTS ) == 1, "a later pause command was refused" );
    realtime = 1.0;
    Require( TogglePauses( 1 ) == 1, "a pause command was refused after the clock restarted" );
    svs.maxclients = 1;
    host_client = &clients[0];
    Require( TogglePauses( REQUESTS ) == REQUESTS, "a pause command was refused in single player" );
}

void TestServerSay()
{
    constexpr int MESSAGE_BYTES = 128;
    cls.state = ca_dedicated;
    fixture::SetArguments( { "say", "hello" } );
    Host_Say_f();
    Require( fixture::said == "\1<server> hello\n", "the server's chat text changed" );
    fixture::SetArguments( { "say", std::string( 200, 'm' ) } );
    for ( int length = 0; length <= 300; ++length ) {
        fixture::hostname.assign( length, 'h' );
        Host_Say_f();
        Require( fixture::said.size() < MESSAGE_BYTES && fixture::said.back() == '\n', "a chat line was damaged" );
        Require( fixture::said.find( std::string( 63, 'm' ) ) != std::string::npos, "a hostname displaced the text" );
    }
}

void TestStatus()
{
    fixture::SetArguments( { "status", "log" } );
    cmd_source = src_client;
    Host_Status_f();
    Require( fixture::statusLog.empty(), "a client wrote to the status log" );
    Require( clients[0].netchan.message.cursize > 0, "a client received no status" );
    cmd_source = src_command;
    Host_Status_f();
    Require( !fixture::statusLog.empty(), "the server console could not write the status log" );
}

void TestEmptyHull()
{
    dclipnode_t node = {};
    node.children[0] = CONTENTS_EMPTY;
    node.children[1] = CONTENTS_SOLID;
    mplane_t plane = {};
    plane.normal[0] = 1.0f;
    hull_t hull = {};
    hull.clipnodes = &node;
    hull.planes = &plane;
    float start[3] = { -8.0f, 0.0f, 0.0f };
    float end[3] = { -16.0f, 0.0f, 0.0f };
    Require( SV_HullPointContents( &hull, 0, start ) == CONTENTS_SOLID, "the solid side of a hull is empty" );

    const int pastEnd = hull.lastclipnode + 1;
    Require( SV_HullPointContents( &hull, pastEnd, start ) == CONTENTS_EMPTY, "a hull without nodes is solid" );
    trace_t trace = {};
    trace.allsolid = TRUE;
    Require( SV_RecursiveHullCheck( &hull, pastEnd, 0.0f, 1.0f, start, end, &trace ), "a hull without nodes blocks" );
    Require( !trace.allsolid && !trace.startsolid && trace.inopen, "a hull without nodes is solid for a trace" );
}

void TestConfigValues()
{
    cvar_t injected = { "name", "a\"\nexec evil.cfg\r", FCVAR_ARCHIVE };
    cvar_t plain = { "_cl_autowepswitch", "50%s; J\xc3\xb6rg", FCVAR_ARCHIVE };
    cvar_t empty = { "cl_logofile", "", FCVAR_ARCHIVE };
    cvar_t temporary = { "sv_cheats", "1" };
    injected.next = &plain;
    plain.next = &empty;
    empty.next = &temporary;
    cvar_vars = &injected;
    Cvar_WriteVariables( nullptr );
    Require( fixture::configFile
                 == "name \"aexec evil.cfg\"\n_cl_autowepswitch \"50%s; J\xc3\xb6rg\"\ncl_logofile \"\"\n",
        "a saved cvar value ended its line or changed" );
}

void TestKeyBindings()
{
    constexpr int LAST_KEY = 255;
    char binding[] = "+attack";
    for ( const int key : { -1, -2, -128, INT_MIN, LAST_KEY + 1 } ) {
        Key_SetBinding( key, binding );
    }
    Key_SetBinding( LAST_KEY, binding );
    Require( keybindings[LAST_KEY] && !std::strcmp( keybindings[LAST_KEY], binding ), "a valid key was not bound" );
}

void TestLogoDownload()
{
    const std::string logo = "!MD50123456789abcdef0123456789abcdef";
    const sizebuf_t& replies = clients[0].netchan.message;
    cmd_source = src_client;
    fixture::SetArguments( { "dlfile", logo } );
    SV_BeginFileDownload_f();
    SV_BeginFileDownload_f();
    Require( fixture::fragments.size() == 2 && replies.cursize == 0, "a requested logo was not sent" );

    fixture::logoQueued = false;
    SV_BeginFileDownload_f();
    Require( replies.cursize == static_cast<int>( logo.size() ) + 2 && replies.data[0] == svc_filetxferfailed
                 && logo == reinterpret_cast<const char*>( replies.data ) + 1,
        "the client was not told that a logo is not coming" );
}

void TestServerinfoSize()
{
    constexpr int KEY_COUNT = 10;
    constexpr std::size_t VALUE_LENGTH = 100;
    // The client keeps what the server sends.
    static_assert( sizeof( client_state_t::serverinfo ) == sizeof( serverinfo ) );
    for ( int index = 0; index < KEY_COUNT; ++index ) {
        fixture::SetArguments( { "serverinfo", "k" + std::to_string( index ), std::string( VALUE_LENGTH, 'x' ) } );
        SV_Serverinfo_f();
    }
    Require( std::strlen( Info_Serverinfo() ) < sizeof( serverinfo ), "serverinfo overran its array" );
    // Needs more than 256 bytes.
    Require( std::strlen( Info_ValueForKey( Info_Serverinfo(), "k3" ) ) == VALUE_LENGTH, "serverinfo lost a key" );
}

void TestCommandFlags()
{
    struct Registration {
        const char* name;
        int flags;
    };
    const Registration registrations[] = {
#include "commands.inc"
    };
    const std::set<std::string> privileged = { "serverinfo", "localinfo", "log", "logaddress", "logaddress_add",
        "logaddress_del", "banid", "removeid", "listid", "writeid", "resetrcon", "addip", "removeip", "listip",
        "writeip", "showinfo", "user", "users" };
    // Clients, or servers through the client, need these.
    const std::set<std::string> open = { "dlfile", "dropclient", "spawn", "new", "sendres", "sendents", "fullupdate",
        "reconnect" };
    std::size_t privilegedFound = 0;
    std::size_t openFound = 0;
    for ( const Registration& command : registrations ) {
        if ( privileged.count( command.name ) ) {
            Require( ( command.flags & CMD_FLAG_PRIVILEGED ) != 0, command.name );
            ++privilegedFound;
        }
        if ( open.count( command.name ) ) {
            Require( command.flags == 0, command.name );
            ++openFound;
        }
        if ( !std::strcmp( command.name, "fullinfo" ) || !std::strcmp( command.name, "setinfo" ) ) {
            Require( command.flags == CMD_FLAG_FILTERED, command.name );
        }
    }
    Require( privilegedFound == privileged.size() && openFound == open.size(), "a server command is missing" );
}
}

int main( int argumentCount, char** arguments )
{
    Require( argumentCount == 2, "expected a case name" );
    const std::string name = arguments[1];
    SetUp();
    const std::pair<const char*, void ( * )()> cases[] = { { "voice", TestVoice },
        { "reply-overflow", TestReplyOverflow }, { "messages-after-drop", TestMessagesAfterDrop },
        { "empty-move", TestEmptyMove }, { "rcon", TestRcon }, { "rcon-failures", TestRconFailures },
        { "challenge", TestChallenge }, { "spawn", TestSpawn }, { "player-hash", TestPlayerHash },
        { "names", TestNames },
        { "resource-lists", TestResourceLists }, { "generic-resources", TestGenericResources },
        { "broadcast-command", TestBroadcastCommand },
        { "broadcast-serverinfo", TestBroadcastServerinfo }, { "filter", TestFilter },
        { "reliable-datagram", TestReliableDatagram }, { "user-messages", TestUserMessages },
        { "light-styles", TestLightStyles }, { "bot-queries", TestBotQueries }, { "multicast", TestMulticast },
        { "pause", TestPause }, { "status", TestStatus }, { "server-say", TestServerSay }, { "empty-hull", TestEmptyHull },
        { "config-values", TestConfigValues }, { "key-bindings", TestKeyBindings },
        { "logo-download", TestLogoDownload },
        { "command-flags", TestCommandFlags }, { "full-datagram", TestFullBroadcast },
        { "full-spectator-datagram", TestFullSpectatorDatagram }, { "ambient-sound", TestAmbientSound },
        { "set-view", TestSetView }, { "spawn-view", TestSpawnView },
        { "update-rate", TestUpdateRate }, { "update-rate-stall", TestUpdateRateAfterStall },
        { "lost-moves", TestLostMoves }, { "skipped-moves", TestSkippedMoves },
        { "skipped-moves-with-backups", TestSkippedMovesWithBackups }, { "long-gap", TestLongGap },
        { "single-player-moves", TestSinglePlayerMoves }, { "serverinfo-size", TestServerinfoSize } };
    if ( name.rfind( "connect", 0 ) == 0 ) {
        TestConnect( name );
        return EXIT_SUCCESS;
    }
    for ( const auto& test : cases ) {
        if ( name == test.first ) {
            test.second();
            return EXIT_SUCCESS;
        }
    }
    Require( false, "unknown case" );
}
