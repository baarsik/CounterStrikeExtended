// Generates navigation for real maps and compares it with their ZBot meshes:
// how long generation takes, what it finds, how much of each mesh the other
// covers, how long the quickest paths between the map's goals take, as the map
// is and for a player that breaks what stands in its way, how long planning them
// takes with and without ways that are closed for a while, what a way that is
// blocked costs, how long a route takes to look at a push, what became of the
// jumps the generation tried, and which ladders a simulated player that a route
// leads gets up and down. It names the map's lifts and what the paths take by
// lift. With --jumps it also says how many simulated players land the jumps from
// around their takeoffs. With learned ways from another directory it says what
// they cost and save. With --points it takes one map without a mesh and measures
// the way between two points and back.
// Usage: nav_bench [--jumps] [--ways <directory>] <maps directory> <map name>...
//        nav_bench --points <x,y,z> <x,y,z> <map.bsp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "ladder_climber.h"
#include "map/hops.h"
#include "map/live.h"
#include "map/navgraph.h"
#include "map/route.h"
#include "map/ways.h"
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

// How long planning a path takes, in milliseconds: the quickest of a few
// runs, as other programs only make one longer.
double PlanMs(const NavGraph &graph, const Vec3 &from, const Vec3 &to, const NavAbility &ability,
    const NavQuery &query) {
    constexpr int Runs = 10;
    double best = 0.0;
    for (int run = 0; run < Runs; run++) {
        std::vector<NavStep> path;
        const auto start = std::chrono::steady_clock::now();
        graph.FindPath(from, to, ability, path, query);
        const double time =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        best = run == 0 ? time : std::min(best, time);
    }

    return best;
}

// Delays for the links of the areas a path leads through, from its start on.
NavQuery DelaysAlong(const NavGraph &graph, const std::vector<NavStep> &path) {
    constexpr std::size_t MostDelays = 128;
    constexpr float DelaySeconds = 20.0f;
    NavQuery query;
    for (const NavStep &step : path) {
        const int links = static_cast<int>(graph.Areas()[static_cast<std::size_t>(step.key.area)].links.size());
        for (int link = 0; link < links && query.delays.size() < MostDelays; link++) {
            AddDelay(query.delays, { step.key.area, link }, DelaySeconds);
        }
    }

    return query;
}

// The value that a share of sorted values lies at or below.
double Quantile(const std::vector<double> &sorted, double share) {
    const std::size_t place = static_cast<std::size_t>(share * static_cast<double>(sorted.size()));
    return sorted[std::min(place, sorted.size() - 1)];
}

void PrintPlanTimes(const char *name, std::vector<double> &times) {
    if (times.empty()) {
        return;
    }

    std::sort(times.begin(), times.end());
    std::printf("  plans: %s, median %.3f ms, p95 %.3f ms, longest %.3f ms\n", name, times[times.size() / 2],
        Quantile(times, 0.95), times.back());
}

// When the search has a path from start enter its last area, in seconds.
float ArrivalSeconds(const NavGraph &graph, const Vec3 &start, const std::vector<NavStep> &path,
    const NavAbility &ability, const NavQuery &query) {
    float seconds = 0.0f;
    Vec3 place = start;
    const NavLink *into = nullptr;
    for (const NavStep &step : path) {
        const NavNode &node = graph.Areas()[static_cast<std::size_t>(step.key.area)];
        const bool crouching = (node.flags & NavCrouchOnly) != 0;
        const float speed = crouching ? ability.walkSpeed * MovementParams().duckSpeedFactor : ability.walkSpeed;
        seconds += Length(step.from - place) / speed;
        for (const NavDelay &delay : query.delays) {
            seconds = delay.key == step.key ? std::max(seconds, delay.seconds) : seconds;
        }

        const NavLink &link = node.links[static_cast<std::size_t>(step.key.link)];
        seconds += into != nullptr ? NavGraph::RestSeconds(*into, link, ability) : 0.0f;
        seconds += NavGraph::LinkSecondsFrom(node, link, ability);
        into = &link;
        place = step.to;
    }

    return seconds;
}

// What it costs a player to find one walk of a path blocked for a while when it
// comes to the area before it, for each of them.
struct Detours {
    std::size_t tried = 0;
    // It waits for the walk to open, as no way around is quicker.
    std::size_t still = 0;
    // How much later the others arrive.
    std::vector<double> extra;
};

void TryDetours(const NavGraph &graph, const Vec3 &start, const Vec3 &goal, const NavAbility &ability,
    Detours &detours) {
    constexpr float BlockSeconds = 20.0f;
    std::vector<NavStep> path;
    if (!graph.FindPath(start, goal, ability, path)) {
        return;
    }

    Vec3 place = start;
    for (std::size_t index = 0; index < path.size(); index++) {
        const NavStep &step = path[index];
        const Vec3 entered = place;
        place = step.to;
        if (step.move != NavMove::Walk) {
            continue;
        }

        NavQuery query;
        AddDelay(query.delays, step.key, BlockSeconds);
        std::vector<NavStep> around;
        if (!graph.FindPath(entered, goal, ability, around, query)) {
            continue;
        }

        detours.tried++;
        const bool waits = std::any_of(
            around.begin(), around.end(), [&step](const NavStep &other) { return other.key == step.key; });
        if (waits) {
            detours.still++;
            continue;
        }

        const std::vector<NavStep> rest(path.begin() + static_cast<std::ptrdiff_t>(index), path.end());
        detours.extra.push_back(ArrivalSeconds(graph, entered, around, ability, query)
            - ArrivalSeconds(graph, entered, rest, ability, NavQuery()));
    }
}

void PrintDetours(Detours &detours) {
    if (detours.extra.empty()) {
        return;
    }

    std::sort(detours.extra.begin(), detours.extra.end());
    std::printf("  one walk blocked: %zu tried, %zu still through it, around it median %.1f s, p90 %.1f s, longest "
                "%.1f s\n",
        detours.tried, detours.still, Quantile(detours.extra, 0.5), Quantile(detours.extra, 0.9),
        detours.extra.back());
}

// How long a route takes for a push, for a player that gets nowhere at any
// place along its way, in a world with as many blocks as it can hold.
void TimePushes(const NavGraph &graph, const Vec3 &start, const Vec3 &goal) {
    constexpr int PushesAtPlace = 1000;
    constexpr float CommandSeconds = 0.01f;
    constexpr int MostBlocks = 128;
    Route route;
    NavLive live;
    live.brushes = graph.WholeBrushes();
    RouteInput input;
    input.feet = start;
    input.onGround = true;
    input.time = 1.0f;
    input.flags = BB_MOVEMENT_SHARES_BLOCKS;
    RouteOutput output;
    route.SetGoal(goal);
    route.Update(graph, input, output, nullptr, &live);
    for (int area = 0; area < MostBlocks && static_cast<std::size_t>(area) < graph.Areas().size(); area++) {
        live.blocks.Report({ area, 0 }, 1, input.time);
        live.blocks.Report({ area, 0 }, 2, input.time);
    }

    const std::vector<NavWaypoint> points = route.Points();
    RoutePush push;
    push.speed = input.movement.maxSpeed;
    std::size_t pushes = 0;
    int stuck = 0;
    const auto began = std::chrono::steady_clock::now();
    for (std::size_t index = 0; index + 1 < points.size(); index++) {
        input.feet = points[index].point;
        input.time += CommandSeconds;
        route.Update(graph, input, output, nullptr, &live);
        push.yaw = output.pathYaw;
        for (int turn = 0; turn < PushesAtPlace; turn++) {
            NavBlock block;
            input.time += CommandSeconds;
            stuck += route.Push(graph, input, push, live, block) ? 1 : 0;
            pushes++;
        }
    }

    const double micros =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - began).count();
    std::printf("  pushes: %zu, stuck %d, %.3f us each\n", pushes, stuck,
        micros / static_cast<double>(std::max<std::size_t>(1, pushes)));
}

float SmoothedLength(const std::vector<NavWaypoint> &points) {
    float length = 0.0f;
    for (std::size_t index = 1; index < points.size(); index++) {
        length += Length(points[index].point - points[index - 1].point);
    }

    return length;
}

// Prints what the map's breakables add to the graph.
void PrintBreakables(const NavGraph &graph, const NavBrushes &brushes) {
    std::size_t broken = 0;
    for (const Breakable &breakable : graph.Breakables()) {
        broken += std::isfinite(graph.BreakSeconds(breakable.model, &brushes)) ? 1 : 0;
    }

    std::size_t opened = 0;
    std::size_t conditional = 0;
    std::size_t supported = 0;
    std::size_t links[MaxLinkBrushes] = {};
    for (const NavNode &area : graph.Areas()) {
        // Each of these areas is one sample.
        opened += area.needs[0] != 0 ? 1 : 0;
        conditional += (area.flags & NavConditional) != 0 ? 1 : 0;
        supported += area.support != 0 ? 1 : 0;
        for (const NavLink &link : area.links) {
            const auto named =
                std::count_if(link.breaks.begin(), link.breaks.end(), [](int model) { return model != 0; });
            if (named > 0) {
                links[named - 1]++;
            }
        }
    }

    std::printf("  breakables: %zu, bots break %zu; added samples %zu, links through one %zu, two %zu; areas on one "
                "%zu, only behind one %zu\n",
        graph.Breakables().size(), broken, opened, links[0], links[1], supported, conditional);
}

// Prints each lift: its floors, the buttons by them, from which sides players get
// on, and how many rides there are from there.
void PrintMovers(const NavGraph &graph) {
    for (std::size_t number = 0; number < graph.Movers().size(); number++) {
        const NavMover &mover = graph.Movers()[number];
        std::size_t rides[2] = {};
        std::size_t under = 0;
        for (const NavNode &area : graph.Areas()) {
            under += area.under == static_cast<int>(number) ? 1 : 0;
            for (const NavLink &link : area.links) {
                if (link.move == NavMove::Ride && link.record == static_cast<int>(number)) {
                    rides[link.stop]++;
                }
            }
        }

        std::printf("  lift *%d: %.1f s, %s, areas under it %zu;", mover.model,
            static_cast<double>(mover.travelSeconds), mover.stays ? "stays" : "returns", under);
        for (std::size_t index = 0; index < mover.stops.size(); index++) {
            const NavStop &stop = mover.stops[index];
            const auto beside = [&stop](const auto &isBeside) {
                return std::any_of(stop.boardings.begin(), stop.boardings.end(),
                    [&isBeside](const NavBoarding &boarding) { return isBeside(boarding.feet); });
            };
            std::string sides;
            sides += beside([&mover](const Vec3 &feet) { return feet.y > mover.maxs.y; }) ? " north" : "";
            sides += beside([&mover](const Vec3 &feet) { return feet.x > mover.maxs.x; }) ? " east" : "";
            sides += beside([&mover](const Vec3 &feet) { return feet.y < mover.mins.y; }) ? " south" : "";
            sides += beside([&mover](const Vec3 &feet) { return feet.x < mover.mins.x; }) ? " west" : "";
            const std::string button = stop.button.model != 0 ? "button *" + std::to_string(stop.button.model)
                                                              : std::string("no button");
            std::printf(" stop %zu floor %.0f %s from%s, rides %zu;", index, static_cast<double>(stop.floorZ),
                button.c_str(), sides.c_str(), rides[index]);
        }

        std::printf("\n");
    }
}

// Prints on how many ladder links a player lands that starts at their takeoff,
// and that starts at different places around it. It is hurt by any fall, so that
// it does not drop where it can climb; one that would take another way is still
// counted by itself.
void PrintLadders(const Bsp &map, const NavGraph &graph) {
    constexpr float SafeFallSpeed = 150.0f;
    // Both nearer than a player begins a climb from.
    constexpr float Aside = 24.0f;
    constexpr float Lift = 18.0f;
    const std::vector<botbrain_fixture::LadderBox> ladders = botbrain_fixture::LadderBoxes(map);
    MovementParams params;
    params.maxSafeFallSpeed = SafeFallSpeed;
    // Down and up.
    std::size_t tried[2] = {};
    std::size_t landed[2] = {};
    std::size_t triedAround[2] = {};
    std::size_t landedAround[2] = {};
    std::size_t otherWay = 0;
    float seconds = 0.0f;
    float slowest = 0.0f;
    // How fast climbs turned the view, up and down and to the sides.
    float pitchRate = 0.0f;
    float yawRate = 0.0f;
    const Vec3 lift(0.0f, 0.0f, Lift + botbrain_fixture::StandingClimberHalfHeight);
    for (const NavNode &area : graph.Areas()) {
        for (const NavLink &link : area.links) {
            if (link.move != NavMove::Ladder) {
                continue;
            }

            const std::size_t up = link.to.z > link.from.z ? 1 : 0;
            const botbrain_fixture::ClimbResult climb =
                botbrain_fixture::ClimbLink(map, ladders, graph, link, link.from, params);
            otherWay += climb.planned ? 0 : 1;
            tried[up] += climb.planned ? 1 : 0;
            landed[up] += climb.planned && climb.landed ? 1 : 0;
            seconds += climb.planned && climb.landed ? climb.seconds : 0.0f;
            for (const float x : { -Aside, 0.0f, Aside }) {
                for (const float y : { -Aside, 0.0f, Aside }) {
                    // On the floor there, if a player gets there from the takeoff.
                    const Vec3 above = link.from + lift + Vec3(x, y, 0.0f);
                    const TraceResult way = map.Trace(link.from + lift, above, Hull::Standing, TraceMask::Navigation);
                    const TraceResult floor = map.Trace(
                        above, above - Vec3(0.0f, 0.0f, 2.0f * Lift), Hull::Standing, TraceMask::Navigation);
                    if (way.startSolid || way.fraction < 1.0f || floor.fraction >= 1.0f) {
                        continue;
                    }

                    const Vec3 start = floor.end - Vec3(0.0f, 0.0f, botbrain_fixture::StandingClimberHalfHeight);
                    const botbrain_fixture::ClimbResult around =
                        botbrain_fixture::ClimbLink(map, ladders, graph, link, start, params);
                    triedAround[up] += around.planned ? 1 : 0;
                    landedAround[up] += around.planned && around.landed ? 1 : 0;
                    pitchRate = std::max(pitchRate, around.view.fastestPitch);
                    yawRate = std::max(yawRate, around.view.fastestYaw);
                    slowest = around.landed ? std::max(slowest, around.seconds) : slowest;
                }
            }
        }
    }

    const std::size_t climbs = landed[0] + landed[1];
    std::printf("  ladders: %zu, up %zu of %zu, down %zu of %zu, another way quicker %zu, mean %.1f s; from around "
                "the takeoffs up %zu of %zu, down %zu of %zu, slowest %.1f s; the view turns up to %.0f degrees a "
                "second up and down, %.0f to the sides\n",
        graph.Ladders().size(), landed[1], tried[1], landed[0], tried[0], otherWay,
        climbs > 0 ? static_cast<double>(seconds) / static_cast<double>(climbs) : 0.0, landedAround[1],
        triedAround[1], landedAround[0], triedAround[0], static_cast<double>(slowest),
        static_cast<double>(pitchRate), static_cast<double>(yawRate));
}

// Prints what became of the hops the graph tried, and how much longer it took to
// build with them: the quickest of a few builds of each kind, by turns.
void PrintHopTests(const Bsp &map, const NavGraph &graph) {
    constexpr int Runs = 3;
    double times[2] = {};
    for (int run = 0; run < Runs; run++) {
        for (const std::size_t tries : { 0, 1 }) {
            NavBuildParams params;
            params.hopFrameBudget = tries != 0 ? params.hopFrameBudget : 0;
            NavGraph other;
            const auto start = std::chrono::steady_clock::now();
            other.Build(map, params);
            const double took =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            times[tries] = run == 0 ? took : std::min(times[tries], took);
        }
    }

    const NavHopCounts &counts = graph.HopCounts();
    std::printf("  jumps: tested %d, always %d, sometimes %d, never %d (erased %d, kept %d), %d frames, %.0f ms of "
                "%.0f\n",
        counts.always + counts.sometimes + counts.never, counts.always, counts.sometimes, counts.never, counts.erased,
        counts.never - counts.erased, counts.frames, times[1] - times[0], times[1]);
}

// Whether a player that begins a hop in this state is up there in the end: it
// lands within the tries of a bot, and stands there some time later.
bool LandsHop(const PlayerMover &mover, const HopPlan &plan, PlayerMoveState state) {
    constexpr float StaysSeconds = 0.5f;
    constexpr float SameHeight = 20.0f;
    const MovementParams &params = mover.Params();
    HopProgress progress;
    for (float time = 0.0f; time < HopSeconds; time += params.frameSeconds) {
        HopSteps steps;
        const HopOutcome outcome =
            SteerHop(plan, state, params, time > 0.0f ? params.frameSeconds : 0.0f, HopTries, progress, steps);
        if (outcome == HopOutcome::Failed) {
            return false;
        }

        if (outcome == HopOutcome::Landed) {
            for (float stood = 0.0f; stood < StaysSeconds; stood += params.frameSeconds) {
                mover.Step(state, MoveInput());
            }

            return std::fabs(PlayerMover::FeetZ(state) - plan.landing.z) < SameHeight;
        }

        MoveInput input;
        input.yaw = steps.yaw;
        input.forward = steps.speed;
        input.jump = steps.jump;
        input.duck = steps.duck;
        mover.Step(state, input);
    }

    return false;
}

// Prints from how many places around their takeoffs simulated players land the
// hops of a graph, by how high those are: standing and running past the takeoff,
// rested and with a jump just behind them. Those nobody lands are left out.
void PrintHopLandings(const Bsp &map, const NavGraph &graph) {
    constexpr float Rises[] = { 44.0f, 55.0f, 62.0f };
    constexpr std::size_t Ranges = sizeof(Rises) / sizeof(Rises[0]);
    constexpr float FrameSeconds = 1.0f / 30.0f;
    constexpr float Circle = 6.2831853f;
    constexpr int Places = 8;
    constexpr float Speed = 240.0f;
    // They run past the takeoff at this angle to the way there.
    constexpr float Slant = 0.6f;
    constexpr float JustJumped = 1300.0f;
    constexpr float Step = 18.0f;
    const Vec3 up(0.0f, 0.0f, botbrain_fixture::StandingClimberHalfHeight);
    // For a trace of the ducking hull over steps.
    const Vec3 raised(0.0f, 0.0f, 2.0f * Step);
    MovementParams params;
    params.frameSeconds = FrameSeconds;
    const PlayerMover mover(map, params, TraceMask::Navigation);
    std::size_t tried[Ranges][2] = {};
    std::size_t landed[Ranges][2] = {};
    for (const NavNode &area : graph.Areas()) {
        for (const NavLink &link : area.links) {
            if (!IsHop(link.move) || link.seconds <= 0.0f || link.seconds >= HopUnfitSeconds) {
                continue;
            }

            HopPlan plan;
            PlanHop(&map, link.from, link.to, link.hopStart, link.move == NavMove::CrouchJump, plan);
            const std::size_t range = static_cast<std::size_t>(
                std::find_if(std::begin(Rises), std::end(Rises) - 1, [&link](float rise) { return link.rise < rise; })
                - std::begin(Rises));
            for (int number = 0; number < 2 * Places; number++) {
                const float distance = number < Places ? 16.0f : 40.0f;
                const float angle = Circle * static_cast<float>(number) / static_cast<float>(Places);
                const Vec3 place = link.from + Vec3(std::cos(angle), std::sin(angle), 0.0f) * distance;
                const TraceResult ground = map.Trace(place + up + Vec3(0.0f, 0.0f, Step),
                    place + up - Vec3(0.0f, 0.0f, Step), Hull::Standing, TraceMask::Navigation);
                const Vec3 feet = ground.end - up;
                const TraceResult way = map.Trace(feet + raised, link.from + raised, Hull::Ducking,
                    TraceMask::Navigation);
                if (ground.startSolid || ground.fraction >= 1.0f || way.startSolid || way.fraction < 1.0f) {
                    continue;
                }

                for (const bool runs : { false, true }) {
                    for (const std::size_t tired : { 0, 1 }) {
                        PlayerMoveState state = mover.Stand(feet);
                        const float across = angle + Slant;
                        state.velocity =
                            Vec3(-std::cos(across), -std::sin(across), 0.0f) * (runs ? Speed : 0.0f);
                        state.staminaMs = tired != 0 ? JustJumped : 0.0f;
                        tried[range][tired]++;
                        landed[range][tired] += LandsHop(mover, plan, state) ? 1 : 0;
                    }
                }
            }
        }
    }

    const auto share = [](std::size_t part, std::size_t whole) {
        return 100.0 * static_cast<double>(part) / static_cast<double>(std::max<std::size_t>(1, whole));
    };
    for (std::size_t range = 0; range < Ranges; range++) {
        const std::size_t starts = tried[range][0] + tried[range][1];
        std::printf("  jumps with a rise up to %.0f: %zu starts, landed %.1f%%, rested %.1f%%, tired %.1f%%\n",
            static_cast<double>(Rises[range]), starts, share(landed[range][0] + landed[range][1], starts),
            share(landed[range][0], tried[range][0]), share(landed[range][1], tried[range][1]));
    }
}

// Prints how many of a map's learned ways the graph takes, how much longer it
// takes to build with them, and how much sooner a player is at the map's goals.
void PrintWays(const World &world, const NavGraph &without, const std::vector<std::uint8_t> &file) {
    constexpr int Runs = 3;
    // By this much a way is not longer.
    constexpr double RoundingSeconds = 0.001;
    std::vector<NavWay> ways;
    std::string error;
    if (!LoadWays(file.data(), file.size(), world.MapCrc(), ways, error)) {
        std::printf("  ways: %s\n", error.c_str());
        return;
    }

    // The quickest of a few builds of each kind, by turns.
    NavGraph graph;
    double seconds[2] = {};
    for (int run = 0; run < Runs; run++) {
        for (const std::size_t with : { 0, 1 }) {
            NavBuildParams params;
            if (with != 0) {
                params.ways = ways;
            }

            const auto start = std::chrono::steady_clock::now();
            graph.Build(world.Map(), params);
            const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            seconds[with] = run == 0 ? took : std::min(seconds[with], took);
        }
    }

    NavAbility ability = NavAbility::From(MovementParams());
    ability.ways = true;
    std::size_t pairs = 0;
    std::size_t quicker = 0;
    std::size_t longer = 0;
    double most = 0.0;
    std::vector<double> times;
    for (int from = 0; from < GoalCount; from++) {
        for (int to = 0; to < GoalCount; to++) {
            if (from == to || !world.GoalAt(from).present || !world.GoalAt(to).present) {
                continue;
            }

            const Vec3 a = world.GoalAt(from).point;
            const Vec3 b = world.GoalAt(to).point;
            const auto arrival = [&](const NavGraph &over) {
                std::vector<NavStep> path;
                over.FindPath(a, b, ability, path);
                const Vec3 last = path.empty() ? a : path.back().to;
                return static_cast<double>(
                    ArrivalSeconds(over, a, path, ability, NavQuery()) + Length(b - last) / ability.walkSpeed);
            };
            const double saved = arrival(without) - arrival(graph);
            pairs++;
            quicker += saved > RoundingSeconds ? 1 : 0;
            longer += saved < -RoundingSeconds ? 1 : 0;
            most = std::max(most, saved);
            times.push_back(PlanMs(graph, a, b, ability, NavQuery()));
        }
    }

    std::printf("  ways: %zu of %zu, built in %.2f s, without in %.2f s; of %zu ways between goals %zu quicker, by "
                "at most %.1f s, %zu longer\n",
        graph.Ways().size(), ways.size(), seconds[1], seconds[0], pairs, quicker, most, longer);
    PrintPlanTimes("over learned ways", times);
}

// Prints the way from one place to another, with or without lifts.
void PrintWay(const NavGraph &graph, const Vec3 &from, const Vec3 &to, bool rides, const char *name) {
    const NavBrushes brushes = graph.WholeBrushes();
    NavAbility ability = NavAbility::From(MovementParams());
    ability.rides = rides;
    NavQuery query;
    query.brushes = &brushes;
    std::vector<NavStep> path;
    const bool found = graph.FindPath(from, to, ability, path, query);
    std::vector<NavWaypoint> points;
    NavGraph::Smooth(from, to, path, points);
    const auto taken = std::count_if(
        path.begin(), path.end(), [](const NavStep &step) { return step.move == NavMove::Ride; });
    std::printf("    %s: %s, smoothed %.0f, by lift %d, %.3f ms\n", name, found ? "found" : "NONE",
        static_cast<double>(SmoothedLength(points)), static_cast<int>(taken),
        PlanMs(graph, from, to, ability, query));
}

int BenchPoints(const char *const *arguments) {
    Vec3 points[2];
    for (std::size_t index = 0; index < 2; index++) {
        Vec3 &point = points[index];
        if (std::sscanf(arguments[index], "%f,%f,%f", &point.x, &point.y, &point.z) != 3) {
            std::printf("not a point: %s\n", arguments[index]);
            return 1;
        }
    }

    std::vector<std::uint8_t> bsp;
    Bsp map;
    std::string error = "cannot be read";
    if (!ReadFile(arguments[2], bsp) || !map.Load(bsp.data(), bsp.size(), error)) {
        std::printf("%s: %s\n", arguments[2], error.c_str());
        return 1;
    }

    NavGraph graph;
    const auto start = std::chrono::steady_clock::now();
    graph.Build(map, NavBuildParams());
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%s: %.2f s, %zu samples, %zu areas\n", arguments[2], seconds, graph.CellCount(),
        graph.Areas().size());
    PrintMovers(graph);
    for (const std::size_t from : { 0, 1 }) {
        std::printf("  %s -> %s\n", arguments[from], arguments[1 - from]);
        PrintWay(graph, points[from], points[1 - from], false, "on foot");
        PrintWay(graph, points[from], points[1 - from], true, "lifts at their first stop");
    }

    return 0;
}

void Bench(const std::string &directory, const std::string &name, const std::string &waysDirectory, bool jumps) {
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
    const NavBrushes brushes = graph.WholeBrushes();
    PrintBreakables(graph, brushes);
    PrintHopTests(world.Map(), graph);
    if (jumps) {
        PrintHopLandings(world.Map(), graph);
    }

    PrintLadders(world.Map(), graph);
    PrintMovers(graph);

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
    std::vector<double> plainTimes;
    std::vector<double> delayedTimes;
    std::vector<double> breakingTimes;
    Detours detours;
    // The way with the most steps.
    std::size_t mostSteps = 0;
    Vec3 longStart;
    Vec3 longGoal;
    const char *const GoalNames[GoalCount] = { "objective A", "objective B", "T spawn", "CT spawn" };
    for (int from = 0; from < GoalCount; from++) {
        for (int to = from + 1; to < GoalCount; to++) {
            if (!world.GoalAt(from).present || !world.GoalAt(to).present) {
                continue;
            }

            const Vec3 a = world.GoalAt(from).point;
            const Vec3 b = world.GoalAt(to).point;
            TryDetours(graph, a, b, runner, detours);
            TryDetours(graph, b, a, runner, detours);
            for (const NavAbility *ability : { &runner, static_cast<const NavAbility *>(&tired) }) {
                std::vector<NavStep> path;
                const auto pathStart = std::chrono::steady_clock::now();
                const bool found = graph.FindPath(a, b, *ability, path);
                const double pathMs =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pathStart).count();
                plainTimes.push_back(PlanMs(graph, a, b, *ability, NavQuery()));
                delayedTimes.push_back(PlanMs(graph, a, b, *ability, DelaysAlong(graph, path)));
                if (path.size() > mostSteps) {
                    mostSteps = path.size();
                    longStart = a;
                    longGoal = b;
                }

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

                // The same way where breakables may be broken for it.
                NavAbility breaker = *ability;
                breaker.breaks = true;
                NavQuery query;
                query.brushes = &brushes;
                std::vector<NavStep> brokenPath;
                const bool opened = graph.FindPath(a, b, breaker, brokenPath, query);
                breakingTimes.push_back(PlanMs(graph, a, b, breaker, query));
                std::vector<NavWaypoint> brokenPoints;
                NavGraph::Smooth(a, b, brokenPath, brokenPoints);
                std::string models;
                for (const NavWaypoint &point : brokenPoints) {
                    for (const int model : point.breaks) {
                        models += model != 0 ? " " + std::to_string(model) : "";
                    }
                }

                std::printf("    breaking: %s, smoothed %.0f, breaks%s\n", opened ? "found" : "NONE",
                    SmoothedLength(brokenPoints), models.empty() ? " nothing" : models.c_str());
            }

            if (!graph.Movers().empty()) {
                PrintWay(graph, a, b, true, "lifts at their first stop");
            }

            // ZBot's walking distance between the goals' areas, for scale.
            const PathField &field = world.GoalAt(to).paths;
            const int zbotArea = world.AreaFor(a);
            if (!field.Empty() && zbotArea >= 0) {
                std::printf("    ZBot walking distance %.0f\n", field.Distance(zbotArea));
            }
        }
    }

    PrintPlanTimes("no delays", plainTimes);
    PrintPlanTimes("up to 128 delays", delayedTimes);
    PrintPlanTimes("breaking", breakingTimes);
    PrintDetours(detours);
    if (mostSteps > 0) {
        TimePushes(graph, longStart, longGoal);
    }

    std::vector<std::uint8_t> ways;
    if (!waysDirectory.empty() && ReadFile(waysDirectory + "/" + name + ".bbways", ways)) {
        PrintWays(world, graph, ways);
    }
}

} // namespace

int main(int argc, char **argv) {
    constexpr int PointArguments = 5;
    if (argc == PointArguments && std::strcmp(argv[1], "--points") == 0) {
        return BenchPoints(argv + 2);
    }

    int first = 1;
    const bool jumps = argc > first && std::strcmp(argv[first], "--jumps") == 0;
    first += jumps ? 1 : 0;
    const bool hasWays = argc > first + 1 && std::strcmp(argv[first], "--ways") == 0;
    const char *const waysDirectory = hasWays ? argv[first + 1] : "";
    first += hasWays ? 2 : 0;
    if (argc < first + 2) {
        std::printf("usage: nav_bench [--jumps] [--ways <directory>] <maps directory> <map name>...\n"
                    "       nav_bench --points <x,y,z> <x,y,z> <map.bsp>\n");
        return 1;
    }

    for (int index = first + 1; index < argc; index++) {
        Bench(argv[first], argv[index], waysDirectory, jumps);
    }

    return 0;
}
