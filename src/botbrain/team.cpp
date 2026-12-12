#include "team.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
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

Vec3 ViewForward(const bb_player_state &player) {
    const float pitch = player.view_angles.x * DegreesToRadians;
    const float yaw = player.view_angles.y * DegreesToRadians;
    return Vec3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch));
}

// Whether spotter, looking where it looks, sees target.
bool Spots(const World &world, const bb_player_state &spotter, const bb_player_state &target) {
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
    m_alive.fill(false);
    m_lastFeet.fill(Vec3());
    m_deaths.clear();
}

void TeamMemory::StartRound(float time) {
    m_live = true;
    m_roundStart = time;
    m_planted = false;
    m_plantSite = -1;
    m_plantTime = 0.0f;
    m_enemies.fill(Sighting());
    m_heard.fill(Sighting());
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

    // Enemies any player of the team sees now.
    for (std::uint32_t target = 0; target < count; target++) {
        const bb_player_state &enemy = players[target];
        if (!Alive(enemy) || enemy.team == m_team || !ValidEntity(enemy.entity_index)) {
            continue;
        }

        for (std::uint32_t index = 0; index < count; index++) {
            const bb_player_state &spotter = players[index];
            if (Alive(spotter) && spotter.team == m_team && Spots(world, spotter, enemy)) {
                m_enemies[static_cast<std::size_t>(enemy.entity_index)] = { true, FeetPosition(enemy), time };
                break;
            }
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
        const Sighting &latest = !heard.known || (seen.known && seen.time >= heard.time) ? seen : heard;
        if (latest.known) {
            callouts.push_back({ entity, latest.position, latest.time });
        }
    }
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
    std::vector<Layer> layers(layerCount);
    for (std::uint32_t index = 0; index < layerCount; index++) {
        Layer &layer = layers[index];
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
        if (!cursor.Has((weights + layer.outputs) * sizeof(float)) || !cursor.Floats(weights, layer.weights)
            || !cursor.Floats(layer.outputs, layer.bias)) {
            error = "truncated or non-finite coordinator weights";
            break;
        }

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
    const Layer &first = m_layers.front();
    std::vector<float> shared(first.bias);
    for (std::uint32_t row = 0; row < first.outputs; row++) {
        const float *weights = first.weights.data() + static_cast<std::size_t>(row) * first.inputs;
        for (int column = 0; column < TeamGlobalFeatures; column++) {
            const std::size_t input = static_cast<std::size_t>(column);
            shared[row] += weights[column] * (global[column] - m_mean[input]) * m_scale[input];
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

        current.assign(first.outputs, 0.0f);
        for (std::uint32_t row = 0; row < first.outputs; row++) {
            const float *weights =
                first.weights.data() + static_cast<std::size_t>(row) * first.inputs + TeamGlobalFeatures;
            float sum = shared[row];
            for (int column = 0; column < TeamRegionFeatures; column++) {
                sum += weights[column] * standardized[static_cast<std::size_t>(column)];
            }

            current[row] = m_layers.size() > 1 ? std::max(sum, 0.0f) : sum;
        }

        for (std::size_t index = 1; index < m_layers.size(); index++) {
            const Layer &layer = m_layers[index];
            const bool hidden = index + 1 < m_layers.size();
            next.assign(layer.outputs, 0.0f);
            for (std::uint32_t row = 0; row < layer.outputs; row++) {
                const float *weights = layer.weights.data() + static_cast<std::size_t>(row) * layer.inputs;
                float sum = layer.bias[row];
                for (std::uint32_t column = 0; column < layer.inputs; column++) {
                    sum += weights[column] * current[column];
                }

                next[row] = hidden ? std::max(sum, 0.0f) : sum;
            }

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
    m_trouble.clear();
    m_wasAlive.fill(false);
    m_supporting.fill(false);
    m_executeSite = -1;
    m_executing = false;
}

void Coordinator::Update(const World &world, const TeamModel &model, const bb_player_state *players,
    std::uint32_t count, const bb_round_state &round, float time) {
    m_memory.Update(world, players, count, round, time);
    m_teamFeet.clear();
    for (std::uint32_t index = 0; index < count; index++) {
        const bb_player_state &player = players[index];
        if (Alive(player) && player.team == m_memory.Team() && ValidEntity(player.entity_index)) {
            m_teamFeet.push_back({ player.entity_index, FeetPosition(player) });
        }
    }

    if (!m_memory.RoundLive()) {
        m_hasDecision = false;
        m_destinations.fill(-1);
        m_commitments.fill(Commitment());
        m_hasStart = false;
        m_trouble.clear();
        m_supporting.fill(false);
        m_executeSite = -1;
        m_executing = false;
        m_rotateSite = -1;
        m_rotating.fill(false);
        m_bombRoles.fill(BB_BOMB_ROLE_NONE);
        m_bombLoose = false;
        m_bombSeen = false;
        for (std::uint32_t index = 0; index < count; index++) {
            if (ValidEntity(players[index].entity_index)) {
                m_wasAlive[static_cast<std::size_t>(players[index].entity_index)] = Alive(players[index]);
            }
        }

        return;
    }

    AssignSupport(players, count, time);
    PlanExecute(world, players, count, round);
    PlanRotation(world, players, count, round, time);
    AssignBombRoles(world, players, count, round);

    if (!m_hasStart || m_memory.RoundStart() != m_startRound) {
        m_hasStart = true;
        m_startRound = m_memory.RoundStart();
        m_startRegions.fill(-1);
    }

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
    // around them.
    std::stable_partition(order.begin(), order.end(),
        [&](std::uint32_t index) { return (players[index].flags & BB_PLAYER_BOT) == 0; });

    std::vector<int> assigned(count, -1);
    std::vector<float> global(TeamGlobalFeatures);
    std::vector<float> regionFeatures(static_cast<std::size_t>(regions) * TeamRegionFeatures);
    std::vector<float> logits(static_cast<std::size_t>(regions));
    for (const std::uint32_t index : order) {
        m_memory.Describe(world, players, count, index, assigned.data(), time, global.data(), regionFeatures.data());
        model.Evaluate(global.data(), regionFeatures.data(), regions, logits.data());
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
    // A fight or a teammate's death draws help this long after it.
    constexpr float TroubleSeconds = 4.0f;
    // Bots this far from it come, the nearest few; nearer, they are there.
    constexpr float SupportRange = 1200.0f;
    constexpr float SupportHeight = 250.0f;
    constexpr float ThereDistance = 200.0f;
    constexpr int HelpersPerTrouble = 2;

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
        if (alive && (player.flags & BB_PLAYER_FIRING) != 0) {
            note(player.entity_index, FeetPosition(player));
        } else if (wasAlive && !alive) {
            note(player.entity_index, FeetPosition(player));
        }

        wasAlive = alive;
    }

    m_trouble.erase(std::remove_if(m_trouble.begin(), m_trouble.end(),
                        [&](const Trouble &trouble) { return time - trouble.time > TroubleSeconds; }),
        m_trouble.end());

    // The nearest bots that are not in a fight of their own answer each,
    // each bot the nearest trouble it is wanted at.
    m_supporting.fill(false);
    std::array<float, TeamEntityCount> distances {};
    for (const Trouble &trouble : m_trouble) {
        std::vector<std::pair<float, int>> helpers;
        for (std::uint32_t index = 0; index < count; index++) {
            const bb_player_state &player = players[index];
            if (player.team != m_memory.Team() || !Alive(player) || (player.flags & BB_PLAYER_BOT) == 0
                || (player.flags & BB_PLAYER_FIRING) != 0 || player.entity_index == trouble.entity
                || !ValidEntity(player.entity_index)) {
                continue;
            }

            const Vec3 feet = FeetPosition(player);
            const float distance = Length2D(feet - trouble.feet);
            if (distance > ThereDistance && distance < SupportRange
                && std::fabs(feet.z - trouble.feet.z) < SupportHeight) {
                helpers.push_back({ distance, player.entity_index });
            }
        }

        std::sort(helpers.begin(), helpers.end());
        const std::size_t taken = std::min(helpers.size(), static_cast<std::size_t>(HelpersPerTrouble));
        for (std::size_t index = 0; index < taken; index++) {
            const auto [distance, entity] = helpers[index];
            const std::size_t slot = static_cast<std::size_t>(entity);
            if (!m_supporting[slot] || distance < distances[slot]) {
                m_supporting[slot] = true;
                m_supportFeet[slot] = trouble.feet;
                distances[slot] = distance;
            }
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
    // A person this near the dropped bomb is taken to pick it up.
    constexpr float PersonFetchDistance = 500.0f;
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
        if (team == BB_TEAM_TERRORIST || (ahead && world.Map().LineOfSight(eye, top))) {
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
    // Off the mesh a position takes its nearest area's walk, which can be
    // shorter than the straight line.
    const Goal &goal = world.GoalAt(slot);
    const int area = world.AreaFor(feet);
    const float walk = area >= 0 && !goal.paths.Empty() ? goal.paths.Distance(area) : PathField::Unreachable;
    const float straight = Length(goal.point - feet);
    return std::isfinite(walk) ? std::max(walk, straight) : straight;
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
            && ValidEntity(player.entity_index) && player.entity_index != anchor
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

bool Coordinator::Support(int entity, Vec3 &feet) const {
    if (!ValidEntity(entity) || !m_supporting[static_cast<std::size_t>(entity)]) {
        return false;
    }

    feet = m_supportFeet[static_cast<std::size_t>(entity)];
    return true;
}

int Coordinator::Destination(int entity) const {
    return ValidEntity(entity) ? m_destinations[static_cast<std::size_t>(entity)] : -1;
}

} // namespace cse::botbrain
