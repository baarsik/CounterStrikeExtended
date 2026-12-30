#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "vec3.h"

namespace cse::botbrain {

class NavGraph;

// A map's ladders beyond these get no links; the map with the most has 16.
constexpr std::size_t MaxLadders = 128;
// Where a ladder has room for a climber is looked for at heights this far
// apart, farther on ladders that would take more tests than this.
constexpr float LadderProbeSpacing = 16.0f;
constexpr int MaxLadderProbes = 64;

// A func_ladder: its box in the world.
struct LadderShape {
    Vec3 mins;
    Vec3 maxs;
    // On which side of the box a climber hangs, along the axis FacesX names: 1
    // for the higher coordinate, -1 for the lower one, 0 when both sides have
    // as much room.
    int front = 0;
    // Of a box as thick as it is wide: whether a climber has more room before
    // its sides along x.
    bool roomierX = false;
    // How much farther inside the box the climbed face is at the top than at the bottom: 0
    // for an upright ladder.
    float lean = 0.0f;

    // The ladder's face looks along the axis its box is thinner in.
    bool FacesX() const {
        return IsSquare() ? roomierX : maxs.x - mins.x < maxs.y - mins.y;
    }

    bool IsSquare() const {
        constexpr float Slack = 1.0f;
        const float difference = (maxs.x - mins.x) - (maxs.y - mins.y);
        return difference <= Slack && difference >= -Slack;
    }

    // At how many places on each side of a ladder this high, above the lowest
    // one, room for a climber is looked for.
    static int Probes(float height) {
        return 1 + static_cast<int>(std::min(height / LadderProbeSpacing, static_cast<float>(MaxLadderProbes - 1)));
    }
};

enum class LadderMotion : std::uint8_t {
    Still,
    Up,
    Down,
};

// A player on a ladder, also one that stands on the ground and touches it.
struct LadderPlayer {
    int entity = 0;
    int team = 0;
    // The one of the graph's Ladders() it is on.
    int ladder = 0;
    Vec3 feet;
    LadderMotion motion = LadderMotion::Still;
    // When it last became Still.
    float stillSince = 0.0f;
    // Off the ground.
    bool hangs = false;
    // How much of the ladder is left the way it moves.
    float left = 0.0f;
};

// Who wants to climb which ladder, from where and for about how long.
struct LadderRequest {
    int entity = 0;
    int team = 0;
    int ladder = 0;
    bool up = false;
    Vec3 entry;
    float climbSeconds = 0.0f;
};

struct LadderReply {
    bool go = false;
    // How many wait to climb the same way before it.
    int ahead = 0;
    // In about how many seconds its turn comes, when it cannot go.
    float freeIn = 0.0f;
};

// A bot's place in the line for a ladder, or its turn on it.
struct LadderTurn {
    int entity = 0;
    int team = 0;
    int ladder = 0;
    bool up = false;
    float climbSeconds = 0.0f;
    // Since when it waits, and when it last asked.
    float since = 0.0f;
    float lastAsked = 0.0f;
    bool granted = false;
    // It has got onto the ladder since.
    bool mounted = false;
    // When it got its turn or, later, was last on the ladder.
    float usedAt = 0.0f;
};

// One that got its turn and is not on the ladder for this long goes to the end of
// the line, also when it was on it before: it may have got off at a floor half
// way. From where bots wait it takes half a second to get on.
constexpr float MountSeconds = 2.0f;

// Who of a team climbs a ladder when, so that its bots do not meet on one. Those
// that go the same way follow each other; of the rest the one that has waited
// longest is next. People and bots that do not ask are waited for where they
// are. Enemies do not count: a bot must not learn of them from its ladder.
class LadderTurns {
public:
    // Where all players are at time.
    void SetPlayers(const NavGraph &graph, const bb_player_state *players, std::size_t count, float time);

    // Whether players were told of lately. Else nobody has to wait.
    bool Active(float time) const;

    // Asks for a turn, or for the one it has to last: repeated in every update,
    // as one not asked for is soon given to others. An entity has one turn, and
    // asking for another ladder or the other way drops it.
    LadderReply Request(const LadderRequest &request, float time);
    void Release(int entity);

    // The nearest teammate on the ladder that is higher than feet, or with up
    // false lower; null for none. The pointer holds until the next change.
    const LadderPlayer *Ahead(int entity, int team, int ladder, const Vec3 &feet, bool up) const;

    // Forgets all turns, not where players are.
    void Clear() {
        m_turns.clear();
    }

    const std::vector<LadderPlayer> &Players() const {
        return m_players;
    }

    const std::vector<LadderTurn> &All() const {
        return m_turns;
    }

private:
    const LadderPlayer *FindPlayer(int entity, int ladder) const;
    // Whether everybody on the ladder leaves room to follow from entry.
    bool HasRoom(const LadderTurn &turn, const Vec3 &entry) const;
    bool MayGo(const LadderTurn &turn, const Vec3 &entry) const;
    LadderReply Wait(const LadderTurn &turn, float time) const;

    std::vector<LadderPlayer> m_players;
    std::vector<LadderTurn> m_turns;
    // Long ago before the first time.
    float m_toldAt = std::numeric_limits<float>::lowest();
};

} // namespace cse::botbrain
