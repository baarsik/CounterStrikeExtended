#pragma once

#include <cstdint>
#include <vector>

#include "botbrain/botbrain.h"

#include "features.h"
#include "map/navgraph.h"
#include "vec3.h"

namespace cse::botbrain {

class World;

// What a lookout knows of one moment: where the bot, which no flash has
// blinded, is and goes, where the eyes of its live teammates that can see are
// and what its team knows of enemies.
struct LookoutInput {
    int team = 0;
    float time = 0.0f;
    Vec3 eye;
    Vec3 velocity;
    // The bot's way: the points ahead from next on.
    const std::vector<NavWaypoint> *way = nullptr;
    std::size_t next = 0;
    std::vector<Vec3> teammateEyes;
    std::vector<Callout> callouts;
    // Enemies the bot has in sight and has not noticed, bit entity - 1: of them
    // only where they were heard counts, in the middle of the area there.
    std::uint32_t pending = 0;
};

// Where a bot checks for enemies while none is in sight. Players moving
// through places nobody has cleared hold their crosshair where enemies would
// show up: the corner ahead, the doorway beside them, the spot a teammate
// called. A lookout scores what the bot can see of the places its team knows
// enemies to be and of the places the map's threats say enemies are first
// seen from where the bot stands and from the way ahead, the nearer ahead the
// more. A place a teammate near it can see is covered, and one the bot has
// looked at for a while counts as checked for some seconds, so the bot moves
// on to the next angle as players clear one after another.
// Where an enemy standing at enemyFeet would come into the sight of a
// player whose eyes are at eye and feet at feet: the enemy's head when the
// player sees it from there, else the farthest point the player sees along
// the walk between them, at head height. Players expecting an enemy hold
// their crosshair on the corner it would come round, not on the wall
// between them. False when the map has no way between them.
bool AppearancePoint(const World &world, const Vec3 &eye, const Vec3 &feet, const Vec3 &enemyFeet, Vec3 &point);

// What a bot with no enemy about knows of the moment, for choosing which of
// its area's threat places to watch.
struct ThreatWatchInput {
    int team = 0;
    float time = 0.0f;
    // When the round's fighting started, negative when unknown.
    float roundStart = -1.0f;
    const bb_player_state *self = nullptr;
    // Of live teammates that no flash has blinded.
    std::vector<Vec3> teammateEyes;
    // Places farther than this off the crosshair are not watched.
    float maxDegrees = 180.0f;
};

// Whether an enemy of team's could be standing with its head at head, seconds
// after the round's fighting started, having run there from its spawn. True
// where that cannot be told: before the start, or without a spawn or a way.
bool EnemyCanHaveReached(const World &world, int team, const Vec3 &head, float seconds);

// The threat place of the bot's area to watch, as players do: the one
// nearest its crosshair, a place in its line of sight counting as nearer,
// among those an enemy could be at and within maxDegrees of the crosshair.
// An enemy cannot yet have walked from its
// spawn to a place early in the round, a place a teammate near it sees is
// covered, and a running player does not check behind. The place's point,
// the mean head position of the enemies first seen in a region, can lie in a
// wall or between floors; the point returned is on the ground of the
// navigation area nearest it, at head height. False for none.
bool ThreatToWatch(const World &world, const ThreatWatchInput &input, float minShare, Vec3 &point);

class Lookout {
public:
    void Reset();

    // Ends the watch of the current place, which does not count as checked for
    // it: the bot can no longer see it. What was checked before stays so.
    void Stop();

    // The point to look at now, false for none worth checking: the bot looks
    // where it would.
    bool Update(const World &world, const LookoutInput &input, Vec3 &point);

private:
    struct Checked {
        Vec3 point;
        float until = 0.0f;
    };

    struct Candidate {
        Vec3 point;
        float score = 0.0f;
    };

    void Collect(const World &world, const LookoutInput &input, std::vector<Candidate> &candidates) const;
    bool WasChecked(const Vec3 &point, float time) const;

    std::vector<Checked> m_checked;
    bool m_watching = false;
    Vec3 m_point;
    float m_score = 0.0f;
    float m_since = 0.0f;
};

} // namespace cse::botbrain
