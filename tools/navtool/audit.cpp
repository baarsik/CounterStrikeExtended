// Compares the ways people take on a map, from recordings, with those of the
// navigation generated for it, and writes the moves bots can learn from them.

#include "audit.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "demo/map_files.h"
#include "demo/snapshot_file.h"
#include "demo/threat_builder.h"
#include "demo/way_audit.h"
#include "map/ways.h"
#include "nav_log.h"
#include "output.h"
#include "world.h"

namespace cse::botbrain::navtool {

namespace {

using demo::WayAudit;
using demo::WayFinding;
using demo::WayKind;
using demo::WayKindCount;
using demo::WayUse;
using demo::WayVerdict;
using demo::WayVerdictCount;

// Fewer recordings say what a few people do.
constexpr std::uint32_t MinWayRecordings = demo::MinThreatRecordings;
// So many places of each kind are printed.
constexpr std::size_t PrintedFindings = 20;

struct AuditOptions {
    std::string mapsDirectory;
    std::string map;
    std::string ways;
    std::string report;
    std::string with;
    std::vector<std::string> recordings;
};

bool PrintUsage() {
    std::fprintf(stderr,
        "usage: navtool audit <maps directory> <map> [--ways out.bbways] [--report out.tsv]\n"
        "                     [--with in.bbways] [--list files.txt] <recording.bbsnap>...\n"
        "         (the maps directory holds <map>.bsp and <map>.nav; a list has one path a line)\n");
    return false;
}

bool ReadList(const std::string &path, std::vector<std::string> &names) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!demo::ReadWholeFile(path, bytes, error)) {
        return Fail(error);
    }

    std::string name;
    bytes.push_back('\n');
    for (const std::uint8_t byte : bytes) {
        if (byte != '\n' && byte != '\r') {
            name.push_back(static_cast<char>(byte));
        } else if (!name.empty()) {
            names.push_back(name);
            name.clear();
        }
    }

    return true;
}

bool ReadOptions(int argc, char **argv, AuditOptions &options) {
    std::vector<std::string> names;
    for (int index = 0; index < argc; index++) {
        const std::string argument = argv[index];
        if (argument.compare(0, 2, "--") != 0) {
            names.push_back(argument);
            continue;
        }

        if (index + 1 >= argc) {
            return Fail(argument + " is not known or lacks its value");
        }

        index++;
        const std::string value = argv[index];
        if (argument == "--ways") {
            options.ways = value;
        } else if (argument == "--report") {
            options.report = value;
        } else if (argument == "--with") {
            options.with = value;
        } else if (argument != "--list") {
            return Fail(argument + " is not known");
        } else if (!ReadList(value, options.recordings)) {
            return false;
        }
    }

    constexpr std::size_t FirstRecording = 2;
    if (names.size() < FirstRecording) {
        return PrintUsage();
    }

    options.mapsDirectory = names[0];
    options.map = names[1];
    options.recordings.insert(options.recordings.end(), names.begin() + FirstRecording, names.end());
    return !options.recordings.empty() || PrintUsage();
}

// Loads the map and its navigation, with the ways of a file's contents unless
// that is empty.
bool LoadNavigation(const demo::MapFiles &files, const std::vector<std::uint8_t> &ways, World &world,
    std::string &error) {
    if (!world.LoadMap(files.bsp.data(), files.bsp.size(), files.nav.data(), files.nav.size(), error)
        || (!ways.empty() && !world.LoadWays(ways.data(), ways.size(), error))) {
        return false;
    }

    world.BuildGraph();
    return true;
}

std::string PlaceText(const Vec3 &place) {
    std::array<char, 64> text {};
    std::snprintf(text.data(), text.size(), "(%.0f %.0f %.0f)", static_cast<double>(place.x),
        static_cast<double>(place.y), static_cast<double>(place.z));
    return text.data();
}

void PrintFindings(const std::vector<WayFinding> &findings) {
    std::array<std::array<int, WayVerdictCount>, WayKindCount> table {};
    for (const WayFinding &finding : findings) {
        table[static_cast<std::size_t>(finding.kind)][static_cast<std::size_t>(finding.verdict)]++;
    }

    std::printf("%-10s", "places");
    for (int verdict = 0; verdict < WayVerdictCount; verdict++) {
        std::printf(" %9s", VerdictName(static_cast<WayVerdict>(verdict)));
    }

    std::printf("\n");
    for (int kind = 0; kind < WayKindCount; kind++) {
        std::printf("%-10s", KindName(static_cast<WayKind>(kind)));
        for (const int count : table[static_cast<std::size_t>(kind)]) {
            std::printf(" %9d", count);
        }

        std::printf("\n");
    }

    for (int kind = 0; kind < WayKindCount; kind++) {
        std::size_t printed = 0;
        for (const WayFinding &finding : findings) {
            if (finding.kind != static_cast<WayKind>(kind) || printed >= PrintedFindings) {
                continue;
            }

            printed++;
            std::printf("%s %s: %s to %s, %u people in %u recordings, %u moves, %.2f s, over the graph %.2f s\n",
                KindName(finding.kind), VerdictName(finding.verdict), PlaceText(finding.from).c_str(),
                PlaceText(finding.to).c_str(), finding.people, finding.recordings, finding.moves,
                static_cast<double>(finding.seconds), static_cast<double>(finding.graphSeconds));
        }
    }
}

void PrintUses(const World &world, const std::vector<WayUse> &uses) {
    const std::vector<WayPlan> &ways = world.Graph().Ways();
    for (std::size_t way = 0; way < ways.size() && way < uses.size(); way++) {
        std::printf("way %zu: %s to %s, %llu recorded moves, %llu after less than a run\n", way,
            PlaceText(ways[way].way.takeoff).c_str(), PlaceText(ways[way].way.landing).c_str(),
            static_cast<unsigned long long>(uses[way].moves), static_cast<unsigned long long>(uses[way].stopped));
    }
}

bool SameWay(const NavWay &left, const NavWay &right) {
    return Length(left.takeoff - right.takeoff) == 0.0f && Length(left.landing - right.landing) == 0.0f
        && left.style == right.style;
}

// Leaves out the ways that the map's normal navigation does not take.
bool KeepAccepted(const demo::MapFiles &files, const std::string &map, std::uint32_t crc, std::uint32_t recordings,
    std::vector<NavWay> &ways) {
    if (ways.empty()) {
        return true;
    }

    World world(map);
    std::string error;
    if (!LoadNavigation(files, SerializeWays(crc, recordings, ways), world, error)) {
        return Fail(error);
    }

    const std::vector<WayPlan> &accepted = world.Graph().Ways();
    const auto refused = std::stable_partition(ways.begin(), ways.end(), [&accepted](const NavWay &way) {
        return std::any_of(accepted.begin(), accepted.end(),
            [&way](const WayPlan &plan) { return SameWay(plan.way, way); });
    });
    for (auto way = refused; way != ways.end(); ++way) {
        std::fprintf(stderr, "navtool: warning: the navigation does not take the way from %s to %s\n",
            PlaceText(way->takeoff).c_str(), PlaceText(way->landing).c_str());
    }

    ways.erase(refused, ways.end());
    return true;
}

bool WriteReport(const AuditOptions &options, std::uint32_t crc, std::uint32_t recordings,
    const std::vector<WayFinding> &findings) {
    std::vector<NavFinding> lines;
    for (const WayFinding &finding : findings) {
        NavFinding line;
        line.kind = KindName(finding.kind);
        line.verdict = VerdictName(finding.verdict);
        line.people = static_cast<int>(finding.people);
        line.recordings = static_cast<int>(finding.recordings);
        line.moves = static_cast<int>(finding.moves);
        line.from = finding.from;
        line.to = finding.to;
        line.seconds = finding.seconds;
        line.graphSeconds = finding.graphSeconds;
        lines.push_back(line);
    }

    const std::string text = AuditReportText(options.map, crc, recordings, lines);
    return WriteWholeFile(options.report, text.data(), text.size());
}

bool Audit(const AuditOptions &options) {
    std::string error;
    demo::MapFiles files;
    constexpr bool NeedsNav = true;
    std::vector<std::uint8_t> known;
    if (!demo::ReadMapFiles(options.mapsDirectory, options.map, NeedsNav, files, error)
        || (!options.with.empty() && !demo::ReadWholeFile(options.with, known, error))) {
        return Fail(error);
    }

    World world(options.map);
    if (!options.with.empty() && known.empty()) {
        return Fail(options.with + ": empty");
    }

    if (!LoadNavigation(files, known, world, error)) {
        return Fail(options.map + ": " + error);
    }

    WayAudit audit(world);
    for (const std::string &path : options.recordings) {
        demo::SnapshotReader reader;
        if (!reader.Open(path, error) || !audit.Add(reader, error)) {
            std::fprintf(stderr, "navtool: %s: %s, skipped\n", path.c_str(), error.c_str());
        }
    }

    const std::uint32_t recordings = audit.Stats().recordings;
    if (recordings == 0) {
        return Fail("no recording of this version of " + options.map);
    }

    if (!options.ways.empty() && recordings < MinWayRecordings) {
        return Fail(std::to_string(recordings) + " recordings, learned ways need at least "
            + std::to_string(MinWayRecordings));
    }

    std::vector<WayFinding> findings;
    std::vector<NavWay> learned;
    audit.Finish(findings, learned);
    std::printf("map %s crc %08x: %u recordings, %llu samples, %llu on ground the graph lacks\n", options.map.c_str(),
        static_cast<unsigned int>(world.MapCrc()), recordings,
        static_cast<unsigned long long>(audit.Stats().samples),
        static_cast<unsigned long long>(audit.Stats().groundless));
    std::printf("%llu moves off the graph's ground and back, %llu much slower over it\n",
        static_cast<unsigned long long>(audit.Stats().moves), static_cast<unsigned long long>(audit.Stats().slower));
    PrintFindings(findings);
    PrintUses(world, audit.Uses());
    if (!options.report.empty() && !WriteReport(options, world.MapCrc(), recordings, findings)) {
        return false;
    }

    if (options.ways.empty()) {
        return true;
    }

    // Those it had stay in the file.
    std::vector<NavWay> ways;
    for (const WayPlan &plan : world.Graph().Ways()) {
        ways.push_back(plan.way);
    }

    ways.insert(ways.end(), learned.begin(), learned.end());
    if (!KeepAccepted(files, options.map, world.MapCrc(), recordings, ways)) {
        return false;
    }

    if (ways.empty()) {
        return Fail("no way to learn, " + options.ways + " is not written");
    }

    const std::vector<std::uint8_t> bytes = SerializeWays(world.MapCrc(), recordings, ways);
    if (!WriteWholeFile(options.ways, bytes.data(), bytes.size())) {
        return false;
    }

    std::printf("%s: %zu ways\n", options.ways.c_str(), ways.size());
    return true;
}

} // namespace

bool RunAudit(int argc, char **argv) {
    AuditOptions options;
    return ReadOptions(argc, argv, options) && Audit(options);
}

} // namespace cse::botbrain::navtool
