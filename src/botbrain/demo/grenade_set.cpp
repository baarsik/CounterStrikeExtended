#include "grenade_set.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include "byte_reader.h"
#include "delta.h"
#include "little_endian.h"
#include "snapshot_builder.h"

namespace cse::botbrain::demo {

namespace {

constexpr char GrenadeMagic[8] = { 'B', 'B', 'N', 'A', 'D', 'E', 'S', '\0' };

constexpr int ExplosiveId = 4;
constexpr int FlashId = 25;
constexpr int SmokeId = 9;

// Grenades fly with this movement type; one lying about to be picked up, or
// just bought, has the same model and another type.
constexpr int MoveTypeBounce = 10;

// Grenades are thrown with a fuse of 1.5 s, and look at it ten times a second:
// between the message that first showed one and the one with its burst lay 1.5
// to 1.8 s in demos. A smoke that still moves then waits until it lies on the
// ground.
constexpr float FuseSeconds = 1.6f;
constexpr float FuseSlack = 0.25f;
// A rolling smoke goes off within this after its throw.
constexpr float LongestSmokeSeconds = 6.0f;
// How far from its thrower's origin a grenade can be when it is first seen
// and still have just left the hand: it starts 16 units ahead of the eye and
// flies 750 units a second, so 150 units are 0.2 s.
constexpr float HandDistance = 150.0f;
// Entities leave a client's sight and come back; another grenade takes over
// an entity number later than this.
constexpr float ReuseSeconds = 2.0f;
// A smoke stays where it went off, smoking, for up to this long.
constexpr float SmokingSeconds = 60.0f;
constexpr float StillDistance = 32.0f;
// The explosion's first sprite is lifted off the grenade by this at most
// (CGrenade::Explode3: 45.6 off the surface, then 20 up).
constexpr float SpriteLift = 65.6f;
// An explosive last seen or heard this near can be the one that went off: at
// 1000 units a second it flies this far in half a second.
constexpr float ExplosionReach = 500.0f;
// The call goes out in the frame of the throw, and reaches the demo within
// this of the grenade.
constexpr float CallSlack = 0.3f;
// The recorder's count of the grenade he threw falls with his call or within
// this after it. Of 34,875 own throws that were seen and called, the counts that
// fell then name the kind of all but 55, and never a wrong one.
constexpr float CountSlack = 0.25f;

float Distance(const bb_vec3 &a, const bb_vec3 &b) {
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

float FlatDistance(const bb_vec3 &a, const bb_vec3 &b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

const bb_player_state *FindPlayer(const bb_snapshot &snapshot, int entity) {
    for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
        if (snapshot.players[index].entity_index == entity) {
            return &snapshot.players[index];
        }
    }

    return nullptr;
}

int GrenadeIdForModel(const std::string &model) {
    if (model == "models/w_hegrenade.mdl") {
        return ExplosiveId;
    }

    if (model == "models/w_flashbang.mdl") {
        return FlashId;
    }

    return model == "models/w_smokegrenade.mdl" ? SmokeId : 0;
}

std::vector<SeenGrenade> GrenadesInSight(const MessageParser &parser) {
    std::vector<SeenGrenade> seen;
    const DeltaDescription *description = parser.Description("entity_state_t");
    if (description == nullptr || !parser.EntitiesUpdated()) {
        return seen;
    }

    for (const PacketEntity &entity : parser.CurrentFrame().entities) {
        if (entity.kind != EntityKind::Normal) {
            continue;
        }

        const DeltaView view(description, &entity.state);
        const int weaponId = GrenadeIdForModel(parser.ModelName(static_cast<int>(view.Number("modelindex"))));
        if (weaponId == 0 || static_cast<int>(view.Number("movetype")) != MoveTypeBounce) {
            continue;
        }

        SeenGrenade grenade;
        grenade.entity = entity.number;
        grenade.weaponId = weaponId;
        grenade.thrower = static_cast<int>(view.Number("owner"));
        grenade.origin.x = static_cast<float>(view.Number("origin[0]"));
        grenade.origin.y = static_cast<float>(view.Number("origin[1]"));
        grenade.origin.z = static_cast<float>(view.Number("origin[2]"));
        seen.push_back(grenade);
    }

    return seen;
}

// The weapon id of the only kind of which the recorder had fewer right after
// time; 0 when none or several fell. Counts before index first belong to an
// earlier clock.
int KindThatFell(const std::vector<GrenadeCarry> &carries, std::size_t first, float time) {
    constexpr int WeaponIds[] = { ExplosiveId, FlashId, SmokeId };   // by GrenadeSlotOf()
    int fell = 0;
    for (std::size_t index = std::max<std::size_t>(first, 1); index < carries.size(); index++) {
        const float after = carries[index].time - time;
        if (after < 0.0f || after > CountSlack) {
            continue;
        }

        for (std::size_t slot = 0; slot < carries[index].counts.size(); slot++) {
            if (carries[index].counts[slot] >= carries[index - 1].counts[slot]) {
                continue;
            }

            if (fell != 0 && fell != WeaponIds[slot]) {
                return 0;
            }

            fell = WeaponIds[slot];
        }
    }

    return fell;
}

bool SameName(const std::string &left, const std::string &right) {
    return left.size() == right.size()
        && std::equal(left.begin(), left.end(), right.begin(), [](unsigned char a, unsigned char b) {
               return std::tolower(a) == std::tolower(b);
           });
}

void PutVec3(std::vector<std::uint8_t> &bytes, std::size_t offset, const bb_vec3 &value) {
    PutF32(bytes, offset, value.x);
    PutF32(bytes, offset + sizeof(float), value.y);
    PutF32(bytes, offset + 2 * sizeof(float), value.z);
}

bb_vec3 ReadVec3(ByteReader &reader) {
    bb_vec3 value {};
    value.x = reader.ReadF32();
    value.y = reader.ReadF32();
    value.z = reader.ReadF32();
    return value;
}

} // namespace

void GrenadeTracker::Name(GrenadeThrow &thrown, int thrower) const {
    thrown.thrower = thrower;
    if (thrower > 0 && thrower <= MaxPlayers) {
        thrown.team = m_teams[static_cast<std::size_t>(thrower)];
        thrown.flags |= thrower == m_recorder ? GrenadeByRecorder : 0u;
    }
}

GrenadeTracker::Track &GrenadeTracker::Start(const bb_snapshot &snapshot, int entity, int weaponId, int thrower,
    const bb_vec3 &origin) {
    const auto found = m_tracks.find(entity);
    if (found != m_tracks.end()) {
        Retire(found->second);
    }

    Track &track = m_tracks[entity];
    track = Track();
    track.firstAt = snapshot.time;
    track.lastAt = snapshot.time;
    track.first = origin;
    track.last = origin;
    GrenadeThrow &thrown = track.thrown;
    thrown.thrownAt = snapshot.time;
    thrown.weaponId = weaponId;
    thrown.entity = static_cast<std::uint32_t>(entity);
    thrown.origin = origin;
    Name(thrown, thrower);
    thrown.timeRemaining = snapshot.round.time_remaining;
    if ((snapshot.round.flags & BB_ROUND_BOMB_PLANTED) != 0) {
        thrown.flags |= GrenadeBombPlanted;
    }

    const bb_player_state *player = thrower != 0 ? FindPlayer(snapshot, thrower) : nullptr;
    if (player != nullptr && (player->flags & BB_PLAYER_ALIVE) != 0
        && Distance(player->origin, origin) < HandDistance) {
        track.inHand = true;
        thrown.flags |= GrenadeThrowSeen;
        thrown.origin = player->origin;
        thrown.velocity = player->velocity;
        thrown.view = player->view_angles;
    }

    return track;
}

void GrenadeTracker::See(const bb_snapshot &snapshot, const SeenGrenade &grenade) {
    const auto found = m_tracks.find(grenade.entity);
    bool same = false;
    if (found != m_tracks.end()) {
        Track &track = found->second;
        const float away = snapshot.time - track.lastAt;
        const int weaponId = track.thrown.weaponId;
        // Heard before it was seen, a grenade has no thrower yet.
        const bool fits = (weaponId == 0 || weaponId == grenade.weaponId)
            && (track.thrown.thrower == 0 || grenade.thrower == 0 || track.thrown.thrower == grenade.thrower);
        const bool smoking = track.done && weaponId == SmokeId && away < SmokingSeconds
            && FlatDistance(track.last, grenade.origin) < StillDistance;
        same = fits && (track.present || smoking || (!track.done && away < ReuseSeconds));
    }

    if (!same) {
        Start(snapshot, grenade.entity, grenade.weaponId, grenade.thrower, grenade.origin).present = true;
        return;
    }

    Track &track = found->second;
    track.present = true;
    track.thrown.weaponId = grenade.weaponId;
    if (track.thrown.thrower == 0 && grenade.thrower != 0) {
        Name(track.thrown, grenade.thrower);
    }

    track.lastAt = snapshot.time;
    if (!track.done) {
        track.last = grenade.origin;
    }
}

GrenadeTracker::Track *GrenadeTracker::ExplosiveNear(const bb_vec3 &origin, float time) {
    Track *best = nullptr;
    float bestDistance = ExplosionReach;
    for (auto &entry : m_tracks) {
        Track &track = entry.second;
        const float age = time - track.firstAt;
        if (track.done || track.thrown.weaponId != ExplosiveId || age > FuseSeconds + FuseSlack
            || (track.inHand && age < FuseSeconds - FuseSlack)) {
            continue;
        }

        const float distance = FlatDistance(track.last, origin);
        if (distance < bestDistance) {
            best = &track;
            bestDistance = distance;
        }
    }

    return best;
}

void GrenadeTracker::Hear(const bb_snapshot &snapshot, const GrenadeSignal &signal) {
    const float now = snapshot.time;
    if (signal.kind == GrenadeSignalKind::Called) {
        Call call;
        call.time = now;
        call.thrown.thrownAt = now;
        call.thrown.timeRemaining = snapshot.round.time_remaining;
        call.thrown.flags = GrenadeCalled;
        if ((snapshot.round.flags & BB_ROUND_BOMB_PLANTED) != 0) {
            call.thrown.flags |= GrenadeBombPlanted;
        }

        Name(call.thrown, signal.entity);
        m_calls.push_back(call);
        return;
    }

    Track *track = nullptr;
    bb_vec3 origin = signal.origin;
    if (signal.entity == 0) {
        track = ExplosiveNear(origin, now);
        const bool sawIt = track != nullptr && now - track->lastAt < FuseSlack;
        origin.z = sawIt ? track->last.z : origin.z - SpriteLift;
    } else {
        const auto found = m_tracks.find(signal.entity);
        if (found != m_tracks.end()) {
            Track &known = found->second;
            const float limit = known.thrown.weaponId == SmokeId || known.thrown.weaponId == 0 ? LongestSmokeSeconds
                                                                                               : ReuseSeconds;
            const int weaponId = known.thrown.weaponId;
            const bool fits = weaponId == 0 || signal.weaponId == 0 || weaponId == signal.weaponId;
            if (fits && (known.present || (!known.done && now - known.firstAt < limit))) {
                track = &known;
            }
        }
    }

    if (track == nullptr) {
        // Entity 0 is the world: an explosion of a grenade never met gets a
        // number no entity has.
        const int unheard = std::min(-1, m_tracks.empty() ? -1 : m_tracks.begin()->first - 1);
        track = &Start(snapshot, signal.entity != 0 ? signal.entity : unheard, signal.weaponId, 0, origin);
    }

    if (track->done) {
        return;
    }

    track->last = origin;
    track->lastAt = now;
    if (signal.weaponId != 0) {
        track->thrown.weaponId = signal.weaponId;
    }

    if (signal.kind == GrenadeSignalKind::Burst) {
        track->done = true;
        track->thrown.burst = origin;
        track->thrown.burstAt = now;
        track->thrown.flags |= GrenadeBurstKnown;
        if (!track->inHand && track->thrown.weaponId != SmokeId) {
            track->thrown.thrownAt = now - FuseSeconds;
        }
    }
}

void GrenadeTracker::Retire(const Track &track) {
    GrenadeThrow thrown = track.thrown;
    if (!track.done && track.inHand && thrown.weaponId != SmokeId
        && track.lastAt - track.firstAt > FuseSeconds - FuseSlack) {
        thrown.burst = track.last;
        thrown.burstAt = track.lastAt;
        thrown.flags |= GrenadeBurstGuessed;
    }

    // A smoke that comes into sight long after it went off was no throw then.
    if (!track.done && !track.inHand && Distance(track.first, track.last) < StillDistance) {
        return;
    }

    m_throws.push_back(thrown);
}

// Joins the calls old enough with the throws of the same moment. A throw
// nobody was seen to make takes the thrower of the only call that fits.
void GrenadeTracker::MatchCalls() {
    while (!m_calls.empty()) {
        const Call call = m_calls.front();
        m_calls.pop_front();
        GrenadeThrow *own = nullptr;
        GrenadeThrow *nobodys = nullptr;
        float ownGap = CallSlack;
        float nobodysGap = FuseSlack;
        for (GrenadeThrow &thrown : m_throws) {
            const float gap = std::fabs(thrown.thrownAt - call.time);
            // The burst of a flash or an explosive tells its throw's time; a
            // smoke may have rolled on.
            const bool timed = (thrown.flags & GrenadeBurstKnown) != 0 && thrown.weaponId != SmokeId;
            if ((thrown.flags & GrenadeCalled) != 0) {
                continue;
            }

            if (thrown.thrower == call.thrown.thrower && gap < ownGap) {
                own = &thrown;
                ownGap = gap;
            } else if (thrown.thrower == 0 && timed && gap < nobodysGap) {
                nobodys = &thrown;
                nobodysGap = gap;
            }
        }

        GrenadeThrow *match = own != nullptr ? own : nobodys;

        if (match == nullptr) {
            m_throws.push_back(call.thrown);
            continue;
        }

        match->flags |= GrenadeCalled | (call.thrown.flags & GrenadeByRecorder);
        match->thrower = call.thrown.thrower;
        match->team = call.thrown.team;
    }
}

void GrenadeTracker::Add(const bb_snapshot &snapshot, int recorder, const PlayerTeams &teams,
    const std::vector<SeenGrenade> &seen, const std::vector<GrenadeSignal> &signals) {
    m_recorder = recorder;
    m_teams = teams;
    for (const SeenGrenade &grenade : seen) {
        See(snapshot, grenade);
    }

    for (auto &entry : m_tracks) {
        Track &track = entry.second;
        const int entity = entry.first;
        track.present = track.present && std::any_of(seen.begin(), seen.end(), [entity](const SeenGrenade &grenade) {
            return grenade.entity == entity;
        });
    }

    for (const GrenadeSignal &signal : signals) {
        Hear(snapshot, signal);
    }
}

void GrenadeTracker::Finish() {
    for (const auto &entry : m_tracks) {
        Retire(entry.second);
    }

    m_tracks.clear();
    MatchCalls();
    std::stable_sort(m_throws.begin(), m_throws.end(), [](const GrenadeThrow &left, const GrenadeThrow &right) {
        return left.thrownAt < right.thrownAt;
    });
}

std::vector<GrenadeThrow> GrenadeTracker::TakeThrows() {
    return std::exchange(m_throws, {});
}

bool ReadGrenades(DemoReader &reader, GrenadeFile &grenades, std::string &error) {
    grenades = GrenadeFile();
    grenades.mapName = reader.Header().mapName;
    grenades.netProtocol = reader.Header().netProtocol;
    grenades.mapCrc = reader.Header().mapCrc;

    MessageParser parser;
    SnapshotBuilder builder;
    GrenadeTracker tracker;
    Frame frame;
    float lastTime = -std::numeric_limits<float>::infinity();
    std::size_t firstCarry = 0;   // of this clock
    const auto collect = [&]() {
        tracker.Finish();
        std::vector<GrenadeThrow> throws = tracker.TakeThrows();
        // An own throw that no entity or sound told of.
        for (GrenadeThrow &thrown : throws) {
            if (thrown.weaponId == 0 && (thrown.flags & GrenadeByRecorder) != 0) {
                thrown.weaponId = KindThatFell(grenades.carries, firstCarry, thrown.thrownAt);
            }
        }

        firstCarry = grenades.carries.size();
        grenades.throws.insert(grenades.throws.end(), throws.begin(), throws.end());
    };

    while (reader.Next(frame, error)) {
        if (frame.type != FrameType::Startup && frame.type != FrameType::Normal) {
            continue;
        }

        if (!parser.Parse(frame, error)) {
            error = "demo time " + std::to_string(frame.time) + ": " + error;
            return false;
        }

        const std::string &level = parser.LevelName();
        if (!level.empty() && !SameName(MapNameForLevel(level), reader.Header().mapName)) {
            break;
        }

        bb_snapshot snapshot {};
        if (frame.type != FrameType::Normal || !builder.Build(parser, frame, snapshot)) {
            continue;
        }

        if (snapshot.time < lastTime) {
            collect();
        }

        lastTime = snapshot.time;
        const int recorder = parser.Spectator() ? 0 : parser.RecorderEntity();
        PlayerTeams teams {};
        std::transform(parser.Game().teams.begin(), parser.Game().teams.end(), teams.begin(), TeamFromName);
        tracker.Add(snapshot, recorder, teams, GrenadesInSight(parser), parser.GrenadeSignals());
        const bb_player_state *self = recorder != 0 ? FindPlayer(snapshot, recorder) : nullptr;
        if (self == nullptr) {
            continue;
        }

        // The dead carry none; the client hears so only as it spawns again.
        GrenadeCarry carry;
        carry.time = snapshot.time;
        if ((self->flags & BB_PLAYER_ALIVE) != 0) {
            std::copy(parser.Game().grenades.begin(), parser.Game().grenades.end(), carry.counts.begin());
        }

        if (grenades.carries.empty() || grenades.carries.back().counts != carry.counts) {
            grenades.carries.push_back(carry);
        }
    }

    grenades.recorderEntity = parser.Spectator() ? 0 : parser.RecorderEntity();
    collect();
    return error.empty();
}

std::vector<std::uint8_t> SerializeGrenades(const GrenadeFile &grenades) {
    std::vector<std::uint8_t> bytes(GrenadeHeaderBytes + GrenadeThrowBytes * grenades.throws.size()
        + GrenadeCarryBytes * grenades.carries.size());
    std::size_t at = sizeof(GrenadeMagic);
    const auto put = [&bytes, &at](std::uint32_t value) {
        PutU32(bytes, at, value);
        at += sizeof(value);
    };
    const auto putFloat = [&bytes, &at](float value) {
        PutF32(bytes, at, value);
        at += sizeof(value);
    };
    const auto putVector = [&bytes, &at](const bb_vec3 &value) {
        PutVec3(bytes, at, value);
        at += 3 * sizeof(float);
    };

    std::memcpy(bytes.data(), GrenadeMagic, sizeof(GrenadeMagic));
    put(GrenadeFileVersion);
    put(static_cast<std::uint32_t>(GrenadeHeaderBytes));
    // Always leave room for the terminator.
    const std::size_t length = std::min(grenades.mapName.size(), GrenadeMapNameBytes - 1);
    std::memcpy(bytes.data() + at, grenades.mapName.data(), length);
    at += GrenadeMapNameBytes;
    put(static_cast<std::uint32_t>(grenades.netProtocol));
    put(static_cast<std::uint32_t>(grenades.recorderEntity));
    put(grenades.mapCrc);
    put(static_cast<std::uint32_t>(grenades.throws.size()));
    put(static_cast<std::uint32_t>(grenades.carries.size()));
    put(0);
    for (const GrenadeThrow &thrown : grenades.throws) {
        putFloat(thrown.thrownAt);
        putFloat(thrown.burstAt);
        put(static_cast<std::uint32_t>(thrown.weaponId));
        put(static_cast<std::uint32_t>(thrown.thrower));
        put(static_cast<std::uint32_t>(thrown.team));
        put(thrown.flags);
        putFloat(thrown.timeRemaining);
        put(thrown.entity);
        putVector(thrown.origin);
        putVector(thrown.velocity);
        putVector(thrown.view);
        putVector(thrown.burst);
    }

    for (const GrenadeCarry &carry : grenades.carries) {
        putFloat(carry.time);
        for (const std::int32_t count : carry.counts) {
            put(static_cast<std::uint32_t>(count));
        }
    }

    return bytes;
}

bool ParseGrenades(const std::vector<std::uint8_t> &bytes, GrenadeFile &grenades, std::string &error) {
    grenades = GrenadeFile();
    ByteReader reader(bytes.data(), bytes.size());
    char magic[sizeof(GrenadeMagic)] {};
    if (!reader.ReadBytes(magic, sizeof(magic)) || std::memcmp(magic, GrenadeMagic, sizeof(magic)) != 0
        || reader.ReadU32() != GrenadeFileVersion || reader.ReadU32() != GrenadeHeaderBytes) {
        error = "not a grenade file of this version";
        return false;
    }

    char name[GrenadeMapNameBytes] {};
    reader.ReadBytes(name, sizeof(name));
    name[sizeof(name) - 1] = '\0';
    grenades.mapName = name;
    grenades.netProtocol = reader.ReadS32();
    grenades.recorderEntity = reader.ReadS32();
    grenades.mapCrc = reader.ReadU32();
    const std::uint64_t throws = reader.ReadU32();
    const std::uint64_t carries = reader.ReadU32();
    reader.ReadU32();
    if (reader.Overflowed() || reader.Remaining() != throws * GrenadeThrowBytes + carries * GrenadeCarryBytes) {
        error = "the grenade file is cut short";
        return false;
    }

    grenades.throws.resize(static_cast<std::size_t>(throws));
    for (GrenadeThrow &thrown : grenades.throws) {
        thrown.thrownAt = reader.ReadF32();
        thrown.burstAt = reader.ReadF32();
        thrown.weaponId = reader.ReadS32();
        thrown.thrower = reader.ReadS32();
        thrown.team = reader.ReadS32();
        thrown.flags = reader.ReadU32();
        thrown.timeRemaining = reader.ReadF32();
        thrown.entity = reader.ReadU32();
        thrown.origin = ReadVec3(reader);
        thrown.velocity = ReadVec3(reader);
        thrown.view = ReadVec3(reader);
        thrown.burst = ReadVec3(reader);
    }

    grenades.carries.resize(static_cast<std::size_t>(carries));
    for (GrenadeCarry &carry : grenades.carries) {
        carry.time = reader.ReadF32();
        for (std::int32_t &count : carry.counts) {
            count = reader.ReadS32();
        }
    }

    return true;
}

} // namespace cse::botbrain::demo
