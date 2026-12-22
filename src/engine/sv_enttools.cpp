#include "sv_enttools.h"

#include "cmd.h"
#include "conprint.h"
#include "cvar.h"
#include "eiface.h"
#include "engine_edict.h"
#include "enginecallbacks.h"
#include "entity_tools_policy.h"
#include "mathlib.h"
#include "net.h"
#include "pr_dlls.h"
#include "protocol.h"
#include "server.h"
#include "server_static.h"
#include "world.h"

#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

#if !defined( _WIN32 )
#define _vsnprintf vsnprintf
#endif

void Log_Printf( const char* format, ... );
string_t AllocEngineString( const char* value );
char* SV_GetIDString( USERID_t* id );

namespace {

using cse::enttools::Access;
using cse::enttools::Caller;
using cse::enttools::FireAction;
using cse::enttools::FireActionInfo;
using cse::enttools::Requirement;
using cse::enttools::Selector;
using cse::enttools::SelectorKind;

// cvar_t predates const strings; the engine never writes through the initial name or value pointers.
cvar_t MakeVariable( const char* name, const char* value, int flags ) {
    return cvar_t{ const_cast<char*>( name ), const_cast<char*>( value ), flags, 0.0f, nullptr };
}

cvar_t sv_enttools_enable = MakeVariable( "sv_enttools_enable", "0", FCVAR_PRIVILEGED );
cvar_t sv_enttools_maxfire = MakeVariable( "sv_enttools_maxfire", "5", FCVAR_PRIVILEGED );
cvar_t sv_enttools_players = MakeVariable( "sv_enttools_players", "0", FCVAR_PRIVILEGED );

// Results of ent_create and ent_getvars, for console scripts (see ent_getvars_cb).
cvar_t ent_last_name = MakeVariable( "ent_last_name", "", 0 );
cvar_t ent_last_num = MakeVariable( "ent_last_num", "", 0 );
cvar_t ent_last_inst = MakeVariable( "ent_last_inst", "", 0 );
cvar_t ent_last_origin = MakeVariable( "ent_last_origin", "", 0 );
cvar_t ent_last_class = MakeVariable( "ent_last_class", "", 0 );

// Alias a script defines to react once ent_create or ent_getvars has filled the ent_last_* variables.
constexpr const char* LAST_CALLBACK_ALIAS = "ent_getvars_cb";
// Separates the keyvalues ent_create applies before spawning from those it applies after.
constexpr const char* POST_SPAWN_SEPARATOR = "|";
// Longest line written by a tool; matches SV_ClientPrintf's buffer.
constexpr int OUTPUT_LINE_BYTES = 1024;
// Bytes of an "!<index>_<serial>" instance code or a decimal index.
constexpr int INSTANCE_CODE_BYTES = 32;
// Hard bound for sv_enttools_maxfire, whatever the cvar says.
constexpr int MAX_FIRE_TARGETS = 1024;
// Bound for health, gravity and angle values; real values are far smaller.
constexpr float MAX_SCALAR_VALUE = 1000000.0f;
// view angle index of the yaw.
constexpr int YAW_AXIS = 1;
// Gravity is printed by ent_info only when it differs from this, the game's "normal" multiplier.
constexpr float NORMAL_GRAVITY = 1.0f;

struct CommandContext {
    Caller caller = Caller::ServerConsole;
    // Connected player that sent the command; null for the server console. Output goes to it.
    client_t* client = nullptr;
    // Player the tools act from: the sender, or the listen-server host at its own console.
    client_t* playerClient = nullptr;
    edict_t* player = nullptr;
    bool truncated = false;
};

struct ResourceGuard {
    bool active = false;
    bool failed = false;
    char missing[MAX_QPATH * 2] = {};
};

ResourceGuard g_resourceGuard;

class ScopedResourceGuard {
public:
    ScopedResourceGuard() {
        g_resourceGuard.active = true;
        g_resourceGuard.failed = false;
        g_resourceGuard.missing[0] = '\0';
    }

    ~ScopedResourceGuard() {
        g_resourceGuard.active = false;
    }

    ScopedResourceGuard( const ScopedResourceGuard& ) = delete;
    ScopedResourceGuard& operator=( const ScopedResourceGuard& ) = delete;
};

void Print( CommandContext* context, const char* format, ... ) {
    char text[OUTPUT_LINE_BYTES];
    va_list arguments;
    va_start( arguments, format );
    _vsnprintf( text, sizeof( text ), format, arguments );
    va_end( arguments );
    text[sizeof( text ) - 1] = '\0';

    if ( !context->client ) {
        Con_Printf( "%s", text );
        return;
    }
    if ( context->truncated || context->client->fakeclient ) {
        return;
    }
    sizebuf_t* message = &context->client->netchan.message;
    const int freeBytes = message->maxsize - message->cursize;
    if ( !cse::enttools::FitsRemoteOutput( freeBytes, std::strlen( text ) + 2 ) ) {
        context->truncated = true;
        constexpr char TRUNCATION_NOTICE[] = "... output truncated; narrow the filter\n";
        // The svc_print byte plus the notice and its terminator; an overflowing reliable write drops the player.
        constexpr int NOTICE_BYTES = 1 + static_cast<int>( sizeof( TRUNCATION_NOTICE ) );
        if ( freeBytes >= NOTICE_BYTES ) {
            MSG_WriteByte( message, svc_print );
            MSG_WriteString( message, TRUNCATION_NOTICE );
        }
        return;
    }
    MSG_WriteByte( message, svc_print );
    MSG_WriteString( message, text );
}

const char* StringOf( string_t value ) {
    if ( !value ) {
        return "";
    }
    return CseStringAddress( pr_strings, value );
}

int EdictIndex( const edict_t* entity ) {
    return static_cast<int>( entity - sv.edicts );
}

bool IsPlayerIndex( int index ) {
    return index >= 1 && index <= svs.maxclients;
}

// An edict the tools may name: in use and carrying a class. Unused player slots have no class.
edict_t* ListableEdict( int index ) {
    if ( index < 0 || index >= sv.num_edicts ) {
        return nullptr;
    }
    edict_t* entity = &sv.edicts[index];
    if ( entity->free || !entity->v.classname ) {
        return nullptr;
    }
    return entity;
}

client_t* FindLoopbackClient() {
    for ( int index = 0; index < svs.maxclients; ++index ) {
        client_t* client = &svs.clients[index];
        if ( client->active && client->netchan.remote_address.type == NA_LOOPBACK ) {
            return client;
        }
    }
    return nullptr;
}

edict_t* PlayerOf( client_t* client ) {
    if ( !client || !client->active || !client->spawned || !client->edict || client->edict->free ) {
        return nullptr;
    }
    return client->edict;
}

// Common start of every tool: forwards to a remote server when this process only runs a client, works
// out who is asking and applies sv_enttools_enable / sv_enttools_players.
bool BeginCommand( CommandContext* context ) {
    if ( cmd_source == src_command ) {
        if ( !sv.active ) {
            if ( g_bIsDedicatedServer ) {
                Con_Printf( "Entity tools need a running map.\n" );
            } else {
                Cmd_ForwardToServer();
            }
            return false;
        }
        context->caller = Caller::ServerConsole;
        if ( !g_bIsDedicatedServer ) {
            if ( client_t* host = FindLoopbackClient() ) {
                context->caller = Caller::ListenHost;
                context->playerClient = host;
                context->player = PlayerOf( host );
            }
        }
    } else {
        context->client = host_client;
        context->playerClient = host_client;
        context->player = PlayerOf( host_client );
        context->caller = host_client->netchan.remote_address.type == NA_LOOPBACK ? Caller::ListenHost
                                                                                   : Caller::RemoteClient;
    }

    const Access access = cse::enttools::Authorize(
        sv_enttools_enable.value > 0.0f, context->caller, sv_enttools_players.value > 0.0f );
    if ( access == Access::Disabled ) {
        Print( context, "Entity tools are disabled on this server (sv_enttools_enable 0).\n" );
        return false;
    }
    if ( access == Access::Denied ) {
        Print( context, "Entity tools are limited to the server operator (sv_enttools_players 0).\n" );
        return false;
    }
    if ( context->client ) {
        char arguments[OUTPUT_LINE_BYTES];
        Log_CopySingleLine( arguments, sizeof( arguments ), Cmd_Args() ? Cmd_Args() : "" );
        Con_DPrintf( "Entity tools: \"%s\" (#%d) ran: %s %s\n", host_client->name, host_client->userid,
            Cmd_Argv( 0 ), arguments );
        Log_Printf( "\"%s<%d><%s><>\" ran entity tool \"%s %s\"\n", host_client->name, host_client->userid,
            SV_GetIDString( &host_client->network_userid ), Cmd_Argv( 0 ), arguments );
    }
    return true;
}

void ViewForward( const edict_t* player, vec3_t forward ) {
    vec3_t right;
    vec3_t up;
    AngleVectors( player->v.v_angle, forward, right, up );
}

// The entity the caller is looking at. The view trace gives the first candidate; then every entity whose
// box lies within the cone around the view and no farther than the traced surface wins when it is seen
// more directly. Brush models are left to the trace, and attached or pushed entities are skipped.
edict_t* FindCrosshairEntity( edict_t* player ) {
    vec3_t eye;
    VectorAdd( player->v.origin, player->v.view_ofs, eye );
    vec3_t forward;
    ViewForward( player, forward );
    vec3_t end;
    VectorMA( eye, cse::enttools::CROSS_TRACE_DISTANCE, forward, end );
    const trace_t trace = SV_Move( eye, vec3_origin, vec3_origin, end, MOVE_NORMAL, player, FALSE );

    edict_t* best = trace.ent && trace.ent != sv.edicts ? trace.ent : nullptr;
    vec3_t traced;
    VectorSubtract( trace.endpos, eye, traced );
    const float maximumDistance = Length( traced ) + cse::enttools::CROSS_DISTANCE_SLACK;
    float bestScore = cse::enttools::CROSS_MINIMUM_COSINE;
    for ( int index = 1; index < sv.num_edicts; ++index ) {
        edict_t* entity = ListableEdict( index );
        if ( !entity || entity == player || entity->v.solid == cse::enttools::ENTITY_SOLID_BSP
            || entity->v.movetype == cse::enttools::ENTITY_MOVETYPE_PUSHSTEP
            || entity->v.movetype == cse::enttools::ENTITY_MOVETYPE_FOLLOW ) {
            continue;
        }
        vec3_t center;
        VectorAdd( entity->v.absmin, entity->v.absmax, center );
        VectorScale( center, 0.5f, center );
        vec3_t toCenter;
        VectorSubtract( center, eye, toCenter );
        const float distance = Length( toCenter );
        if ( distance > maximumDistance ) {
            continue;
        }
        const float score = cse::enttools::CrossScore( eye, forward, entity->v.absmin, entity->v.absmax );
        if ( score <= bestScore ) {
            continue;
        }
        const trace_t sight = SV_Move( eye, vec3_origin, vec3_origin, center, MOVE_NORMAL, player, FALSE );
        if ( sight.ent != entity
            && sight.fraction * distance + cse::enttools::CROSS_DISTANCE_SLACK < distance ) {
            continue;
        }
        bestScore = score;
        best = entity;
    }
    return best;
}

int MaxFireTargets() {
    const float configured = sv_enttools_maxfire.value;
    if ( !( configured > 0.0f ) ) {
        return 0;
    }
    if ( configured < 1.0f ) {
        return 1;
    }
    return configured > MAX_FIRE_TARGETS ? MAX_FIRE_TARGETS : static_cast<int>( configured );
}

// Resolves an index, instance code or !cross; returns false when the selector is a name pattern.
bool ResolveDirectSelector( CommandContext* context, const Selector& selector, const char* text, edict_t** result ) {
    *result = nullptr;
    switch ( selector.kind ) {
    case SelectorKind::Invalid:
        Print( context, "Bad entity \"%s\". Use an index, !<index>_<serial>, !cross or a name.\n", text );
        return true;
    case SelectorKind::Crosshair:
        if ( !context->player ) {
            Print( context, "!cross needs a player; use an index or name from the server console.\n" );
            return true;
        }
        *result = FindCrosshairEntity( context->player );
        if ( !*result ) {
            Print( context, "No entity under the crosshair.\n" );
        }
        return true;
    case SelectorKind::Index:
    case SelectorKind::Instance: {
        edict_t* entity = ListableEdict( selector.index );
        if ( !entity || ( selector.kind == SelectorKind::Instance && entity->serialnumber != selector.serial ) ) {
            Print( context, "No entity %s.\n", text );
            return true;
        }
        *result = entity;
        return true;
    }
    case SelectorKind::Pattern:
        break;
    }
    return false;
}

// One entity: an index, instance code, !cross or the first entity whose targetname matches.
edict_t* ResolveSingle( CommandContext* context, const char* text ) {
    const Selector selector = cse::enttools::ParseSelector( text );
    edict_t* entity = nullptr;
    if ( ResolveDirectSelector( context, selector, text, &entity ) ) {
        return entity;
    }
    for ( int index = svs.maxclients + 1; index < sv.num_edicts; ++index ) {
        edict_t* candidate = ListableEdict( index );
        if ( candidate && cse::enttools::MatchPattern( selector.pattern, StringOf( candidate->v.targetname ) ) ) {
            return candidate;
        }
    }
    Print( context, "No entity named \"%s\".\n", text );
    return nullptr;
}

// ent_fire targets: one entity for an index, instance code or !cross; otherwise up to "limit" entities
// whose targetname or classname matches, skipping player slots.
int ResolveFireTargets( CommandContext* context, const char* text, edict_t** targets, int limit ) {
    const Selector selector = cse::enttools::ParseSelector( text );
    edict_t* entity = nullptr;
    if ( ResolveDirectSelector( context, selector, text, &entity ) ) {
        if ( !entity || limit < 1 ) {
            return 0;
        }
        targets[0] = entity;
        return 1;
    }
    int count = 0;
    for ( int index = svs.maxclients + 1; index < sv.num_edicts && count < limit; ++index ) {
        edict_t* candidate = ListableEdict( index );
        if ( candidate
            && ( cse::enttools::MatchPattern( selector.pattern, StringOf( candidate->v.targetname ) )
                 || cse::enttools::MatchPattern( selector.pattern, StringOf( candidate->v.classname ) ) ) ) {
            targets[count++] = candidate;
        }
    }
    return count;
}

bool IsFiniteVector( const vec3_t value ) {
    return std::isfinite( value[0] ) && std::isfinite( value[1] ) && std::isfinite( value[2] );
}

model_t* ModelForIndexChecked( int modelIndex ) {
    if ( modelIndex <= 0 || modelIndex >= MAX_MODELS || !sv.model_precache[modelIndex] ) {
        return nullptr;
    }
    return sv.models[modelIndex];
}

int FindPrecachedModel( const char* name ) {
    for ( int index = 1; index < MAX_MODELS && sv.model_precache[index]; ++index ) {
        if ( Q_strcasecmp( sv.model_precache[index], name ) == 0 ) {
            return index;
        }
    }
    return 0;
}

// The game turns a player's view and weapon model names into indexes every frame, and the engine stops
// with a fatal error when a name is not precached. Keyvalues set these names without precaching them.
bool IsPrecachedModelName( string_t name ) {
    const char* text = StringOf( name );
    return !text[0] || FindPrecachedModel( text ) != 0;
}

// Whether the engine can simulate, collide and send these entity variables without a fatal error or a
// client-side out-of-range model.
bool IsStateSafe( const entvars_t& variables, int index ) {
    if ( variables.modelindex < 0 || variables.modelindex >= MAX_MODELS
        || ( variables.modelindex > 0 && !sv.model_precache[variables.modelindex] ) ) {
        return false;
    }
    if ( !IsPrecachedModelName( variables.viewmodel ) || !IsPrecachedModelName( variables.weaponmodel ) ) {
        return false;
    }
    const model_t* model = ModelForIndexChecked( variables.modelindex );
    const bool brushModel = model && model->type == mod_brush;
    // The world is simulated too, so it gets the same movetype check as any other edict.
    if ( !cse::enttools::IsValidMovetype( variables.movetype, IsPlayerIndex( index ) ) ) {
        return false;
    }
    if ( !cse::enttools::IsValidSolid( variables.solid, variables.movetype, brushModel ) ) {
        return false;
    }
    return IsFiniteVector( variables.origin ) && IsFiniteVector( variables.angles )
        && IsFiniteVector( variables.velocity ) && IsFiniteVector( variables.mins ) && IsFiniteVector( variables.maxs )
        && cse::enttools::IsValidHull( variables.mins, variables.maxs );
}

edict_t* LiveEdictOrNull( edict_t* entity ) {
    return entity && !entity->free ? entity : nullptr;
}

// Weapons and other items a player carries point back to the player, and the game keeps them in the
// player's inventory, which a plain removal would leave pointing at freed memory.
bool IsAttachedToPlayer( const entvars_t& variables ) {
    return ( variables.owner && IsPlayerIndex( EdictIndex( variables.owner ) ) )
        || ( variables.aiment && IsPlayerIndex( EdictIndex( variables.aiment ) ) );
}

void Relink( edict_t* entity, qboolean touchTriggers ) {
    if ( entity != sv.edicts && !entity->free ) {
        SV_LinkEdict( entity, touchTriggers );
    }
}

// The spot ent_create and movehere use: ahead of the caller along its view yaw, raised off the floor.
void PlacementInFront( const edict_t* player, vec3_t position ) {
    const float yaw = player->v.v_angle[YAW_AXIS] * static_cast<float>( M_PI / 180.0 );
    VectorCopy( player->v.origin, position );
    position[0] += std::cos( yaw ) * cse::enttools::PLACE_FORWARD_DISTANCE;
    position[1] += std::sin( yaw ) * cse::enttools::PLACE_FORWARD_DISTANCE;
    position[2] += cse::enttools::PLACE_RAISE_DISTANCE;
}

bool AliasExists( const char* name ) {
    for ( cmdalias_t* alias = cmd_alias; alias; alias = alias->next ) {
        if ( Q_strcasecmp( alias->name, name ) == 0 ) {
            return true;
        }
    }
    return false;
}

// Fills the caller's ent_last_* variables from the entity and runs its ent_getvars_cb alias.
void SendLastEntity( CommandContext* context, edict_t* entity ) {
    char instance[INSTANCE_CODE_BYTES];
    std::snprintf( instance, sizeof( instance ), "!%d_%d", EdictIndex( entity ), entity->serialnumber );
    char number[INSTANCE_CODE_BYTES];
    std::snprintf( number, sizeof( number ), "%d", EdictIndex( entity ) );
    char origin[OUTPUT_LINE_BYTES];
    std::snprintf( origin, sizeof( origin ), "%f %f %f", entity->v.origin[0], entity->v.origin[1],
        entity->v.origin[2] );
    char name[cse::enttools::MAX_ARGUMENT_BYTES];
    cse::enttools::SanitizeForCommandLine( StringOf( entity->v.targetname ), name, sizeof( name ) );
    char classname[cse::enttools::MAX_ARGUMENT_BYTES];
    cse::enttools::SanitizeForCommandLine( StringOf( entity->v.classname ), classname, sizeof( classname ) );

    if ( !context->client ) {
        Cvar_DirectSet( &ent_last_name, name );
        Cvar_DirectSet( &ent_last_num, number );
        Cvar_DirectSet( &ent_last_inst, instance );
        Cvar_DirectSet( &ent_last_origin, origin );
        Cvar_DirectSet( &ent_last_class, classname );
        if ( AliasExists( LAST_CALLBACK_ALIAS ) ) {
            Cbuf_InsertText( "ent_getvars_cb\n" );
        }
        return;
    }

    // A connected player keeps these variables in its own console; send them as commands.
    char text[OUTPUT_LINE_BYTES * 2];
    std::snprintf( text, sizeof( text ),
        "ent_last_name \"%s\"\nent_last_num %s\nent_last_inst %s\nent_last_origin \"%s\"\n"
        "ent_last_class \"%s\"\n%s\n",
        name, number, instance, origin, classname, LAST_CALLBACK_ALIAS );
    sizebuf_t* message = &context->client->netchan.message;
    if ( !context->client->fakeclient
        && cse::enttools::FitsRemoteOutput( message->maxsize - message->cursize, std::strlen( text ) + 2 ) ) {
        MSG_WriteByte( message, svc_stufftext );
        MSG_WriteString( message, text );
    }
}

void EntList_f() {
    CommandContext context;
    if ( !BeginCommand( &context ) ) {
        return;
    }
    const char* filter = Cmd_Argc() > 1 ? Cmd_Argv( 1 ) : nullptr;
    for ( int index = 0; index < sv.num_edicts && !context.truncated; ++index ) {
        edict_t* entity = ListableEdict( index );
        if ( !entity ) {
            continue;
        }
        const entvars_t& v = entity->v;
        if ( filter && !cse::enttools::MatchPattern( filter, StringOf( v.classname ) )
            && !cse::enttools::MatchPattern( filter, StringOf( v.targetname ) ) ) {
            continue;
        }
        vec3_t center;
        VectorAdd( v.absmin, v.absmax, center );
        VectorScale( center, 0.5f, center );
        char line[OUTPUT_LINE_BYTES];
        int length = std::snprintf( line, sizeof( line ), "%5d origin: %.0f %.0f %.0f borigin: %.0f %.0f %.0f",
            index, v.origin[0], v.origin[1], v.origin[2], center[0], center[1], center[2] );
        const struct {
            const char* label;
            string_t value;
        } fields[] = { { "class:", v.classname }, { "global:", v.globalname }, { "name:", v.targetname },
            { "target:", v.target }, { "model:", v.model } };
        for ( const auto& field : fields ) {
            if ( field.value && length > 0 && length < static_cast<int>( sizeof( line ) ) ) {
                length += std::snprintf( line + length, sizeof( line ) - length, ", %s %s", field.label,
                    StringOf( field.value ) );
            }
        }
        Print( &context, "%s\n", line );
    }
}

void EntInfo_f() {
    CommandContext context;
    if ( !BeginCommand( &context ) ) {
        return;
    }
    if ( Cmd_Argc() != 2 ) {
        Print( &context, "Use ent_info <index|name|inst>\n" );
        return;
    }
    edict_t* entity = ResolveSingle( &context, Cmd_Argv( 1 ) );
    if ( !entity ) {
        return;
    }
    const entvars_t& v = entity->v;
    vec3_t center;
    VectorAdd( v.absmin, v.absmax, center );
    VectorScale( center, 0.5f, center );
    Print( &context, "origin: %.0f %.0f %.0f\n", v.origin[0], v.origin[1], v.origin[2] );
    Print( &context, "angles: %.0f %.0f %.0f\n", v.angles[0], v.angles[1], v.angles[2] );
    Print( &context, "borigin: %.0f %.0f %.0f\n", center[0], center[1], center[2] );
    const struct {
        const char* label;
        string_t value;
    } fields[] = { { "class", v.classname }, { "global", v.globalname }, { "name", v.targetname },
        { "target", v.target }, { "model", v.model } };
    for ( const auto& field : fields ) {
        if ( field.value ) {
            Print( &context, "%s: %s\n", field.label, StringOf( field.value ) );
        }
    }
    Print( &context, "health: %.0f\n", v.health );
    if ( v.gravity != NORMAL_GRAVITY ) {
        Print( &context, "gravity: %.2f\n", v.gravity );
    }
    Print( &context, "movetype: %d\n", v.movetype );
    Print( &context, "rendermode: %d\n", v.rendermode );
    Print( &context, "renderfx: %d\n", v.renderfx );
    Print( &context, "renderamt: %f\n", v.renderamt );
    Print( &context, "rendercolor: %f %f %f\n", v.rendercolor[0], v.rendercolor[1], v.rendercolor[2] );
    Print( &context, "maxspeed: %f\n", v.maxspeed );
    if ( v.solid ) {
        Print( &context, "solid: %d\n", v.solid );
    }
    Print( &context, "flags: 0x%x\n", static_cast<unsigned>( v.flags ) );
    Print( &context, "spawnflags: 0x%x\n", static_cast<unsigned>( v.spawnflags ) );
}

void EntGetvars_f() {
    CommandContext context;
    if ( !BeginCommand( &context ) ) {
        return;
    }
    if ( Cmd_Argc() != 2 ) {
        Print( &context, "Use ent_getvars <index|name|inst>\n" );
        return;
    }
    if ( edict_t* entity = ResolveSingle( &context, Cmd_Argv( 1 ) ) ) {
        SendLastEntity( &context, entity );
    }
}

struct FireValues {
    float number = 0.0f;
    float secondNumber = 0.0f;
    int integer = 0;
    int count = 0;
    vec3_t vector = {};
    const char* text = nullptr;
    const char* key = nullptr;
    // The other entity of touch, use and become*: given by selector, or else the caller's player.
    edict_t* other = nullptr;
};

bool ParseVectorValues( int firstValue, int count, float limit, vec3_t output ) {
    const char* parts[cse::enttools::VECTOR_COMPONENTS] = {};
    for ( int index = 0; index < count && index < cse::enttools::VECTOR_COMPONENTS; ++index ) {
        parts[index] = Cmd_Argv( firstValue + index );
    }
    return cse::enttools::ParseVector( parts, count, limit, output );
}

// Parses the action's values once, before any entity is touched.
bool ParseFireValues( CommandContext* context, const FireActionInfo& action, int firstValue, FireValues* values ) {
    const int count = Cmd_Argc() - firstValue;
    values->count = count;
    if ( count < action.minimumValues || count > action.maximumValues ) {
        Print( context, "Usage: ent_fire <target> %s %s\n", action.name, action.usage );
        return false;
    }
    const char* first = count > 0 ? Cmd_Argv( firstValue ) : nullptr;
    bool valid = true;
    switch ( action.action ) {
    case FireAction::Health:
    case FireAction::Gravity:
        valid = cse::enttools::ParseNumber( first, MAX_SCALAR_VALUE, &values->number );
        break;
    case FireAction::Renderamt:
        valid = cse::enttools::ParseNumber( first, cse::enttools::MAX_RENDER_CHANNEL, &values->number )
             && values->number >= 0.0f;
        break;
    case FireAction::Movetype:
        valid = cse::enttools::ParseInteger(
            first, cse::enttools::ENTITY_MOVETYPE_NONE, cse::enttools::ENTITY_MOVETYPE_PUSHSTEP, &values->integer );
        break;
    case FireAction::Solid:
        valid = cse::enttools::ParseInteger(
            first, cse::enttools::ENTITY_SOLID_NOT, cse::enttools::ENTITY_SOLID_BSP, &values->integer );
        break;
    case FireAction::Rendermode:
        valid = cse::enttools::ParseInteger( first, 0, cse::enttools::MAX_RENDER_MODE, &values->integer );
        break;
    case FireAction::Renderfx:
        valid = cse::enttools::ParseInteger( first, 0, cse::enttools::MAX_RENDER_FX, &values->integer );
        break;
    case FireAction::Rendercolor:
        valid = ParseVectorValues( firstValue, count, cse::enttools::MAX_RENDER_CHANNEL, values->vector )
             && values->vector[0] >= 0.0f && values->vector[1] >= 0.0f && values->vector[2] >= 0.0f;
        break;
    case FireAction::Hullmin:
    case FireAction::Hullmax:
        valid = ParseVectorValues( firstValue, count, cse::enttools::MAX_COORDINATE, values->vector );
        break;
    case FireAction::Angles:
        // Missing components are zero.
        for ( int axis = 0; axis < count && valid; ++axis ) {
            valid = cse::enttools::ParseNumber(
                Cmd_Argv( firstValue + axis ), MAX_SCALAR_VALUE, &values->vector[axis] );
        }
        break;
    case FireAction::Rename:
    case FireAction::Settarget:
    case FireAction::Setmodel:
        values->text = first ? first : "";
        valid = std::strlen( values->text ) < cse::enttools::MAX_ARGUMENT_BYTES;
        break;
    case FireAction::Set:
        values->key = first;
        values->text = Cmd_Argv( firstValue + 1 );
        valid = values->key[0] && std::strlen( values->key ) < cse::enttools::MAX_ARGUMENT_BYTES
             && std::strlen( values->text ) < cse::enttools::MAX_ARGUMENT_BYTES;
        break;
    case FireAction::Moveup:
        values->number = cse::enttools::DEFAULT_MOVEUP_DISTANCE;
        if ( count > 0 ) {
            valid = cse::enttools::ParseNumber( first, cse::enttools::MAX_COORDINATE, &values->number );
        }
        if ( valid && count > 1 ) {
            valid = cse::enttools::ParseNumber(
                Cmd_Argv( firstValue + 1 ), cse::enttools::MAX_COORDINATE, &values->secondNumber );
            if ( valid && !context->player ) {
                Print( context, "Moving forward follows a player's view; run it as a player in the game.\n" );
                return false;
            }
        }
        break;
    case FireAction::Setflag:
    case FireAction::Clearflag:
        valid = cse::enttools::ParseFlagBit( first, &values->integer );
        if ( valid && cse::enttools::IsEngineOwnedFlagBit( values->integer ) ) {
            Print( context, "Flag bit %d is managed by the engine; use \"kill\" to remove an entity.\n",
                values->integer );
            return false;
        }
        break;
    case FireAction::Setspawnflag:
    case FireAction::Clearspawnflag:
        valid = cse::enttools::ParseFlagBit( first, &values->integer );
        break;
    default:
        break;
    }
    if ( !valid ) {
        Print( context, "Bad value for %s. Usage: ent_fire <target> %s %s\n", action.name, action.name, action.usage );
        return false;
    }
    if ( action.action == FireAction::Setmodel ) {
        values->integer = FindPrecachedModel( values->text );
        if ( !values->integer ) {
            Print( context, "Model \"%s\" is not precached on this map.\n", values->text );
            return false;
        }
    }
    if ( action.requirement == Requirement::OtherOrCallerPlayer ) {
        values->other = count > 0 ? ResolveSingle( context, first ) : context->player;
        if ( !values->other && count == 0 ) {
            Print( context, "\"%s\" without an entity acts with your player; name one from the server console.\n",
                action.name );
            return false;
        }
        // become* with an unknown entity clears the link; touch and use need a game object.
        const bool link = action.action == FireAction::Becomeowner || action.action == FireAction::Becomeenemy
                       || action.action == FireAction::Becomeaiment;
        if ( !link && ( !values->other || !values->other->pvPrivateData ) ) {
            return false;
        }
    }
    return true;
}

void ReportGuardFailure( CommandContext* context ) {
    if ( g_resourceGuard.failed ) {
        Print( context, "The game asked for %s, which this map has not precached.\n", g_resourceGuard.missing );
    }
}

void PrintFireHelp( CommandContext* context ) {
    std::size_t count = 0;
    const FireActionInfo* actions = cse::enttools::FireActions( &count );
    Print( context, "Available commands:\n" );
    for ( std::size_t index = 0; index < count; ++index ) {
        Print( context, "    %s %s\n", actions[index].name, actions[index].usage );
    }
}

// Applies one action to one entity.
void ApplyFireAction( CommandContext* context, edict_t* entity, const FireActionInfo& action,
    const FireValues& values ) {
    const int index = EdictIndex( entity );
    const entvars_t before = entity->v;
    entvars_t& v = entity->v;
    qboolean touchTriggers = FALSE;
    bool keyvalueHandled = false;
    switch ( action.action ) {
    case FireAction::Health:
        v.health = values.number;
        break;
    case FireAction::Gravity:
        v.gravity = values.number;
        break;
    case FireAction::Movetype:
        v.movetype = values.integer;
        break;
    case FireAction::Solid:
        v.solid = values.integer;
        break;
    case FireAction::Rendermode:
        v.rendermode = values.integer;
        break;
    case FireAction::Rendercolor:
        VectorCopy( values.vector, v.rendercolor );
        break;
    case FireAction::Renderfx:
        v.renderfx = values.integer;
        break;
    case FireAction::Renderamt:
        v.renderamt = values.number;
        break;
    case FireAction::Hullmin:
    case FireAction::Hullmax: {
        vec3_t mins;
        vec3_t maxs;
        VectorCopy( action.action == FireAction::Hullmin ? values.vector : v.mins, mins );
        VectorCopy( action.action == FireAction::Hullmax ? values.vector : v.maxs, maxs );
        if ( !cse::enttools::IsValidHull( mins, maxs ) ) {
            Print( context, "#%d: hullmin must not exceed hullmax on any axis.\n", index );
            return;
        }
        PF_setsize_I( entity, mins, maxs );
        break;
    }
    case FireAction::Angles:
        VectorCopy( values.vector, v.angles );
        break;
    case FireAction::Rename:
        v.targetname = values.text[0] ? AllocEngineString( values.text ) : 0;
        break;
    case FireAction::Settarget:
        v.target = values.text[0] ? AllocEngineString( values.text ) : 0;
        break;
    case FireAction::Setmodel: {
        const model_t* model = ModelForIndexChecked( values.integer );
        if ( v.solid == cse::enttools::ENTITY_SOLID_BSP && ( !model || model->type != mod_brush ) ) {
            Print( context, "#%d is solid BSP and needs a brush model (*number).\n", index );
            return;
        }
        PF_setmodel_I( entity, CseStringAddress( pr_strings, AllocEngineString( sv.model_precache[values.integer] ) ) );
        break;
    }
    case FireAction::Set: {
        if ( !entity->pvPrivateData ) {
            Print( context, "#%d has no game object to receive keyvalues.\n", index );
            return;
        }
        char key[cse::enttools::MAX_ARGUMENT_BYTES];
        char value[cse::enttools::MAX_ARGUMENT_BYTES];
        Q_strncpy( key, values.key, sizeof( key ) - 1 );
        key[sizeof( key ) - 1] = '\0';
        Q_strncpy( value, values.text, sizeof( value ) - 1 );
        value[sizeof( value ) - 1] = '\0';
        KeyValueData data = { const_cast<char*>( StringOf( v.classname ) ), key, value, 0 };
        ScopedResourceGuard guard;
        gEntityInterface.pfnKeyValue( entity, &data );
        ReportGuardFailure( context );
        keyvalueHandled = data.fHandled != 0;
        break;
    }
    case FireAction::Touch:
    case FireAction::Use: {
        // An action on an earlier target may have removed the other entity.
        if ( !entity->pvPrivateData || values.other == entity || values.other->free || !values.other->pvPrivateData ) {
            return;
        }
        ScopedResourceGuard guard;
        if ( action.action == FireAction::Touch ) {
            gEntityInterface.pfnTouch( entity, values.other );
        } else {
            gEntityInterface.pfnUse( entity, values.other );
        }
        ReportGuardFailure( context );
        return;
    }
    case FireAction::Movehere: {
        vec3_t position;
        PlacementInFront( context->player, position );
        PF_setorigin_I( entity, position );
        touchTriggers = TRUE;
        break;
    }
    case FireAction::Drop2floor: {
        const int result = PF_droptofloor_I( entity );
        if ( result <= 0 ) {
            Print( context, "#%d: %s\n", index, result < 0 ? "stuck in solid" : "no floor within 256 units" );
        }
        return;
    }
    case FireAction::Moveup: {
        vec3_t position;
        VectorCopy( v.origin, position );
        position[2] += values.number;
        if ( values.count > 1 ) {
            const float yaw = context->player->v.v_angle[YAW_AXIS] * static_cast<float>( M_PI / 180.0 );
            position[0] += std::cos( yaw ) * values.secondNumber;
            position[1] += std::sin( yaw ) * values.secondNumber;
        }
        PF_setorigin_I( entity, position );
        break;
    }
    case FireAction::Becomeowner:
        v.owner = LiveEdictOrNull( values.other );
        break;
    case FireAction::Becomeenemy:
        v.enemy = LiveEdictOrNull( values.other );
        break;
    case FireAction::Becomeaiment:
        v.aiment = LiveEdictOrNull( values.other );
        break;
    case FireAction::Setflag:
        v.flags |= static_cast<int>( 1u << values.integer );
        Print( context, "flags set to 0x%x\n", static_cast<unsigned>( v.flags ) );
        break;
    case FireAction::Clearflag:
        v.flags &= ~static_cast<int>( 1u << values.integer );
        Print( context, "flags set to 0x%x\n", static_cast<unsigned>( v.flags ) );
        break;
    case FireAction::Setspawnflag:
        v.spawnflags |= static_cast<int>( 1u << values.integer );
        Print( context, "spawnflags set to 0x%x\n", static_cast<unsigned>( v.spawnflags ) );
        break;
    case FireAction::Clearspawnflag:
        v.spawnflags &= ~static_cast<int>( 1u << values.integer );
        Print( context, "spawnflags set to 0x%x\n", static_cast<unsigned>( v.spawnflags ) );
        break;
    case FireAction::Kill:
        if ( index == 0 || IsPlayerIndex( index ) ) {
            Print( context, "#%d is the world or a player slot and cannot be removed.\n", index );
            return;
        }
        if ( IsAttachedToPlayer( v ) ) {
            Print( context, "#%d belongs to a player; the game must remove it.\n", index );
            return;
        }
        // The game library's own deferred removal: the engine frees the edict after its next think.
        v.flags |= cse::enttools::FLAG_KILLME;
        v.targetname = 0;
        return;
    case FireAction::Help:
        return;
    }

    if ( !entity->free
        && ( cse::enttools::ChangesEngineOwnedFlags( before.flags, v.flags )
             || ( IsStateSafe( before, index ) && !IsStateSafe( v, index ) ) ) ) {
        v = before;
        Relink( entity, FALSE );
        Print( context, "#%d: refused; the result would be an invalid movetype, solid, model, size or engine flag.\n",
            index );
        return;
    }
    Relink( entity, touchTriggers );
    if ( keyvalueHandled ) {
        Print( context, "value set successfully!\n" );
    }
}

void EntFire_f() {
    CommandContext context;
    if ( !BeginCommand( &context ) ) {
        return;
    }
    if ( Cmd_Argc() < 3 ) {
        Print( &context, "Use ent_fire <index|name|inst> <command> [<values>]\n"
                         "Use ent_fire 0 help to get command list\n" );
        return;
    }
    const FireActionInfo* action = cse::enttools::FindFireAction( Cmd_Argv( 2 ) );
    if ( !action ) {
        Print( &context, "Unknown command %s\nUse ent_fire 0 help to list commands.\n", Cmd_Argv( 2 ) );
        return;
    }
    if ( action->action == FireAction::Help ) {
        PrintFireHelp( &context );
        return;
    }
    if ( cse::enttools::IsOperatorOnly( action->action ) && context.caller == Caller::RemoteClient ) {
        Print( &context, "\"%s\" is limited to the server operator.\n", action->name );
        return;
    }
    if ( action->requirement == Requirement::CallerPlayer && !context.player ) {
        Print( &context, "\"%s\" acts from a player's position; run it as a player in the game.\n", action->name );
        return;
    }
    constexpr int FIRST_VALUE_ARGUMENT = 3;
    FireValues values;
    if ( !ParseFireValues( &context, *action, FIRST_VALUE_ARGUMENT, &values ) ) {
        return;
    }

    edict_t* targets[MAX_FIRE_TARGETS];
    const int count = ResolveFireTargets( &context, Cmd_Argv( 1 ), targets, MaxFireTargets() );
    for ( int index = 0; index < count; ++index ) {
        // An earlier action (use, kill) may have freed a later target.
        if ( targets[index]->free ) {
            continue;
        }
        Print( &context, "entity %d\n", EdictIndex( targets[index] ) );
        ApplyFireAction( &context, targets[index], *action, values );
    }
}

// Free edicts ED_Alloc would hand out now, plus never-used slots.
int UsedEdictsForCreate() {
    constexpr double REUSE_DELAY = 0.5;
    constexpr float INITIAL_REUSE_WINDOW = 2.0f;
    int available = sv.max_edicts - sv.num_edicts;
    for ( int index = svs.maxclients + 1; index < sv.num_edicts; ++index ) {
        const edict_t* entity = &sv.edicts[index];
        if ( entity->free
            && ( entity->freetime < INITIAL_REUSE_WINDOW || sv.time - entity->freetime > REUSE_DELAY ) ) {
            ++available;
        }
    }
    return sv.max_edicts - available;
}

// Passes keyvalue pairs from [first, end) to the game, converting "angle" like map loading does.
void ApplyKeyvalues( CommandContext* context, edict_t* entity, int first, int end ) {
    for ( int argument = first; argument + 1 < end && !entity->free; argument += 2 ) {
        char key[cse::enttools::MAX_ARGUMENT_BYTES];
        char value[cse::enttools::MAX_ARGUMENT_BYTES];
        Q_strncpy( key, Cmd_Argv( argument ), sizeof( key ) - 1 );
        key[sizeof( key ) - 1] = '\0';
        Q_strncpy( value, Cmd_Argv( argument + 1 ), sizeof( value ) - 1 );
        value[sizeof( value ) - 1] = '\0';
        if ( Q_strcasecmp( key, "classname" ) == 0 ) {
            continue;
        }
        if ( Q_strcmp( key, "angle" ) == 0 ) {
            // A yaw, or -1/-2 for straight up/down.
            constexpr int MAP_ANGLE_STRAIGHT_UP = -1;
            const float angle = Q_atof( value );
            if ( angle >= 0.0f ) {
                std::snprintf( value, sizeof( value ), "%f %f %f", entity->v.angles[0], angle, entity->v.angles[2] );
            } else {
                std::snprintf( value, sizeof( value ), "%s",
                    static_cast<int>( angle ) == MAP_ANGLE_STRAIGHT_UP ? "-90 0 0" : "90 0 0" );
            }
            Q_strcpy( key, "angles" );
        }
        KeyValueData data = { const_cast<char*>( StringOf( entity->v.classname ) ), key, value, 0 };
        gEntityInterface.pfnKeyValue( entity, &data );
        if ( data.fHandled ) {
            Print( context, "value \"%s\" set to \"%s\"!\n", data.szKeyName, data.szValue );
        }
    }
}

void EntCreate_f() {
    CommandContext context;
    if ( !BeginCommand( &context ) ) {
        return;
    }
    if ( Cmd_Argc() < 2 ) {
        Print( &context, "Use ent_create <classname> <key1> <value1> <key2> <value2> ...\n" );
        return;
    }
    const char* classname = Cmd_Argv( 1 );
    switch ( cse::enttools::CheckCreatableClassname( classname ) ) {
    case cse::enttools::ClassnameCheck::Allowed:
        break;
    case cse::enttools::ClassnameCheck::Reserved:
        Print( &context, "\"%s\" exists only in its engine slot and cannot be created.\n", classname );
        return;
    default:
        Print( &context, "\"%s\" is not an entity class name (lowercase letters, digits, underscores).\n", classname );
        return;
    }
    const ENTITYINIT initialize = GetGameLibraryEntityInit( classname );
    if ( !initialize ) {
        Print( &context, "Invalid entity! The game has no class \"%s\".\n", classname );
        return;
    }

    // Keyvalues before "|" are applied before spawning, those after it once the entity has spawned.
    constexpr int FIRST_KEY_ARGUMENT = 2;
    int separator = Cmd_Argc();
    bool hasOrigin = false;
    for ( int argument = FIRST_KEY_ARGUMENT; argument < Cmd_Argc(); ++argument ) {
        const char* text = Cmd_Argv( argument );
        if ( separator == Cmd_Argc() && Q_strcmp( text, POST_SPAWN_SEPARATOR ) == 0 ) {
            separator = argument;
            continue;
        }
        if ( std::strlen( text ) >= cse::enttools::MAX_ARGUMENT_BYTES ) {
            Print( &context, "Keys and values must be shorter than %d characters.\n",
                static_cast<int>( cse::enttools::MAX_ARGUMENT_BYTES ) );
            return;
        }
        if ( ( argument - FIRST_KEY_ARGUMENT ) % 2 == 0 && Q_strcasecmp( text, "origin" ) == 0 ) {
            hasOrigin = true;
        }
    }
    if ( !hasOrigin && !context.player ) {
        Print( &context, "From the server console give a position: ent_create %s origin \"x y z\"\n", classname );
        return;
    }
    if ( !cse::enttools::HasEdictHeadroom( UsedEdictsForCreate(), sv.max_edicts ) ) {
        Print( &context, "Too few free entity slots left (%d in use of %d).\n", sv.num_edicts, sv.max_edicts );
        return;
    }

    edict_t* entity = ED_Alloc();
    entity->v.classname = AllocEngineString( classname );
    initialize( &entity->v );
    if ( !entity->pvPrivateData ) {
        ED_Free( entity );
        Print( &context, "Invalid entity! \"%s\" did not create a game object.\n", classname );
        return;
    }
    if ( context.player ) {
        PlacementInFront( context.player, entity->v.origin );
    }
    SV_LinkEdict( entity, FALSE );

    ScopedResourceGuard guard;
    ApplyKeyvalues( &context, entity, FIRST_KEY_ARGUMENT, separator );

    const bool defaultName = !entity->v.targetname;
    if ( defaultName ) {
        char name[cse::enttools::MAX_ARGUMENT_BYTES];
        cse::enttools::DefaultTargetname( context.playerClient ? context.playerClient->name : "console",
            context.playerClient ? context.playerClient->userid : 0, EdictIndex( entity ), name, sizeof( name ) );
        entity->v.targetname = AllocEngineString( name );
    }

    // Spawn, settle and run one think, as the next frames would, then settle again.
    bool failed = entity->free || gEntityInterface.pfnSpawn( entity ) < 0 || entity->free
               || ( entity->v.flags & cse::enttools::FLAG_KILLME );
    if ( !failed && !g_resourceGuard.failed ) {
        PF_droptofloor_I( entity );
        gGlobalVariables.time = static_cast<float>( sv.time );
        gEntityInterface.pfnThink( entity );
        failed = entity->free || ( entity->v.flags & cse::enttools::FLAG_KILLME );
        if ( !failed ) {
            PF_droptofloor_I( entity );
        }
    }
    if ( failed || g_resourceGuard.failed || !IsStateSafe( entity->v, EdictIndex( entity ) )
        || cse::enttools::ChangesEngineOwnedFlags( 0, entity->v.flags ) ) {
        if ( !entity->free ) {
            ED_Free( entity );
        }
        if ( g_resourceGuard.failed ) {
            ReportGuardFailure( &context );
        } else if ( failed ) {
            Print( &context, "Invalid entity! \"%s\" refused to spawn here.\n", classname );
        } else {
            Print( &context,
                "\"%s\" spawned with an invalid movetype, solid, model, size or engine flag and was removed.\n",
                classname );
        }
        return;
    }

    Print( &context, "Created %d: %s, targetname %s\n", EdictIndex( entity ), classname,
        StringOf( entity->v.targetname ) );
    if ( defaultName ) {
        SendLastEntity( &context, entity );
    }
    if ( separator < Cmd_Argc() ) {
        const entvars_t spawned = entity->v;
        ApplyKeyvalues( &context, entity, separator + 1, Cmd_Argc() );
        ReportGuardFailure( &context );
        const int index = EdictIndex( entity );
        if ( !entity->free
            && ( cse::enttools::ChangesEngineOwnedFlags( spawned.flags, entity->v.flags )
                 || !IsStateSafe( entity->v, index ) ) ) {
            entity->v = spawned;
            Print( &context, "#%d: keyvalues after \"|\" refused; they would leave an invalid movetype, solid, "
                             "model, size or engine flag.\n", index );
        }
        // Keyvalues write origin and bounds directly; relink so collision and visibility follow them.
        Relink( entity, FALSE );
    }
}

bool IsEntToolsCommand( const char* name ) {
    return Q_strcasecmp( name, "ent_list" ) == 0 || Q_strcasecmp( name, "ent_info" ) == 0
        || Q_strcasecmp( name, "ent_getvars" ) == 0 || Q_strcasecmp( name, "ent_fire" ) == 0
        || Q_strcasecmp( name, "ent_create" ) == 0;
}

}

void SV_EntTools_Init() {
    Cvar_RegisterVariable( &sv_enttools_enable );
    Cvar_RegisterVariable( &sv_enttools_maxfire );
    Cvar_RegisterVariable( &sv_enttools_players );
    Cvar_RegisterVariable( &ent_last_name );
    Cvar_RegisterVariable( &ent_last_num );
    Cvar_RegisterVariable( &ent_last_inst );
    Cvar_RegisterVariable( &ent_last_origin );
    Cvar_RegisterVariable( &ent_last_class );
    Cmd_AddCommand( const_cast<char*>( "ent_list" ), EntList_f );
    Cmd_AddCommand( const_cast<char*>( "ent_info" ), EntInfo_f );
    Cmd_AddCommand( const_cast<char*>( "ent_getvars" ), EntGetvars_f );
    Cmd_AddCommand( const_cast<char*>( "ent_fire" ), EntFire_f );
    Cmd_AddCommand( const_cast<char*>( "ent_create" ), EntCreate_f );
}

bool SV_EntTools_HandleClientCommand( const char* text ) {
    // Like a stock server, anything else (and everything while disabled or before the player has spawned)
    // goes on to the game library.
    if ( !( sv_enttools_enable.value > 0.0f ) || !sv.active || !host_client->spawned ) {
        return false;
    }
    COM_Parse( text );
    if ( !IsEntToolsCommand( com_token ) ) {
        return false;
    }
    Cmd_ExecuteString( text, src_client );
    return true;
}

bool SV_EntTools_RefuseLateResource( const char* kind, const char* name ) {
    if ( !g_resourceGuard.active ) {
        return false;
    }
    if ( !g_resourceGuard.failed ) {
        g_resourceGuard.failed = true;
        std::snprintf( g_resourceGuard.missing, sizeof( g_resourceGuard.missing ), "%s \"%s\"", kind,
            name ? name : "" );
    }
    return true;
}
