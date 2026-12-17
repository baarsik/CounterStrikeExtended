// Generates navigation for real maps and compares it with their ZBot meshes:
// how long generation takes, what it finds, how much of each mesh the other
// covers, and how long the quickest paths between the map's goals take.
// Usage: nav_bench <maps directory> <map name>...

#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "map/navgraph.h"
#include "world.h"

namespace {

using namespace cse::botbrain;

bool ReadFile(const std::string &path, std::vector<std::uint8_t> &data) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return false;
    }

    data.clear();
    std::uint8_t buffer[65536];
    for (std::size_t read = 0; (read = std::fread(buffer, 1, sizeof(buffer), file)) > 0;) {
        data.insert(data.end(), buffer, buffer + read);
    }

    std::fclose(file);
    return true;
}

const char *MoveName(NavMove move) {
    static const char *const Names[NavMoveCount] = { "walk", "crouch", "drop", "jump", "crouchjump", "gap", "ladder" };
    return Names[static_cast<int>(move)];
}

void Bench(const std::string &directory, const std::string &name) {
    constexpr float CoverReach = 24.0f;
    std::vector<std::uint8_t> bsp;
    std::vector<std::uint8_t> nav;
    if (!ReadFile(directory + "/" + name + ".bsp", bsp) || !ReadFile(directory + "/" + name + ".nav", nav)) {
        std::printf("%s: missing .bsp or .nav\n", name.c_str());
        return;
    }

    World world(name);
    std::string error;
    if (!world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error)) {
        std::printf("%s: %s\n", name.c_str(), error.c_str());
        return;
    }

    NavGraph graph;
    NavBuildParams params;
    const auto start = std::chrono::steady_clock::now();
    graph.Build(world.Map(), params);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::size_t moves[NavMoveCount] = {};
    std::size_t crouchAreas = 0;
    for (const NavNode &area : graph.Areas()) {
        crouchAreas += (area.flags & NavCrouchOnly) != 0 ? 1 : 0;
        for (const NavLink &link : area.links) {
            moves[static_cast<int>(link.move)]++;
        }
    }

    std::printf("%s: %.2f s, %zu samples, %zu areas (%zu crouch only), ZBot %zu areas\n  links:", name.c_str(),
        seconds, graph.CellCount(), graph.Areas().size(), crouchAreas, world.Navigation().Areas().size());
    for (int move = 0; move < NavMoveCount; move++) {
        std::printf(" %s %zu", MoveName(static_cast<NavMove>(move)), moves[move]);
    }

    std::printf("\n");

    // Coverage both ways: area centres the other finds ground under. ZBot
    // areas count only where a player fits, as some lie in sky or walls.
    constexpr float DuckingHalfHeight = 18.0f;
    std::size_t zbotAreas = 0;
    std::size_t zbotCovered = 0;
    for (const NavArea &area : world.Navigation().Areas()) {
        const Vec3 mins = world.Map().WorldMins();
        const Vec3 maxs = world.Map().WorldMaxs();
        const float rest = area.center.z + DuckingHalfHeight;
        bool fits = false;
        for (const auto &[low, high] : world.Map().ClearSpans(area.center.x, area.center.y, mins.z, maxs.z,
                 Hull::Ducking, TraceMask::Navigation)) {
            fits = fits || (std::fabs(low - rest) <= CoverReach && high > low);
        }

        if (!fits) {
            continue;
        }

        zbotAreas++;
        zbotCovered += graph.NearestArea(area.center, CoverReach) >= 0 ? 1 : 0;
    }

    std::size_t ownCovered = 0;
    for (const NavNode &area : graph.Areas()) {
        const Vec3 above = area.center + Vec3(0.0f, 0.0f, 1.0f);
        const int zbot = world.Navigation().AreaAt(above);
        ownCovered += zbot >= 0 ? 1 : 0;
    }

    std::printf("  ZBot area centres a player fits on (%zu) on generated ground %.1f%%, generated area centres on ZBot "
                "areas %.1f%%\n",
        zbotAreas, 100.0 * static_cast<double>(zbotCovered) / static_cast<double>(std::max<std::size_t>(1, zbotAreas)),
        100.0 * static_cast<double>(ownCovered) / static_cast<double>(std::max<std::size_t>(1, graph.Areas().size())));

    // Paths between the goals, for a knife runner and for a player whose
    // jumps are lower (stamina) and who will not jump gaps.
    const NavAbility runner = NavAbility::From(params.movement);
    NavAbility tired = runner;
    tired.jumpSpeed *= 0.8f;
    tired.runSpeed = 0.0f;
    const char *const GoalNames[GoalCount] = { "objective A", "objective B", "T spawn", "CT spawn" };
    for (int from = 0; from < GoalCount; from++) {
        for (int to = from + 1; to < GoalCount; to++) {
            if (!world.GoalAt(from).present || !world.GoalAt(to).present) {
                continue;
            }

            const Vec3 a = world.GoalAt(from).point;
            const Vec3 b = world.GoalAt(to).point;
            for (const NavAbility *ability : { &runner, static_cast<const NavAbility *>(&tired) }) {
                std::vector<NavStep> path;
                const auto pathStart = std::chrono::steady_clock::now();
                const bool found = graph.FindPath(a, b, *ability, path);
                const double pathMs =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pathStart).count();
                float length = 0.0f;
                Vec3 previous = a;
                std::size_t special = 0;
                for (const NavStep &step : path) {
                    length += Length(step.from - previous) + Length(step.to - step.from);
                    previous = step.to;
                    special += step.move != NavMove::Walk && step.move != NavMove::Crouch ? 1 : 0;
                }

                length += Length(b - previous);
                std::vector<NavWaypoint> points;
                NavGraph::Smooth(a, b, path, points);
                // Smoothed walks should stay on ground: probes along them
                // with an area under them.
                constexpr float ProbeSpacing = 8.0f;
                float smoothed = 0.0f;
                std::size_t probes = 0;
                std::size_t grounded = 0;
                for (std::size_t index = 1; index < points.size(); index++) {
                    const Vec3 &segmentStart = points[index - 1].point;
                    const Vec3 &end = points[index].point;
                    smoothed += Length(end - segmentStart);
                    if (points[index].move != NavMove::Walk) {
                        continue;
                    }

                    // Ground between the ends' heights counts, as the
                    // ground need not rise or fall evenly between them.
                    constexpr float LevelSpacing = 48.0f;
                    const float low = std::min(segmentStart.z, end.z);
                    const float high = std::max(segmentStart.z, end.z);
                    const int count = std::max(1, static_cast<int>(Length2D(end - segmentStart) / ProbeSpacing));
                    for (int probe = 0; probe <= count; probe++) {
                        const float fraction = static_cast<float>(probe) / static_cast<float>(count);
                        const Vec3 point = segmentStart + (end - segmentStart) * fraction;
                        bool onGround = false;
                        for (float z = high; z >= low - LevelSpacing && !onGround; z -= LevelSpacing) {
                            onGround = graph.AreaAt(Vec3(point.x, point.y, z)) >= 0;
                        }

                        probes++;
                        grounded += onGround ? 1 : 0;
                    }
                }

                std::printf("  %s -> %s (%s): %s, %zu steps, %zu special, %.0f units, smoothed %.0f in %zu points "
                            "(%.1f%% on ground), %.2f ms\n",
                    GoalNames[from], GoalNames[to], ability == &runner ? "runner" : "tired", found ? "found" : "NONE",
                    path.size(), special, length, smoothed, points.size(),
                    100.0 * static_cast<double>(grounded) / static_cast<double>(std::max<std::size_t>(1, probes)),
                    pathMs);
            }

            // ZBot's walking distance between the goals' areas, for scale.
            const PathField &field = world.GoalAt(to).paths;
            const int zbotArea = world.AreaFor(a);
            if (!field.Empty() && zbotArea >= 0) {
                std::printf("    ZBot walking distance %.0f\n", field.Distance(zbotArea));
            }
        }
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        std::printf("usage: nav_bench <maps directory> <map name>...\n");
        return 1;
    }

    for (int index = 2; index < argc; index++) {
        Bench(argv[1], argv[index]);
    }

    return 0;
}
