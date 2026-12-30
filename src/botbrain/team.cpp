#include "team.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <tuple>
#include <utility>

#include "features.h"
#include "world.h"

namespace cse::botbrain {

namespace {

constexpr char TeamModelMagic[8] = { 'B', 'B', 'T', 'E', 'A', 'M', '\0', '\0' };
// Header field offsets.
constexpr std::size_t VersionOffset = 8;
constexpr std::size_t HeaderSizeOffset = 12;
constexpr std::size_t FeatureVersionOffset = 16;
constexpr std::size_t GlobalFeaturesOffset = 20;
constexpr std::size_t RegionFeaturesOffset = 24;
constexpr std::size_t LayerCountOffset = 28;
constexpr std::size_t StaySecondsOffset = 32;
constexpr std::size_t DecisionSecondsOffset = 36;
static_assert(DecisionSecondsOffset + sizeof(float) <= TeamModelHeaderBytes);

// A round timer set back by more than this starts a round: recordings of
// spectators carry no freeze period, only the timer the game resets.
constexpr float RoundTimerJump = 30.0f;
// Players spot enemies within this angle of where they look.
constexpr float SpotHalfAngleDegrees = 60.0f;
constexpr float DegreesToRadians = 3.14159265358979f / 180.0f;
// What players know of enemies fades: a sighting this old is forgotten.
constexpr float KnownSeconds = 30.0f;
// Weights of a sighting and a death fall by a factor of e over these times.
constexpr float EnemyFadeSeconds = 10.0f;
constexpr float DeathFadeSeconds = 20.0f;
// Scales that bring times, counts and distances near 0 to 1.
constexpr float RoundScaleSeconds = 120.0f;
constexpr float MaxRoundScale = 2.0f;
constexpr float PlantScaleSeconds = 45.0f;
constexpr float TeamSize = 5.0f;
constexpr float TeamDistanceScale = 4000.0f;
// Things this far away weigh 1/e as much as things in the region.
constexpr float TeamNearDistance = 600.0f;
// Relative distances, as shares of the walk between the spawns, stop here;
// unreachable places read as this far.
constexpr float MaxRelativeDistance = 2.0f;
constexpr float HealthScale = 100.0f;
// A destination the model now gives less than this chance is dropped.
constexpr float KeepChance = 0.05f;
// Players keep to a plan. Drawn afresh each decision, bots changed their
// destination every 7 s, half the time within 6 s of choosing it and one
// change in nine straight back to where they had just meant to go, which
// read as wandering. A new destination is kept this long unless the model
// all but rules it out, a bot that got there stays at least
// TeamStaySeconds, and one is not sent back to the destination it left
// this recently.
constexpr float CommitSeconds = 8.0f;
constexpr float CommitChance = 0.01f;
constexpr float ReturnSeconds = 15.0f;
// A person of the team this near a dropped bomb or a hostage is taken to fetch it.
constexpr float PersonFetchDistance = 500.0f;

// Round feature indices.
enum TeamRoundFeature : int {
    RoundTerrorist = 0,
    RoundCounterTerrorist,
    RoundElapsed,
    RoundRemaining,
    RoundPlanted,
    RoundSincePlant,
    RoundTeamAlive,
    RoundEnemiesAlive,
    RoundEnemiesKnown,
    RoundLastSighting,
    RoundTeamDeaths,
    RoundEnemyDeaths,
    RoundHealth,
    RoundArmor,
    RoundFeatureEnd,
};
static_assert(RoundFeatureEnd == TeamRoundFeatures);

bool OnTeam(const bb_player_state &player) {
    return player.team == BB_TEAM_TERRORIST || player.team == BB_TEAM_CT;
}

bool Alive(const bb_player_state &player) {
    return (player.flags & BB_PLAYER_ALIVE) != 0 && OnTeam(player);
}

bool ValidEntity(int entity) {
    return entity > 0 && entity < TeamEntityCount;
}

bool IsBot(const bb_player_state &player) {
    return (player.flags & BB_PLAYER_BOT) != 0;
}

// The walk over paths from feet to a goal straight units away: at least that, since
// off the mesh a position takes its nearest area's walk, which can be shorter, and
// just that where the mesh has no way.
float WalkDistance(const World &world, const PathField &paths, const Vec3 &feet, float straight) {
    const int area = world.AreaFor(feet);
    const float walk = area >= 0 && !paths.Empty() ? paths.Distance(area) : PathField::Unreachable;
    return std::isfinite(walk) ? std::max(walk, straight) : straight;
}

// The walk from feet in area to a region, to a step of a few units: from feet to the next area on the way and on
// from there. The walk from the area's middle would stay the same while a bot crosses it.
float WalkTo(const World &world, const Region &region, int area, const Vec3 &feet) {
    const float walk = area >= 0 && !region.paths.Empty() ? region.paths.Distance(area) : PathField::Unreachable;
    if (walk == PathField::Unreachable) {
        return walk;
    }

    const int next = region.paths.NextArea(world.Navigation(), area);
    if (next < 0) {
        return std::min(walk, Length(region.point - feet));
    }

    const NavArea &entered = world.Navigation().Areas()[static_cast<std::size_t>(next)];
    const float x = std::clamp(feet.x, entered.lo.x, entered.hi.x);
    const float y = std::clamp(feet.y, entered.lo.y, entered.hi.y);
    return region.paths.Distance(next) + std::hypot(feet.x - x, feet.y - y);
}

Vec3 ViewForward(const bb_player_state &player) {
    const float pitch = player.view_angles.x * DegreesToRadians;
    const float yaw = player.view_angles.y * DegreesToRadians;
    return Vec3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch));
}

// Whether spotter, looking where it looks, sees target.
bool Spots(const World &world, const bb_player_state &spotter, const bb_player_state &target) {
    if (Blinded(spotter)) {
        return false;
    }

    const Vec3 eye = EyePosition(spotter);
    const Vec3 toTarget = ToVec3(target.origin) - eye;
    const float distance = Length(toTarget);
    if (distance <= 0.0f) {
        return true;
    }

    const float cosine = Dot(ViewForward(spotter), toTarget) / distance;
    if (cosine < std::cos(SpotHalfAngleDegrees * DegreesToRadians)) {
        return false;
    }

    return SeesPlayerFrom(world, eye, target);
}

float Fade(float age, float seconds) {
    return std::exp(-std::max(age, 0.0f) / seconds);
}

class Cursor {
public:
    Cursor(const std::uint8_t *data, std::size_t size) : m_data(data), m_size(size) {
    }

    bool Has(std::size_t bytes) const {
        return bytes <= m_size - m_position;
    }

    std::uint32_t U32() {
        std::uint32_t value = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            value |= static_cast<std::uint32_t>(m_data[m_position++]) << shift;
        }

        return value;
    }

    float F32() {
        const std::uint32_t bits = U32();
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    bool Floats(std::size_t count, std::vector<float> &values) {
        values.resize(count);
        bool finite = true;
        for (float &value : values) {
            value = F32();
            finite = finite && std::isfinite(value);
        }

        return finite;
    }

    void Seek(std::size_t position) {
        m_position = position;
    }

    std::size_t Position() const {
        return m_position;
    }

    std::size_t Size() const {
        return m_size;
    }

private:
    const std::uint8_t *m_data;
    std::size_t m_size;
    std::size_t m_position = 0;
};

} // namespace

void TeamMemory::Reset() {
    m_live = false;
    m_hasTime = false;
    m_freeze = false;
    m_lastTime = 0.0f;
    m_lastRemaining = 0.0f;
    m_roundStart = 0.0f;
    m_timeRemaining = 0.0f;
    m_planted = false;
    m_plantSite = -1;
    m_plantTime = 0.0f;
    m_enemies.fill(Sighting());
    m_heard.fill(Sighting());
    m_sawEnemyAt.fill(NeverSaw);
    m_alive.fill(false);
    m_lastFeet.fill(Vec3());
    m_deaths.clear();
}

void TeamMemory::SetNoticed(int spotter, std::uint32_t enemies) {
    if (ValidEntity(spotter)) {
        m_slow |= EntityBit(spotter);
        m_noticed[static_cast<std::size_t>(spotter)] = enemies;
    }
}

void TeamMemory::ClearNoticed(int spotter) {
    if (ValidEntity(spotter)) {
        m_slow &= ~EntityBit(spotter);
    }
}

bool TeamMemory::HasNoticed(int spotter, int enemy) const {
    return !ValidEntity(spotter) || (m_slow & EntityBit(spotter)) == 0
        || (m_noticed[static_cast<std::size_t>(spotter)] & EntityBit(enemy)) != 0;
}

void TeamMemory::StartRound(float time) {
    m_live = true;
    m_roundStart = time;
    m_planted = false;
    m_plantSite = -1;
    m_plantTime = 0.0f;
    m_enemies.fill(Sighting());
    m_heard.fill(Sighting());
    m_sawEnemyAt.fill(NeverSaw);
    m_deaths.clear();
}

void TeamMemory::Update(const World &world, const bb_player_state *players, std::uint32_t count,
    const bb_round_state &round, float time) {
    if (m_hasTime && time < m_lastTime) {
        Reset();
    }

    const bool freeze = (round.flags & BB_ROUND_FREEZE_PERIOD) != 0;
    const bool start = m_hasTime
        && ((m_freeze && !freeze) || round.time_remaining > m_lastRemaining + RoundTimerJump);
    m_hasTime = true;
    m_lastTime = time;
    m_freeze = freeze;
    m_lastRemaining = round.time_remaining;
    m_timeRemaining = round.time_remaining;
    if (freeze) {
        m_live = false;
    } else if (start) {
        StartRound(time);
    }

    // Deaths, and where everyone stands.
    int teamAlive = 0;
    int enemiesAlive = 0;
    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        const int entity = player.entity_index;
        if (!ValidEntity(entity)) {
            continue;
        }

        const std::size_t slot = static_cast<std::size_t>(entity);
        const bool alive = Alive(player);
        if (m_live && m_alive[slot] && !alive && OnTeam(player)) {
            m_deaths.push_back({ world.AreaFor(m_lastFeet[slot]), player.team, time });
        }

        m_alive[slot] = alive;
        if (alive) {
            m_lastFeet[slot] = FeetPosition(player);
            (player.team == m_team ? teamAlive : enemiesAlive)++;
        } else if (player.team != m_team) {
            m_enemies[slot].known = false;
            m_heard[slot].known = false;
        }
    }

    if (m_live && (teamAlive == 0 || enemiesAlive == 0)) {
        m_live = false;
    }

    if (!m_live) {
        return;
    }

    // The bomb's site: the objective nearest a live terrorist when it went down.
    const bool planted = (round.flags & BB_ROUND_BOMB_PLANTED) != 0;
    if (planted && !m_planted) {
        float nearest = 0.0f;
        for (std::uint32_t index = 0; index < count; index++) {
            const bb_player_state &player = players[index];
            if (!Alive(player) || player.team != BB_TEAM_TERRORIST) {
                continue;
            }

            for (int site = GoalFirstObjective; site <= GoalSecondObjective; site++) {
                const Goal &goal = world.GoalAt(site);
                const float distance = Length(goal.point - FeetPosition(player));
                if (goal.present && (m_plantSite < 0 || distance < nearest)) {
                    nearest = distance;
                    m_plantSite = site;
                }
            }
        }

        m_plantTime = time;
    } else if (!planted) {
        m_plantSite = -1;
    }

    m_planted = planted;

    // Enemies any player of the team sees now, and who of the team sees one.
    for (std::uint32_t target = 0; target < count; target++) {
        const bb_player_state &enemy = players[target];
        if (!Alive(enemy) || enemy.team == m_team || !ValidEntity(enemy.entity_index)) {
            continue;
        }

        bool seen = false;
        for (std::uint32_t index = 0; index < count; index++) {
            const bb_player_state &spotter = players[index];
            if (!Alive(spotter) || spotter.team != m_team || !HasNoticed(spotter.entity_index, enemy.entity_index)) {
                continue;
            }

            // Sight lines cost time: none is drawn that tells nothing new.
            float *sawAt = ValidEntity(spotter.entity_index)
                ? &m_sawEnemyAt[static_cast<std::size_t>(spotter.entity_index)] : nullptr;
            const bool known = seen && (sawAt == nullptr || *sawAt == time);
            if (known || !Spots(world, spotter, enemy)) {
                continue;
            }

            seen = true;
            if (sawAt != nullptr) {
                *sawAt = time;
            }
        }

        if (seen) {
            m_enemies[static_cast<std::size_t>(enemy.entity_index)] = { true, FeetPosition(enemy), time };
        }
    }

    // Enemies a player of the team hears fire. Gunfire in Half-Life's sound
    // falls silent at 1 / (0.8 * 0.001) units, its normal attenuation.
    constexpr float HearingDistance = 1250.0f;
    for (std::uint32_t target = 0; target < count; target++) {
        const bb_player_state &enemy = players[target];
        if (!Alive(enemy) || enemy.team == m_team || !ValidEntity(enemy.entity_index)
            || (enemy.flags & BB_PLAYER_FIRING) == 0) {
            continue;
        }

        for (std::uint32_t index = 0; index < count; index++) {
            const bb_player_state &listener = players[index];
            if (Alive(listener) && listener.team == m_team
                && Length(ToVec3(enemy.origin) - ToVec3(listener.origin)) <= HearingDistance) {
                m_heard[static_cast<std::size_t>(enemy.entity_index)] = { true, FeetPosition(enemy), time };
                break;
            }
        }
    }
}

void TeamMemory::Callouts(std::vector<Callout> &callouts) const {
    callouts.clear();
    if (!m_live) {
        return;
    }

    for (int entity = 1; entity < TeamEntityCount; entity++) {
        const Sighting &seen = m_enemies[static_cast<std::size_t>(entity)];
        const Sighting &heard = m_heard[static_cast<std::size_t>(entity)];
        const bool sighting = !heard.known || (seen.known && seen.time >= heard.time);
        const Sighting &latest = sighting ? seen : heard;
        if (!latest.known) {
            continue;
        }

        Callout callout;
        callout.entity = entity;
        callout.position = latest.position;
        callout.time = latest.time;
        callout.heard = !sighting;
        if (sighting && heard.known) {
            callout.alsoHeard = true;
            callout.heardPosition = heard.position;
            callout.heardTime = heard.time;
        }

        callouts.push_back(callout);
    }
}

bool TeamMemory::SawEnemyNear(const Vec3 &point, float reach, float seconds, float time) const {
    if (!m_live) {
        return false;
    }

    return std::any_of(m_enemies.begin(), m_enemies.end(), [&](const Sighting &seen) {
        return seen.known && time - seen.time <= seconds && Length(seen.position - point) <= reach;
    });
}

bool TeamMemory::KnowsEnemy(float seconds, float time) const {
    const auto recent = [&](const Sighting &sighting) {
        return sighting.known && time - sighting.time <= seconds;
    };
    return m_live
        && (std::any_of(m_enemies.begin(), m_enemies.end(), recent)
            || std::any_of(m_heard.begin(), m_heard.end(), recent));
}

bool TeamMemory::SawEnemy(int spotter, float seconds, float time) const {
    return m_live && ValidEntity(spotter) && time - m_sawEnemyAt[static_cast<std::size_t>(spotter)] <= seconds;
}

void TeamMemory::Describe(const World &world, const bb_player_state *players, std::uint32_t count, std::uint32_t self,
    const int *assigned, float time, float *global, float *regionFeatures) const {
    const int regions = world.RegionCount();
    std::fill(global, global + TeamGlobalFeatures, 0.0f);
    std::fill(regionFeatures, regionFeatures + static_cast<std::size_t>(std::max(regions, 0)) * TeamRegionFeatures,
        0.0f);
    if (self >= count || regions <= 0) {
        return;
    }

    auto at = [&](int region, int feature) -> float & {
        return regionFeatures[static_cast<std::size_t>(region) * TeamRegionFeatures + feature];
    };

    // Walking distance from a region to an area; unreachable is infinite.
    auto distance = [&](int region, int area) {
        return area >= 0 ? world.RegionAt(region).paths.Distance(area) : std::numeric_limits<float>::infinity();
    };

    auto nearness = [](float walk) {
        return std::isfinite(walk) ? std::exp(-walk / TeamNearDistance) : 0.0f;
    };

    // The map's scale: the walk between the spawns.
    const Goal &ownSpawn = world.GoalAt(m_team == BB_TEAM_TERRORIST ? GoalTerroristSpawn : GoalCounterTerroristSpawn);
    const Goal &enemySpawn =
        world.GoalAt(m_team == BB_TEAM_TERRORIST ? GoalCounterTerroristSpawn : GoalTerroristSpawn);
    const int ownSpawnArea = ownSpawn.present ? world.AreaFor(ownSpawn.point) : -1;
    const int enemySpawnArea = enemySpawn.present ? world.AreaFor(enemySpawn.point) : -1;
    float mapScale = ownSpawn.present && enemySpawnArea >= 0 ? ownSpawn.paths.Distance(enemySpawnArea) : 0.0f;
    if (!std::isfinite(mapScale) || mapScale <= 0.0f) {
        mapScale = TeamDistanceScale;
    }

    auto relative = [&](float walk) {
        return std::isfinite(walk) ? std::min(walk / mapScale, MaxRelativeDistance) : MaxRelativeDistance;
    };

    const bb_player_state &me = players[self];
    global[RoundTerrorist] = m_team == BB_TEAM_TERRORIST ? 1.0f : 0.0f;
    global[RoundCounterTerrorist] = m_team == BB_TEAM_CT ? 1.0f : 0.0f;
    global[RoundElapsed] = std::clamp((time - m_roundStart) / RoundScaleSeconds, 0.0f, MaxRoundScale);
    global[RoundRemaining] = std::clamp(m_timeRemaining / RoundScaleSeconds, 0.0f, MaxRoundScale);
    global[RoundPlanted] = m_planted ? 1.0f : 0.0f;
    global[RoundSincePlant] = m_planted ? std::clamp((time - m_plantTime) / PlantScaleSeconds, 0.0f, 1.0f) : 0.0f;
    global[RoundHealth] = std::clamp(me.health / HealthScale, 0.0f, 1.0f);
    global[RoundArmor] = std::clamp(me.armor / HealthScale, 0.0f, 1.0f);
    global[TeamRoundFeatures + WeaponCategoryOf(me.weapon_id)] = 1.0f;

    // Where the map's places are, as areas.
    const int selfArea = world.AreaFor(FeetPosition(me));
    const int selfRegion = world.RegionOfArea(selfArea);
    std::array<int, GoalSecondObjective + 1> objectiveAreas {};
    std::array<int, GoalSecondObjective + 1> objectiveRegions {};
    for (int site = GoalFirstObjective; site <= GoalSecondObjective; site++) {
        const Goal &goal = world.GoalAt(site);
        objectiveAreas[static_cast<std::size_t>(site)] = goal.present ? world.AreaFor(goal.point) : -1;
        objectiveRegions[static_cast<std::size_t>(site)] = goal.present ? world.RegionFor(goal.point) : -1;
    }

    const int plantArea = m_planted && m_plantSite >= GoalFirstObjective && m_plantSite <= GoalSecondObjective
        ? objectiveAreas[static_cast<std::size_t>(m_plantSite)]
        : -1;
    for (int region = 0; region < regions; region++) {
        const float walk = distance(region, selfArea);
        at(region, TeamRegionSelf) = region == selfRegion ? 1.0f : 0.0f;
        at(region, TeamRegionDistance) = std::isfinite(walk) ? std::min(walk / TeamDistanceScale, 1.0f) : 1.0f;
        at(region, TeamRegionRelativeDistance) = relative(walk);
        float nearer = std::numeric_limits<float>::infinity();
        float farther = -1.0f;
        for (int site = GoalFirstObjective; site <= GoalSecondObjective; site++) {
            const int area = objectiveAreas[static_cast<std::size_t>(site)];
            if (area < 0) {
                continue;
            }

            const float toSite = distance(region, area);
            nearer = std::min(nearer, toSite);
            farther = std::max(farther, std::isfinite(toSite) ? toSite : mapScale * MaxRelativeDistance);
            if (objectiveRegions[static_cast<std::size_t>(site)] == region) {
                at(region, TeamRegionHoldsObjective) = 1.0f;
            }
        }

        at(region, TeamRegionNearObjective) = relative(nearer);
        at(region, TeamRegionFarObjective) = farther >= 0.0f ? relative(farther) : MaxRelativeDistance;
        at(region, TeamRegionPlantSite) = plantArea >= 0 ? relative(distance(region, plantArea)) : 0.0f;
        at(region, TeamRegionOwnSpawn) = relative(distance(region, ownSpawnArea));
        at(region, TeamRegionEnemySpawn) = relative(distance(region, enemySpawnArea));
    }

    // Adds weight at an area: to its region, and to every region by nearness.
    auto spread = [&](int area, float weight, int inside, int near) {
        if (area < 0 || weight == 0.0f) {
            return;
        }

        const int home = world.RegionOfArea(area);
        for (int region = 0; region < regions; region++) {
            if (region == home) {
                at(region, inside) += weight;
            }

            at(region, near) += weight * nearness(distance(region, area));
        }
    };

    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (!Alive(player)) {
            continue;
        }

        if (player.team != m_team) {
            global[RoundEnemiesAlive] += 1.0f / TeamSize;
            continue;
        }

        global[RoundTeamAlive] += 1.0f / TeamSize;
        if (index == self) {
            continue;
        }

        spread(world.AreaFor(FeetPosition(player)), 1.0f / TeamSize, TeamRegionTeammates, TeamRegionTeammatesNear);
        if (assigned != nullptr && assigned[index] >= 0 && assigned[index] < regions) {
            const int area = world.AreaFor(world.RegionAt(assigned[index]).point);
            spread(area, 1.0f / TeamSize, TeamRegionAssigned, TeamRegionAssignedNear);
        }
    }

    float latest = KnownSeconds;
    for (int entity = 1; entity < TeamEntityCount; entity++) {
        const Sighting &sighting = m_enemies[static_cast<std::size_t>(entity)];
        const float age = time - sighting.time;
        if (!sighting.known || !m_alive[static_cast<std::size_t>(entity)] || age > KnownSeconds) {
            continue;
        }

        global[RoundEnemiesKnown] += 1.0f / TeamSize;
        latest = std::min(latest, std::max(age, 0.0f));
        spread(world.AreaFor(sighting.position), Fade(age, EnemyFadeSeconds), TeamRegionEnemies,
            TeamRegionEnemiesNear);
    }

    global[RoundLastSighting] = latest / KnownSeconds;
    for (const Death &death : m_deaths) {
        const bool ours = death.team == m_team;
        global[ours ? RoundTeamDeaths : RoundEnemyDeaths] += 1.0f / TeamSize;
        spread(death.area, Fade(time - death.time, DeathFadeSeconds),
            ours ? TeamRegionTeamDeaths : TeamRegionEnemyDeaths,
            ours ? TeamRegionTeamDeathsNear : TeamRegionEnemyDeathsNear);
    }
}

bool TeamModel::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    m_mean.clear();
    m_scale.clear();
    m_layers.clear();
    if (data == nullptr || size < TeamModelHeaderBytes
        || std::memcmp(data, TeamModelMagic, sizeof(TeamModelMagic)) != 0) {
        error = "not a bot brain coordinator file";
        return false;
    }

    Cursor cursor(data, size);
    cursor.Seek(VersionOffset);
    const std::uint32_t version = cursor.U32();
    cursor.Seek(HeaderSizeOffset);
    const std::uint32_t headerBytes = cursor.U32();
    cursor.Seek(FeatureVersionOffset);
    const std::uint32_t featureVersion = cursor.U32();
    cursor.Seek(GlobalFeaturesOffset);
    const std::uint32_t globalFeatures = cursor.U32();
    cursor.Seek(RegionFeaturesOffset);
    const std::uint32_t regionFeatures = cursor.U32();
    cursor.Seek(LayerCountOffset);
    const std::uint32_t layerCount = cursor.U32();
    cursor.Seek(StaySecondsOffset);
    const float staySeconds = cursor.F32();
    cursor.Seek(DecisionSecondsOffset);
    const float decisionSeconds = cursor.F32();
    if (version != TeamModelFileVersion || headerBytes != TeamModelHeaderBytes) {
        error = "unsupported coordinator file version";
        return false;
    }

    if (featureVersion != TeamFeatureVersion || globalFeatures != static_cast<std::uint32_t>(TeamGlobalFeatures)
        || regionFeatures != static_cast<std::uint32_t>(TeamRegionFeatures) || staySeconds != TeamStaySeconds
        || decisionSeconds != TeamDecisionSeconds) {
        error = "the coordinator was trained for different features";
        return false;
    }

    if (layerCount == 0 || layerCount > MaxModelLayers) {
        error = "unsupported coordinator layer count";
        return false;
    }

    constexpr std::uint32_t InputCount = TeamInputFeatures;
    cursor.Seek(TeamModelHeaderBytes);
    if (!cursor.Has(2 * static_cast<std::size_t>(InputCount) * sizeof(float))
        || !cursor.Floats(InputCount, m_mean) || !cursor.Floats(InputCount, m_scale)) {
        error = "truncated or non-finite coordinator normalization";
        m_mean.clear();
        m_scale.clear();
        return false;
    }

    std::uint32_t inputs = InputCount;
    std::vector<DenseLayer> layers(layerCount);
    std::vector<float> rows;
    for (std::uint32_t index = 0; index < layerCount; index++) {
        DenseLayer &layer = layers[index];
        if (!cursor.Has(2 * sizeof(std::uint32_t))) {
            error = "truncated coordinator layer";
            break;
        }

        layer.inputs = cursor.U32();
        layer.outputs = cursor.U32();
        const bool last = index + 1 == layerCount;
        if (layer.inputs != inputs || layer.outputs == 0 || layer.outputs > MaxModelWidth
            || (last && layer.outputs != 1)) {
            error = "coordinator layer sizes do not chain";
            break;
        }

        const std::size_t weights = static_cast<std::size_t>(layer.inputs) * layer.outputs;
        if (!cursor.Has((weights + layer.outputs) * sizeof(float)) || !cursor.Floats(weights, rows)
            || !cursor.Floats(layer.outputs, layer.bias)) {
            error = "truncated or non-finite coordinator weights";
            break;
        }

        layer.SetWeights(rows);
        inputs = layer.outputs;
    }

    if (error.empty() && cursor.Position() != cursor.Size()) {
        error = "unexpected data after the coordinator";
    }

    if (!error.empty()) {
        m_mean.clear();
        m_scale.clear();
        return false;
    }

    m_layers = std::move(layers);
    return true;
}

void TeamModel::Evaluate(const float *global, const float *regions, int count, float *logits) const {
    if (count <= 0) {
        return;
    }

    std::fill(logits, logits + count, 0.0f);
    if (m_layers.empty()) {
        return;
    }

    // The first layer's sum over the global features is the same for every
    // region.
    const DenseLayer &first = m_layers.front();
    const std::size_t width = first.outputs;
    std::vector<float> shared(first.bias);
    float *sums = shared.data();
    for (std::size_t input = 0; input < static_cast<std::size_t>(TeamGlobalFeatures); input++) {
        const float *weights = first.weights.data() + input * width;
        const float offset = global[input] - m_mean[input];
        const float scale = m_scale[input];
        for (std::size_t output = 0; output < width; output++) {
            sums[output] += weights[output] * offset * scale;
        }
    }

    std::vector<float> standardized(TeamRegionFeatures);
    std::vector<float> current;
    std::vector<float> next;
    for (int region = 0; region < count; region++) {
        const float *features = regions + static_cast<std::size_t>(region) * TeamRegionFeatures;
        for (int column = 0; column < TeamRegionFeatures; column++) {
            const std::size_t input = static_cast<std::size_t>(TeamGlobalFeatures + column);
            standardized[static_cast<std::size_t>(column)] = (features[column] - m_mean[input]) * m_scale[input];
        }

        current.assign(shared.begin(), shared.end());
        first.AddInputs(TeamGlobalFeatures, TeamRegionFeatures, standardized.data(), current.data());
        for (std::size_t index = 1; index < m_layers.size(); index++) {
            // Every layer but the last ends in a ReLU.
            for (float &value : current) {
                value = std::max(value, 0.0f);
            }

            const DenseLayer &layer = m_layers[index];
            next.assign(layer.bias.begin(), layer.bias.end());
            layer.AddInputs(0, layer.inputs, current.data(), next.data());
            std::swap(current, next);
        }

        logits[region] = current.front();
    }
}

void Coordinator::Reset() {
    m_memory.Reset();
    m_hasDecision = false;
    m_lastDecision = 0.0f;
    m_destinations.fill(-1);
    m_commitments.fill(Commitment());
    m_startRegions.fill(-1);
    m_bombRoles.fill(BB_BOMB_ROLE_NONE);
    m_bombLoose = false;
    m_bombSeen = false;
    m_hasStart = false;
    m_wasAlive.fill(false);
    ForgetCalls();
    m_executeSite = -1;
    m_executing = false;
    m_hostages.clear();
    m_rescuePoints.clear();
    ClearErrands();
    for (std::vector<CoursePoint> &course : m_courses) {
        course.clear();
    }
}

void Coordinator::ForgetCalls() {
    m_trouble.clear();
    m_helps.fill(0);
    m_foughtAt.fill(-std::numeric_limits<float>::infinity());
}

std::vector<Coordinator::Trouble>::const_iterator Coordinator::FindCall(int entity) const {
    return std::find_if(m_trouble.begin(), m_trouble.end(),
        [entity](const Trouble &trouble) { return trouble.entity == entity; });
}

void Coordinator::PlanByCourse(const CoursePlan *plan, bool quietOnly) {
    m_plansByCourse = plan != nullptr;
    m_courseQuietOnly = quietOnly;
    m_coursePlan = plan != nullptr ? *plan : CoursePlan {};
    for (std::vector<CoursePoint> &course : m_courses) {
        course.clear();
    }
}

void Coordinator::FollowCourse(int entity, const Vec3 &feet, float time) {
    // Between two updates further apart, in time or space, the bot died or was put elsewhere.
    constexpr float MaxGapSeconds = 1.0f;
    constexpr float MaxStep = 200.0f;
    std::vector<CoursePoint> &course = m_courses[static_cast<std::size_t>(entity)];
    const bool follows = !course.empty() && time >= course.back().time && time - course.back().time <= MaxGapSeconds
        && Length(feet - course.back().feet) <= MaxStep;
    if (!follows || !m_memory.RoundLive()) {
        course.clear();
    }

    course.push_back({ time, feet });
    const auto kept = std::find_if(course.begin() + 1, course.end(), [time](const CoursePoint &point) {
        return time - point.time < CourseSeconds;
    });
    course.erase(course.begin(), kept - 1);
}

void Coordinator::WeighByCourse(const World &world, int entity, const Vec3 &feet, std::vector<float> &logits) const {
    constexpr std::size_t ModelWeight = 0;
    constexpr std::size_t Stood = 1;
    constexpr std::size_t Here = 2;
    constexpr std::size_t StoodHere = 3;
    constexpr std::size_t FirstPart = 4;
    // One that came no farther than this stood.
    constexpr float LeastWay = 60.0f;
    const std::vector<CoursePoint> &course = m_courses[static_cast<std::size_t>(entity)];
    const Vec3 before = course.empty() ? feet : course.front().feet;
    const float went = Length(feet - before);
    const bool stood = went < LeastWay;
    const int here = world.RegionFor(feet);
    const int area = world.AreaFor(feet);
    const int areaBefore = world.AreaFor(before);
    for (std::size_t region = 0; region < logits.size(); region++) {
        std::size_t number = Stood;
        if (static_cast<int>(region) == here) {
            number = stood ? StoodHere : Here;
        } else if (!stood) {
            const Region &there = world.RegionAt(static_cast<int>(region));
            const float from = WalkTo(world, there, areaBefore, before);
            const float to = WalkTo(world, there, area, feet);
            // As good as no way where there is no course.
            std::size_t part = CourseParts / 2;
            if (from != PathField::Unreachable && to != PathField::Unreachable) {
                const float share = std::clamp((from - to) / went, -1.0f, 1.0f);
                part = std::min(static_cast<std::size_t>((share + 1.0f) / 2.0f * static_cast<float>(CourseParts)),
                    CourseParts - 1);
            }

            number = FirstPart + part;
        }

        logits[region] = m_coursePlan[ModelWeight] * logits[region] + m_coursePlan[number];
    }
}

void Coordinator::Update(const World &world, const TeamModel &model, const bb_player_state *players,
    std::uint32_t count, const bb_round_state &round, float time) {
    m_memory.Update(world, players, count, round, time);
    m_teamFeet.clear();
    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (Alive(player) && player.team == m_memory.Team() && ValidEntity(player.entity_index)) {
            m_teamFeet.push_back({ player.entity_index, FeetPosition(player) });
            if (m_plansByCourse && IsBot(player)) {
                FollowCourse(player.entity_index, FeetPosition(player), time);
            }
        }
    }

    if (!m_memory.RoundLive()) {
        m_hasDecision = false;
        m_destinations.fill(-1);
        m_commitments.fill(Commitment());
        m_hasStart = false;
        ForgetCalls();
        m_executeSite = -1;
        m_executing = false;
        m_rotateSite = -1;
        m_rotating.fill(false);
        m_bombRoles.fill(BB_BOMB_ROLE_NONE);
        m_bombLoose = false;
        m_bombSeen = false;
        ClearErrands();
        for (std::uint32_t index = 0; index < count; index++) {
            if (ValidEntity(players[index].entity_index)) {
                m_wasAlive[static_cast<std::size_t>(players[index].entity_index)] = Alive(players[index]);
            }
        }

        return;
    }

    // Without a freeze period one live round follows the other.
    if (!m_hasStart || m_memory.RoundStart() != m_startRound) {
        m_hasStart = true;
        m_startRound = m_memory.RoundStart();
        m_startRegions.fill(-1);
        ForgetCalls();
    }

    AssignHostageRoles(world, players, count, round, time);
    UpdateHostageWaits(players, count, time);
    AssignSupport(players, count, time);
    PlanExecute(world, players, count, round);
    PlanRotation(world, players, count, round, time);
    AssignBombRoles(world, players, count, round);

    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (Alive(player) && player.team == m_memory.Team() && ValidEntity(player.entity_index)) {
            int &start = m_startRegions[static_cast<std::size_t>(player.entity_index)];
            if (start < 0) {
                start = world.RegionFor(FeetPosition(player));
            }
        }
    }

    if (m_hasDecision && time >= m_lastDecision && time - m_lastDecision < TeamDecisionSeconds) {
        return;
    }

    const int regions = world.RegionCount();
    if (!model.Loaded() || regions <= 0 || regions > MaxTeamRegions) {
        m_destinations.fill(-1);
        return;
    }

    m_hasDecision = true;
    m_lastDecision = time;

    // The team's live players in a random order; the dead go nowhere.
    std::vector<std::uint32_t> order;
    std::array<bool, TeamEntityCount> live {};
    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (Alive(player) && player.team == m_memory.Team() && ValidEntity(player.entity_index)) {
            order.push_back(index);
            live[static_cast<std::size_t>(player.entity_index)] = true;
        }
    }

    for (int entity = 0; entity < TeamEntityCount; entity++) {
        if (!live[static_cast<std::size_t>(entity)]) {
            m_destinations[static_cast<std::size_t>(entity)] = -1;
            m_commitments[static_cast<std::size_t>(entity)] = Commitment();
        }
    }

    for (std::size_t index = order.size(); index > 1; index--) {
        const std::size_t other = static_cast<std::size_t>(m_random.Next() % index);
        std::swap(order[index - 1], order[other]);
    }

    // People come first: the coordinator sends them nowhere, but takes each
    // to be on the way to its likeliest next stop, and plans the bots
    // around them. So it does around bots that are after the hostages.
    std::stable_partition(order.begin(), order.end(),
        [&](std::uint32_t index) { return !IsBot(players[index]) || OnErrand(players[index].entity_index); });

    std::vector<int> assigned(count, -1);
    std::vector<float> global(TeamGlobalFeatures);
    std::vector<float> regionFeatures(static_cast<std::size_t>(regions) * TeamRegionFeatures);
    std::vector<float> logits(static_cast<std::size_t>(regions));
    // As long as a bot itself remembers an enemy.
    constexpr float EnemySeconds = 5.0f;
    const bool weighsCourse =
        m_plansByCourse && !(m_courseQuietOnly && m_memory.KnowsEnemy(EnemySeconds, time));
    for (const std::uint32_t index : order) {
        const std::size_t slot = static_cast<std::size_t>(players[index].entity_index);
        if (OnErrand(players[index].entity_index)) {
            m_destinations[slot] = ErrandRegion(world, m_errands[slot], FeetPosition(players[index]));
            m_commitments[slot] = Commitment();
            assigned[index] = m_destinations[slot];
            continue;
        }

        m_memory.Describe(world, players, count, index, assigned.data(), time, global.data(), regionFeatures.data());
        model.Evaluate(global.data(), regionFeatures.data(), regions, logits.data());
        if (weighsCourse && IsBot(players[index])) {
            WeighByCourse(world, players[index].entity_index, FeetPosition(players[index]), logits);
        }

        const float largest = *std::max_element(logits.begin(), logits.end());
        float total = 0.0f;
        for (float &logit : logits) {
            logit = std::exp(logit - largest);
            total += logit;
        }

        const bb_player_state &player = players[index];
        int &destination = m_destinations[static_cast<std::size_t>(player.entity_index)];
        if ((player.flags & BB_PLAYER_BOT) == 0) {
            destination = static_cast<int>(std::max_element(logits.begin(), logits.end()) - logits.begin());
            assigned[index] = destination;
            continue;
        }

        const int here = world.RegionFor(FeetPosition(player));
        // A player who stays where it spawned looks idle to anyone watching,
        // and players seldom do: about one in seven at the start of a round
        // on de_dust2, most of them waiting to buy. A bot is never told to
        // stay in its spawn's region.
        const int start = m_startRegions[static_cast<std::size_t>(player.entity_index)];
        if (here >= 0 && here == start) {
            const float spawn = logits[static_cast<std::size_t>(here)];
            if (total - spawn > 0.0f) {
                total -= spawn;
                logits[static_cast<std::size_t>(here)] = 0.0f;
            }
        }

        Commitment &commitment = m_commitments[static_cast<std::size_t>(player.entity_index)];
        const bool valid = destination >= 0 && destination < regions;
        if (valid && destination == here && commitment.arrivedAt < 0.0f) {
            commitment.arrivedAt = time;
        }

        const float weight = valid ? logits[static_cast<std::size_t>(destination)] : 0.0f;
        const bool committed = time - commitment.chosenAt < CommitSeconds;
        const bool travelling = valid && destination != here;
        const bool stays = valid && destination == here && weight > 0.0f && commitment.arrivedAt >= 0.0f
            && time - commitment.arrivedAt < TeamStaySeconds;
        const bool keep = stays
            || (travelling && (weight >= KeepChance * total || (committed && weight >= CommitChance * total)));
        if (!keep) {
            const int previous = commitment.previous;
            const bool recent = time - commitment.previousAt < ReturnSeconds;
            if (previous >= 0 && previous < regions && previous != here && recent) {
                const float back = logits[static_cast<std::size_t>(previous)];
                if (total - back > 0.0f) {
                    total -= back;
                    logits[static_cast<std::size_t>(previous)] = 0.0f;
                }
            }

            const int before = destination;
            float remaining = m_random.Uniform() * total;
            // Rounding can leave a little over: the likeliest then.
            destination = static_cast<int>(std::max_element(logits.begin(), logits.end()) - logits.begin());
            for (int region = 0; region < regions; region++) {
                remaining -= logits[static_cast<std::size_t>(region)];
                if (remaining < 0.0f) {
                    destination = region;
                    break;
                }
            }

            if (destination != before) {
                commitment.previous = before;
                commitment.previousAt = time;
                commitment.chosenAt = time;
                commitment.arrivedAt = destination == here ? time : -1.0f;
            }
        }

        assigned[index] = destination;
    }
}

void Coordinator::AssignSupport(const bb_player_state *players, std::uint32_t count, float time) {
    // A fight or a teammate's death draws help this long after it; then he is safe, or nobody is left to trade. It
    // was 4 s while helpers kept being swapped. Now that they stay, 3 s send bots for about as much of their life.
    constexpr float TroubleSeconds = 3.0f;
    // A shot is a fight only of one who saw an enemy this lately, both of the one who calls and of one who might
    // come: long enough for an enemy just killed or gone behind a corner. Bots that also fire at nothing were sent
    // to a teammate for 23 to 26 % of their life with every shot a fight, and are for 10 to 11 % so; bots that
    // hardly do for 11.9 % and 11.5 %. Rebuilt from the records of 48 games, not measured: docs/bot-brain.md.
    constexpr float FightSightSeconds = 1.0f;
    // This long after its last shot in a fight a bot is still in that: its goal must not change between two
    // bursts.
    constexpr float OwnFightSeconds = 1.0f;
    // Bots this far from it come, the nearest few; nearer, they are there.
    constexpr float SupportRange = 1200.0f;
    constexpr float SupportHeight = 250.0f;
    constexpr float ThereDistance = 200.0f;
    constexpr int HelpersPerTrouble = 2;

    const auto fights = [&](const bb_player_state &player) {
        return Alive(player) && (player.flags & BB_PLAYER_FIRING) != 0
            && m_memory.SawEnemy(player.entity_index, FightSightSeconds, time);
    };

    // Fights and deaths of the team, one per player, the latest.
    const auto note = [&](int entity, const Vec3 &feet) {
        for (Trouble &trouble : m_trouble) {
            if (trouble.entity == entity) {
                trouble = { entity, feet, time };
                return;
            }
        }

        m_trouble.push_back({ entity, feet, time });
    };

    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (player.team != m_memory.Team() || !ValidEntity(player.entity_index)) {
            continue;
        }

        bool &wasAlive = m_wasAlive[static_cast<std::size_t>(player.entity_index)];
        const bool alive = Alive(player);
        if (fights(player)) {
            m_foughtAt[static_cast<std::size_t>(player.entity_index)] = time;
            note(player.entity_index, FeetPosition(player));
        } else if (wasAlive && !alive) {
            note(player.entity_index, FeetPosition(player));
        }

        wasAlive = alive;
    }

    m_trouble.erase(std::remove_if(m_trouble.begin(), m_trouble.end(),
                        [&](const Trouble &trouble) { return time - trouble.time > TroubleSeconds; }),
        m_trouble.end());

    // The bots that may help.
    std::array<bool, TeamEntityCount> free {};
    std::array<Vec3, TeamEntityCount> feet {};
    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (player.team != m_memory.Team() || !Alive(player) || !IsBot(player) || !ValidEntity(player.entity_index)
            || OnErrand(player.entity_index)) {
            continue;
        }

        const std::size_t slot = static_cast<std::size_t>(player.entity_index);
        free[slot] = time - m_foughtAt[slot] > OwnFightSeconds;
        feet[slot] = FeetPosition(player);
    }

    // One that is sent stays with its teammate until his call is over, however near another one calls.
    std::array<int, TeamEntityCount> helpers {};
    for (std::size_t slot = 0; slot < m_helps.size(); slot++) {
        if (m_helps[slot] != 0 && (!free[slot] || FindCall(m_helps[slot]) == m_trouble.end())) {
            m_helps[slot] = 0;
        }

        helpers[static_cast<std::size_t>(m_helps[slot])]++;
    }

    // The nearest of the others answer each call, each bot the nearest one it is wanted at.
    struct Offer {
        float distance;
        int helper;
        int caller;
    };
    std::vector<Offer> offers;
    for (const Trouble &trouble : m_trouble) {
        for (std::size_t slot = 0; slot < m_helps.size(); slot++) {
            const int helper = static_cast<int>(slot);
            const float distance = Length2D(feet[slot] - trouble.feet);
            if (free[slot] && m_helps[slot] == 0 && helper != trouble.entity && distance > ThereDistance
                && distance < SupportRange && std::fabs(feet[slot].z - trouble.feet.z) < SupportHeight) {
                offers.push_back({ distance, helper, trouble.entity });
            }
        }
    }

    std::sort(offers.begin(), offers.end(), [](const Offer &left, const Offer &right) {
        return std::tie(left.distance, left.helper, left.caller) < std::tie(right.distance, right.helper, right.caller);
    });
    for (const Offer &offer : offers) {
        int &helped = m_helps[static_cast<std::size_t>(offer.helper)];
        int &sent = helpers[static_cast<std::size_t>(offer.caller)];
        if (helped == 0 && sent < HelpersPerTrouble) {
            helped = offer.caller;
            sent++;
        }
    }
}

void Coordinator::PlanExecute(const World &world, const bb_player_state *players, std::uint32_t count,
    const bb_round_state &round) {
    // Players take a site by this much of the round's end at the latest:
    // the walk there, a fight, and the plant's three seconds.
    constexpr float ExecuteSeconds = 45.0f;
    m_executing = false;
    if (m_memory.Team() != BB_TEAM_TERRORIST || (round.flags & BB_ROUND_BOMB_PLANTED) != 0
        || round.time_remaining > ExecuteSeconds) {
        return;
    }

    const bb_player_state *carrier = nullptr;
    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (player.team == BB_TEAM_TERRORIST && Alive(player) && (player.flags & BB_PLAYER_HAS_BOMB) != 0) {
            carrier = &player;
        }
    }

    if (carrier == nullptr) {
        return;
    }

    // The site is chosen once a round: the one the carrier is nearest by
    // walking then, or in a straight line where the mesh has no way.
    if (m_executeSite < 0) {
        const Vec3 feet = FeetPosition(*carrier);
        float nearest = std::numeric_limits<float>::infinity();
        for (int site = GoalFirstObjective; site <= GoalSecondObjective; site++) {
            if (!world.GoalAt(site).present) {
                continue;
            }

            const float distance = SiteDistance(world, site, feet);
            if (distance < nearest) {
                nearest = distance;
                m_executeSite = site;
            }
        }
    }

    if (m_executeSite >= 0) {
        m_executing = true;
        m_executeFeet = world.GoalAt(m_executeSite).point;
    }
}

bool Coordinator::Retake(int entity, const Vec3 &bomb, float bombSecondsLeft, float defuseSeconds,
    Vec3 &hold) const {
    // Players wait this near the bomb for the rest, and count those this
    // near as gathered.
    constexpr float StageDistance = 1000.0f;
    constexpr float GatherDistance = 1300.0f;
    constexpr std::size_t GroupSize = 2;
    // The walk in from the stage at running speed, the defuse and a margin
    // for the fight: with less time left, nobody waits.
    constexpr float RunSpeed = 250.0f;
    constexpr float MarginSeconds = 4.0f;
    if (m_memory.Team() != BB_TEAM_CT || !std::isfinite(bombSecondsLeft)
        || bombSecondsLeft < StageDistance / RunSpeed + defuseSeconds + MarginSeconds) {
        return false;
    }

    const Vec3 *feet = nullptr;
    std::size_t gathered = 0;
    for (const auto &[member, memberFeet] : m_teamFeet) {
        if (member == entity) {
            feet = &memberFeet;
        }

        if (Length(memberFeet - bomb) < GatherDistance) {
            gathered++;
        }
    }

    if (feet == nullptr || Length(*feet - bomb) >= StageDistance
        || gathered >= std::min(GroupSize, m_teamFeet.size())) {
        return false;
    }

    hold = *feet;
    return true;
}

void Coordinator::AssignBombRoles(const World &world, const bb_player_state *players, std::uint32_t count,
    const bb_round_state &round) {
    // A bomb that moves this far was picked up and dropped again.
    constexpr float MovedDistance = 32.0f;
    // A player sees the bomb within this half angle of where it looks, and
    // its top this high above its origin.
    constexpr float SeeHalfAngleDegrees = 60.0f;
    constexpr float BombHeight = 8.0f;
    const int team = m_memory.Team();
    const bool loose = (round.flags & BB_ROUND_BOMB_LOOSE) != 0;
    const bool planted = (round.flags & BB_ROUND_BOMB_PLANTED) != 0;
    const Vec3 bomb = ToVec3(round.bomb);
    const bool moved = !loose || !m_bombLoose || Length(bomb - m_looseBomb) > MovedDistance;
    if (moved) {
        m_bombSeen = false;
        m_looseBomb = bomb;
    }

    m_bombLoose = loose;

    // The team sees the dropped bomb; terrorists always know where it is.
    for (std::uint32_t index = 0; loose && !m_bombSeen && index < count; index++) {
        const bb_player_state &player = players[index];
        if (player.team != team || !Alive(player)) {
            continue;
        }

        const Vec3 eye = EyePosition(player);
        const Vec3 top = bomb + Vec3(0.0f, 0.0f, BombHeight);
        const Vec3 toward = top - eye;
        const float distance = Length(toward);
        const bool ahead = distance <= 0.0f
            || Dot(ViewForward(player), toward) / distance >= std::cos(SeeHalfAngleDegrees * DegreesToRadians);
        if (team == BB_TEAM_TERRORIST || (ahead && !Blinded(player) && SightLine(world, eye, top))) {
            m_bombSeen = true;
        }
    }

    // Who keeps a role and who would take one, among the team's live bots.
    std::array<int, TeamEntityCount> roles {};
    int kept = -1;
    int nearest = -1;
    float nearestDistance = std::numeric_limits<float>::infinity();
    bool personFetches = false;
    const int wanted = team == BB_TEAM_TERRORIST ? BB_BOMB_ROLE_FETCH : BB_BOMB_ROLE_GUARD_LOOSE;
    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (player.team != team || !Alive(player) || !ValidEntity(player.entity_index)) {
            continue;
        }

        const float distance = Length(ToVec3(player.origin) - bomb);
        if ((player.flags & BB_PLAYER_BOT) == 0) {
            personFetches = personFetches || (team == BB_TEAM_TERRORIST && loose && distance < PersonFetchDistance);
            continue;
        }

        const int entity = player.entity_index;
        if (!moved && m_bombRoles[static_cast<std::size_t>(entity)] == wanted) {
            kept = entity;
        }

        if ((player.flags & BB_PLAYER_FIRING) == 0 && distance < nearestDistance) {
            nearest = entity;
            nearestDistance = distance;
        }

        if (planted && team == BB_TEAM_TERRORIST) {
            roles[static_cast<std::size_t>(entity)] = BB_BOMB_ROLE_GUARD_PLANTED;
        }
    }

    const int chosen = kept >= 0 ? kept : nearest;
    if (loose && m_bombSeen && chosen >= 0 && !personFetches) {
        roles[static_cast<std::size_t>(chosen)] = wanted;
    }

    m_bombRoles = roles;
}

int Coordinator::BombRole(int entity) const {
    return ValidEntity(entity) ? m_bombRoles[static_cast<std::size_t>(entity)] : BB_BOMB_ROLE_NONE;
}

float Coordinator::SiteDistance(const World &world, int slot, const Vec3 &feet) {
    const Goal &goal = world.GoalAt(slot);
    return WalkDistance(world, goal.paths, feet, Length(goal.point - feet));
}

void Coordinator::SetHostages(const std::vector<bb_hostage> &hostages, const std::vector<Vec3> &rescuePoints) {
    m_hostages = hostages;
    const bool same = std::equal(rescuePoints.begin(), rescuePoints.end(), m_rescuePoints.begin(),
        m_rescuePoints.end(), [](const Vec3 &left, const Vec3 &right) {
            return left.x == right.x && left.y == right.y && left.z == right.z;
        });
    if (!same) {
        m_rescuePoints = rescuePoints;
        m_rescuePaths = PathField();
    }
}

void Coordinator::ClearErrands() {
    m_errands.fill(Errand());
    for (HostageWalk &walk : m_hostageWalks) {
        walk.personSince = -1.0f;
    }
}

bool Coordinator::OnErrand(int entity) const {
    return ValidEntity(entity) && m_errands[static_cast<std::size_t>(entity)].role != BB_HOSTAGE_ROLE_NONE;
}

std::size_t Coordinator::FindHostage(int entity) const {
    const auto place = std::find_if(m_hostages.begin(), m_hostages.end(),
        [entity](const bb_hostage &hostage) { return hostage.entity_index == entity; });
    return static_cast<std::size_t>(place - m_hostages.begin());
}

bool Coordinator::IsAvailable(std::size_t hostage, float time) const {
    // As long as a bot waits for its team before a retake.
    constexpr float PersonPatience = 10.0f;
    const float personSince = m_hostageWalks[hostage].personSince;
    return m_hostages[hostage].leader == 0 && (personSince < 0.0f || time - personSince >= PersonPatience);
}

float Coordinator::WalkToHostage(const World &world, std::size_t hostage, const Vec3 &feet) const {
    return WalkDistance(world, m_hostageWalks[hostage].paths, feet, Length(ToVec3(m_hostages[hostage].feet) - feet));
}

float Coordinator::WalkToRescue(const World &world, const Vec3 &feet) const {
    float straight = std::numeric_limits<float>::infinity();
    for (const Vec3 &point : m_rescuePoints) {
        straight = std::min(straight, Length(point - feet));
    }

    return WalkDistance(world, m_rescuePaths, feet, straight);
}

int Coordinator::ErrandRegion(const World &world, const Errand &errand, const Vec3 &feet) const {
    if (errand.role == BB_HOSTAGE_ROLE_FETCH) {
        const std::size_t hostage = FindHostage(errand.hostage);
        return hostage < m_hostages.size() ? world.RegionFor(ToVec3(m_hostages[hostage].feet)) : -1;
    }

    const auto nearest = std::min_element(m_rescuePoints.begin(), m_rescuePoints.end(),
        [&feet](const Vec3 &left, const Vec3 &right) { return Length(left - feet) < Length(right - feet); });
    return nearest != m_rescuePoints.end() ? world.RegionFor(*nearest) : -1;
}

void Coordinator::UpdateHostageWalks(const World &world, const bb_player_state *players, std::uint32_t count,
    float time) {
    std::vector<HostageWalk> walks(m_hostages.size());
    for (std::size_t index = 0; index < m_hostages.size(); index++) {
        const bb_hostage &hostage = m_hostages[index];
        HostageWalk &walk = walks[index];
        const auto known = std::find_if(m_hostageWalks.begin(), m_hostageWalks.end(),
            [&hostage](const HostageWalk &other) { return other.entity == hostage.entity_index; });
        if (known != m_hostageWalks.end()) {
            walk = std::move(*known);
            m_hostageWalks.erase(known);
        }

        walk.entity = hostage.entity_index;
        if (hostage.leader != 0) {
            walk.personSince = -1.0f;
            continue;
        }

        const Vec3 feet = ToVec3(hostage.feet);
        const int area = world.AreaFor(feet);
        if (area != walk.area) {
            walk.area = area;
            walk.paths = PathField();
            if (area >= 0) {
                walk.paths.Build(world.Navigation(), { area });
            }
        }

        // One that leads hostages already leaves the others to the bots.
        const bool person = std::any_of(players, players + count, [&](const bb_player_state &player) {
            return player.team == m_memory.Team() && Alive(player) && !IsBot(player)
                && ValidEntity(player.entity_index)
                && m_errands[static_cast<std::size_t>(player.entity_index)].followers == 0
                && Length(FeetPosition(player) - feet) < PersonFetchDistance;
        });
        if (!person) {
            walk.personSince = -1.0f;
        } else if (walk.personSince < 0.0f || walk.personSince > time) {
            walk.personSince = time;
        }
    }

    m_hostageWalks = std::move(walks);
    if (m_rescuePaths.Empty() && !m_rescuePoints.empty()) {
        std::vector<int> areas;
        for (const Vec3 &point : m_rescuePoints) {
            const int area = world.AreaFor(point);
            if (area >= 0) {
                areas.push_back(area);
            }
        }

        m_rescuePaths.Build(world.Navigation(), areas);
    }
}

void Coordinator::AssignHostageRoles(const World &world, const bb_player_state *players, std::uint32_t count,
    const bb_round_state &round, float time) {
    // The learned policy's pace on its way to a goal, and time for one full wait for
    // hostages that fell behind.
    constexpr float ErrandPace = 140.0f;
    constexpr float ErrandSlack = 10.0f;
    if (m_memory.Team() != BB_TEAM_CT || m_hostages.empty()) {
        m_errands.fill(Errand());
        m_hostageWalks.clear();
        return;
    }

    // The team's live bots by entity index, with who follows whom now.
    std::array<const bb_player_state *, TeamEntityCount> bots {};
    std::array<int, TeamEntityCount> followers {};
    for (const bb_hostage &hostage : m_hostages) {
        if (ValidEntity(hostage.leader)) {
            followers[static_cast<std::size_t>(hostage.leader)]++;
        }
    }

    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (player.team == m_memory.Team() && Alive(player) && IsBot(player) && ValidEntity(player.entity_index)) {
            bots[static_cast<std::size_t>(player.entity_index)] = &player;
        }
    }

    // A bot whose hostages are as they were keeps to what it does; the others that
    // lead some choose anew. Who did fetch, alone, may go on with it.
    std::array<bool, TeamEntityCount> chooses {};
    std::vector<int> fetched;
    int fetcher = 0;
    int fetcherHostage = 0;
    for (int entity = 1; entity < TeamEntityCount; entity++) {
        const std::size_t slot = static_cast<std::size_t>(entity);
        Errand &errand = m_errands[slot];
        const int before = errand.followers;
        errand.followers = followers[slot];
        const bool fetches = errand.role == BB_HOSTAGE_ROLE_FETCH;
        if (bots[slot] == nullptr) {
            errand.role = BB_HOSTAGE_ROLE_NONE;
            errand.hostage = 0;
            continue;
        }

        const std::size_t hostage = fetches ? FindHostage(errand.hostage) : m_hostages.size();
        const bool free = hostage < m_hostages.size() && m_hostages[hostage].leader == 0;
        if (errand.followers > 0) {
            chooses[slot] = errand.followers != before || errand.role == BB_HOSTAGE_ROLE_NONE || (fetches && !free);
            if (!chooses[slot] && fetches) {
                fetched.push_back(errand.hostage);
            }

            continue;
        }

        if (fetches && fetcher == 0) {
            fetcher = entity;
            fetcherHostage = free ? errand.hostage : 0;
        }

        errand.role = BB_HOSTAGE_ROLE_NONE;
        errand.hostage = 0;
    }

    UpdateHostageWalks(world, players, count, time);
    for (int entity = 1; entity < TeamEntityCount; entity++) {
        const std::size_t slot = static_cast<std::size_t>(entity);
        if (!chooses[slot]) {
            continue;
        }

        // The nearest free one that nobody fetches, when it is nearer than the rescue
        // zone and there is time for both walks.
        const Vec3 feet = FeetPosition(*bots[slot]);
        float nearest = WalkToRescue(world, feet);
        int chosen = 0;
        for (std::size_t index = 0; index < m_hostages.size(); index++) {
            const int hostage = m_hostages[index].entity_index;
            const bool taken =
                hostage == fetcherHostage || std::find(fetched.begin(), fetched.end(), hostage) != fetched.end();
            if (taken || !IsAvailable(index, time)) {
                continue;
            }

            const float walk = WalkToHostage(world, index, feet);
            const float back = WalkToRescue(world, ToVec3(m_hostages[index].feet));
            if (walk < nearest && (walk + back) / ErrandPace + ErrandSlack <= round.time_remaining) {
                nearest = walk;
                chosen = hostage;
            }
        }

        m_errands[slot].role = chosen != 0 ? BB_HOSTAGE_ROLE_FETCH : BB_HOSTAGE_ROLE_RESCUE;
        m_errands[slot].hostage = chosen;
        if (chosen != 0) {
            fetched.push_back(chosen);
        }
    }

    if (!fetched.empty()) {
        return;
    }

    // One bot without hostages fetches: the one that did, or else the one with the
    // shortest walk to one.
    int chosenBot = 0;
    int chosenHostage = 0;
    float shortest = std::numeric_limits<float>::infinity();
    for (int entity = 1; entity < TeamEntityCount; entity++) {
        const std::size_t slot = static_cast<std::size_t>(entity);
        const bool fires = bots[slot] != nullptr && (bots[slot]->flags & BB_PLAYER_FIRING) != 0;
        if (bots[slot] == nullptr || followers[slot] > 0 || (fetcher != 0 ? entity != fetcher : fires)) {
            continue;
        }

        const Vec3 feet = FeetPosition(*bots[slot]);
        for (std::size_t index = 0; index < m_hostages.size(); index++) {
            // A person who comes by does not take over from a bot on its way there.
            const int hostage = m_hostages[index].entity_index;
            const bool keeps = hostage == fetcherHostage;
            if (!keeps && !IsAvailable(index, time)) {
                continue;
            }

            const float walk = keeps ? 0.0f : WalkToHostage(world, index, feet);
            if (walk < shortest) {
                shortest = walk;
                chosenBot = entity;
                chosenHostage = hostage;
            }
        }
    }

    if (chosenBot != 0) {
        m_errands[static_cast<std::size_t>(chosenBot)].role = BB_HOSTAGE_ROLE_FETCH;
        m_errands[static_cast<std::size_t>(chosenBot)].hostage = chosenHostage;
    }
}

void Coordinator::UpdateHostageWaits(const bb_player_state *players, std::uint32_t count, float time) {
    // The game's own wait. At a run, 200 to 500 units take 1.2 s, so it begins before
    // a hostage that lost its leader gives up, after 5 s.
    constexpr float HostageWaitRange = 500.0f;
    constexpr float HostageWaitSeconds = 10.0f;
    constexpr float HostageWalkOnSeconds = 3.0f;
    // The game takes a hostage nearer than this for close enough.
    constexpr float HostageNearRange = 200.0f;
    if (m_hostages.empty()) {
        return;
    }

    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (!ValidEntity(player.entity_index)) {
            continue;
        }

        Errand &errand = m_errands[static_cast<std::size_t>(player.entity_index)];
        if (errand.followers == 0 || !Alive(player)) {
            errand.waits = false;
            continue;
        }

        float farthest = 0.0f;
        for (const bb_hostage &hostage : m_hostages) {
            if (hostage.leader == player.entity_index) {
                farthest = std::max(farthest, Length(ToVec3(hostage.feet) - FeetPosition(player)));
            }
        }

        if (!errand.waits) {
            if (farthest > HostageWaitRange && time >= errand.walkOnUntil) {
                errand.waits = true;
                errand.waitSince = time;
            }
        } else if (farthest < HostageNearRange) {
            errand.waits = false;
        } else if (time - errand.waitSince >= HostageWaitSeconds) {
            errand.waits = false;
            errand.walkOnUntil = time + HostageWalkOnSeconds;
        }
    }
}

int Coordinator::HostageRole(int entity, int &hostage) const {
    hostage = ValidEntity(entity) ? m_errands[static_cast<std::size_t>(entity)].hostage : 0;
    return ValidEntity(entity) ? m_errands[static_cast<std::size_t>(entity)].role : BB_HOSTAGE_ROLE_NONE;
}

bool Coordinator::WaitsForHostages(int entity) const {
    return ValidEntity(entity) && m_errands[static_cast<std::size_t>(entity)].waits;
}

void Coordinator::PlanRotation(const World &world, const bb_player_state *players, std::uint32_t count,
    const bb_round_state &round, float time) {
    // Enemies this near a site, called out this recently, mean it is hit.
    constexpr float SiteWalk = 1000.0f;
    constexpr float CalloutSeconds = 5.0f;
    constexpr int HitEnemies = 2;
    // The team keeps going this long after the last such callout.
    constexpr float RotateSeconds = 20.0f;
    // With this many players or more, one stays at the other site.
    constexpr std::size_t AnchorTeamSize = 3;
    m_rotating.fill(false);
    if (m_memory.Team() != BB_TEAM_CT || (round.flags & BB_ROUND_BOMB_PLANTED) != 0) {
        m_rotateSite = -1;
        return;
    }

    std::vector<Callout> callouts;
    m_memory.Callouts(callouts);
    for (int site = GoalFirstObjective; site <= GoalSecondObjective; site++) {
        if (!world.GoalAt(site).present) {
            continue;
        }

        int enemies = 0;
        for (const Callout &callout : callouts) {
            if (time - callout.time <= CalloutSeconds && SiteDistance(world, site, callout.position) < SiteWalk) {
                enemies++;
            }
        }

        if (enemies >= HitEnemies) {
            m_rotateSite = site;
            m_rotateUntil = time + RotateSeconds;
        }
    }

    if (m_rotateSite < 0 || time > m_rotateUntil) {
        m_rotateSite = -1;
        return;
    }

    m_rotateFeet = world.GoalAt(m_rotateSite).point;
    const int other = m_rotateSite == GoalFirstObjective ? GoalSecondObjective : GoalFirstObjective;
    int anchor = -1;
    if (m_teamFeet.size() >= AnchorTeamSize && world.GoalAt(other).present) {
        float nearest = std::numeric_limits<float>::infinity();
        for (const auto &[member, feet] : m_teamFeet) {
            const float distance = SiteDistance(world, other, feet);
            if (distance < nearest) {
                nearest = distance;
                anchor = member;
            }
        }
    }

    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (player.team == BB_TEAM_CT && Alive(player) && (player.flags & BB_PLAYER_BOT) != 0
            && ValidEntity(player.entity_index) && player.entity_index != anchor && !OnErrand(player.entity_index)
            && SiteDistance(world, m_rotateSite, FeetPosition(player)) >= SiteWalk) {
            m_rotating[static_cast<std::size_t>(player.entity_index)] = true;
        }
    }
}

bool Coordinator::Rotate(int entity, Vec3 &feet) const {
    if (m_rotateSite < 0 || !ValidEntity(entity) || !m_rotating[static_cast<std::size_t>(entity)]) {
        return false;
    }

    feet = m_rotateFeet;
    return true;
}

bool Coordinator::Execute(Vec3 &feet) const {
    if (!m_executing) {
        return false;
    }

    feet = m_executeFeet;
    return true;
}

int Coordinator::Support(int entity, Vec3 &feet) const {
    const int caller = ValidEntity(entity) ? m_helps[static_cast<std::size_t>(entity)] : 0;
    const auto call = FindCall(caller);
    if (call == m_trouble.end()) {
        return 0;
    }

    feet = call->feet;
    return caller;
}

int Coordinator::Destination(int entity) const {
    return ValidEntity(entity) ? m_destinations[static_cast<std::size_t>(entity)] : -1;
}

} // namespace cse::botbrain
