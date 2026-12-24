// Works on the navigation generated for a map: export writes it, with the
// map's faces and where bots had trouble, for the page viewer.html; audit
// compares it with recordings of people; summary tells what the logs of servers say
// of the bots that used it.

#include "navtool.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "audit.h"
#include "demo/map_files.h"
#include "export.h"
#include "map/bsp.h"
#include "map/movement.h"
#include "map/navgraph.h"
#include "map_faces.h"
#include "nav_log.h"
#include "output.h"
#include "summary.h"
#include "vec3.h"
#include "world.h"

namespace cse::botbrain::navtool {

namespace {

constexpr int ExitSuccess = 0;
constexpr int ExitFailure = 1;

// What export is asked for.
struct ExportOptions {
    std::string mapsDirectory;
    std::string map;
    std::string output;
    std::string ways;
    std::string audit;
    std::vector<std::string> logs;
    std::vector<std::pair<Vec3, Vec3>> routes;
    std::string page;
    MovementParams movement;
};

void PrintUsage() {
    std::fprintf(stderr,
        "usage: navtool export <maps directory> <map> <out.json | out.html>\n"
        "                      [--ways map.bbways] [--audit report.tsv] [--log server.log]...\n"
        "                      [--route \"x y z\" \"x y z\"]... [--speed 250] [--gravity 800]\n"
        "                      [--jump 268.33] [--page tools/navtool/viewer.html]\n"
        "         (the maps directory holds <map>.bsp and, for the goals, <map>.nav; a page\n"
        "         with the data in it needs --page, the viewer; --ways needs <map>.nav)\n"
        "       navtool audit, which says how\n"
        "       navtool summary, which says how\n");
}

bool EndsWith(const std::string &text, const std::string &end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

// Reads numbers with spaces between them; the whole text must be read.
bool ReadNumbers(const char *text, float *values, int count) {
    for (int index = 0; index < count; index++) {
        char *end = nullptr;
        values[index] = std::strtof(text, &end);
        if (end == text || !std::isfinite(values[index])) {
            return false;
        }

        text = end;
    }

    while (*text == ' ') {
        text++;
    }

    return *text == '\0';
}

bool ReadPlace(const char *text, Vec3 &place) {
    constexpr int Axes = 3;
    constexpr float MaxCoordinate = 32768.0f;
    float values[Axes] = {};
    if (!ReadNumbers(text, values, Axes)) {
        return false;
    }

    for (const float value : values) {
        if (std::fabs(value) > MaxCoordinate) {
            return false;
        }
    }

    place = Vec3(values[0], values[1], values[2]);
    return true;
}

// Reads the arguments after "export"; prints what is wrong with them.
bool ReadOptions(int argc, char **argv, ExportOptions &options) {
    // A server allows no more, and with less nothing moves.
    constexpr float MinMovement = 1.0f;
    constexpr float MaxMovement = 10000.0f;
    const struct {
        const char *name;
        float *value;
    } numbers[] = {
        { "--speed", &options.movement.maxSpeed },
        { "--gravity", &options.movement.gravity },
        { "--jump", &options.movement.jumpSpeed },
    };
    std::vector<std::string> names;
    for (int index = 0; index < argc; index++) {
        const std::string argument = argv[index];
        if (argument.compare(0, 2, "--") != 0) {
            names.push_back(argument);
            continue;
        }

        const int needed = argument == "--route" ? 2 : 1;
        if (index + needed >= argc) {
            return Fail(argument + " is not known or lacks its value");
        }

        const char *value = argv[index + 1];
        bool known = true;
        if (argument == "--ways") {
            options.ways = value;
        } else if (argument == "--audit") {
            options.audit = value;
        } else if (argument == "--log") {
            options.logs.push_back(value);
        } else if (argument == "--page") {
            options.page = value;
        } else if (argument == "--route") {
            std::pair<Vec3, Vec3> route;
            if (!ReadPlace(value, route.first) || !ReadPlace(argv[index + 2], route.second)) {
                return Fail("--route takes two places, each as \"x y z\"");
            }

            options.routes.push_back(route);
        } else {
            known = false;
            for (const auto &number : numbers) {
                if (argument != number.name) {
                    continue;
                }

                known = true;
                if (!ReadNumbers(value, number.value, 1) || *number.value < MinMovement
                    || *number.value > MaxMovement) {
                    return Fail(argument + " takes a number from 1 to 10000");
                }
            }
        }

        if (!known) {
            return Fail(argument + " is not known");
        }

        index += needed;
    }

    constexpr std::size_t NameCount = 3;
    if (names.size() != NameCount) {
        PrintUsage();
        return false;
    }

    options.mapsDirectory = names[0];
    options.map = names[1];
    options.output = names[2];
    return true;
}

void PrintLogStats(const std::string &path, const NavLogStats &stats) {
    if (stats.malformed > 0) {
        std::fprintf(stderr, "navtool: %s: %d damaged lines left out\n", path.c_str(), stats.malformed);
    }

    if (stats.otherVersion > 0) {
        std::fprintf(stderr, "navtool: warning: %s: %d lines are of another version of the map and left out\n",
            path.c_str(), stats.otherVersion);
    }

    if (stats.otherGraph > 0) {
        std::fprintf(stderr,
            "navtool: warning: %s: %d lines are of another graph of the map; learned ways change it too\n",
            path.c_str(), stats.otherGraph);
    }

    if (stats.beyondLimit > 0) {
        std::fprintf(stderr, "navtool: %s: more than %zu places, %d lines left out\n", path.c_str(), MaxNavPlaces,
            stats.beyondLimit);
    }
}

// "x y z" in whole units.
std::string PlaceText(const Vec3 &place) {
    return std::to_string(std::lround(place.x)) + " " + std::to_string(std::lround(place.y)) + " "
        + std::to_string(std::lround(place.z));
}

void AddGoals(const World &world, NavExport &data) {
    constexpr const char *GoalNames[GoalCount] = { "objective A", "objective B", "T spawn", "CT spawn" };
    for (int slot = 0; slot < GoalCount; slot++) {
        if (world.GoalAt(slot).present) {
            data.goals.push_back({ GoalNames[slot], world.GoalAt(slot).point });
        }
    }
}

void AddRoutes(const ExportOptions &options, NavExport &data) {
    for (const ExportGoal &from : data.goals) {
        for (const ExportGoal &to : data.goals) {
            if (&from != &to) {
                data.routes.push_back(
                    PlanRoute(*data.graph, data.ability, from.name + " to " + to.name, from.at, to.at));
            }
        }
    }

    for (const auto &[from, to] : options.routes) {
        data.routes.push_back(
            PlanRoute(*data.graph, data.ability, PlaceText(from) + " to " + PlaceText(to), from, to));
    }
}

bool Export(const ExportOptions &options) {
    const bool asPage = EndsWith(options.output, ".html");
    if (asPage && options.page.empty()) {
        return Fail("a page needs --page, the path of viewer.html");
    }

    std::string error;
    demo::MapFiles files;
    constexpr bool NeedsNav = false;
    if (!demo::ReadMapFiles(options.mapsDirectory, options.map, NeedsNav, files, error)) {
        return Fail(error);
    }

    NavExport data;
    data.map = options.map;
    data.ability = NavAbility::From(options.movement);
    data.ability.breaks = true;
    data.ability.rides = true;
    World world(options.map);
    Bsp bareMap;
    NavGraph bareGraph;
    const Bsp *map = &bareMap;
    data.graph = &bareGraph;
    if (files.hasNav) {
        if (!world.LoadMap(files.bsp.data(), files.bsp.size(), files.nav.data(), files.nav.size(), error)) {
            return Fail(options.map + ": " + error);
        }

        if (!options.ways.empty()) {
            std::vector<std::uint8_t> ways;
            if (!demo::ReadWholeFile(options.ways, ways, error)
                || !world.LoadWays(ways.data(), ways.size(), error)) {
                return Fail(options.ways + ": " + error);
            }

            data.ability.ways = true;
        }

        world.BuildGraph();
        map = &world.Map();
        data.graph = &world.Graph();
        data.crc = world.MapCrc();
        AddGoals(world, data);
    } else {
        if (!options.ways.empty()) {
            return Fail("--ways needs " + files.base + ".nav");
        }

        if (!bareMap.Load(files.bsp.data(), files.bsp.size(), error)
            || !MapCrc(files.bsp.data(), files.bsp.size(), data.crc, error)) {
            return Fail(options.map + ": " + error);
        }

        std::fprintf(stderr, "navtool: no %s.nav: the export has no goals\n", files.base.c_str());
        bareGraph.Build(bareMap, NavBuildParams());
    }

    if (!ReadMapFaces(files.bsp.data(), files.bsp.size(), *map, data.vertices, data.groups, error)) {
        return Fail(options.map + ": " + error);
    }

    if (!options.audit.empty() && !ReadAuditReport(options.audit, options.map, data.crc, data.findings, error)) {
        return Fail(error);
    }

    for (const std::string &log : options.logs) {
        NavLogStats stats;
        const bool read = ReadNavLog(log, options.map, data.crc, data.stuck, stats, error, data.graph->Id());
        PrintLogStats(log, stats);
        if (!read) {
            return Fail(error);
        }
    }

    AddRoutes(options, data);
    std::string text = WriteNavJson(data);
    if (asPage) {
        std::vector<std::uint8_t> page;
        std::string html;
        if (!demo::ReadWholeFile(options.page, page, error)) {
            return Fail(error);
        }

        if (!PutInPage(std::string(page.begin(), page.end()), text, html, error)) {
            return Fail(options.page + ": " + error);
        }

        text = std::move(html);
    }

    if (!WriteWholeFile(options.output, text.data(), text.size())) {
        return false;
    }

    std::size_t links = 0;
    for (const NavNode &area : data.graph->Areas()) {
        links += area.links.size();
    }

    const auto landings = std::count_if(data.stuck.begin(), data.stuck.end(),
        [](const NavPlace &place) { return place.kind == PlaceKind::Landed; });
    std::printf("%s: map %s crc %08x, %zu areas, %zu links, %zu routes, %zu findings, %zu places with trouble\n",
        options.output.c_str(), options.map.c_str(), static_cast<unsigned int>(data.crc), data.graph->Areas().size(),
        links, data.routes.size(), data.findings.size(),
        data.stuck.size() - static_cast<std::size_t>(landings));
    return true;
}

} // namespace

int RunNavTool(int argc, char **argv) {
    constexpr int FirstOption = 2;
    if (argc >= FirstOption && std::string(argv[1]) == "audit") {
        return RunAudit(argc - FirstOption, argv + FirstOption) ? ExitSuccess : ExitFailure;
    }

    if (argc >= FirstOption && std::string(argv[1]) == "summary") {
        return RunSummary(argc - FirstOption, argv + FirstOption) ? ExitSuccess : ExitFailure;
    }

    if (argc < FirstOption || std::string(argv[1]) != "export") {
        PrintUsage();
        return ExitFailure;
    }

    ExportOptions options;
    return ReadOptions(argc - FirstOption, argv + FirstOption, options) && Export(options) ? ExitSuccess
                                                                                          : ExitFailure;
}

} // namespace cse::botbrain::navtool
