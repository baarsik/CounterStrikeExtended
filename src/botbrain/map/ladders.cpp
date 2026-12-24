#include "map/ladders.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "map/navgraph.h"

namespace cse::botbrain {

namespace {

// As many players as a server can have, and turns for them.
constexpr std::size_t MaxPlayers = 32;
// A turn not asked for this long is gone: its bot died, left or went elsewhere.
// Bots ask at every command, 10 to 40 ms apart.
constexpr float TurnGone = 0.5f;
// Without word of the players for this long nobody has to wait.
constexpr float ToldSeconds = 0.5f;
// A climber slower than this stands.
constexpr float StillSpeed = 20.0f;
// One follows another on a ladder this far behind: a body, and what it climbs in
// a tenth of a second. One in twenty players follows closer.
constexpr float ClimbGap = 100.0f;
// About how fast players climb, how long one that stands there stays at least,
// and how long one takes to get on.
constexpr float ClimbSpeed = 200.0f;
constexpr float LeastStandSeconds = 1.0f;
constexpr float GetOnSeconds = 1.0f;
constexpr float HullHalfWidth = 16.0f;
constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;

bool IsFinite(const Vec3 &value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

// The first ladder that a player touches, or -1.
int LadderAt(const std::vector<LadderShape> &ladders, const Vec3 &origin, float halfHeight) {
    constexpr float Slack = 1.0f;
    const Vec3 reach(HullHalfWidth + Slack, HullHalfWidth + Slack, halfHeight + Slack);
    for (std::size_t index = 0; index < ladders.size(); index++) {
        const Vec3 low = ladders[index].mins - reach;
        const Vec3 high = ladders[index].maxs + reach;
        if (origin.x >= low.x && origin.x <= high.x && origin.y >= low.y && origin.y <= high.y && origin.z >= low.z
            && origin.z <= high.z) {
            return static_cast<int>(index);
        }
    }

    return -1;
}

// How far feet at height are from a place in the direction of a climb.
float Beyond(float height, float from, bool up) {
    return up ? height - from : from - height;
}

bool IsSameLine(const LadderTurn &left, const LadderTurn &right) {
    return left.entity != right.entity && left.team == right.team && left.ladder == right.ladder;
}

// Whether a turn is waited for longer; of equals the lower entity's.
bool IsOlder(const LadderTurn &left, const LadderTurn &right) {
    return left.since != right.since ? left.since < right.since : left.entity < right.entity;
}

} // namespace

void LadderTurns::SetPlayers(const NavGraph &graph, const bb_player_state *players, std::size_t count, float time) {
    std::vector<LadderPlayer> found;
    for (std::size_t index = 0; index < count && found.size() < MaxPlayers; index++) {
        const bb_player_state &state = players[index];
        const Vec3 origin = ToVec3(state.origin);
        const Vec3 velocity = ToVec3(state.velocity);
        const bool plays = state.team == BB_TEAM_TERRORIST || state.team == BB_TEAM_CT;
        constexpr std::uint32_t Climbs = BB_PLAYER_ALIVE | BB_PLAYER_ON_LADDER;
        if (!plays || (state.flags & Climbs) != Climbs || !IsFinite(origin) || !IsFinite(velocity)) {
            continue;
        }

        const float half = (state.flags & BB_PLAYER_DUCKING) != 0 ? DuckingHalfHeight : StandingHalfHeight;
        LadderPlayer player;
        player.ladder = LadderAt(graph.Ladders(), origin, half);
        if (player.ladder < 0) {
            continue;
        }

        player.entity = state.entity_index;
        player.team = state.team;
        player.feet = origin - Vec3(0.0f, 0.0f, half);
        player.hangs = (state.flags & BB_PLAYER_ON_GROUND) == 0;
        player.stillSince = time;
        const LadderShape &ladder = graph.Ladders()[static_cast<std::size_t>(player.ladder)];
        if (velocity.z >= StillSpeed) {
            player.motion = LadderMotion::Up;
            player.left = std::max(ladder.maxs.z - player.feet.z, 0.0f);
        } else if (velocity.z <= -StillSpeed) {
            player.motion = LadderMotion::Down;
            player.left = std::max(player.feet.z - ladder.mins.z, 0.0f);
        } else {
            const LadderPlayer *before = FindPlayer(player.entity, player.ladder);
            if (before != nullptr && before->motion == LadderMotion::Still && before->stillSince <= time) {
                player.stillSince = before->stillSince;
            }
        }

        found.push_back(player);
    }

    m_players = std::move(found);
    m_toldAt = time;
}

bool LadderTurns::Active(float time) const {
    return time >= m_toldAt && time - m_toldAt <= ToldSeconds;
}

LadderReply LadderTurns::Request(const LadderRequest &request, float time) {
    m_turns.erase(std::remove_if(m_turns.begin(), m_turns.end(),
                      [&request, time](const LadderTurn &turn) {
                          const bool gone = !(time >= turn.lastAsked && time - turn.lastAsked <= TurnGone);
                          const bool same =
                              turn.team == request.team && turn.ladder == request.ladder && turn.up == request.up;
                          return gone || (turn.entity == request.entity && !same);
                      }),
        m_turns.end());
    auto place = std::find_if(m_turns.begin(), m_turns.end(),
        [&request](const LadderTurn &turn) { return turn.entity == request.entity; });
    if (place == m_turns.end()) {
        if (m_turns.size() >= MaxPlayers) {
            return LadderReply();
        }

        place = m_turns.insert(m_turns.end(), LadderTurn());
        place->entity = request.entity;
        place->team = request.team;
        place->ladder = request.ladder;
        place->up = request.up;
        place->since = time;
    }

    LadderTurn &turn = *place;
    turn.lastAsked = time;
    turn.climbSeconds = request.climbSeconds;
    const LadderPlayer *self = FindPlayer(request.entity, request.ladder);
    if (turn.granted && self != nullptr) {
        turn.mounted = true;
        turn.usedAt = time;
    } else if (turn.granted && time - turn.usedAt >= MountSeconds) {
        turn.granted = false;
        turn.since = time;
    }

    // One that hangs there already does not make room by waiting.
    const bool hangs = self != nullptr && self->hangs;
    if (!turn.granted && (hangs || MayGo(turn, request.entry))) {
        turn.granted = true;
        turn.mounted = hangs;
        turn.usedAt = time;
    }

    return turn.granted ? LadderReply { true, 0, 0.0f } : Wait(turn, time);
}

void LadderTurns::Release(int entity) {
    m_turns.erase(std::remove_if(m_turns.begin(), m_turns.end(),
                      [entity](const LadderTurn &turn) { return turn.entity == entity; }),
        m_turns.end());
}

const LadderPlayer *LadderTurns::Ahead(int entity, int team, int ladder, const Vec3 &feet, bool up) const {
    const LadderPlayer *nearest = nullptr;
    for (const LadderPlayer &player : m_players) {
        const float beyond = Beyond(player.feet.z, feet.z, up);
        if (player.entity != entity && player.team == team && player.ladder == ladder && beyond > 0.0f
            && (nearest == nullptr || beyond < Beyond(nearest->feet.z, feet.z, up))) {
            nearest = &player;
        }
    }

    return nearest;
}

const LadderPlayer *LadderTurns::FindPlayer(int entity, int ladder) const {
    const auto place = std::find_if(m_players.begin(), m_players.end(),
        [entity, ladder](const LadderPlayer &player) { return player.entity == entity && player.ladder == ladder; });
    return place != m_players.end() ? &*place : nullptr;
}

bool LadderTurns::HasRoom(const LadderTurn &turn, const Vec3 &entry) const {
    const LadderMotion along = turn.up ? LadderMotion::Up : LadderMotion::Down;
    return std::all_of(m_players.begin(), m_players.end(), [&](const LadderPlayer &player) {
        if (player.entity == turn.entity || player.team != turn.team || player.ladder != turn.ladder) {
            return true;
        }

        // One that holds still on its turn goes on; one that comes back on it
        // does not.
        const bool goesOn = player.motion == LadderMotion::Still
            && std::any_of(m_turns.begin(), m_turns.end(), [&turn, &player](const LadderTurn &other) {
                   return other.entity == player.entity && IsSameLine(other, turn) && other.granted
                       && other.up == turn.up;
               });
        return Beyond(player.feet.z, entry.z, turn.up) >= ClimbGap && (player.motion == along || goesOn);
    });
}

bool LadderTurns::MayGo(const LadderTurn &turn, const Vec3 &entry) const {
    const bool blocked = std::any_of(m_turns.begin(), m_turns.end(), [&turn](const LadderTurn &other) {
        if (!IsSameLine(other, turn)) {
            return false;
        }

        // Somebody was here before, comes the other way or is just getting on.
        return other.granted ? other.up != turn.up || !other.mounted : IsOlder(other, turn);
    });
    return !blocked && HasRoom(turn, entry);
}

LadderReply LadderTurns::Wait(const LadderTurn &turn, float time) const {
    LadderReply reply;
    for (const LadderPlayer &player : m_players) {
        if (player.entity == turn.entity || player.team != turn.team || player.ladder != turn.ladder) {
            continue;
        }

        // One that stands is expected to stay as long again.
        reply.freeIn += player.motion == LadderMotion::Still ? std::max(time - player.stillSince, LeastStandSeconds)
                                                             : player.left / ClimbSpeed;
    }

    for (const LadderTurn &other : m_turns) {
        if (!IsSameLine(other, turn)) {
            continue;
        }

        if (other.granted) {
            reply.freeIn += other.mounted ? 0.0f : GetOnSeconds;
        } else if (IsOlder(other, turn)) {
            reply.freeIn += other.climbSeconds;
            reply.ahead += other.up == turn.up ? 1 : 0;
        }
    }

    return reply;
}

} // namespace cse::botbrain
