#pragma once

// Engine-free rules for the server entity tools (ent_list, ent_info, ent_getvars, ent_fire, ent_create).
// The engine glue in sv_enttools.cpp resolves edicts and calls the game library; everything here only
// parses text and decides, so the native fixtures can exercise it without a running server.

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cse::enttools {

// Longest selector, classname, key or value accepted from a command line. Map keyvalues use the
// same 256-byte key buffer in ED_ParseEdict; longer values are refused instead of truncated.
constexpr std::size_t MAX_ARGUMENT_BYTES = 256;
// Class names are looked up as exported factory symbols of the game library.
constexpr std::size_t MAX_CLASSNAME_BYTES = 64;
// Highest flag bit addressable by setflag/clearflag/setspawnflag/clearspawnflag (32-bit int fields).
constexpr int MAX_FLAG_BIT = 31;
// Coordinates and sizes beyond this magnitude are refused; the engine's world spans +/-4096 units and
// entity deltas cannot encode much more, so anything larger is a typo or an attempt to break clients.
constexpr float MAX_COORDINATE = 16384.0f;
// Color and alpha channels are bytes on the wire.
constexpr float MAX_RENDER_CHANNEL = 255.0f;
// Default distance moved by "ent_fire <id> moveup" without a value.
constexpr float DEFAULT_MOVEUP_DISTANCE = 25.0f;
// ent_create without an origin and "ent_fire <id> movehere" place the entity this far ahead of the caller
// along its view yaw, and this far above its origin.
constexpr float PLACE_FORWARD_DISTANCE = 100.0f;
constexpr float PLACE_RAISE_DISTANCE = 25.0f;
// !cross: the view trace reaches this far, a candidate may lie up to the slack beyond the traced surface,
// and it must be within the cone whose cosine is given (about 20 degrees off the view direction).
constexpr float CROSS_TRACE_DISTANCE = 1000.0f;
constexpr float CROSS_DISTANCE_SLACK = 30.0f;
constexpr float CROSS_MINIMUM_COSINE = 0.94f;
// Free edict slots kept in reserve after ent_create so the game library can still allocate the
// children, gibs and temporary entities its spawn code creates. ED_Alloc ends the process when full.
constexpr int EDICT_CREATE_RESERVE = 64;
// Bytes kept free in a remote caller's reliable channel; output stops here rather than overflowing
// the channel, which would drop the client.
constexpr int REMOTE_OUTPUT_RESERVE = 512;
// Engine-owned bits of entvars_t::flags that ent_fire must not toggle: they decide whether an edict is a
// client, bot or proxy and when the engine frees it. Values match common/const.h.
constexpr int FLAG_CLIENT = 1 << 3;
constexpr int FLAG_FAKECLIENT = 1 << 13;
constexpr int FLAG_PROXY = 1 << 20;
constexpr int FLAG_KILLME = 1 << 30;
constexpr int ENGINE_OWNED_FLAGS = FLAG_CLIENT | FLAG_FAKECLIENT | FLAG_PROXY | FLAG_KILLME;

// common/const.h movement and collision types.
constexpr int ENTITY_MOVETYPE_NONE = 0;
constexpr int ENTITY_MOVETYPE_WALK = 3;
constexpr int ENTITY_MOVETYPE_STEP = 4;
constexpr int ENTITY_MOVETYPE_FLY = 5;
constexpr int ENTITY_MOVETYPE_TOSS = 6;
constexpr int ENTITY_MOVETYPE_PUSH = 7;
constexpr int ENTITY_MOVETYPE_NOCLIP = 8;
constexpr int ENTITY_MOVETYPE_FLYMISSILE = 9;
constexpr int ENTITY_MOVETYPE_BOUNCE = 10;
constexpr int ENTITY_MOVETYPE_BOUNCEMISSILE = 11;
constexpr int ENTITY_MOVETYPE_FOLLOW = 12;
constexpr int ENTITY_MOVETYPE_PUSHSTEP = 13;
constexpr int ENTITY_SOLID_NOT = 0;
constexpr int ENTITY_SOLID_BSP = 4;
// Highest kRender* mode (kRenderTransAdd) and kRenderFx* effect (kRenderFxClampMinScale) stock clients draw.
constexpr int MAX_RENDER_MODE = 5;
constexpr int MAX_RENDER_FX = 20;

enum class SelectorKind {
    Invalid,
    Crosshair,
    Index,
    Instance,
    Pattern,
};

struct Selector {
    SelectorKind kind = SelectorKind::Invalid;
    int index = -1;
    int serial = -1;
    const char *pattern = nullptr;
};

inline bool EqualsIgnoreCase(const char *left, const char *right) {
    if (!left || !right) {
        return false;
    }
    while (*left && *right) {
        if (std::tolower(static_cast<unsigned char>(*left)) != std::tolower(static_cast<unsigned char>(*right))) {
            return false;
        }
        ++left;
        ++right;
    }
    return *left == *right;
}

// Parses an unsigned decimal of at most nine digits, which cannot overflow int.
inline bool ParseIndex(const char *begin, const char *end, int *value) {
    constexpr std::ptrdiff_t MAX_INDEX_DIGITS = 9;
    constexpr int DECIMAL_BASE = 10;
    const std::ptrdiff_t length = end - begin;
    if (length <= 0 || length > MAX_INDEX_DIGITS) {
        return false;
    }
    int result = 0;
    for (const char *cursor = begin; cursor != end; ++cursor) {
        if (!std::isdigit(static_cast<unsigned char>(*cursor))) {
            return false;
        }
        result = result * DECIMAL_BASE + (*cursor - '0');
    }
    *value = result;
    return true;
}

// "!cross" is the entity under the caller's crosshair, "!<index>_<serial>" an instance code (as stored in
// ent_last_inst), a plain number an edict index and anything else a targetname/classname pattern.
inline Selector ParseSelector(const char *text) {
    Selector selector;
    if (!text || !text[0] || std::strlen(text) >= MAX_ARGUMENT_BYTES) {
        return selector;
    }
    if (text[0] == '!') {
        if (EqualsIgnoreCase(text, "!cross")) {
            selector.kind = SelectorKind::Crosshair;
            return selector;
        }
        const char *separator = std::strchr(text + 1, '_');
        if (!separator) {
            return selector;
        }
        int index = 0;
        int serial = 0;
        if (!ParseIndex(text + 1, separator, &index)
            || !ParseIndex(separator + 1, separator + std::strlen(separator), &serial)) {
            return selector;
        }
        selector.kind = SelectorKind::Instance;
        selector.index = index;
        selector.serial = serial;
        return selector;
    }
    int index = 0;
    if (ParseIndex(text, text + std::strlen(text), &index)) {
        selector.kind = SelectorKind::Index;
        selector.index = index;
        return selector;
    }
    selector.kind = SelectorKind::Pattern;
    selector.pattern = text;
    return selector;
}

// Case-insensitive glob over the whole value: '*' matches any run of characters, '?' one character and '\\'
// makes the next pattern character literal. Linear backtracking keeps hostile patterns such as "*a*a*a*b"
// from going exponential.
inline bool MatchPattern(const char *pattern, const char *value) {
    if (!pattern || !value) {
        return false;
    }
    const char *star = nullptr;
    const char *resume = nullptr;
    while (*value) {
        if (*pattern == '*') {
            star = pattern++;
            resume = value;
            continue;
        }
        if (*pattern) {
            const bool escaped = *pattern == '\\' && pattern[1];
            const char *literal = escaped ? pattern + 1 : pattern;
            const bool anyCharacter = !escaped && *pattern == '?';
            if (anyCharacter || std::tolower(static_cast<unsigned char>(*literal))
                    == std::tolower(static_cast<unsigned char>(*value))) {
                pattern = literal + 1;
                ++value;
                continue;
            }
        }
        if (!star) {
            return false;
        }
        pattern = star + 1;
        value = ++resume;
    }
    while (*pattern == '*') {
        ++pattern;
    }
    return *pattern == '\0';
}

enum class ClassnameCheck {
    Allowed,
    Empty,
    TooLong,
    BadCharacter,
    Reserved,
};

// The engine resolves a class name by asking the dynamic loader for an exported symbol of that name, so
// an unchecked name can call any exported function, including C runtime functions visible through the
// game library. Entity factories are lowercase identifiers; game API entry points and mangled C++ symbols
// contain uppercase letters. worldspawn and player only exist in their engine-managed slots.
inline ClassnameCheck CheckCreatableClassname(const char *name) {
    if (!name || !name[0]) {
        return ClassnameCheck::Empty;
    }
    const std::size_t length = std::strlen(name);
    if (length >= MAX_CLASSNAME_BYTES) {
        return ClassnameCheck::TooLong;
    }
    if (!std::islower(static_cast<unsigned char>(name[0]))) {
        return ClassnameCheck::BadCharacter;
    }
    for (std::size_t index = 0; index < length; ++index) {
        const auto character = static_cast<unsigned char>(name[index]);
        if (!std::islower(character) && !std::isdigit(character) && character != '_') {
            return ClassnameCheck::BadCharacter;
        }
    }
    if (std::strcmp(name, "worldspawn") == 0 || std::strcmp(name, "player") == 0) {
        return ClassnameCheck::Reserved;
    }
    return ClassnameCheck::Allowed;
}

enum class FireAction {
    Health,
    Gravity,
    Movetype,
    Solid,
    Rendermode,
    Rendercolor,
    Renderfx,
    Renderamt,
    Hullmin,
    Hullmax,
    Angles,
    Rename,
    Settarget,
    Setmodel,
    Set,
    Touch,
    Use,
    Movehere,
    Drop2floor,
    Moveup,
    Becomeowner,
    Becomeenemy,
    Becomeaiment,
    Setflag,
    Clearflag,
    Setspawnflag,
    Clearspawnflag,
    Kill,
    Help,
};

enum class Requirement {
    None,
    // The action acts from the caller's player: movehere places in front of it.
    CallerPlayer,
    // The action needs another entity: the optional selector value, or else the caller's player.
    OtherOrCallerPlayer,
};

struct FireActionInfo {
    const char *name;
    FireAction action;
    int minimumValues;
    int maximumValues;
    Requirement requirement;
    const char *usage;
};

// Vector values are three numbers given either as three arguments or as one quoted argument.
constexpr int VECTOR_COMPONENTS = 3;

inline const FireActionInfo *FireActions(std::size_t *count) {
    static constexpr FireActionInfo ACTIONS[] = {
        { "health", FireAction::Health, 1, 1, Requirement::None, "<value>" },
        { "gravity", FireAction::Gravity, 1, 1, Requirement::None, "<value>" },
        { "movetype", FireAction::Movetype, 1, 1, Requirement::None, "<movetype number>" },
        { "solid", FireAction::Solid, 1, 1, Requirement::None, "<solid number>" },
        { "rendermode", FireAction::Rendermode, 1, 1, Requirement::None, "<0-5>" },
        { "rendercolor", FireAction::Rendercolor, 1, VECTOR_COMPONENTS, Requirement::None, "<r g b>" },
        { "renderfx", FireAction::Renderfx, 1, 1, Requirement::None, "<0-20>" },
        { "renderamt", FireAction::Renderamt, 1, 1, Requirement::None, "<0-255>" },
        { "hullmin", FireAction::Hullmin, 1, VECTOR_COMPONENTS, Requirement::None, "<x y z>" },
        { "hullmax", FireAction::Hullmax, 1, VECTOR_COMPONENTS, Requirement::None, "<x y z>" },
        { "angles", FireAction::Angles, 0, VECTOR_COMPONENTS, Requirement::None, "[pitch] [yaw] [roll]" },
        { "rename", FireAction::Rename, 0, 1, Requirement::None, "[targetname]" },
        { "settarget", FireAction::Settarget, 0, 1, Requirement::None, "[target]" },
        { "setmodel", FireAction::Setmodel, 1, 1, Requirement::None, "<precached model>" },
        { "set", FireAction::Set, 2, 2, Requirement::None, "<key> <value>" },
        { "touch", FireAction::Touch, 0, 1, Requirement::OtherOrCallerPlayer, "[toucher]" },
        { "use", FireAction::Use, 0, 1, Requirement::OtherOrCallerPlayer, "[activator]" },
        { "movehere", FireAction::Movehere, 0, 0, Requirement::CallerPlayer, "" },
        { "drop2floor", FireAction::Drop2floor, 0, 0, Requirement::None, "" },
        { "moveup", FireAction::Moveup, 0, 2, Requirement::None, "[up distance] [forward distance]" },
        { "becomeowner", FireAction::Becomeowner, 0, 1, Requirement::OtherOrCallerPlayer, "[entity]" },
        { "becomeenemy", FireAction::Becomeenemy, 0, 1, Requirement::OtherOrCallerPlayer, "[entity]" },
        { "becomeaiment", FireAction::Becomeaiment, 0, 1, Requirement::OtherOrCallerPlayer, "[entity]" },
        { "setflag", FireAction::Setflag, 1, 1, Requirement::None, "<bit 0-31>" },
        { "clearflag", FireAction::Clearflag, 1, 1, Requirement::None, "<bit 0-31>" },
        { "setspawnflag", FireAction::Setspawnflag, 1, 1, Requirement::None, "<bit 0-31>" },
        { "clearspawnflag", FireAction::Clearspawnflag, 1, 1, Requirement::None, "<bit 0-31>" },
        { "kill", FireAction::Kill, 0, 0, Requirement::None, "" },
        { "help", FireAction::Help, 0, 0, Requirement::None, "" },
    };
    *count = sizeof(ACTIONS) / sizeof(ACTIONS[0]);
    return ACTIONS;
}

inline const FireActionInfo *FindFireAction(const char *name) {
    std::size_t count = 0;
    const FireActionInfo *actions = FireActions(&count);
    for (std::size_t index = 0; index < count; ++index) {
        if (EqualsIgnoreCase(actions[index].name, name)) {
            return &actions[index];
        }
    }
    return nullptr;
}

// Strict float: the whole argument must be a finite number within the given magnitude.
inline bool ParseNumber(const char *text, float limit, float *value) {
    if (!text || !text[0] || std::strlen(text) >= MAX_ARGUMENT_BYTES) {
        return false;
    }
    char *end = nullptr;
    errno = 0;
    const double parsed = std::strtod(text, &end);
    if (errno != 0 || end == text) {
        return false;
    }
    while (std::isspace(static_cast<unsigned char>(*end))) {
        ++end;
    }
    if (*end != '\0' || !std::isfinite(parsed) || std::fabs(parsed) > limit) {
        return false;
    }
    *value = static_cast<float>(parsed);
    return true;
}

// Strict integer within [minimum, maximum].
inline bool ParseInteger(const char *text, int minimum, int maximum, int *value) {
    if (!text || !text[0] || std::strlen(text) >= MAX_ARGUMENT_BYTES) {
        return false;
    }
    char *end = nullptr;
    errno = 0;
    constexpr int DECIMAL_BASE = 10;
    const long parsed = std::strtol(text, &end, DECIMAL_BASE);
    if (errno != 0 || end == text || *end != '\0' || parsed < minimum || parsed > maximum) {
        return false;
    }
    *value = static_cast<int>(parsed);
    return true;
}

// Reads three numbers from either three arguments or a single space-separated argument.
inline bool ParseVector(const char *const *values, int count, float limit, float output[VECTOR_COMPONENTS]) {
    if (count == VECTOR_COMPONENTS) {
        for (int axis = 0; axis < VECTOR_COMPONENTS; ++axis) {
            if (!ParseNumber(values[axis], limit, &output[axis])) {
                return false;
            }
        }
        return true;
    }
    if (count != 1 || !values[0] || std::strlen(values[0]) >= MAX_ARGUMENT_BYTES) {
        return false;
    }
    char buffer[MAX_ARGUMENT_BYTES];
    std::strcpy(buffer, values[0]);
    const char *parts[VECTOR_COMPONENTS] = {};
    int parsedCount = 0;
    char *cursor = buffer;
    while (*cursor) {
        while (std::isspace(static_cast<unsigned char>(*cursor))) {
            *cursor++ = '\0';
        }
        if (!*cursor) {
            break;
        }
        if (parsedCount == VECTOR_COMPONENTS) {
            return false;
        }
        parts[parsedCount++] = cursor;
        while (*cursor && !std::isspace(static_cast<unsigned char>(*cursor))) {
            ++cursor;
        }
    }
    if (parsedCount != VECTOR_COMPONENTS) {
        return false;
    }
    return ParseVector(parts, VECTOR_COMPONENTS, limit, output);
}

inline bool ParseFlagBit(const char *text, int *bit) {
    return ParseInteger(text, 0, MAX_FLAG_BIT, bit);
}

inline bool IsEngineOwnedFlagBit(int bit) {
    return bit >= 0 && bit <= MAX_FLAG_BIT && (ENGINE_OWNED_FLAGS & static_cast<int>(1u << bit)) != 0;
}

// Whether a change of flags touches one the engine manages. Keyvalues reach flags too ("set flags ..."),
// so every change is checked, not only setflag and clearflag.
inline bool ChangesEngineOwnedFlags(int before, int after) {
    return ((before ^ after) & ENGINE_OWNED_FLAGS) != 0;
}

// Actions only the server console, rcon and the listen-server host may run, even with sv_enttools_players 1.
// kill frees the game object without the game's own cleanup, and game code may still point to it.
inline bool IsOperatorOnly(FireAction action) {
    return action == FireAction::Kill;
}

// Movement types SV_Physics simulates for ordinary edicts; any other value ends the server with
// "bad movetype". Players are moved by player movement code instead, which understands a smaller set.
inline bool IsValidMovetype(int movetype, bool isPlayer) {
    if (isPlayer) {
        return movetype == ENTITY_MOVETYPE_NONE || movetype == ENTITY_MOVETYPE_WALK
            || movetype == ENTITY_MOVETYPE_FLY || movetype == ENTITY_MOVETYPE_TOSS
            || movetype == ENTITY_MOVETYPE_NOCLIP || movetype == ENTITY_MOVETYPE_BOUNCE;
    }
    switch (movetype) {
    case ENTITY_MOVETYPE_NONE:
    case ENTITY_MOVETYPE_STEP:
    case ENTITY_MOVETYPE_FLY:
    case ENTITY_MOVETYPE_TOSS:
    case ENTITY_MOVETYPE_PUSH:
    case ENTITY_MOVETYPE_NOCLIP:
    case ENTITY_MOVETYPE_FLYMISSILE:
    case ENTITY_MOVETYPE_BOUNCE:
    case ENTITY_MOVETYPE_BOUNCEMISSILE:
    case ENTITY_MOVETYPE_FOLLOW:
    case ENTITY_MOVETYPE_PUSHSTEP:
        return true;
    default:
        return false;
    }
}

// ENTITY_SOLID_BSP collides against the entity's brush hulls; the engine stops with a fatal error if a
// ENTITY_SOLID_BSP entity is not a pushing brush model.
inline bool IsValidSolid(int solid, int movetype, bool brushModel) {
    if (solid < ENTITY_SOLID_NOT || solid > ENTITY_SOLID_BSP) {
        return false;
    }
    if (solid == ENTITY_SOLID_BSP) {
        return brushModel && (movetype == ENTITY_MOVETYPE_PUSH || movetype == ENTITY_MOVETYPE_PUSHSTEP);
    }
    return true;
}

inline bool IsValidHull(const float mins[VECTOR_COMPONENTS], const float maxs[VECTOR_COMPONENTS]) {
    for (int axis = 0; axis < VECTOR_COMPONENTS; ++axis) {
        if (!(mins[axis] <= maxs[axis])) {
            return false;
        }
    }
    return true;
}

enum class Caller {
    // Server console, rcon or a config file on the machine running the server.
    ServerConsole,
    // The player hosting a listen server (loopback connection).
    ListenHost,
    // Any other connected player.
    RemoteClient,
};

enum class Access {
    Disabled,
    Denied,
    Allowed,
};

// sv_enttools_enable gates every caller. Remote players additionally need sv_enttools_players, because
// the tools can create, move and remove any entity.
inline Access Authorize(bool enabled, Caller caller, bool remotePlayersAllowed) {
    if (!enabled) {
        return Access::Disabled;
    }
    if (caller == Caller::RemoteClient && !remotePlayersAllowed) {
        return Access::Denied;
    }
    return Access::Allowed;
}

// ent_create may run only if, after the new entity, EDICT_CREATE_RESERVE slots remain for the game.
inline bool HasEdictHeadroom(int usedEdicts, int maxEdicts) {
    return maxEdicts - usedEdicts > EDICT_CREATE_RESERVE;
}

// Remote output is written into the caller's reliable channel; stop before it could overflow.
inline bool FitsRemoteOutput(int freeBytes, std::size_t textBytes) {
    return freeBytes > REMOTE_OUTPUT_RESERVE
        && textBytes < static_cast<std::size_t>(freeBytes - REMOTE_OUTPUT_RESERVE);
}

// Values sent back to a remote player in console text become part of a command line on that client.
// Quotes, separators and control characters would let an entity name inject commands, so they become '_'.
inline void SanitizeForCommandLine(const char *text, char *output, std::size_t outputBytes) {
    if (!output || outputBytes == 0) {
        return;
    }
    std::size_t written = 0;
    for (const char *cursor = text ? text : ""; *cursor && written + 1 < outputBytes; ++cursor) {
        const auto character = static_cast<unsigned char>(*cursor);
        const bool unsafe = character < ' ' || character == '"' || character == ';' || character == '\\'
            || character == 0x7f;
        output[written++] = unsafe ? '_' : static_cast<char>(character);
    }
    output[written] = '\0';
}

// How directly a view looks at a box: the cosine between the view direction and the direction from the eye
// to the nearest point of the box. Zero when the eye is inside the box, which therefore never wins.
inline float CrossScore(const float eye[VECTOR_COMPONENTS], const float forward[VECTOR_COMPONENTS],
    const float absmin[VECTOR_COMPONENTS], const float absmax[VECTOR_COMPONENTS]) {
    float direction[VECTOR_COMPONENTS];
    float lengthSquared = 0.0f;
    for (int axis = 0; axis < VECTOR_COMPONENTS; ++axis) {
        const float center = (absmin[axis] + absmax[axis]) * 0.5f;
        const float halfExtent = (absmax[axis] - absmin[axis]) * 0.5f;
        const float offset = center - eye[axis];
        const float reduced = std::fabs(offset) > halfExtent ? std::fabs(offset) - halfExtent : 0.0f;
        direction[axis] = offset < 0.0f ? -reduced : reduced;
        lengthSquared += direction[axis] * direction[axis];
    }
    if (lengthSquared <= 0.0f) {
        return 0.0f;
    }
    const float length = std::sqrt(lengthSquared);
    float dot = 0.0f;
    for (int axis = 0; axis < VECTOR_COMPONENTS; ++axis) {
        dot += direction[axis] / length * forward[axis];
    }
    return dot;
}

// Name given to an entity created without a targetname: the caller's name in lowercase letters with
// everything else as '_', then its user id and the new entity's index, e.g. "pl_yer_3_e120".
inline void DefaultTargetname(const char *callerName, int userId, int entityIndex, char *output,
    std::size_t outputBytes) {
    if (!output || outputBytes == 0) {
        return;
    }
    constexpr std::size_t MAX_NAME_PART_BYTES = 64;
    char name[MAX_NAME_PART_BYTES];
    std::size_t written = 0;
    for (const char *cursor = callerName ? callerName : ""; *cursor && written + 1 < sizeof(name); ++cursor) {
        const int lower = std::tolower(static_cast<unsigned char>(*cursor));
        name[written++] = lower >= 'a' && lower <= 'z' ? static_cast<char>(lower) : '_';
    }
    name[written] = '\0';
    std::snprintf(output, outputBytes, "%s_%d_e%d", name, userId, entityIndex);
}

}
