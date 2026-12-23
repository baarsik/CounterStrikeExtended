#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "vec3.h"

namespace cse::botbrain::navtool {

// Each list a file can fill ends here; the rest is left out.
constexpr std::size_t MaxNavPlaces = 10000;
constexpr std::size_t MaxNavFindings = 10000;

enum class PlaceKind : std::uint8_t {
    Stuck = 0,     // a bot stayed there although its route led on, to its goal
    Failed = 1,    // a move did not land
    Blocked = 2,   // bots found the way shut
};

// "stuck", "failed" or "blocked".
const char *PlaceKindName(PlaceKind kind);

// Where bots had trouble, from a server's log.
struct NavPlace {
    PlaceKind kind = PlaceKind::Stuck;
    Vec3 from;
    Vec3 to;
    // How many lines told of it.
    int count = 0;
    // Stuck: "pushing" or "standing"; failed: the move and the cause; blocked:
    // the class of what stood there.
    std::string detail;
};

// What ReadNavLog left out.
struct NavLogStats {
    int malformed = 0;      // lines of the map that end early or hold numbers no map has
    int otherVersion = 0;   // lines after a "map" line with another CRC
    int beyondLimit = 0;    // lines for places beyond MaxNavPlaces
};

// Adds the places in a server's console log to places: its "bot_brain:"
// lines "stuck", "failed" and "blocked" for this map, those near each other
// counted together. False when the file cannot be read or has no such line.
bool ReadNavLog(const std::string &path, const std::string &mapName, std::uint32_t crc,
    std::vector<NavPlace> &places, NavLogStats &stats, std::string &error);

// A finding of an audit of the navigation against recordings.
struct NavFinding {
    std::string kind;
    std::string verdict;
    int people = 0;
    int recordings = 0;
    int moves = 0;
    Vec3 from;
    Vec3 to;
    float seconds = 0.0f;
    // Over the graph; infinite without a way.
    float graphSeconds = 0.0f;
};

// An audit's report: a line naming the map and how many recordings it was
// compared with, a line of column names and a line for each finding, with tabs
// between the columns.
std::string AuditReportText(const std::string &mapName, std::uint32_t crc, std::uint32_t recordings,
    const std::vector<NavFinding> &findings);

// Reads an audit's report, which must be of this map.
bool ReadAuditReport(const std::string &path, const std::string &mapName, std::uint32_t crc,
    std::vector<NavFinding> &findings, std::string &error);

} // namespace cse::botbrain::navtool
