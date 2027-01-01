#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "map/bsp.h"
#include "map/live.h"
#include "map/nav.h"
#include "map/navgraph.h"
#include "nade_places.h"
#include "places.h"
#include "presence.h"
#include "smoke.h"
#include "stops.h"
#include "threats.h"
#include "vec3.h"

namespace cse::botbrain {

// Places a bot may want to reach, by slot. Objectives follow the map's entity
// order: bomb sites on bomb maps; the rescue zone and the hostages on hostage
// maps; the VIP or escape zones otherwise.
enum GoalSlot : int {
    GoalFirstObjective = 0,
    GoalSecondObjective = 1,
    GoalTerroristSpawn = 2,
    GoalCounterTerroristSpawn = 3,
    GoalCount = 4,
};

struct Goal {
    bool present = false;
    Vec3 point;          // where the goal is: a zone's centre or the centroid of its points
    PathField paths;     // walking distances to the goal's areas
};

// A part of the map a bot can be sent to: neighbouring navigation areas,
// about RegionWidth across. Bots choose where in a region to go themselves.
struct Region {
    Vec3 point;          // the centre of the region's most central area
    std::vector<int> areas;
    PathField paths;     // walking distances to the region's areas
};

// Per-map knowledge shared by every bot on the map: geometry, navigation and
// goals. A world without map data still names its map, but features that need
// the map are unavailable.
class World {
public:
    explicit World(std::string mapName) : m_mapName(std::move(mapName)) {
    }

    // Loads the map's BSP and navigation mesh, which must have been generated
    // for that BSP; on failure the world keeps no map data and error says why.
    bool LoadMap(const std::uint8_t *bsp, std::size_t bspSize, const std::uint8_t *nav, std::size_t navSize,
        std::string &error);

    const std::string &MapName() const {
        return m_mapName;
    }

    bool HasMapData() const {
        return m_hasMap;
    }

    // The map's CRC, as demos record it; 0 without map data.
    std::uint32_t MapCrc() const {
        return m_mapCrc;
    }

    // Loads where enemies show up on this map, built for the loaded map and
    // mesh; without map data or on failure the world has no threats and
    // error says why.
    bool LoadThreats(const std::uint8_t *data, std::size_t size, std::string &error);

    const ThreatMap &Threats() const {
        return m_threats;
    }

    // Loads how often enemies are near each area over a round, built for the
    // loaded map and mesh; without map data or on failure the world knows
    // nothing of it and error says why.
    bool LoadPresence(const std::uint8_t *data, std::size_t size, std::string &error);

    const PresenceMap &Presence() const {
        return m_presence;
    }

    // Loads where people look and enemies come into sight, built for the loaded map; without
    // map data or on failure there is no such table and error says why.
    bool LoadPlaces(const std::uint8_t *data, std::size_t size, std::string &error);

    const PlaceTable &Places() const {
        return m_places;
    }

    // Loads how open each place is, learned on the loaded map; without map data or on
    // failure no place is known and error says why.
    bool LoadOpenPlaces(const std::uint8_t *data, std::size_t size, std::string &error);

    // Loads how much more or less often bots stop where it is open or not, for every
    // map; on failure they stop as they learned and error says why.
    bool LoadStops(const std::uint8_t *data, std::size_t size, std::string &error) {
        return m_stops.Load(data, size, error);
    }

    bool KnowsStops() const {
        return m_openPlaces.Loaded() && m_stops.Loaded();
    }

    // The factors on the odds that a bot of team with its feet there begins to stand
    // and goes on, so long after the freeze time ended; 1 without both files.
    StopFactors StopsAt(int team, const Vec3 &feet, float roundSeconds) const {
        return m_stops.At(m_openPlaces.ClassAt(team, feet), roundSeconds);
    }

    // Loads where people throw grenades, recorded on the loaded map; without map
    // data or on failure there are no such places and error says why.
    bool LoadNadePlaces(const std::uint8_t *data, std::size_t size, std::string &error);

    const NadePlaces &PeoplesNades() const {
        return m_nadePlaces;
    }

    const Bsp &Map() const {
        return m_bsp;
    }

    const NavMesh &Navigation() const {
        return m_nav;
    }

    // Loads the moves people were seen to make on this map, which BuildGraph
    // then adds to the navigation; without map data or on failure there are
    // none and error says why.
    bool LoadWays(const std::uint8_t *data, std::size_t size, std::string &error);

    // Generates the world's own navigation from the map's geometry, which
    // bots plan their ways over, and starts its live state afresh; takes up
    // to a second on large maps.
    void BuildGraph();

    bool HasGraph() const {
        return m_hasGraph;
    }

    const NavGraph &Graph() const {
        return m_graph;
    }

    // What is true of the graph's ways now.
    NavLive &Live() {
        return m_live;
    }

    const NavLive &Live() const {
        return m_live;
    }

    // The smoke that hides players now.
    SmokeClouds &Smoke() {
        return m_smoke;
    }

    const SmokeClouds &Smoke() const {
        return m_smoke;
    }

    const Goal &GoalAt(int slot) const {
        return m_goals[static_cast<std::size_t>(slot)];
    }

    // The navigation area under position, or the nearest one.
    int AreaFor(const Vec3 &position) const;

    int RegionCount() const {
        return static_cast<int>(m_regions.size());
    }

    const Region &RegionAt(int region) const {
        return m_regions[static_cast<std::size_t>(region)];
    }

    // The region of a navigation area, or -1 without map data.
    int RegionOfArea(int area) const {
        return m_hasMap && area >= 0 && static_cast<std::size_t>(area) < m_areaRegions.size()
            ? m_areaRegions[static_cast<std::size_t>(area)]
            : -1;
    }

    // The region of the navigation area under position, or of the nearest
    // one; -1 without map data.
    int RegionFor(const Vec3 &position) const;

    // A spot in region for a player to hold: one of the mesh's hiding spots
    // there that the world's navigation reaches, sniper spots first for a
    // sniper, picked by seed. False when the region has none.
    bool HoldSpot(int region, bool sniper, std::uint32_t seed, Vec3 &spot) const;

private:
    void FindGoals();
    void BuildRegions();

    std::string m_mapName;
    bool m_hasMap = false;
    std::uint32_t m_mapCrc = 0;
    Bsp m_bsp;
    NavMesh m_nav;
    std::vector<NavWay> m_ways;
    bool m_hasGraph = false;
    NavGraph m_graph;
    NavLive m_live;
    SmokeClouds m_smoke;
    std::array<Goal, GoalCount> m_goals;
    std::vector<Region> m_regions;
    std::vector<int> m_areaRegions;
    ThreatMap m_threats;
    PresenceMap m_presence;
    PlaceTable m_places;
    NadePlaces m_nadePlaces;
    OpenPlaces m_openPlaces;
    StopTable m_stops;
};

} // namespace cse::botbrain
