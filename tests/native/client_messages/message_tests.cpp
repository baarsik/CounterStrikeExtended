#include "fixture.h"
#include "cse_features.h"
#include "cse_fog.h"

#include "messages.inc"
#include "client.inc"

namespace {
constexpr int CLIENTS = 32;
constexpr int HEADER_BYTES = 3; // the entity count and the acknowledged sequence
constexpr int WIRE_INTEGER_BITS = 32;
constexpr int MESSAGE_BYTES = 65536;
constexpr unsigned int FIELD_MASK = 1; // one mask byte with the first field present

byte output[MESSAGE_BYTES];
sizebuf_t outgoing;

[[noreturn]] void Fail( const char* what ) {
    std::fprintf( stderr, "failed: %s\n", what );
    std::exit( 1 );
}

void Require( bool condition, const char* what ) {
    if ( !condition ) {
        Fail( what );
    }
}

template<typename Exception, typename Action>
void RequireThrows( Action action, const char* what ) {
    try {
        action();
    } catch ( const Exception& ) {
        return;
    }
    Fail( what );
}

// Writes whole bytes first, then bits.
void Begin( const std::vector<byte>& header = {} ) {
    outgoing = {};
    outgoing.buffername = "test";
    outgoing.data = output;
    outgoing.maxsize = sizeof( output );
    std::memset( output, 0, sizeof( output ) );
    for ( const byte value : header ) {
        MSG_WriteByte( &outgoing, value );
    }
    MSG_StartBitWriting( &outgoing );
}

void Bits( unsigned int value, int count ) {
    MSG_WriteBits( value, count );
}

// A copy of nearly the exact size, so the sanitizer sees reads past the end. The bit reader loads whole words.
void Receive( const void* data, int size ) {
    std::free( net_message.data );
    net_message.data = static_cast<byte*>( std::malloc( static_cast<size_t>( size ) + sizeof( std::uint64_t ) ) );
    std::memcpy( net_message.data, data, static_cast<size_t>( size ) );
    net_message.cursize = size;
    net_message.maxsize = size;
    msg_readcount = 0;
    msg_badread = 0;
}

void Finish() {
    MSG_EndBitWriting( &outgoing );
    Receive( output, outgoing.cursize );
}

delta_description_t Field( int type, const char* name, int offset, int bits ) {
    delta_description_t field{};
    field.fieldType = type;
    std::strcpy( field.fieldName, name );
    field.fieldOffset = offset;
    field.fieldSize = 1;
    field.significant_bits = bits;
    field.premultiply = 1.0f;
    field.postmultiply = 1.0f;
    return field;
}

void ReceiveDescription( const char* name, const std::vector<delta_description_t>& fields ) {
    std::vector<byte> header( name, name + std::strlen( name ) + 1 );
    Begin( header );
    Bits( static_cast<unsigned int>( fields.size() ), DELTA_DESCRIPTION_COUNT_BITS );
    const delta_description_t empty{};
    for ( delta_description_t field : fields ) {
        delta_description_t base = empty;
        DELTA_WriteDelta( reinterpret_cast<byte*>( &base ), reinterpret_cast<byte*>( &field ), true, &g_MetaDelta,
            nullptr );
    }
    Finish();
    CL_Parse_DeltaDescription();
}

void Connect() {
    cls.state = ca_active;
    cls.signon = 2;
    cl.maxclients = CLIENTS;
    CL_ReallocateDynamicData( CLIENTS );
    for ( const char* name : { "clientdata_t", "entity_state_t", "entity_state_player_t", "custom_entity_state_t",
              "usercmd_t", "weapon_data_t", "event_t" } ) {
        DELTA_RegisterDescription( const_cast<char*>( name ) );
    }
}

void ConnectWithEntities() {
    Connect();
    for ( const char* name : { "entity_state_t", "entity_state_player_t", "custom_entity_state_t" } ) {
        ReceiveDescription(
            name, { Field( DT_INTEGER, "iuser1", offsetof( entity_state_t, iuser1 ), WIRE_INTEGER_BITS ) } );
    }
}

packet_entities_t& ReceivedEntities() {
    return cl.frames[cl.parsecountmod].packet_entities;
}

// One entity of a full update, one above the previous number, with its fields.
void NextEntity( unsigned int value ) {
    Bits( 1, 1 );
    Bits( 0, 1 ); // not a beam
    Bits( 0, 1 ); // no baseline offset
    Bits( 1, 3 );
    Bits( FIELD_MASK, 8 );
    Bits( value, WIRE_INTEGER_BITS );
}

void ReceiveEntities( int count, int entities ) {
    Begin( { static_cast<byte>( count ), static_cast<byte>( count >> 8 ) } );
    for ( int index = 0; index < entities; ++index ) {
        NextEntity( static_cast<unsigned int>( index ) );
    }
    Bits( 0, 16 );
    Finish();
    CL_ParsePacketEntities( false, nullptr );
}

// The count is a hint from the server. More entities than announced are kept up to the protocol's limit.
void EntityCount() {
    ConnectWithEntities();
    ReceiveEntities( 3, 3 );
    Require( ReceivedEntities().num_entities == 3 && ReceivedEntities().entities[2].iuser1 == 2, "matching count" );
    ReceiveEntities( 1, 40 );
    Require( ReceivedEntities().entities[39].number == 40 && ReceivedEntities().entities[39].iuser1 == 39,
        "more entities than announced" );
    ReceiveEntities( 1, MAX_PACKET_ENTITIES );
    Require( ReceivedEntities().entities[MAX_PACKET_ENTITIES - 1].iuser1 == MAX_PACKET_ENTITIES - 1, "full packet" );
    Require( fixture::packets == 3, "valid packets are processed" );
    RequireThrows<fixture::HostEndGame>( [] { ReceiveEntities( 1, MAX_PACKET_ENTITIES + 1 ); }, "too many entities" );
    ReceiveEntities( 0xffff, 1 );
    Require( ReceivedEntities().num_entities == 0, "negative count" );
}

// Servers with a larger entity limit use every number that fits the message.
void EntityNumbers() {
    ConnectWithEntities();
    for ( const int number : { 1, 1500, 2047 } ) {
        Begin( { 1, 0 } );
        Bits( 0, 1 );
        Bits( 1, 1 );
        Bits( static_cast<unsigned int>( number ), 11 );
        Bits( 0, 2 );
        Bits( 1, 3 );
        Bits( FIELD_MASK, 8 );
        Bits( 7, WIRE_INTEGER_BITS );
        Bits( 0, 16 );
        Finish();
        CL_ParsePacketEntities( false, nullptr );
        Require( ReceivedEntities().entities[0].number == number && ReceivedEntities().entities[0].iuser1 == 7,
            "entity number" );
    }
    RequireThrows<fixture::HostError>( [] { CL_EntityNum( -1 ); }, "negative entity number" );

    // Relative numbers can climb past the value that once marked the end of the old packet.
    constexpr int LARGEST_STEP = 63;
    constexpr int OLD_END_MARKER = 9999;
    cls.netchan.incoming_sequence = 2;
    cl.parsecountmod = 2;
    packet_entities_t& old = cl.frames[1].packet_entities;
    old.num_entities = 1;
    old.entities = static_cast<entity_state_t*>( Mem_ZeroMalloc( sizeof( entity_state_t ) ) );
    old.entities[0].number = 1;
    Begin( { 4, 0, 1 } );
    int number = 0;
    while ( number < OLD_END_MARKER ) {
        const int step = std::min( LARGEST_STEP, OLD_END_MARKER - number );
        Bits( 1, 1 ); // remove
        Bits( 0, 1 );
        Bits( static_cast<unsigned int>( step ), 6 );
        number += step;
    }
    Bits( 0, 16 );
    Finish();
    CL_ParsePacketEntities( true, nullptr );
    Require( ReceivedEntities().entities[0].number == 1, "old entity copied once" );
}

void EntityOffset() {
    ConnectWithEntities();
    Begin( { 2, 0 } );
    NextEntity( 5 );
    Bits( 1, 1 );
    Bits( 0, 1 );
    Bits( 1, 1 ); // like the entity one place before
    Bits( 1, 6 );
    Bits( 0, 3 );
    Bits( 0, 16 );
    Finish();
    CL_ParsePacketEntities( false, nullptr );
    Require( ReceivedEntities().entities[1].iuser1 == 5, "baseline from the same packet" );

    Begin( { 4, 0 } );
    Bits( 1, 1 );
    Bits( 0, 1 );
    Bits( 1, 1 );
    Bits( 63, 6 );
    Bits( 0, 3 );
    Bits( 0, 16 );
    Finish();
    RequireThrows<fixture::HostEndGame>( [] { CL_ParsePacketEntities( false, nullptr ); }, "offset before the packet" );
}

// A message that breaks off reads as ones for ever, so the loops must notice.
void EntityTruncated() {
    ConnectWithEntities();
    ReceiveDescription( "clientdata_t", { Field( DT_INTEGER, "m_iId", 0, 5 ) } );
    ReceiveDescription( "weapon_data_t", { Field( DT_INTEGER, "m_iId", 0, 5 ) } );
    Receive( "", 0 );
    CL_ParseClientdata();
    Receive( "", 0 );
    CL_ParseBaseline();
    cls.netchan.incoming_sequence = 2;
    cl.parsecountmod = 2;
    Receive( "\1\0\1", HEADER_BYTES );
    RequireThrows<fixture::HostEndGame>( [] { CL_ParsePacketEntities( true, nullptr ); }, "truncated packet" );
}

void MissingDescriptions() {
    Connect();
    RequireThrows<fixture::HostError>( [] { ReceiveEntities( 1, 1 ); }, "entities without a description" );
    Begin();
    Bits( 1, 4 );
    Finish();
    RequireThrows<fixture::HostError>( CL_ParseClientdata, "client data without a description" );
    usercmd_t from{};
    usercmd_t to{};
    Begin();
    Require( DELTA_WriteDelta( reinterpret_cast<byte*>( &from ), reinterpret_cast<byte*>( &to ), true,
                 *DELTA_LookupRegistration( const_cast<char*>( "usercmd_t" ) ), nullptr )
            == 0,
        "command without a description" );
}

// The command description decides which client memory is sent, and how much is written.
void UsercmdDescription() {
    Connect();
    constexpr int OPTION_FLAG = DT_SIGNED;
    const int last = static_cast<int>( sizeof( usercmd_t ) - sizeof( int ) );
    const std::vector<delta_description_t> stock = {
        Field( DT_SHORT, "lerp_msec", offsetof( usercmd_t, lerp_msec ), 9 ),
        Field( DT_BYTE, "msec", offsetof( usercmd_t, msec ), 8 ),
        Field( DT_ANGLE, "viewangles[1]", offsetof( usercmd_t, viewangles[1] ), 16 ),
        Field( DT_FLOAT | OPTION_FLAG, "forwardmove", offsetof( usercmd_t, forwardmove ), 12 ),
        Field( DT_INTEGER, "impact_index", last, WIRE_INTEGER_BITS ),
    };
    ReceiveDescription( "usercmd_t", stock );
    Require( ( *DELTA_LookupRegistration( const_cast<char*>( "usercmd_t" ) ) )->fieldCount == 5, "stock description" );

    const std::vector<delta_description_t> refused = {
        Field( DT_INTEGER, "before", -4, WIRE_INTEGER_BITS ),
        Field( DT_INTEGER, "after", last + 1, WIRE_INTEGER_BITS ),
        Field( DT_INTEGER, "far", 65532, WIRE_INTEGER_BITS ),
        Field( DT_ANGLE, "angle", 4, WIRE_INTEGER_BITS ),
        Field( DT_STRING, "text", last, 1 ),
        Field( DT_INTEGER, "empty", 0, 0 ),
        Field( DT_INTEGER, "wide", 0, WIRE_INTEGER_BITS + 1 ),
    };
    for ( const delta_description_t& field : refused ) {
        RequireThrows<fixture::HostError>( [&] { ReceiveDescription( "usercmd_t", { field } ); }, field.fieldName );
        Require( !*DELTA_LookupRegistration( const_cast<char*>( "usercmd_t" ) ), "refused description is dropped" );
    }
    const std::vector<delta_description_t> tooMany( 57, stock[1] );
    RequireThrows<fixture::HostError>( [&] { ReceiveDescription( "usercmd_t", tooMany ); }, "too many fields" );
}

// Sends a structure from the server's side of the table to the client's.
template<typename State>
State SendState( delta_t* description, const State& sent ) {
    State empty{};
    State copy = sent;
    State received{};
    Begin();
    DELTA_WriteDelta(
        reinterpret_cast<byte*>( &empty ), reinterpret_cast<byte*>( &copy ), true, description, nullptr );
    Finish();
    MSG_StartBitReading( &net_message );
    DELTA_ParseDelta(
        reinterpret_cast<byte*>( &empty ), reinterpret_cast<byte*>( &received ), description, sizeof( State ) );
    MSG_EndBitReading( &net_message );
    return received;
}

// The table that Counter-Strike servers load from cstrike/delta.lst.
void CounterStrikeDeltaTable() {
    constexpr char TABLE_NAME[] = "delta.lst";
    std::FILE* file = std::fopen( CSE_DELTA_TABLE, "rb" );
    Require( file, "open the staged table" );
    std::vector<byte>& table = fixture::files[TABLE_NAME];
    for ( int value = std::fgetc( file ); value != EOF; value = std::fgetc( file ) ) {
        table.push_back( static_cast<byte>( value ) );
    }
    std::fclose( file );

    std::map<std::string, delta_t*> descriptions;
    for ( const char* name : { "clientdata_t", "entity_state_t", "entity_state_player_t", "custom_entity_state_t",
              "usercmd_t", "weapon_data_t", "event_t" } ) {
        Require( DELTA_Load( const_cast<char*>( name ), &descriptions[name], const_cast<char*>( TABLE_NAME ) )
                && descriptions[name] && descriptions[name]->fieldCount > 0,
            name );
    }

    // Fire delays, and what is left of them after some commands. Milliseconds would lose part of each.
    for ( const float timer : { 0.0955f, 0.0875f, 1.45f, 0.0300001f, 0.0004f, -0.0004f, -1.0f } ) {
        weapon_data_t weapon{};
        weapon.m_flNextPrimaryAttack = timer;
        weapon.m_flNextSecondaryAttack = timer;
        const weapon_data_t receivedWeapon = SendState( descriptions["weapon_data_t"], weapon );
        Require( receivedWeapon.m_flNextPrimaryAttack == timer, "exact primary attack timer" );
        Require( receivedWeapon.m_flNextSecondaryAttack == timer, "exact secondary attack timer" );

        clientdata_t client{};
        client.m_flNextAttack = timer;
        Require( SendState( descriptions["clientdata_t"], client ).m_flNextAttack == timer, "exact attack timer" );
    }

    for ( const int flags : { EFLAG_SLERP, EFLAG_FLESH_SOUND, EFLAG_SLERP | EFLAG_FLESH_SOUND } ) {
        entity_state_t entity{};
        entity.eflags = flags;
        Require( SendState( descriptions["entity_state_t"], entity ).eflags == flags, "both entity flags" );
    }

    for ( auto& description : descriptions ) {
        DELTA_FreeDescription( &description.second );
    }
}

void StaticSound( int index, int flags ) {
    const byte message[] = { 0, 0, 0, 0, 0, 0, static_cast<byte>( index ), static_cast<byte>( index >> 8 ), 255, 64, 1,
        0, 100, static_cast<byte>( flags ) };
    Receive( message, sizeof( message ) );
    CL_ParseStaticSound();
}

void ChannelSound( unsigned int flags, unsigned int index ) {
    constexpr unsigned int LARGE_INDEX = 1 << 2;
    Begin();
    Bits( flags | LARGE_INDEX, 9 );
    Bits( 1, 3 );
    Bits( 1, 11 );
    Bits( index, 16 );
    Bits( 0, 3 );
    Finish();
    CL_Parse_Sound();
}

void Sounds() {
    Connect();
    static sfx_t precached = {};
    std::strcpy( precached.name, "known.wav" );
    cl.sound_precache[5] = &precached;
    static char sentence[] = "HG_ALERT0";
    rgpszrawsentence[0] = sentence;
    cszrawsentences = 2; // the second one has no name

    StaticSound( 5, 0 );
    StaticSound( MAX_SOUNDS, 0 );
    StaticSound( -1, 0 );
    ChannelSound( 0, 5 );
    ChannelSound( 0, 65535 );
    Require( fixture::sounds == std::vector<std::string>{ "known.wav", "none", "none", "known.wav", "none" },
        "sound numbers" );

    fixture::sounds.clear();
    StaticSound( 0, SND_SENTENCE );
    StaticSound( 1, SND_SENTENCE );
    StaticSound( 2, SND_SENTENCE );
    StaticSound( MAX_SENTENCES + 3, SND_SENTENCE );
    StaticSound( -1, SND_SENTENCE );
    ChannelSound( SND_SENTENCE, 0 );
    ChannelSound( SND_SENTENCE, 100 );
    ChannelSound( SND_SENTENCE, MAX_SENTENCES + 3 );
    Require( fixture::sounds
            == std::vector<std::string>{ "!HG_ALERT0", "!", "!", "!#3", "!", "!HG_ALERT0", "!", "!#3" },
        "sentence numbers" );

    // The server leaves out coordinates that are zero.
    ChannelSound( 0, 5 );
    Require( fixture::soundOrigin[0] == 0 && fixture::soundOrigin[1] == 0 && fixture::soundOrigin[2] == 0,
        "left out sound coordinates" );
}

// A text that did not change replaces a longer one in a reused frame.
void KeptText() {
    delta_description_t field = Field( DT_STRING, "physinfo", offsetof( clientdata_t, physinfo ), 1 );
    delta_t description{};
    description.fieldCount = 1;
    description.pdd = &field;
    clientdata_t from{};
    std::strcpy( from.physinfo, "new" );
    clientdata_t to{};
    std::strcpy( to.physinfo, "older text" );
    Begin();
    Bits( 0, 3 ); // no changed fields
    Finish();
    MSG_StartBitReading( &net_message );
    DELTA_ParseDelta(
        reinterpret_cast<byte*>( &from ), reinterpret_cast<byte*>( &to ), &description, sizeof( clientdata_t ) );
    Require( !std::strcmp( to.physinfo, "new" ), "kept text" );
}

void Userinfo() {
    Connect();
    Receive( "", 0 );
    CL_UpdateUserinfo();
    std::vector<byte> message = { 3, 77, 0, 0, 0, 'x', 0 };
    message.resize( message.size() + sizeof( cl.players[0].hashedcdkey ) );
    Receive( message.data(), static_cast<int>( message.size() ) );
    CL_UpdateUserinfo();
    Require( cl.players[3].userid == 77 && !std::strcmp( cl.players[3].userinfo, "x" ), "player slot" );
    message[0] = MAX_CLIENTS;
    Receive( message.data(), static_cast<int>( message.size() ) );
    RequireThrows<fixture::HostEndGame>( CL_UpdateUserinfo, "slot above the limit" );
}

void Pings() {
    Connect();
    Begin();
    Bits( 1, 1 );
    Bits( 4, PING_SLOT_BITS );
    Bits( 50, PING_VALUE_BITS );
    Bits( 2, PING_LOSS_BITS );
    Bits( 0, 1 );
    Finish();
    CL_Parse_Pings();
    Require( cl.players[4].ping == 50 && cl.players[4].packet_loss == 2, "ping" );
    Receive( "\xff", 1 );
    CL_Parse_Pings();
}

void Director() {
    Receive( "\2ab", 3 );
    CL_Parse_Director();
    Require( fixture::directorBytes == 2 && msg_readcount == 3 && !msg_badread, "whole message" );
    Receive( "\xff" "ab", 3 );
    fixture::directorBytes = 0;
    CL_Parse_Director();
    Require( fixture::directorBytes == 0 && msg_badread, "size past the end" );
}

void LightStyle() {
    Receive( "\5abc\0next", 9 );
    CL_Parse_LightStyle();
    Require( !std::strcmp( cl_lightstyle[5].map, "abc" ) && cl_lightstyle[5].length == 3, "light style" );
    Receive( "\xff" "abc\0next", 9 );
    CL_Parse_LightStyle();
    Require( msg_readcount == 5, "an ignored light style is still consumed" );
    Receive( "", 0 );
    CL_Parse_LightStyle();
}

void ReceiveServerInfo( int maxClients, int playerNumber ) {
    static byte replies[256];
    cls.netchan.message.data = replies;
    cls.netchan.message.maxsize = sizeof( replies );
    cls.netchan.message.buffername = "replies";
    Begin();
    MSG_EndBitWriting( &outgoing );
    outgoing.cursize = 0;
    MSG_WriteLong( &outgoing, PROTOCOL_VERSION );
    MSG_WriteLong( &outgoing, 1 );
    MSG_WriteLong( &outgoing, 0 );
    const byte digest[sizeof( cl.clientdllmd5 )] = {};
    MSG_WriteBuf( &outgoing, sizeof( digest ), digest );
    MSG_WriteByte( &outgoing, maxClients );
    MSG_WriteByte( &outgoing, playerNumber );
    MSG_WriteByte( &outgoing, 0 );
    for ( const char* text : { "cstrike", "host", "maps/de_dust2.bsp", "" } ) {
        MSG_WriteString( &outgoing, text );
    }
    MSG_WriteByte( &outgoing, 0 );
    Receive( output, outgoing.cursize );
    CL_ParseServerInfo();
}

void ServerInfo() {
    Connect();
    ReceiveServerInfo( MAX_CLIENTS, MAX_CLIENTS - 1 );
    Require( cl.maxclients == MAX_CLIENTS && cl.playernum == MAX_CLIENTS - 1, "largest valid values" );
    ReceiveServerInfo( 1, 0 );
    Require( cl.maxclients == 1 && cl.playernum == 0, "smallest valid values" );
    for ( const int maxClients : { 0, MAX_CLIENTS + 1, 255 } ) {
        RequireThrows<fixture::HostEndGame>( [&] { ReceiveServerInfo( maxClients, 0 ); }, "client limit" );
        Require( cl.maxclients == 1, "a refused client limit is not kept" );
    }
    for ( const int playerNumber : { MAX_CLIENTS, 255 } ) {
        RequireThrows<fixture::HostEndGame>( [&] { ReceiveServerInfo( 1, playerNumber ); }, "player number" );
        Require( cl.playernum == 0, "a refused player number is not kept" );
    }
}

std::string LongestFogLine() {
    cse::fog::Fog fog;
    fog.kind = cse::fog::Kind::Free;
    fog.locked = true;
    fog.density = cse::fog::kFreeDensityRange.highest;
    fog.base = cse::fog::kBaseRange.lowest;
    fog.falloff = cse::fog::kFalloffRange.highest;
    fog.hasSunAngle = true;
    fog.sunYaw = cse::fog::kSunYawRange.lowest;
    fog.sunPitch = cse::fog::kSunPitchRange.lowest;
    return cse::fog::WriteFogLine( fog );
}

// The policy counts from the message on. The queued command runs only after the whole buffer.
void ServerFeatures() {
    const std::string info = "\\hostname\\Dust 2, all day\\proxy\\10.0.0.1:27015\\cse\\1,1!1"
        "\\csefog\\1 1 200 190 170 500 15 90 15 100";
    const std::string command = "fullserverinfo \"" + info + "\"\n";
    std::string message( 1, static_cast<char>( svc_stufftext ) );
    message += command;
    message.push_back( '\0' );
    message.push_back( static_cast<char>( svc_lightstyle ) );
    message += "\5abc";
    message.push_back( '\0' );
    Receive( message.data(), static_cast<int>( message.size() ) );
    Require( MSG_ReadByte() == svc_stufftext, "first message" );
    CL_Parse_StuffText();
    Require( fixture::serverinfos == std::vector<std::string>{ info }, "the whole serverinfo before the next message" );
    Require( fixture::serverCommands == std::vector<std::string>{ command }, "the command is still queued" );
    Require( MSG_ReadByte() == svc_lightstyle, "second message" );
    CL_Parse_LightStyle();
    Require( !std::strcmp( cl_lightstyle[5].map, "abc" ), "the next message is read" );

    for ( const char* other : { "fullserverinfo\n", "fullserverinfo \\cse\\1 more\n", "echo \\cse\\1\n" } ) {
        Receive( other, static_cast<int>( std::strlen( other ) + 1 ) );
        CL_Parse_StuffText();
        Require( fixture::serverinfos.size() == 1 && fixture::serverCommands.back() == other, other );
    }

    // The policy itself is never run as a command.
    cse::features::Policy small{ 1, { { 1, false }, { 1, true } } };
    cse::features::Policy largest{ 1, {} };
    while ( cse::features::WritePolicy( largest ).size() + 2 <= cse::features::kMaxPolicyBytes ) {
        largest.choices.push_back( { cse::features::kMaxVersion, true } );
    }
    for ( const cse::features::Policy& policy : { small, largest } ) {
        for ( const std::string& fogLine : { std::string(), LongestFogLine() } ) {
            const std::string text = cse::features::PolicyCommand( policy, fogLine );
            Receive( text.c_str(), static_cast<int>( text.size() + 1 ) );
            const std::size_t queued = fixture::serverCommands.size();
            CL_Parse_StuffText();
            Require( fixture::policies.back() == cse::features::WritePolicy( policy ), "the whole policy" );
            Require( fixture::fogLines.back() == fogLine, "the whole fog line" );
            Require( fixture::serverCommands.size() == queued && fixture::serverinfos.size() == 1,
                "nothing is queued" );
        }
    }
    Require( fixture::disconnectTexts.empty(), "the client stays" );

    // The client leaves while it reads the message, before the resource list that can follow.
    fixture::leaveReason = "This server requires 100% of something.";
    const std::string required = cse::features::PolicyCommand( small, "" );
    Receive( required.c_str(), static_cast<int>( required.size() + 1 ) );
    RequireThrows<fixture::HostEndGame>( CL_Parse_StuffText, "the client leaves" );
    Require( fixture::disconnectTexts == std::vector<std::string>{ fixture::leaveReason }, "with the reason" );
    Require( fixture::disconnectTitle == "#GameUI_DisconnectedFromServerExtended", "in the dialog that shows it" );
    fixture::leaveReason.clear();

    // Only single-player has no server to ask.
    Connect();
    const struct {
        int maxClients;
        bool serverActive;
        bool demo;
        int calls;
    } games[] = { { 1, true, false, 1 }, { 1, false, true, 1 }, { 1, false, false, 0 }, { 2, true, true, 0 } };
    for ( const auto& game : games ) {
        fixture::serverActive = game.serverActive;
        cls.demoplayback = game.demo;
        ReceiveServerInfo( game.maxClients, 0 );
        Require( fixture::allowAllCalls == game.calls, "single-player allows everything" );
    }

    // Half-Life draws none of these features, so its renderer must not prepare them.
    const struct {
        const char* directory;
        int calls;
    } directories[] = { { "valve", 0 }, { "czero", 1 }, { "cstrike", 1 } };
    fixture::serverActive = true;
    cls.demoplayback = false;
    for ( const auto& directory : directories ) {
        fixture::gameDirectory = directory.directory;
        ReceiveServerInfo( 1, 0 );
        Require( fixture::allowAllCalls == directory.calls, directory.directory );
    }
}

// The client drops a whole fullserverinfo with a word that its command filter blocks, and with it every other key.
// HLTV viewers get the policy and the fog line that way, so neither may look like a blocked command.
void FeatureCommands() {
    Connect();
    for ( int version = 1; version <= cse::features::kMaxVersion; ++version ) {
        const cse::features::Policy policy{ 1, { { version, false }, { 0, false }, { version, true } } };
        for ( const std::string& fogLine : { std::string(), LongestFogLine() } ) {
            const auto command = cse::features::HltvServerinfoCommand( "\\*gamedir\\cstrike", policy, fogLine );
            Require( !command.text.empty() && !command.withoutFog, "there is room" );
            Require( ValidStuffText( command.text.c_str() ), command.text.c_str() );
        }
    }
    Require( !ValidStuffText( "fullserverinfo \"\\cse\\1,tickrate:1\"\n" ), "the filter finds words inside of values" );
}

void ExtraInfo() {
    for ( const std::string name : { "czero", "", "cstrike_russian", "../secret", "a/b", "a\\b", "c:temp", ".." } ) {
        std::string message = name;
        message.push_back( '\0' );
        message.push_back( '\1' );
        Receive( message.data(), static_cast<int>( message.size() ) );
        sv_cheats.value = 0.0f;
        CL_Set_ServerExtraInfo();
        Require( sv_cheats.value == 1.0f, "the cheat setting always applies" );
    }
    Require( fixture::gameDirectories == std::vector<std::string>{ "czero", "", "cstrike_russian" },
        "plain directory names only" );
}

void Events() {
    constexpr int EVENT_LIMIT = static_cast<int>( ARRAYSIZE( cl.event_precache ) );
    event_args_t arguments{};
    for ( const int index : { -1, EVENT_LIMIT, 1023 } ) {
        CL_QueueEvent( 0, index, 0.0f, &arguments );
    }
    Require( !cl.events.ei[0].index, "invalid events are not queued" );
    CL_QueueEvent( 0, EVENT_LIMIT - 1, 0.0f, &arguments );
    Require( cl.events.ei[0].index == EVENT_LIMIT - 1, "last event" );
}

std::vector<resource_t*> NeedResources( int count, const char* prefix ) {
    cl.resourcesneeded.pNext = &cl.resourcesneeded;
    cl.resourcesneeded.pPrev = &cl.resourcesneeded;
    cl.resourcesonhand.pNext = &cl.resourcesonhand;
    cl.resourcesonhand.pPrev = &cl.resourcesonhand;
    std::vector<resource_t*> resources;
    for ( int index = 0; index < count; ++index ) {
        auto* resource = static_cast<resource_t*>( Mem_ZeroMalloc( sizeof( resource_t ) ) );
        std::snprintf( resource->szFileName, sizeof( resource->szFileName ), "%s%05d.wav", prefix, index );
        resource->type = t_generic;
        resource->ucFlags = RES_WASMISSING;
        resource->pNext = &cl.resourcesneeded;
        resource->pPrev = cl.resourcesneeded.pPrev;
        resource->pPrev->pNext = resource;
        cl.resourcesneeded.pPrev = resource;
        resources.push_back( resource );
    }
    return resources;
}

// More requests than one buffer holds are split. Every file is still requested once and in order.
void ResourceBatch() {
    constexpr int MANY_FILES = 1280; // the largest resource list
    cls.state = ca_connected;
    NeedResources( 3, "a/" );
    CL_BatchResourceRequest();
    Require( fixture::fragments.size() == 1 && fixture::requests.size() == 3, "a short list is one transfer" );

    fixture::fragments.clear();
    fixture::requests.clear();
    const std::string longName( 53, 'd' );
    NeedResources( MANY_FILES, longName.c_str() );
    CL_BatchResourceRequest();
    Require( fixture::fragments.size() == 2 && fixture::requests.size() == MANY_FILES, "a long list is split" );
    for ( int index = 0; index < MANY_FILES; ++index ) {
        char expected[MAX_PATH];
        std::snprintf( expected, sizeof( expected ), "dlfile %s%05d.wav", longName.c_str(), index );
        Require( fixture::requests[static_cast<size_t>( index )] == expected, "requests keep their order" );
    }
    Require( fixture::registrations == 0, "registration waits for the files" );

    NeedResources( 0, "" );
    CL_BatchResourceRequest();
    Require( fixture::registrations == 1, "registration without missing files" );
}

void AddMissing( const char* name, resourcetype_t type ) {
    resource_t* resource = NeedResources( 1, "" )[0];
    std::strcpy( resource->szFileName, name );
    resource->type = type;
}

resource_t* OnHand() {
    resource_t* resource = cl.resourcesonhand.pNext;
    Require( resource != &cl.resourcesonhand && cl.resourcesneeded.pNext == &cl.resourcesneeded, "file is on hand" );
    return resource;
}

template <typename Action>
bool EndsConnection( Action action ) {
    try {
        action();
    } catch ( const fixture::HostError& ) {
        return true;
    }
    return false;
}

// A file of another size that came over HTTP is used when the client would otherwise go on without the file.
void ReservedDownload() {
    cls.state = ca_connected;
    AddMissing( "gfx/a.tga", t_generic );
    CL_ProcessFile( false, "gfx/a.tga" );
    Require( ( OnHand()->ucFlags & RES_WASMISSING ) != 0, "a refused file stays missing" );
    Require( fixture::registrations == 1, "the client goes on without it" );

    fixture::reservedFiles["sound/a.wav"] = { 1 };
    AddMissing( "a.wav", t_sound );
    CL_ProcessFile( false, "sound/a.wav" );
    Require( ( OnHand()->ucFlags & RES_WASMISSING ) == 0, "the reserve stands in for a refused file" );
    Require( fixture::files.count( "sound/a.wav" ) == 1 && fixture::registrations == 2, "it is in place" );

    fixture::files["b.txt"] = { 2 };
    fixture::reservedFiles["b.txt"] = { 1 };
    AddMissing( "b.txt", t_generic );
    CL_ProcessFile( true, "b.txt" );
    Require( fixture::files["b.txt"][0] == 2 && fixture::reservedFiles.empty(), "a delivered file ends the reserve" );

    // The copy is gone when it is needed, although the engine counted the file as received.
    fixture::reservedFiles["d.txt"] = {};
    AddMissing( "d.txt", t_generic );
    CL_ProcessFile( true, "d.txt" );
    Require( ( OnHand()->ucFlags & RES_WASMISSING ) != 0, "a damaged reserve leaves the file missing" );

    // The client's own setting refuses the request.
    fixture::reservedFiles["c.txt"] = { 1 };
    AddMissing( "c.txt", t_generic );
    cl_allow_download.value = 0.0f;
    CL_BatchResourceRequest();
    cl_allow_download.value = 1.0f;
    OnHand();
    Require( fixture::files.count( "c.txt" ) == 1 && fixture::requests.empty(), "no request, but the file" );
}

// A map from the reserve is checked before it gets its final name, where it would never be requested again.
void ReservedMap() {
    constexpr CRC32_t SERVER_CHECKSUM = 77;
    char map[] = "maps/a.bsp";
    cls.state = ca_connected;
    std::strcpy( cl.levelname, map );
    cl.serverCRC = SERVER_CHECKSUM;
    CL_CheckCRCs( cl.levelname );
    Require( cl.mapCRC == SERVER_CHECKSUM, "a missing map can be downloaded" );

    // The server may write the name differently.
    for ( const char* name : { "maps/a.bsp", "maps\\A.BSP", "maps//a.bsp" } ) {
        fixture::files.clear();
        fixture::registrations = 0;
        fixture::mapChecksum = SERVER_CHECKSUM;
        fixture::reservedFiles[name] = { 1 };
        AddMissing( name, t_model );
        CL_ProcessFile( false, name );
        Require( fixture::registrations == 1 && fixture::files.count( name ) == 1, "the server's map is used" );
        Require( cl.mapCRC == SERVER_CHECKSUM, "its checksum is known" );

        fixture::files.clear();
        fixture::unmarkedMaps.clear();
        fixture::mapChecksum = SERVER_CHECKSUM + 1;
        fixture::reservedFiles[name] = { 1 };
        AddMissing( name, t_model );
        Require( EndsConnection( [name] { CL_ProcessFile( false, name ); } ), "another map ends the connection" );
        Require( fixture::registrations == 1 && fixture::files.empty(), "it never gets the final name" );
        Require( fixture::unmarkedMaps == std::vector<std::string>{ map }, "the next attempt may download it again" );
    }

    // Other files have no checksum.
    fixture::reservedFiles["maps/b.bsp"] = { 1 };
    AddMissing( "maps/b.bsp", t_model );
    CL_ProcessFile( false, "maps/b.bsp" );
    Require( fixture::files.count( "maps/b.bsp" ) == 1, "only the server's map is checked" );

    // The player does not allow downloads any more.
    fixture::files.clear();
    fixture::reservedFiles[map] = { 1 };
    cl_allow_download.value = 0.0f;
    Require( EndsConnection( [] { CL_CheckCRCs( cl.levelname ); } ), "another map without downloads" );
    Require( fixture::files.empty(), "it is dropped, too" );
    fixture::mapChecksum = SERVER_CHECKSUM;
    fixture::reservedFiles[map] = { 1 };
    CL_CheckCRCs( cl.levelname );
    cl_allow_download.value = 1.0f;
    Require( fixture::files.count( map ) == 1, "the server's map without downloads" );

    // A map that was there before is never removed.
    fixture::mapChecksum = SERVER_CHECKSUM + 1;
    fixture::reservedFiles[map] = { 1 };
    CL_ProcessFile( true, map );
    Require( fixture::reservedFiles.empty() && fixture::files.count( map ) == 1, "the reserve ends" );
    Require( EndsConnection( [] { CL_CheckCRCs( cl.levelname ); } ), "a wrong map of the player" );
    Require( fixture::files.count( map ) == 1, "it stays" );
}

void StartupSequence() {
    cls.state = ca_connected;
    for ( const char* name : { "sequences/global.seq", "Sequences\\GLOBAL.SEQ", "./sequences//./global.seq",
              "sequences/de_dust2.seq", "maps/sequences/global.seq" } ) {
        std::strcpy( NeedResources( 1, "" )[0]->szFileName, name );
        CL_BatchResourceRequest();
    }
    Require( fixture::requests
            == std::vector<std::string>{ "dlfile sequences/de_dust2.seq", "dlfile maps/sequences/global.seq" },
        "only the file that is read at startup is refused" );
}

// A file checker on the server recognises a missing file by the repeated hash of the one before it.
void Consistency() {
    Connect();
    const std::vector<resource_t*> resources = NeedResources( 3, "check" );
    fixture::files["check00001.wav"] = { 1, 2, 3, 4 };
    Begin();
    Bits( 1, 1 );
    for ( int index = 0; index < 3; ++index ) {
        Bits( 1, 1 );
        Bits( 1, 1 );
        Bits( index == 0 ? 0 : 1, 5 );
    }
    Bits( 0, 1 );
    Finish();
    MSG_StartBitReading( &net_message );
    CL_ParseConsistencyInfo();
    MSG_EndBitReading( &net_message );
    Require( cl.num_consistency == 3, "checked files" );
    for ( resource_t* resource : resources ) {
        std::memset( resource, 'Z', sizeof( *resource ) );
        std::free( resource );
    }

    Begin();
    MSG_EndBitWriting( &outgoing );
    outgoing.cursize = 0;
    CL_SendConsistencyInfo( &outgoing );
    Receive( output, outgoing.cursize );
    MSG_ReadByte();
    MSG_ReadShort();
    MSG_StartBitReading( &net_message );
    const unsigned int expected[] = { 0, 0x04030201, 0x04030201 };
    for ( unsigned int index = 0; index < 3; ++index ) {
        Require( MSG_ReadBits( 1 ) == 1 && MSG_ReadBits( 12 ) == index, "file index" );
        Require( MSG_ReadBits( 32 ) == expected[index], "file hash" );
    }
    Require( MSG_ReadBits( 1 ) == 0, "end of the list" );
    MSG_EndBitReading( &net_message );

    // A second list replaces the first.
    NeedResources( 1, "check" );
    Begin();
    Bits( 0b0'00000'1'1'1, 9 );
    Finish();
    MSG_StartBitReading( &net_message );
    CL_ParseConsistencyInfo();
    MSG_EndBitReading( &net_message );
    Require( cl.num_consistency == 1, "the list starts again" );
}

void PlayerHulls() {
    Connect();
    cl.playernum = CLIENTS - 1;
    cl.parsecount = 5;
    cl.parsecountmod = 5;
    const int hulls[] = { 0, 1, 3, 4, -1, 1000000 };
    for ( int hull = 0; hull < 4; ++hull ) {
        player_maxs[hull][0] = static_cast<float>( hull );
    }
    for ( int slot = 0; slot < static_cast<int>( ARRAYSIZE( hulls ) ); ++slot ) {
        entity_state_t& state = cl.frames[5].playerstate[slot];
        state.messagenum = 5;
        state.modelindex = 1;
        state.solid = SOLID_SLIDEBOX;
        state.usehull = hulls[slot];
    }
    CL_SetUpPlayerPrediction( false, true );
    CL_SetSolidPlayers( CLIENTS - 1 );
    const float expected[] = { 0.0f, 1.0f, 3.0f, 0.0f, 0.0f, 0.0f };
    Require( pmove->numphysent == static_cast<int>( ARRAYSIZE( hulls ) ), "solid players" );
    for ( int index = 0; index < pmove->numphysent; ++index ) {
        Require( pmove->physents[index].maxs[0] == expected[index], "player hull" );
    }
    pmove->numphysent = MAX_PHYSENTS;
    CL_SetSolidPlayers( CLIENTS - 1 );
    Require( pmove->numphysent == MAX_PHYSENTS, "full collision list" );
}

// The movement code of the client library uses both values as array indices.
void PlayerIndex() {
    Connect();
    cl.playernum = 4;
    static local_state_t from;
    static local_state_t to;
    usercmd_t command{};
    command.msec = 10;
    const struct {
        int number;
        int hull;
        int expectedIndex;
        int expectedHull;
    } cases[] = { { 3, 1, 2, 1 }, { MAX_CLIENTS, 3, MAX_CLIENTS - 1, 3 }, { 0, 0, 4, 0 }, { 900, 4, 4, 0 },
        { -7, -4, 4, 0 } };
    for ( const auto& test : cases ) {
        from.playerstate.number = test.number;
        from.playerstate.usehull = test.hull;
        double elapsed = 0.0;
        CL_RunUsercmd( &from, &to, &command, false, &elapsed, 0 );
        Require( fixture::movePlayer == test.expectedIndex && fixture::moveHull == test.expectedHull,
            "player index and hull" );
    }
}

// Every movement step fills the same collision entries again, so an entity can follow a player in one.
void EntityHulls() {
    Connect();
    static model_t model;
    static physent_t entry;
    fixture::model = &model;
    entity_state_t state{};
    state.solid = SOLID_BSP;
    for ( const int number : { 1, CLIENTS } ) {
        state.number = number;
        CL_AddStateToEntlist( &entry, &state );
        Require( entry.info == number && entry.player == number, "player entry" );
        state.number = CLIENTS + 1;
        CL_AddStateToEntlist( &entry, &state );
        Require( entry.info == CLIENTS + 1 && entry.player == 0, "an entity does not stay a player" );
    }
}

void TextMessage() {
    Receive( "", 0 );
    CL_ParseTextMessage();
    std::vector<byte> message( 20 );
    message[0] = 1;
    message.insert( message.end(), { 'h', 'i', 0 } );
    Receive( message.data(), static_cast<int>( message.size() ) );
    CL_ParseTextMessage();
    Require( !std::strcmp( gNetworkTextMessageBuffer[1], "hi" ), "text channel" );
}

void DemoTitle() {
    SetDemoMessage( "title", 0.0f, 0.0f, 0.0f );
    Require( !std::strcmp( gDemoMessageBuffer, "title" ), "short title" );
    const std::string text( 5000, 'x' );
    SetDemoMessage( text.c_str(), 0.0f, 0.0f, 0.0f );
    Require( std::strlen( gDemoMessageBuffer ) == sizeof( gDemoMessageBuffer ) - 1, "long title is cut" );
}

void DemoCopy() {
    const std::string content( 3000, 'c' );
    const struct {
        int size;
        long copied;
    } cases[] = { { 0, 0 }, { 10, 10 }, { 2500, 2500 }, { 3000, 3000 }, { -5, 0 }, { INT_MAX, 3000 } };
    for ( const auto& test : cases ) {
        FILE* source = std::tmpfile();
        FILE* copy = std::tmpfile();
        Require( source && copy, "temporary files" );
        std::fwrite( content.data(), 1, content.size(), source );
        std::rewind( source );
        CL_DemoCopyFileChunk( copy, source, test.size );
        std::fseek( copy, 0, SEEK_END );
        Require( std::ftell( copy ) == test.copied, "copied size" );
        std::fclose( source );
        std::fclose( copy );
    }
}

void ParseFile() {
    constexpr size_t CLIENT_BUFFER_BYTES = 1024;
    for ( const size_t length : { size_t{ 5 }, CLIENT_BUFFER_BYTES - 1, CLIENT_BUFFER_BYTES, size_t{ 1500 } } ) {
        std::string text = std::string( length, 'x' ) + " tail";
        auto* token = static_cast<char*>( std::malloc( CLIENT_BUFFER_BYTES ) );
        std::memset( token, 'Z', CLIENT_BUFFER_BYTES );
        const char* rest = COM_ParseFile( text.data(), token );
        Require( std::strlen( token ) == std::min( length, CLIENT_BUFFER_BYTES - 1 ), "token length" );
        Require( !std::strcmp( rest, " tail" ), "remaining text" );
        std::free( token );
    }
}

// Config files that do not fit the command buffer are executed one line at a time.
void ParseLine() {
    const std::string russian = "say \"\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82\"";
    const std::string text = russian + "\r\n\r\nbind x kill\n";
    const char* rest = COM_ParseLine( text.c_str() );
    Require( com_token == russian, "a line keeps its UTF-8 text" );
    Require( rest && !std::strcmp( rest, "bind x kill\n" ), "the next line follows" );
    rest = COM_ParseLine( rest );
    Require( !std::strcmp( com_token, "bind x kill" ) && !rest, "last line" );
    COM_ParseLine( rest );
    Require( !com_token[0], "nothing follows the last line" );

    // A line longer than a token continues in the next one without losing a character.
    const std::string filler( COM_TOKEN_SIZE - 1, 'x' );
    const std::string split = filler + "\xD0\x9F tail";
    rest = COM_ParseLine( split.c_str() );
    Require( com_token == filler && rest && !std::strcmp( rest, "\xD0\x9F tail" ), "a cut line keeps its text" );

    // Sanitizers see a read past the end of an empty file.
    auto* empty = static_cast<char*>( std::calloc( 1, 1 ) );
    Require( !COM_ParseLine( empty ) && !com_token[0], "empty file" );
    std::free( empty );
}

void StartupTimings() {
    constexpr int CONNECTIONS = 100;
    for ( int index = 0; index < CONNECTIONS; ++index ) {
        AddStartupTiming( "step" );
    }
    Require( g_iCurrentTiming < MAX_STARTUP_TIMINGS, "timing table" );
}

// A server must not start demos on the client.
void CommandFlags() {
    const struct {
        const char* name;
        int flags;
    } commands[] = {
#include "commands.inc"
    };
    for ( const char* name : { "playdemo", "viewdemo", "timedemo", "gg", "swapdemo", "setdemoinfo", "listen" } ) {
        bool found = false;
        for ( const auto& command : commands ) {
            if ( !std::strcmp( command.name, name ) ) {
                found = true;
                Require( ( command.flags & CMD_FLAG_PRIVILEGED ) != 0, name );
            }
        }
        Require( found, name );
    }
}
}

int main( int argc, char** argv ) {
    const struct {
        const char* name;
        void ( *run )();
    } tests[] = { { "entity-count", EntityCount }, { "entity-numbers", EntityNumbers },
        { "entity-offset", EntityOffset }, { "entity-truncated", EntityTruncated },
        { "missing-descriptions", MissingDescriptions }, { "usercmd-description", UsercmdDescription },
        { "cs-delta-table", CounterStrikeDeltaTable }, { "sounds", Sounds }, { "kept-text", KeptText },
        { "userinfo", Userinfo }, { "pings", Pings }, { "director", Director },
        { "light-style", LightStyle }, { "server-info", ServerInfo },
        { "server-features", ServerFeatures }, { "feature-commands", FeatureCommands }, { "extra-info", ExtraInfo },
        { "events", Events }, { "resource-batch", ResourceBatch },
        { "reserved-download", ReservedDownload }, { "reserved-map", ReservedMap },
        { "startup-sequence", StartupSequence },
        { "consistency", Consistency }, { "player-hulls", PlayerHulls }, { "player-index", PlayerIndex },
        { "entity-hulls", EntityHulls },
        { "text-message", TextMessage }, { "demo-title", DemoTitle }, { "demo-copy", DemoCopy },
        { "parse-file", ParseFile }, { "parse-line", ParseLine }, { "startup-timings", StartupTimings },
        { "command-flags", CommandFlags } };
    if ( argc != 2 ) {
        Fail( "expected a case name" );
    }
    for ( const auto& test : tests ) {
        if ( !std::strcmp( test.name, argv[1] ) ) {
            DELTA_Init();
            test.run();
            return 0;
        }
    }
    Fail( "unknown case" );
}
