#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "map/navgraph.h"
#include "map_faces.h"
#include "nav_log.h"
#include "vec3.h"

namespace cse::botbrain::navtool {

struct ExportGoal {
    std::string name;
    Vec3 at;
};

// A way over the graph, as a route leads a bot along it.
struct ExportRoute {
    std::string name;
    Vec3 from;
    Vec3 to;
    // Where the search starts and ends, -1 when there is no ground near.
    int fromArea = -1;
    int toArea = -1;
    bool found = false;
    // The seconds the search counts, to where the way enters the last area.
    float cost = 0.0f;
    // Along points.
    float length = 0.0f;
    std::vector<NavWaypoint> points;
};

// Plans over a map as a round begins: its breakables are all whole, and breakable
// at the map's health, and its lifts at their first stops.
ExportRoute PlanRoute(const NavGraph &graph, const NavAbility &ability, const std::string &name, const Vec3 &from,
    const Vec3 &to);

// What the viewer shows of a map.
struct NavExport {
    std::string map;
    std::uint32_t crc = 0;
    NavAbility ability;
    const NavGraph *graph = nullptr;
    std::vector<Vec3> vertices;
    std::vector<MapGroup> groups;
    std::vector<ExportGoal> goals;
    std::vector<ExportRoute> routes;
    std::vector<NavFinding> findings;
    // From logs, moves that landed too.
    std::vector<NavPlace> stuck;
};

// The "botbrain-nav" JSON document of data, whose graph must be set. The same
// data gives the same text. It is ASCII and holds no '<', so it can stand in
// an HTML script element.
std::string WriteNavJson(const NavExport &data);

// Puts json into the viewer's page, between the tags of its one, empty data
// element. False when the page does not have exactly one.
bool PutInPage(const std::string &page, const std::string &json, std::string &html, std::string &error);

} // namespace cse::botbrain::navtool
