#include "world.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace cse::botbrain {

namespace {

// A goal's extent: boxes (zones) or points (spawns, hostages).
struct GoalShape {
    std::vector<std::pair<Vec3, Vec3>> boxes;
    std::vector<Vec3> points;

    bool Empty() const {
        return boxes.empty() && points.empty();
    }
};

// Point entities that mark zones cover this far around their origin.
constexpr float PointZoneHalfSize = 64.0f;
// Navigation areas count as inside a zone when their centre is within the
// zone grown by these margins.
constexpr float ZoneAreaMarginXY = 32.0f;
constexpr float ZoneAreaMarginZ = 72.0f;

bool IsClass(const BspEntity &entity, const char *name) {
    return entity.ClassName() == name;
}

// Adds the entity's brush bounds, or a box around its origin, to shape.
void AddZone(const Bsp &bsp, const BspEntity &entity, GoalShape &shape) {
    Vec3 mins;
    Vec3 maxs;
    if (bsp.ModelBounds(entity.BrushModel(), mins, maxs) && entity.BrushModel() > 0) {
        shape.boxes.emplace_back(mins + entity.Origin(), maxs + entity.Origin());
        return;
    }

    const Vec3 half(PointZoneHalfSize, PointZoneHalfSize, PointZoneHalfSize);
    shape.boxes.emplace_back(entity.Origin() - half, entity.Origin() + half);
}

std::vector<GoalShape> ObjectiveShapes(const Bsp &bsp) {
    std::vector<GoalShape> shapes;
    for (const BspEntity &entity : bsp.Entities()) {
        if (IsClass(entity, "func_bomb_target") || IsClass(entity, "info_bomb_target")) {
            GoalShape site;
            AddZone(bsp, entity, site);
            shapes.push_back(site);
        }
    }

    if (!shapes.empty()) {
        return shapes;
    }

    GoalShape rescue;
    GoalShape hostages;
    GoalShape zones;
    for (const BspEntity &entity : bsp.Entities()) {
        if (IsClass(entity, "func_hostage_rescue") || IsClass(entity, "info_hostage_rescue")) {
            AddZone(bsp, entity, rescue);
        } else if (IsClass(entity, "hostage_entity")) {
            hostages.points.push_back(entity.Origin());
        } else if (IsClass(entity, "func_vip_safetyzone") || IsClass(entity, "func_escapezone")) {
            AddZone(bsp, entity, zones);
        }
    }

    if (!hostages.Empty()) {
        // Without a rescue zone the game rescues hostages at the CT spawn.
        if (rescue.Empty()) {
            for (const BspEntity &entity : bsp.Entities()) {
                if (IsClass(entity, "info_player_start")) {
                    rescue.points.push_back(entity.Origin());
                }
            }
        }

        shapes.push_back(rescue);
        shapes.push_back(hostages);
    } else if (!zones.Empty()) {
        shapes.push_back(zones);
    }

    return shapes;
}

GoalShape SpawnShape(const Bsp &bsp, const char *className) {
    GoalShape shape;
    for (const BspEntity &entity : bsp.Entities()) {
        if (IsClass(entity, className)) {
            shape.points.push_back(entity.Origin());
        }
    }

    return shape;
}

} // namespace

bool World::LoadMap(const std::uint8_t *bsp, std::size_t bspSize, const std::uint8_t *nav, std::size_t navSize,
    std::string &error) {
    m_hasMap = false;
    m_hasGraph = false;
    m_mapCrc = 0;
    m_goals = {};
    m_threats.Clear();
    m_presence.Clear();
    m_nadePlaces.Clear();
    m_openPlaces.Clear();
    m_places.Clear();
    m_ways.clear();
    if (!m_bsp.Load(bsp, bspSize, error)) {
        error = "map: " + error;
        return false;
    }

    if (!m_nav.Load(nav, navSize, error)) {
        error = "navigation: " + error;
        return false;
    }

    // A mesh generated for another build of the map no longer fits its
    // geometry. Version 1 to 3 meshes do not record the size.
    if (m_nav.BspSize() != 0 && m_nav.BspSize() != bspSize) {
        error = "navigation: the mesh was generated for a different build of the map";
        return false;
    }

    std::uint32_t mapCrc = 0;
    if (!cse::botbrain::MapCrc(bsp, bspSize, mapCrc, error)) {
        error = "map: " + error;
        return false;
    }

    m_nav.AddLadders(m_bsp);
    m_hasMap = true;
    m_mapCrc = mapCrc;
    FindGoals();
    BuildRegions();
    return true;
}

void World::BuildGraph() {
    m_hasGraph = false;
    m_live = NavLive();
    if (!m_hasMap) {
        return;
    }

    NavBuildParams params;
    params.ways = m_ways;
    m_graph.Build(m_bsp, params);
    std::vector<int> brushes;
    for (const Breakable &breakable : m_bsp.Breakables()) {
        brushes.push_back(breakable.model);
    }

    for (const NavMover &mover : m_graph.Movers()) {
        brushes.push_back(mover.model);
    }

    m_live.brushes.Track(brushes);
    m_hasGraph = true;
}

bool World::LoadThreats(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (!m_hasMap) {
        m_threats.Clear();
        error = "threats need map data";
        return false;
    }

    return m_threats.Load(data, size, m_mapCrc, m_nav.Areas().size(), error);
}

bool World::LoadPresence(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (!m_hasMap) {
        m_presence.Clear();
        error = "presence needs map data";
        return false;
    }

    return m_presence.Load(data, size, m_mapCrc, m_nav.Areas().size(), error);
}

bool World::LoadNadePlaces(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (!m_hasMap) {
        m_nadePlaces.Clear();
        error = "people's grenade places need map data";
        return false;
    }

    return m_nadePlaces.Load(data, size, m_mapCrc, error);
}

bool World::LoadOpenPlaces(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (!m_hasMap) {
        m_openPlaces.Clear();
        error = "open places need map data";
        return false;
    }

    return m_openPlaces.Load(data, size, m_mapCrc, error);
}

bool World::LoadPlaces(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (!m_hasMap) {
        m_places.Clear();
        error = "places need map data";
        return false;
    }

    return m_places.Load(data, size, m_mapCrc, m_bsp.WorldMins(), m_bsp.WorldMaxs(), error);
}

bool World::LoadWays(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (!m_hasMap) {
        m_ways.clear();
        error = "ways need map data";
        return false;
    }

    return cse::botbrain::LoadWays(data, size, m_mapCrc, m_ways, error);
}

int World::AreaFor(const Vec3 &position) const {
    const int area = m_nav.AreaAt(position);
    return area >= 0 ? area : m_nav.NearestArea(position);
}

int World::RegionFor(const Vec3 &position) const {
    const int area = m_hasMap ? AreaFor(position) : -1;
    return area >= 0 ? m_areaRegions[static_cast<std::size_t>(area)] : -1;
}

// Weighted k-means over the areas' centres, each area weighing its floor
// space, from centres spread by farthest-point seeding: the same mesh always
// gives the same regions, in the server and in training data.
void World::BuildRegions() {
    // A region's typical width: a few seconds' run, about one tactical place
    // (a bomb site, a corridor, a choke point).
    constexpr float RegionWidth = 448.0f;
    // Heights count this much more than horizontal distance, so stacked
    // floors (a catwalk over a tunnel) fall into different regions.
    // Static so the distance lambda can read it without a capture; MSVC
    // rejects the uncaptured local constant.
    static constexpr float HeightWeight = 4.0f;
    constexpr int MaxRegions = 256;
    constexpr int Iterations = 24;
    constexpr float MinFloorSpace = 1.0f;
    const std::vector<NavArea> &areas = m_nav.Areas();
    m_regions.clear();
    m_areaRegions.assign(areas.size(), -1);
    if (areas.empty()) {
        return;
    }

    std::vector<float> weights(areas.size());
    float floorSpace = 0.0f;
    for (std::size_t index = 0; index < areas.size(); index++) {
        const NavArea &area = areas[index];
        weights[index] = std::max((area.hi.x - area.lo.x) * (area.hi.y - area.lo.y), MinFloorSpace);
        floorSpace += weights[index];
    }

    const int count = std::clamp(static_cast<int>(std::lround(floorSpace / (RegionWidth * RegionWidth))), 1,
        std::min(MaxRegions, static_cast<int>(areas.size())));
    const auto distance = [](const Vec3 &a, const Vec3 &b) {
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        const float dz = (a.z - b.z) * HeightWeight;
        return dx * dx + dy * dy + dz * dz;
    };

    std::vector<Vec3> centres;
    centres.push_back(areas[static_cast<std::size_t>(
        std::max_element(weights.begin(), weights.end()) - weights.begin())].center);
    std::vector<float> nearest(areas.size(), std::numeric_limits<float>::infinity());
    while (static_cast<int>(centres.size()) < count) {
        std::size_t farthest = 0;
        for (std::size_t index = 0; index < areas.size(); index++) {
            nearest[index] = std::min(nearest[index], distance(areas[index].center, centres.back()));
            if (nearest[index] > nearest[farthest]) {
                farthest = index;
            }
        }

        centres.push_back(areas[farthest].center);
    }

    for (int iteration = 0; iteration < Iterations; iteration++) {
        for (std::size_t index = 0; index < areas.size(); index++) {
            int best = 0;
            for (int centre = 1; centre < count; centre++) {
                if (distance(areas[index].center, centres[static_cast<std::size_t>(centre)])
                    < distance(areas[index].center, centres[static_cast<std::size_t>(best)])) {
                    best = centre;
                }
            }

            m_areaRegions[index] = best;
        }

        std::vector<Vec3> sums(static_cast<std::size_t>(count));
        std::vector<float> totals(static_cast<std::size_t>(count), 0.0f);
        for (std::size_t index = 0; index < areas.size(); index++) {
            const std::size_t region = static_cast<std::size_t>(m_areaRegions[index]);
            sums[region] = sums[region] + areas[index].center * weights[index];
            totals[region] += weights[index];
        }

        for (std::size_t region = 0; region < centres.size(); region++) {
            if (totals[region] > 0.0f) {
                centres[region] = sums[region] * (1.0f / totals[region]);
            }
        }
    }

    // Drop regions that lost every area, then give each its paths and the
    // area nearest its centre as its point.
    std::vector<int> renumbered(static_cast<std::size_t>(count), -1);
    for (std::size_t index = 0; index < areas.size(); index++) {
        int &region = renumbered[static_cast<std::size_t>(m_areaRegions[index])];
        if (region < 0) {
            region = static_cast<int>(m_regions.size());
            m_regions.emplace_back();
            m_regions.back().point = areas[index].center;
        }

        Region &owner = m_regions[static_cast<std::size_t>(region)];
        const Vec3 &centre = centres[static_cast<std::size_t>(m_areaRegions[index])];
        if (distance(areas[index].center, centre) < distance(owner.point, centre)) {
            owner.point = areas[index].center;
        }

        owner.areas.push_back(static_cast<int>(index));
        m_areaRegions[index] = region;
    }

    for (Region &region : m_regions) {
        region.paths.Build(m_nav, region.areas);
    }
}

void World::FindGoals() {
    std::array<GoalShape, GoalCount> shapes;
    const std::vector<GoalShape> objectives = ObjectiveShapes(m_bsp);
    for (std::size_t index = 0; index < objectives.size() && index <= GoalSecondObjective; index++) {
        shapes[index] = objectives[index];
    }

    shapes[GoalTerroristSpawn] = SpawnShape(m_bsp, "info_player_deathmatch");
    shapes[GoalCounterTerroristSpawn] = SpawnShape(m_bsp, "info_player_start");

    const std::vector<NavArea> &areas = m_nav.Areas();
    for (std::size_t slot = 0; slot < shapes.size(); slot++) {
        const GoalShape &shape = shapes[slot];
        if (shape.Empty()) {
            continue;
        }

        std::vector<int> seeds;
        Vec3 sum;
        for (const auto &[mins, maxs] : shape.boxes) {
            const std::size_t seedsBefore = seeds.size();
            for (std::size_t index = 0; index < areas.size(); index++) {
                const Vec3 &center = areas[index].center;
                if (center.x >= mins.x - ZoneAreaMarginXY && center.x <= maxs.x + ZoneAreaMarginXY
                    && center.y >= mins.y - ZoneAreaMarginXY && center.y <= maxs.y + ZoneAreaMarginXY
                    && center.z >= mins.z - ZoneAreaMarginZ && center.z <= maxs.z + ZoneAreaMarginZ) {
                    seeds.push_back(static_cast<int>(index));
                }
            }

            const Vec3 middle = (mins + maxs) * 0.5f;
            if (seeds.size() == seedsBefore) {
                seeds.push_back(AreaFor(middle));
            }

            sum = sum + middle;
        }

        for (const Vec3 &point : shape.points) {
            seeds.push_back(AreaFor(point));
            sum = sum + point;
        }

        Goal &goal = m_goals[slot];
        goal.present = true;
        goal.point = sum * (1.0f / static_cast<float>(shape.boxes.size() + shape.points.size()));
        goal.paths.Build(m_nav, seeds);
    }
}

bool World::HoldSpot(int region, bool sniper, std::uint32_t seed, Vec3 &spot) const {
    if (!m_hasMap || region < 0 || region >= RegionCount()) {
        return false;
    }

    constexpr std::uint8_t SniperFlags = NavSpotGoodSniper | NavSpotIdealSniper;
    std::vector<Vec3> spots;
    std::vector<Vec3> sniperSpots;
    for (const int area : m_regions[static_cast<std::size_t>(region)].areas) {
        for (const NavSpot &candidate : m_nav.Areas()[static_cast<std::size_t>(area)].spots) {
            // A spot in the void, behind what has to be broken first or under a
            // lift is none.
            const int ground = m_hasGraph ? m_graph.AreaAt(candidate.position) : -1;
            if (m_hasGraph
                && (ground < 0 || m_graph.Areas()[static_cast<std::size_t>(ground)].under >= 0
                    || (m_graph.Areas()[static_cast<std::size_t>(ground)].flags & NavConditional) != 0)) {
                continue;
            }

            spots.push_back(candidate.position);
            if ((candidate.flags & SniperFlags) != 0) {
                sniperSpots.push_back(candidate.position);
            }
        }
    }

    const std::vector<Vec3> &pool = sniper && !sniperSpots.empty() ? sniperSpots : spots;
    if (pool.empty()) {
        return false;
    }

    spot = pool[seed % pool.size()];
    return true;
}

} // namespace cse::botbrain
