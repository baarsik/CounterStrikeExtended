#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"
#include "map/nav.h"
#include "model.h"
#include "vec3.h"
#include "course_plan.h"

namespace cse::botbrain {

class World;

// A team's coordinator: what the team knows together (where its players
// saw enemies, who died where, where the bomb went down) and where each of
// its players should head next. Players call out what they see; a team
// moves as one. Nothing of it reaches players: it only steers bots.
//
// The coordinator knows no map: it scores each region of whatever map is
// loaded from what lies there and around it (how far it is from the player,
// the objectives and the spawns, who stands, was sent, was seen or died
// there) with one network shared by every region, and draws a destination
// from the scores. Training data and the server compute the same features,
// and any change to them must raise TeamFeatureVersion.
constexpr std::uint32_t TeamFeatureVersion = 3;

// A destination is a player's next stop: the first region it goes on to
// stay in for TeamStaySeconds, its own if it stays there, looking at most
// TeamHorizonSeconds ahead, or where its life or the round ends if that is
// sooner. The region a player is in a set time ahead lies on the way more
// often than at the end of it, and destinations drawn from it shifted
// every few seconds.
constexpr float TeamStaySeconds = 4.0f;
constexpr float TeamHorizonSeconds = 40.0f;
// The coordinator reconsiders its team's destinations this often; training
// data is sampled at the same interval.
constexpr float TeamDecisionSeconds = 2.0f;
// How much of a bot's way tells where it is going, for a plan that goes by it.
constexpr float CourseSeconds = 2.0f;

// Features of the whole round and of the player being sent, the same for
// every region.
constexpr int TeamRoundFeatures = 14;
constexpr int TeamGlobalFeatures = TeamRoundFeatures + WeaponCategoryCount;

// Features of one region, for the player being sent. Distances are walking
// distances; "near" sums weigh things by how near they are (a factor of e
// every TeamNearDistance units), "relative" distances are shares of the
// walk between the two spawns, so maps of every size read alike.
enum TeamRegionFeature : int {
    TeamRegionSelf = 0,           // 1 in the player's own region
    TeamRegionDistance,           // from the player, over TeamDistanceScale, at most 1
    TeamRegionRelativeDistance,   // from the player, relative
    TeamRegionNearObjective,      // to the nearer objective, relative
    TeamRegionFarObjective,       // to the farther objective, relative
    TeamRegionHoldsObjective,     // 1 where an objective's centre lies
    TeamRegionPlantSite,          // to the site the bomb is planted at, relative; 0 until then
    TeamRegionOwnSpawn,           // to the team's spawn, relative
    TeamRegionEnemySpawn,         // to the enemies' spawn, relative
    TeamRegionTeammates,          // live teammates there, over TeamSize
    TeamRegionTeammatesNear,      // live teammates, by nearness, over TeamSize
    TeamRegionAssigned,           // teammates already sent there, over TeamSize
    TeamRegionAssignedNear,       // teammates already sent, by their destination's nearness, over TeamSize
    TeamRegionEnemies,            // enemies last seen there, fading with time
    TeamRegionEnemiesNear,        // enemies last seen, by nearness, fading
    TeamRegionTeamDeaths,         // the team's deaths there this round, fading
    TeamRegionTeamDeathsNear,     // the team's deaths, by nearness, fading
    TeamRegionEnemyDeaths,        // the enemies' deaths there this round, fading
    TeamRegionEnemyDeathsNear,    // the enemies' deaths, by nearness, fading
    TeamRegionFeatures,
};

// The network's input: the global features, then one region's.
constexpr int TeamInputFeatures = TeamGlobalFeatures + TeamRegionFeatures;

// Maps have at most this many regions.
constexpr int MaxTeamRegions = 256;

// Entity indices of players: 1 to 32.
constexpr int TeamEntityCount = 33;

// What one team knows together. Update it with every player's state, in
// order, from a recording or a server; it starts a round when the freeze
// period ends or the round timer is set back.
class TeamMemory {
public:
    explicit TeamMemory(int team = BB_TEAM_TERRORIST) : m_team(team) {
        m_sawEnemyAt.fill(NeverSaw);
    }

    void Reset();

    int Team() const {
        return m_team;
    }

    // Whether a round is under way: it started, and neither team is out.
    bool RoundLive() const {
        return m_live;
    }

    float RoundStart() const {
        return m_roundStart;
    }

    // Takes in where everyone is now: the team spots enemies its players
    // see, and notes deaths and the bomb.
    void Update(const World &world, const bb_player_state *players, std::uint32_t count, const bb_round_state &round,
        float time);

    // Which enemies (bit entity - 1) the player with entity index spotter has
    // noticed: of those the team spots through it, from the next update on, only
    // these. Holds through rounds and Reset, until told again or cleared; everyone
    // else is taken to notice at once. What it hears does not depend on it.
    void SetNoticed(int spotter, std::uint32_t enemies);
    void ClearNoticed(int spotter);

    // The features of players[self], a live player of this team, given the
    // destination regions already chosen for players (one per player, -1
    // for none): TeamGlobalFeatures values in global, and TeamRegionFeatures
    // for each of the world's regions in turn in regions.
    void Describe(const World &world, const bb_player_state *players, std::uint32_t count, std::uint32_t self,
        const int *assigned, float time, float *global, float *regions) const;

    // What the team knows of each live enemy this round, the newer of where
    // a player of the team last saw it and where one heard it fire, in
    // callouts (cleared first), one for each enemy. A sighting carries along
    // where the enemy was heard; one heard later than seen does not say where
    // it was seen.
    void Callouts(std::vector<Callout> &callouts) const;

    // Whether a player of the team saw a live enemy within reach of point, this
    // round and in the last seconds before time. Hearing one does not count.
    bool SawEnemyNear(const Vec3 &point, float reach, float seconds, float time) const;

    // Whether a player of the team saw or heard a live enemy this round, in the last seconds before time.
    bool KnowsEnemy(float seconds, float time) const;

    // Whether this player of the team itself saw a live enemy this round, in the last seconds before time. For a
    // person as for a bot that is what lay in its view and in a clear line, not whether it took note, which the
    // host tells of slow bots alone (SetNoticed).
    bool SawEnemy(int spotter, float seconds, float time) const;

private:
    struct Sighting {
        bool known = false;
        Vec3 position;
        float time = 0.0f;
    };

    struct Death {
        int area = -1;
        int team = 0;
        float time = 0.0f;
    };

    void StartRound(float time);
    // Whether spotter calls out enemy, a valid entity, if it sees it.
    bool HasNoticed(int spotter, int enemy) const;

    int m_team;
    bool m_live = false;
    bool m_hasTime = false;
    bool m_freeze = false;
    float m_lastTime = 0.0f;
    float m_lastRemaining = 0.0f;
    float m_roundStart = 0.0f;
    float m_timeRemaining = 0.0f;
    bool m_planted = false;
    int m_plantSite = -1;
    float m_plantTime = 0.0f;
    std::array<Sighting, TeamEntityCount> m_enemies {};
    // Where players of the team heard enemies fire; kept apart from what
    // they saw, which the coordinator's model learned from.
    std::array<Sighting, TeamEntityCount> m_heard {};
    // When each player of the team last saw an enemy itself.
    static constexpr float NeverSaw = -std::numeric_limits<float>::infinity();
    std::array<float, TeamEntityCount> m_sawEnemyAt {};
    static_assert(TeamEntityCount - 1 <= 32, "a mask has a bit for every entity but 0");
    // Of the players told to notice late: which they are, bit entity - 1, and
    // the enemies each has noticed.
    std::uint32_t m_slow = 0;
    std::array<std::uint32_t, TeamEntityCount> m_noticed {};
    std::array<bool, TeamEntityCount> m_alive {};
    std::array<Vec3, TeamEntityCount> m_lastFeet {};
    std::vector<Death> m_deaths;
};

// A coordinator model ("BBTEAM", version 2): a multilayer perceptron from
// the standardized global and region features to one region's logit, for
// any map. tools/botbrain_team_train.py writes it.
constexpr std::uint32_t TeamModelFileVersion = 2;
constexpr std::size_t TeamModelHeaderBytes = 64;

class TeamModel {
public:
    // Reads a model file. On failure the model stays empty.
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);

    bool Loaded() const {
        return !m_layers.empty();
    }

    // The logit of each of count regions, from the global features and
    // each region's features in turn (as TeamMemory::Describe gives them).
    void Evaluate(const float *global, const float *regions, int count, float *logits) const;

private:
    std::vector<float> m_mean;
    std::vector<float> m_scale;
    std::vector<DenseLayer> m_layers;
};

// Sends the players of one team. Every TeamDecisionSeconds it goes through
// the live players in a random order, each seeing where those before it were
// sent, and draws a destination for those that have none, have reached
// theirs or whose destination the model now gives little chance; the others
// keep theirs, as a player keeps to a plan.
class Coordinator {
public:
    explicit Coordinator(int team, std::uint64_t seed = 0) : m_memory(team), m_random(seed) {
        Reset();
    }

    void Reset();

    int Team() const {
        return m_memory.Team();
    }

    // As TeamMemory's.
    void SetNoticed(int spotter, std::uint32_t enemies) {
        m_memory.SetNoticed(spotter, enemies);
    }

    void ClearNoticed(int spotter) {
        m_memory.ClearNoticed(spotter);
    }

    void Update(const World &world, const TeamModel &model, const bb_player_state *players, std::uint32_t count,
        const bb_round_state &round, float time);

    // From now on weighs the regions for the bots it sends by these numbers too: by how much of a bot's last
    // CourseSeconds of way led to each. Null to go by its model alone again, as at first. With quietOnly it goes by
    // its model alone while the team knows of an enemy, too.
    void PlanByCourse(const CoursePlan *plan, bool quietOnly = false);

    // The region the bot with this entity index is sent to, the region a
    // person is taken to be heading for, or -1.
    int Destination(int entity) const;

    // Where the bot with this entity index goes to back up a teammate in a
    // fight, or to trade one who just fell. Returns that teammate's entity
    // index, or 0 when it is not needed. A teammate fights when it fires and
    // saw an enemy within the last second.
    int Support(int entity, Vec3 &feet) const;

    // Late in a round with the bomb not down, a terrorist coordinator sends
    // its bots, the bomb's carrier too, to the bomb site the carrier is
    // nearest: the site's point in feet. False otherwise.
    bool Execute(Vec3 &feet) const;

    // The bomb role (a bb_bomb_role) of the player with this entity index.
    int BombRole(int entity) const;

    // The living hostages not yet rescued and the middles of the rescue zones, for
    // the updates to come; without any, nothing of the errand below happens.
    void SetHostages(const std::vector<bb_hostage> &hostages, const std::vector<Vec3> &rescuePoints);

    // The hostage role (a bb_hostage_role) of the player with this entity index, and
    // in hostage the entity index of the one it fetches, or 0.
    int HostageRole(int entity, int &hostage) const;

    // Whether the player with this entity index stands and waits for hostages that
    // follow it.
    bool WaitsForHostages(int entity) const;

    // Whether the player with this entity index, of a counter-terrorist
    // team, rotates to a bomb site the enemy hit: two or more enemies the
    // team saw or heard within 1000 units' walk of it in the last 5 s. The
    // team's players more than that from it go, all but the one nearest the
    // other site while three or more live, for 20 s after the last such
    // callout or until the bomb is down. Gives the site's point in feet.
    bool Rotate(int entity, Vec3 &feet) const;

    // Once the bomb is down at bomb (feet), whether the player with this
    // entity index holds where it is to regroup before the retake: within
    // 1000 units of the bomb, while fewer than two of its team (or all of
    // them, if fewer live) are within 1300, and while the walk in and the
    // defuse leave time. Gives its feet now in hold.
    bool Retake(int entity, const Vec3 &bomb, float bombSecondsLeft, float defuseSeconds, Vec3 &hold) const;

    const TeamMemory &Memory() const {
        return m_memory;
    }

private:
    // Where a player of the team fought or fell, and when.
    struct Trouble {
        int entity = 0;
        Vec3 feet;
        float time = 0.0f;
    };

    // Where a bot was, and when.
    struct CoursePoint {
        float time = 0.0f;
        Vec3 feet;
    };

    // Goes on with the way of a live bot of the team.
    void FollowCourse(int entity, const Vec3 &feet, float time);
    // Weighs the logits of each region for this bot by its way.
    void WeighByCourse(const World &world, int entity, const Vec3 &feet, std::vector<float> &logits) const;

    void ForgetCalls();
    // The call for help of the player with this entity index, or the end of m_trouble.
    std::vector<Trouble>::const_iterator FindCall(int entity) const;
    void AssignSupport(const bb_player_state *players, std::uint32_t count, float time);
    void PlanExecute(const World &world, const bb_player_state *players, std::uint32_t count,
        const bb_round_state &round);
    void PlanRotation(const World &world, const bb_player_state *players, std::uint32_t count,
        const bb_round_state &round, float time);
    void AssignBombRoles(const World &world, const bb_player_state *players, std::uint32_t count,
        const bb_round_state &round);
    // Walking distance from feet to the goal in slot, at least the straight
    // one, which stands in where the mesh has no way.
    static float SiteDistance(const World &world, int slot, const Vec3 &feet);

    // What a player does about the hostages, and how it waits for its own.
    struct Errand {
        int role = BB_HOSTAGE_ROLE_NONE;
        int hostage = 0;
        int followers = 0;
        bool waits = false;
        float waitSince = 0.0f;
        float walkOnUntil = 0.0f;
    };

    // Walking distances to one hostage.
    struct HostageWalk {
        int entity = 0;
        int area = -1;
        PathField paths;
        // Since when a person is about, who may take it; negative while nobody is.
        float personSince = -1.0f;
    };

    void AssignHostageRoles(const World &world, const bb_player_state *players, std::uint32_t count,
        const bb_round_state &round, float time);
    void UpdateHostageWaits(const bb_player_state *players, std::uint32_t count, float time);
    // Brings m_hostageWalks up to date: one for each hostage, in their order.
    void UpdateHostageWalks(const World &world, const bb_player_state *players, std::uint32_t count, float time);
    void ClearErrands();
    // Whether the hostage at this place in m_hostages is free, and not a person's to
    // take.
    bool IsAvailable(std::size_t hostage, float time) const;
    // The place of a hostage in m_hostages, or the number of them.
    std::size_t FindHostage(int entity) const;
    float WalkToHostage(const World &world, std::size_t hostage, const Vec3 &feet) const;
    float WalkToRescue(const World &world, const Vec3 &feet) const;
    // The region a bot on the errand goes to, or -1.
    int ErrandRegion(const World &world, const Errand &errand, const Vec3 &feet) const;
    bool OnErrand(int entity) const;

    TeamMemory m_memory;
    Random m_random;
    bool m_hasDecision = false;
    float m_lastDecision = 0.0f;
    std::array<int, TeamEntityCount> m_destinations {};
    // How each bot keeps to its destination: when it was chosen, when the
    // bot got there (or -1), and the one before it and when it was left.
    struct Commitment {
        float chosenAt = 0.0f;
        float arrivedAt = -1.0f;
        int previous = -1;
        float previousAt = 0.0f;
    };
    std::array<Commitment, TeamEntityCount> m_commitments {};
    // Where each player was when the round started, or -1, and that start.
    std::array<int, TeamEntityCount> m_startRegions {};
    float m_startRound = 0.0f;
    bool m_hasStart = false;
    std::vector<Trouble> m_trouble;
    std::array<bool, TeamEntityCount> m_wasAlive {};
    // Whom each bot backs up, by entity index, or 0, and when each player last
    // fired in a fight.
    std::array<int, TeamEntityCount> m_helps {};
    std::array<float, TeamEntityCount> m_foughtAt {};
    // The bomb site of this round's execute (a GoalSlot), or -1, and its point.
    int m_executeSite = -1;
    bool m_executing = false;
    Vec3 m_executeFeet;
    // The site the enemy hit (a GoalSlot) or -1, until when the team rotates
    // there, and who goes.
    int m_rotateSite = -1;
    float m_rotateUntil = 0.0f;
    Vec3 m_rotateFeet;
    std::array<bool, TeamEntityCount> m_rotating {};
    // Each player's bomb role, where the dropped bomb lay at the last
    // update, and whether the team saw it there.
    std::array<int, TeamEntityCount> m_bombRoles {};
    bool m_bombLoose = false;
    Vec3 m_looseBomb;
    bool m_bombSeen = false;
    // The hostages and rescue zones as last told, the walks to them, and each
    // player's errand.
    std::vector<bb_hostage> m_hostages;
    std::vector<Vec3> m_rescuePoints;
    std::vector<HostageWalk> m_hostageWalks;
    PathField m_rescuePaths;
    std::array<Errand, TeamEntityCount> m_errands {};
    // The numbers of PlanByCourse, and the last CourseSeconds of each bot's way, the oldest point first.
    bool m_plansByCourse = false;
    bool m_courseQuietOnly = false;
    CoursePlan m_coursePlan {};
    std::array<std::vector<CoursePoint>, TeamEntityCount> m_courses;
    // The team's live players at the last update: entity index and feet.
    std::vector<std::pair<int, Vec3>> m_teamFeet;
};

} // namespace cse::botbrain
