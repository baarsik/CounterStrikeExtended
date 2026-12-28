#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "vec3.h"

namespace cse::botbrain::navtool {

// Each list a file can fill ends here; the rest is left out.
constexpr std::size_t MaxNavPlaces = 10000;
constexpr std::size_t MaxNavFindings = 10000;
constexpr std::size_t MaxNavGames = 1000;

enum class PlaceKind : std::uint8_t {
    Stuck = 0,     // a bot stayed there although its route led on, to its goal
    Failed = 1,    // a move did not land
    Blocked = 2,   // bots found the way shut
    NoWay = 3,     // a bot found no way from there to where it was sent
    Landed = 4,    // no trouble: a move landed
};

constexpr std::size_t PlaceKindCount = 5;

// "stuck", "failed", "blocked", "noway" or "landed".
const char *PlaceKindName(PlaceKind kind);

// Why it happened, and how often for that reason.
struct NavReason {
    std::string name;
    int count = 0;
};

// Where bots had trouble or a move landed, from a server's log.
struct NavPlace {
    PlaceKind kind = PlaceKind::Stuck;
    Vec3 from;
    Vec3 to;
    // How many lines told of it.
    int count = 0;
    // Failed: the move and the cause; blocked: the class of what stood there; no
    // way: who sent the bot; landed: the move. Empty for a stay.
    std::string detail;
    // Of a stay its causes, "pushing" or "standing" in a log that names none; of a
    // failed move what went wrong with it, if the log tells.
    std::vector<NavReason> reasons;
    // Lost there: how long the stays and the failed moves took together.
    float seconds = 0.0f;
};

// The detail with the reasons, those of most lines first: "holds 3, rule-off 1", or
// "gap time: short 3, stayed 1". A single reason of a stay has no number.
std::string PlaceDetail(const NavPlace &place);

// Counts place with one near it, or adds it to places; the index of the one that
// counts it now, or MaxNavPlaces without room for it. Stays from one place are one
// wherever the bots were to go, others only when they lead to one place as well.
std::size_t AddPlace(std::vector<NavPlace> &places, const NavPlace &place);

// What ReadNavLog left out.
struct NavLogStats {
    int malformed = 0;      // lines of the map that end early or hold numbers no map has
    int otherVersion = 0;   // lines after a "map" line with another CRC
    int beyondLimit = 0;    // lines for places beyond MaxNavPlaces
    int otherGraph = 0;     // lines that count, but tell of another graph of the map
};

// Adds the places in a server's console log to places: its "bot_brain:"
// lines "stuck", "failed", "blocked", "noway" and "landed" for this map, those near
// each other counted together. graph is the checksum of the navigation to compare the
// log's with, 0 for none. False when the file cannot be read or has no such line.
bool ReadNavLog(const std::string &path, const std::string &mapName, std::uint32_t crc,
    std::vector<NavPlace> &places, NavLogStats &stats, std::string &error, std::uint32_t graph = 0);

// How a game's moves of one kind ended. Whole numbers, as every number of a game that
// adds up what lines tell: a damaged log's do not fit an int.
struct NavMoveTally {
    double landed = 0.0;
    double failed = 0.0;
    // Waited in vain, for a ladder or a lift; they never began.
    double waited = 0.0;
    // Together, of those that landed and of those that did not.
    double seconds = 0.0;
    double lost = 0.0;
};

// How long a mover had the bots, and how often it took one over.
struct NavMoverTally {
    double seconds = 0.0;
    double times = 0.0;
};

// One map played, from its "map" line to the next one or the log's end.
struct NavGame {
    std::string log;
    std::string map;
    std::uint32_t crc = 0;
    // 0 in an older log.
    std::uint32_t graph = 0;
    int ways = 0;
    // As the game began; empty in an older log.
    std::vector<std::pair<std::string, std::string>> settings;
    bool settingsChanged = false;
    int rounds = 0;
    int stays = 0;
    // Stays told of later than at full speed.
    int slowStays = 0;
    double stood = 0.0;
    // From the "round" lines, 0 in an older log. lived and noWay are seconds of all
    // bots together, played is the game's time.
    double lived = 0.0;
    double played = 0.0;
    double noWay = 0.0;
    double decisions = 0.0;
    // Of lived and decisions, the terrorists'. An older log does not tell them.
    bool bySide = false;
    double livedT = 0.0;
    double decisionsT = 0.0;
    double frames = 0.0;
    double throws = 0.0;
    double blinded = 0.0;
    std::map<std::string, NavMoverTally> movers;
    std::map<std::string, NavMoveTally> moves;
    std::vector<NavPlace> places;
    // Moves that landed were logged, and the log ended early at its limit.
    bool landings = false;
    bool full = false;
    NavLogStats stats;
};

// Whether the bots of a game decided as often as they should.
enum class NavSpeed : std::uint8_t { Unknown = 0, Full, Slowed };

NavSpeed SpeedOf(const NavGame &game);
// How often a second the bots of a side decided that did so too seldom for their model, or both sides
// in an older log; negative when none did.
double SlowDecisionsOf(const NavGame &game);

// Adds the games in a server's console log to games. False when the file cannot be
// read or has none.
bool ReadNavGames(const std::string &path, std::vector<NavGame> &games, std::string &error);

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
