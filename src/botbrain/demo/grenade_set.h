#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"
#include "demo_file.h"
#include "message_parser.h"

namespace cse::botbrain::demo {

// Grenade file ("BBNADES", version 1): what a demo tells of grenades, kept
// apart from its snapshots and training samples. All values are little-endian;
// docs/bot-brain.md describes the layout. Times are server times, as in the
// snapshots of the same demo.
constexpr std::uint32_t GrenadeFileVersion = 1;
constexpr std::size_t GrenadeHeaderBytes = 104;
constexpr std::size_t GrenadeThrowBytes = 80;
constexpr std::size_t GrenadeCarryBytes = 16;
constexpr std::size_t GrenadeMapNameBytes = 64;

enum GrenadeThrowFlags : std::uint32_t {
    // The grenade was seen leaving its thrower: time, place and view are the
    // throw's. Without it the time is worked out from the burst or the call.
    GrenadeThrowSeen = 1u << 0,
    // The burst is known, from its sound or its explosion.
    GrenadeBurstKnown = 1u << 1,
    // The burst is where an explosive or a flash was last seen as its fuse ran
    // out, without having heard it.
    GrenadeBurstGuessed = 1u << 2,
    // The thrower's team heard its call.
    GrenadeCalled = 1u << 3,
    // The recording player threw it.
    GrenadeByRecorder = 1u << 4,
    GrenadeBombPlanted = 1u << 5,
};

struct GrenadeThrow {
    float thrownAt = 0.0f;
    float burstAt = 0.0f;             // 0 when unknown
    std::int32_t weaponId = 0;        // 0 when unknown
    std::int32_t thrower = 0;         // entity index, 0 when unknown
    std::int32_t team = 0;            // bb_team of the thrower
    std::uint32_t flags = 0;          // GrenadeThrowFlags
    float timeRemaining = 0.0f;       // on the round's clock
    std::uint32_t entity = 0;         // of the grenade, for looking it up in the demo
    // The thrower's when it was seen throwing, with its velocity and view; else
    // where the grenade was first met, which may be anywhere on its way.
    bb_vec3 origin {};
    bb_vec3 velocity {};
    bb_vec3 view {};
    bb_vec3 burst {};
};

// The recording player's grenades from this time on, by GrenadeSlotOf().
struct GrenadeCarry {
    float time = 0.0f;
    std::array<std::int32_t, 3> counts {};
};

struct GrenadeFile {
    std::string mapName;
    std::int32_t netProtocol = 0;
    std::int32_t recorderEntity = 0;   // 0 for a spectator, who carries none
    std::uint32_t mapCrc = 0;
    std::vector<GrenadeThrow> throws;
    std::vector<GrenadeCarry> carries;
};

// A grenade entity in flight, or lying where it will go off.
struct SeenGrenade {
    int entity = 0;
    int weaponId = 0;
    int thrower = 0;
    bb_vec3 origin {};
};

// Team (bb_team) by entity index, as the scoreboard has it: a thrower need
// not be among a message's players.
using PlayerTeams = std::array<int, MaxPlayers + 1>;

// Puts what single messages tell of grenades together to throws.
class GrenadeTracker {
public:
    // snapshot holds the players of the same message.
    void Add(const bb_snapshot &snapshot, int recorder, const PlayerTeams &teams,
        const std::vector<SeenGrenade> &seen, const std::vector<GrenadeSignal> &signals);
    // The recording ends, or the server's clock starts afresh: every throw is
    // complete.
    void Finish();

    // Complete throws in order of time, moved out.
    std::vector<GrenadeThrow> TakeThrows();

private:
    struct Track {
        GrenadeThrow thrown;
        float firstAt = 0.0f;
        float lastAt = 0.0f;
        bb_vec3 first {};
        bb_vec3 last {};
        bool inHand = false;    // first seen beside its thrower
        bool present = false;   // in the last message's entities
        bool done = false;      // went off
    };

    struct Call {
        float time = 0.0f;
        GrenadeThrow thrown;
    };

    Track &Start(const bb_snapshot &snapshot, int entity, int weaponId, int thrower, const bb_vec3 &origin);
    void See(const bb_snapshot &snapshot, const SeenGrenade &grenade);
    void Hear(const bb_snapshot &snapshot, const GrenadeSignal &signal);
    // Names the thrower and its team.
    void Name(GrenadeThrow &thrown, int thrower) const;
    Track *ExplosiveNear(const bb_vec3 &origin, float time);
    void Retire(const Track &track);
    void MatchCalls();

    int m_recorder = 0;
    PlayerTeams m_teams {};
    std::map<int, Track> m_tracks;
    std::vector<GrenadeThrow> m_throws;
    std::deque<Call> m_calls;
};

// Follows every message of a demo and collects its grenades. A demo that
// follows its server to another map ends there, as its snapshots do.
bool ReadGrenades(DemoReader &reader, GrenadeFile &grenades, std::string &error);

std::vector<std::uint8_t> SerializeGrenades(const GrenadeFile &grenades);
bool ParseGrenades(const std::vector<std::uint8_t> &bytes, GrenadeFile &grenades, std::string &error);

} // namespace cse::botbrain::demo
