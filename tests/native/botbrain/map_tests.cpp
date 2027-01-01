// Map loading checks on a synthetic version 30 BSP: a walled room with a
// pillar, a glass wall brush entity and two visibility leaves; and the
// movement simulation and navigation generated in it.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "ladder_climber.h"
#include "map/bsp.h"
#include "map/gaps.h"
#include "map/hops.h"
#include "map/ladders.h"
#include "map/movement.h"
#include "map/movers.h"
#include "map/nav.h"
#include "map/navgraph.h"
#include "map/route.h"
#include "map/ways.h"
#include "map_fixture.h"

namespace {

using namespace cse::botbrain;
using namespace botbrain_fixture;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "map_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool Near(float value, float expected) {
    constexpr float Tolerance = 0.01f;
    return std::fabs(value - expected) <= Tolerance;
}


void TestLoading() {
    const std::vector<std::uint8_t> file = RoomMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    CHECK(error.empty());

    CHECK(map.Entities().size() == 4);
    if (map.Entities().size() == 4) {
        const BspEntity &wall = map.Entities()[1];
        CHECK(wall.ClassName() == "func_wall");
        CHECK(wall.BrushModel() == 1);
        const BspEntity &spawn = map.Entities()[2];
        CHECK(spawn.BrushModel() == -1);
        CHECK(Near(spawn.Origin().x, -400.0f));
        CHECK(Near(spawn.Origin().z, 36.0f));
    }

    Vec3 mins;
    Vec3 maxs;
    CHECK(map.ModelBounds(1, mins, maxs));
    CHECK(Near(mins.x, GlassNear));
    CHECK(!map.ModelBounds(2, mins, maxs));
    CHECK(Near(map.WorldMaxs().z, RoomHeight));

    // Malformed files are rejected.
    CHECK(!map.Load(file.data(), file.size() / 2, error));
    std::vector<std::uint8_t> wrongVersion = file;
    wrongVersion[0] = 29;
    CHECK(!map.Load(wrongVersion.data(), wrongVersion.size(), error));
    const std::vector<std::uint8_t> cyclic = RoomMap(NodeLinks::Cycle);
    CHECK(!map.Load(cyclic.data(), cyclic.size(), error));
    CHECK(!error.empty());

    // Shared subtrees load and trace like separate copies.
    const std::vector<std::uint8_t> shared = RoomMap(NodeLinks::Shared);
    CHECK(map.Load(shared.data(), shared.size(), error));
    const Vec3 start(-400.0f, 0.0f, 100.0f);
    const TraceResult trace = map.Trace(start, Vec3(0.0f, 0.0f, 100.0f), Hull::Ducking, TraceMask::Movement);
    CHECK(Near(trace.end.x, -(PillarHalfWidth + HullHalfWidth) - DistEpsilon));
}

// A BSP whose only lumps are the given entities and planes.
std::vector<std::uint8_t> LumpOnlyMap(const std::string &entities, const std::string &planes) {
    constexpr std::int32_t Version = 30;
    constexpr int Lumps = 15;
    constexpr int EntitiesLump = 0;
    constexpr int PlanesLump = 1;
    constexpr std::int32_t HeaderSize = static_cast<std::int32_t>(sizeof(std::int32_t) * (1 + 2 * Lumps));
    std::vector<std::uint8_t> file;
    PutS32(file, Version);
    const std::int32_t entitiesSize = static_cast<std::int32_t>(entities.size());
    for (int lump = 0; lump < Lumps; lump++) {
        if (lump == EntitiesLump) {
            PutS32(file, HeaderSize);
            PutS32(file, entitiesSize);
        } else if (lump == PlanesLump) {
            PutS32(file, HeaderSize + entitiesSize);
            PutS32(file, static_cast<std::int32_t>(planes.size()));
        } else {
            PutS32(file, HeaderSize);
            PutS32(file, 0);
        }
    }

    file.insert(file.end(), entities.begin(), entities.end());
    file.insert(file.end(), planes.begin(), planes.end());
    return file;
}

void TestMapCrc() {
    // CRC-32 of "123456789" is 0xCBF43926; the engine leaves it uninverted.
    constexpr std::uint32_t UninvertedCheckValue = 0x340BC6D9u;
    std::uint32_t crc = 0;
    std::string error;
    std::vector<std::uint8_t> file = LumpOnlyMap("{ }", "123456789");
    CHECK(MapCrc(file.data(), file.size(), crc, error));
    CHECK(crc == UninvertedCheckValue);

    // Entities do not count; any other lump does.
    file = LumpOnlyMap("{ \"classname\" \"worldspawn\" }", "123456789");
    CHECK(MapCrc(file.data(), file.size(), crc, error));
    CHECK(crc == UninvertedCheckValue);
    file = LumpOnlyMap("{ }", "123456780");
    CHECK(MapCrc(file.data(), file.size(), crc, error));
    CHECK(crc != UninvertedCheckValue);

    CHECK(!MapCrc(file.data(), file.size() - 1, crc, error));
    CHECK(!error.empty());
}

void TestTraces() {
    const std::vector<std::uint8_t> file = RoomMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));

    constexpr float EyeHeight = 100.0f;
    CHECK(map.PointContents(Vec3(100.0f, 100.0f, EyeHeight)) == ContentsEmpty);
    CHECK(map.PointContents(Vec3(0.0f, 0.0f, EyeHeight)) == ContentsSolid);
    CHECK(map.PointContents(Vec3(600.0f, 0.0f, EyeHeight)) == ContentsSolid);

    // Sight is blocked by the pillar but not by the glass.
    const Vec3 west(-400.0f, 0.0f, EyeHeight);
    CHECK(map.LineOfSight(west, Vec3(-100.0f, 0.0f, EyeHeight)));
    CHECK(!map.LineOfSight(west, Vec3(250.0f, 0.0f, EyeHeight)));
    CHECK(map.LineOfSight(Vec3(250.0f, 0.0f, EyeHeight), Vec3(400.0f, 0.0f, EyeHeight)));
    CHECK(map.LineOfSight(west, Vec3(-400.0f, 400.0f, EyeHeight)));

    // A standing player walking east stops at the pillar's hull face.
    TraceResult trace = map.Trace(west, Vec3(0.0f, 0.0f, EyeHeight), Hull::Standing, TraceMask::Movement);
    const float pillarFace = -(PillarHalfWidth + HullHalfWidth);
    CHECK(Near(trace.end.x, pillarFace - DistEpsilon));
    CHECK(Near(trace.fraction, (pillarFace - DistEpsilon - west.x) / (0.0f - west.x)));
    CHECK(Near(trace.normal.x, -1.0f));
    CHECK(!trace.startSolid);

    // The glass wall stops movement but not sight lines.
    const Vec3 beforeGlass(250.0f, 0.0f, EyeHeight);
    const Vec3 pastGlass(400.0f, 0.0f, EyeHeight);
    trace = map.Trace(beforeGlass, pastGlass, Hull::Standing, TraceMask::Movement);
    CHECK(Near(trace.end.x, GlassNear - HullHalfWidth - DistEpsilon));
    trace = map.Trace(beforeGlass, pastGlass, Hull::Point, TraceMask::Vision);
    CHECK(trace.fraction == 1.0f);
    trace = map.Trace(beforeGlass, pastGlass, Hull::Point, TraceMask::Movement);
    CHECK(Near(trace.end.x, GlassNear - DistEpsilon));

    // Falling players land with their hull on the floor.
    const Vec3 below(-400.0f, 0.0f, -100.0f);
    trace = map.Trace(west, below, Hull::Standing, TraceMask::Movement);
    CHECK(Near(trace.end.z, StandingHalfHeight + DistEpsilon));
    trace = map.Trace(west, below, Hull::Ducking, TraceMask::Movement);
    CHECK(Near(trace.end.z, DuckingHalfHeight + DistEpsilon));

    // Starting inside the pillar is solid.
    trace = map.Trace(Vec3(0.0f, 0.0f, EyeHeight), west, Hull::Standing, TraceMask::Movement);
    CHECK(trace.startSolid);
    CHECK(trace.fraction == 0.0f);
}

void TestVisibility() {
    const std::vector<std::uint8_t> file = RoomMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));

    constexpr float Eye = 50.0f;
    const Vec3 playerMins(-17.0f, -17.0f, -37.0f);
    const Vec3 playerMaxs(17.0f, 17.0f, 37.0f);
    const Vec3 eastPlayer(200.0f, 100.0f, Eye);
    const Vec3 westPlayer(-200.0f, 0.0f, Eye);

    // East of the pillar only sees east; the view origin merges leaves within
    // eight units, so standing near the boundary sees both.
    const Vec3 eastView(200.0f, 0.0f, Eye);
    CHECK(map.PotentiallyVisible(eastView, eastPlayer + playerMins, eastPlayer + playerMaxs));
    CHECK(!map.PotentiallyVisible(eastView, westPlayer + playerMins, westPlayer + playerMaxs));
    CHECK(map.PotentiallyVisible(westPlayer, westPlayer + playerMins, westPlayer + playerMaxs));
    const Vec3 nearBoundary(PillarHalfWidth + 4.0f, 100.0f, Eye);
    CHECK(map.PotentiallyVisible(nearBoundary, westPlayer + playerMins, westPlayer + playerMaxs));
    // A box reaching into the east leaf is visible from the east.
    const Vec3 straddling(PillarHalfWidth, 200.0f, Eye);
    CHECK(map.PotentiallyVisible(eastView, straddling + playerMins, straddling + playerMaxs));
}


void TestNavigation() {
    NavMesh mesh;
    std::string error;
    const std::vector<std::uint8_t> file = NavFile(TestAreas);
    CHECK(mesh.Load(file.data(), file.size(), error));
    CHECK(mesh.Areas().size() == TestAreas.size());
    CHECK(mesh.BspSize() == NavBspSize);
    if (mesh.Areas().size() != TestAreas.size()) {
        return;
    }

    constexpr int West = 0;
    constexpr int Corridor = 1;
    constexpr int East = 2;
    constexpr int Balcony = 3;
    CHECK(mesh.Areas()[West].successors == std::vector<int>({ Corridor, East }));
    // Hiding spots keep their position and flags.
    CHECK(mesh.Areas()[East].spots.size() == 1);
    if (mesh.Areas()[East].spots.size() == 1) {
        const NavSpot &spot = mesh.Areas()[East].spots.front();
        CHECK(Near(spot.position.x, 300.0f) && Near(spot.position.y, 0.0f) && Near(spot.position.z, 0.0f));
        CHECK(spot.flags == TestSniperSpotFlags);
    }


    constexpr float StandingOrigin = 36.0f;
    CHECK(mesh.AreaAt(Vec3(0.0f, 200.0f, StandingOrigin)) == Corridor);
    CHECK(mesh.AreaAt(Vec3(300.0f, 0.0f, StandingOrigin)) == East);
    CHECK(mesh.AreaAt(Vec3(300.0f, 250.0f, BalconyZ + StandingOrigin)) == Balcony);
    // Under the balcony nothing is below the position; far above, it is out of reach.
    CHECK(mesh.AreaAt(Vec3(300.0f, 250.0f, StandingOrigin)) == -1);
    CHECK(mesh.AreaAt(Vec3(300.0f, 0.0f, 500.0f)) == -1);
    CHECK(mesh.NearestArea(Vec3(300.0f, 250.0f, StandingOrigin)) == East);

    NavArea sloped;
    sloped.lo = Vec3(0.0f, 0.0f, 0.0f);
    sloped.hi = Vec3(100.0f, 100.0f, 100.0f);
    sloped.northEastZ = 0.0f;
    sloped.southWestZ = 100.0f;
    CHECK(Near(sloped.GroundZ(50.0f, 50.0f), 50.0f));
    CHECK(Near(sloped.GroundZ(-50.0f, 0.0f), 0.0f));

    // Routes follow one-way links: east reaches west only through the corridor.
    PathField toWest;
    toWest.Build(mesh, { West });
    CHECK(toWest.Distance(West) == 0.0f);
    CHECK(toWest.NextArea(mesh, West) == -1);
    CHECK(toWest.NextArea(mesh, East) == Corridor);
    const NavArea &west = mesh.Areas()[West];
    const NavArea &corridor = mesh.Areas()[Corridor];
    const NavArea &east = mesh.Areas()[East];
    CHECK(Near(toWest.Distance(East), Length(east.center - corridor.center) + Length(corridor.center - west.center)));
    PathField toEast;
    toEast.Build(mesh, { East });
    CHECK(toEast.NextArea(mesh, West) == East);

    // The balcony is unreachable until the map's ladder links it.
    PathField toBalcony;
    toBalcony.Build(mesh, { Balcony });
    CHECK(toBalcony.Distance(East) == PathField::Unreachable);
    const std::vector<std::uint8_t> map = RoomMap();
    Bsp bsp;
    CHECK(bsp.Load(map.data(), map.size(), error));
    mesh.AddLadders(bsp);
    toBalcony.Build(mesh, { Balcony });
    CHECK(toBalcony.NextArea(mesh, East) == Balcony);
    CHECK(toBalcony.Distance(West) < PathField::Unreachable);

    // Malformed files are rejected.
    const std::vector<std::uint8_t> repeated = NavFile({ TestAreas[0], TestAreas[0] });
    CHECK(!mesh.Load(repeated.data(), repeated.size(), error));
    CHECK(!mesh.Load(file.data(), file.size() - 1, error));
    std::vector<std::uint8_t> wrongMagic = file;
    wrongMagic[0] = 0;
    CHECK(!mesh.Load(wrongMagic.data(), wrongMagic.size(), error));
    CHECK(!mesh.Load(nullptr, 0, error));

    // An area with swapped corners is kept, as in ZBot, and so is one with
    // absurd extents; both must stay inside the lookup grid.
    constexpr float Huge = 1.0e30f;
    const std::vector<std::uint8_t> swapped = NavFile({ { 1, 1000.0f, 1000.0f, 650.0f, 100.0f, 0.0f, {} } });
    CHECK(mesh.Load(swapped.data(), swapped.size(), error));
    CHECK(mesh.AreaAt(Vec3(800.0f, 500.0f, StandingOrigin)) == -1);
    const std::vector<std::uint8_t> endless = NavFile({ TestAreas[0], { 2, -Huge, Huge, Huge, -Huge, 0.0f, {} } });
    CHECK(mesh.Load(endless.data(), endless.size(), error));
    CHECK(mesh.Areas().size() == 2);
}

// Overwrites one float of a model's record: mins, then maxs.
void SetModelBound(std::vector<std::uint8_t> &file, int model, int bound, float value) {
    constexpr std::size_t DirectoryEntryBytes = 2 * sizeof(std::int32_t);
    constexpr std::size_t TestModelBytes = 64;
    std::int32_t offset = 0;
    std::memcpy(&offset, file.data() + sizeof(std::int32_t) + LumpModels * DirectoryEntryBytes, sizeof(offset));
    std::memcpy(file.data() + static_cast<std::size_t>(offset) + static_cast<std::size_t>(model) * TestModelBytes
            + static_cast<std::size_t>(bound) * sizeof(value),
        &value, sizeof(value));
}

void TestWorldBounds() {
    constexpr int MinX = 0;
    constexpr int MaxY = 4;
    std::string error;
    for (const float bound : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
             1.0e9f }) {
        std::vector<std::uint8_t> file = RoomMap();
        SetModelBound(file, 0, MaxY, bound);
        Bsp map;
        CHECK(!map.Load(file.data(), file.size(), error));
    }

    // A ladder without sensible bounds is searched for within the grid only.
    std::vector<std::uint8_t> file = RoomMap();
    SetModelBound(file, 1, MinX, -1.0e30f);
    SetModelBound(file, 1, MaxY, std::numeric_limits<float>::infinity());
    Bsp map;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    CHECK(!graph.Areas().empty());
}

void TestClearSpans() {
    const std::vector<std::uint8_t> file = RoomMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));

    // Over the floor a hull's origin is clear from resting on the floor to
    // touching the ceiling.
    constexpr float Below = -100.0f;
    constexpr float Above = RoomHeight + 100.0f;
    auto spans = map.ClearSpans(-400.0f, 0.0f, Below, Above, Hull::Standing, TraceMask::Movement);
    CHECK(spans.size() == 1);
    if (spans.size() == 1) {
        CHECK(Near(spans[0].first, StandingHalfHeight));
        CHECK(Near(spans[0].second, RoomHeight - StandingHalfHeight));
    }

    spans = map.ClearSpans(-400.0f, 0.0f, Below, Above, Hull::Ducking, TraceMask::Movement);
    CHECK(spans.size() == 1);
    if (spans.size() == 1) {
        CHECK(Near(spans[0].first, DuckingHalfHeight));
        CHECK(Near(spans[0].second, RoomHeight - DuckingHalfHeight));
    }

    // Nothing in the pillar or the glass wall brush, unless brushes are left
    // out.
    CHECK(map.ClearSpans(0.0f, 0.0f, Below, Above, Hull::Standing, TraceMask::Movement).empty());
    CHECK(map.ClearSpans(305.0f, -400.0f, Below, Above, Hull::Standing, TraceMask::Movement).empty());
    CHECK(map.ClearSpans(305.0f, -400.0f, Below, Above, Hull::Point, TraceMask::Vision).size() == 1);
}

void TestMovement() {
    const std::vector<std::uint8_t> file = RoomMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    const MovementParams params;
    const PlayerMover mover(map, params);
    constexpr int SecondFrames = 100;

    // Standing settles on the floor.
    PlayerMoveState state = mover.Stand(Vec3(-400.0f, -300.0f, 0.0f));
    CHECK(state.onGround);
    CHECK(std::fabs(PlayerMover::FeetZ(state)) < 0.1f);

    // Running east reaches the speed limit within a second.
    MoveInput run;
    run.forward = params.maxSpeed;
    for (int frame = 0; frame < SecondFrames; frame++) {
        mover.Step(state, run);
    }

    CHECK(std::fabs(Length2D(state.velocity) - params.maxSpeed) < 1.0f);
    CHECK(state.onGround);

    // A standing jump lifts the feet about the jump height and lands.
    state = mover.Stand(Vec3(-400.0f, -300.0f, 0.0f));
    MoveInput jump;
    jump.jump = true;
    float highest = 0.0f;
    bool landed = false;
    for (int frame = 0; frame < SecondFrames && !landed; frame++) {
        mover.Step(state, jump);
        jump.jump = false;
        highest = std::max(highest, PlayerMover::FeetZ(state));
        landed = frame > 0 && state.onGround;
    }

    constexpr float RiseTolerance = 1.5f;
    CHECK(std::fabs(highest - params.JumpHeight()) < RiseTolerance);
    CHECK(landed);
    CHECK(std::fabs(NavAbility::From(params).JumpRise() - highest) < RiseTolerance);

    // Right after landing, stamina makes the next jump lower.
    jump.jump = true;
    float second = 0.0f;
    landed = false;
    for (int frame = 0; frame < SecondFrames && !landed; frame++) {
        mover.Step(state, jump);
        jump.jump = false;
        second = std::max(second, PlayerMover::FeetZ(state));
        landed = frame > 0 && state.onGround;
    }

    CHECK(second < highest - RiseTolerance);

    // Ducking in the air lifts the feet by the difference of the hulls.
    state = mover.Stand(Vec3(-400.0f, -300.0f, 0.0f));
    jump.jump = true;
    float crouched = 0.0f;
    for (int frame = 0; frame < SecondFrames; frame++) {
        jump.duck = frame > 0;
        mover.Step(state, jump);
        jump.jump = false;
        crouched = std::max(crouched, PlayerMover::FeetZ(state));
    }

    CHECK(crouched > highest + StandingHalfHeight - DuckingHalfHeight - RiseTolerance);

    // Walls stop a run.
    state = mover.Stand(Vec3(-400.0f, -300.0f, 0.0f));
    run.yaw = 180.0f;
    for (int frame = 0; frame < SecondFrames; frame++) {
        mover.Step(state, run);
    }

    constexpr float WallTolerance = 0.1f;
    CHECK(std::fabs(state.origin.x + RoomHalfWidth - HullHalfWidth) < WallTolerance);

    // A direction given as one is taken as it is, without the sines of the yaw, whose last
    // bits are not the same on every platform.
    state = mover.Stand(Vec3(-400.0f, -300.0f, 0.0f));
    run.yaw = 90.0f;
    run.heading = Vec3(1.0f, 0.0f, 0.0f);
    for (int frame = 0; frame < SecondFrames; frame++) {
        mover.Step(state, run);
    }

    CHECK(state.velocity.y == 0.0f && state.velocity.x > params.maxSpeed - 1.0f);
}

void TestNavAbility() {
    const NavAbility runner = NavAbility::From(MovementParams());
    NavLink link;

    // Jumps by height, under gravity.
    constexpr float LowRise = 40.0f;
    constexpr float HighRise = 60.0f;
    link.move = NavMove::Jump;
    link.rise = LowRise;
    CHECK(NavGraph::Allows(link, runner));
    link.rise = HighRise;
    CHECK(!NavGraph::Allows(link, runner));
    link.move = NavMove::CrouchJump;
    CHECK(NavGraph::Allows(link, runner));
    NavAbility heavy = runner;
    constexpr float DoubleGravity = 1600.0f;
    heavy.gravity = DoubleGravity;
    link.move = NavMove::Jump;
    link.rise = LowRise;
    CHECK(!NavGraph::Allows(link, heavy));

    // Gaps by run-up speed: a flat jump stays in the air 2 v / g.
    constexpr float ShortGap = 150.0f;
    constexpr float LongGap = 200.0f;
    constexpr float FastRun = 320.0f;
    link = NavLink();
    link.move = NavMove::Gap;
    link.span = ShortGap;
    CHECK(Near(runner.AirSeconds(0.0f), 2.0f * runner.jumpSpeed / runner.gravity));
    CHECK(NavGraph::Allows(link, runner));
    link.span = LongGap;
    CHECK(!NavGraph::Allows(link, runner));
    NavAbility fast = runner;
    fast.runSpeed = FastRun;
    CHECK(NavGraph::Allows(link, fast));

    // Drops by the safe fall height, which grows as gravity falls.
    constexpr float DeepDrop = 300.0f;
    constexpr float LowGravity = 400.0f;
    link = NavLink();
    link.move = NavMove::Drop;
    link.fall = DeepDrop;
    CHECK(!NavGraph::Allows(link, runner));
    MovementParams light;
    light.gravity = LowGravity;
    CHECK(NavGraph::Allows(link, NavAbility::From(light)));
}

void TestNavGraph() {
    const std::vector<std::uint8_t> file = RoomMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    CHECK(!graph.Areas().empty());

    // Ground where the spawn is; none in the pillar; none past the glass
    // wall, which nothing crosses from the spawn.
    const Vec3 west(-400.0f, 0.0f, 0.0f);
    const Vec3 east(250.0f, 0.0f, 0.0f);
    CHECK(graph.AreaAt(west) >= 0);
    CHECK(graph.AreaAt(east) >= 0);
    CHECK(graph.AreaAt(Vec3(0.0f, 0.0f, 0.0f)) < 0);
    CHECK(graph.AreaAt(Vec3(400.0f, 0.0f, 0.0f)) < 0);
    CHECK(graph.AreaAt(Vec3(-400.0f, 0.0f, RoomHeight)) < 0);
    for (const NavNode &area : graph.Areas()) {
        CHECK(area.flags == 0);
        CHECK(std::fabs(area.center.z) < 0.1f);
    }

    // A path around the pillar, pulled tight, keeps a hull off it.
    const NavAbility ability = NavAbility::From(MovementParams());
    std::vector<NavStep> path;
    CHECK(graph.FindPath(west, east, ability, path));
    CHECK(!path.empty());
    std::vector<NavWaypoint> points;
    NavGraph::Smooth(west, east, path, points);
    CHECK(points.size() >= 3);
    float length = 0.0f;
    constexpr float ProbeSpacing = 4.0f;
    const float clearance = PillarHalfWidth + HullHalfWidth;
    bool clear = true;
    for (std::size_t index = 1; index < points.size(); index++) {
        const Vec3 &start = points[index - 1].point;
        const Vec3 &end = points[index].point;
        CHECK(points[index].move == NavMove::Walk);
        length += Length(end - start);
        const int count = static_cast<int>(Length(end - start) / ProbeSpacing) + 1;
        for (int probe = 0; probe <= count; probe++) {
            const Vec3 point = start + (end - start) * (static_cast<float>(probe) / static_cast<float>(count));
            clear = clear && (std::fabs(point.x) >= clearance || std::fabs(point.y) >= clearance);
        }
    }

    CHECK(clear);
    // Around the pillar's hull corner: longer than straight, shorter than
    // the way along the walls.
    const float straight = Length(east - west);
    CHECK(length > straight);
    CHECK(length < straight + 2.0f * clearance);

    // Times to the goal: zero there, finite at the start, none past the wall.
    std::vector<float> seconds;
    const int goal = graph.AreaAt(east);
    graph.TimesTo(goal, ability, seconds);
    CHECK(seconds.size() == graph.Areas().size());
    if (goal >= 0 && seconds.size() == graph.Areas().size()) {
        CHECK(seconds[static_cast<std::size_t>(goal)] == 0.0f);
        const float fromWest = seconds[static_cast<std::size_t>(graph.AreaAt(west))];
        CHECK(fromWest > straight / ability.walkSpeed);
        CHECK(fromWest < 2.0f * straight / ability.walkSpeed);
    }

    CHECK(!graph.FindPath(west, Vec3(400.0f, 0.0f, 0.0f), ability, path));
}

constexpr float DegreesPerRadian = 57.2957795f;

// A simulated player a route leads over a synthetic map: it walks toward the
// route's goal a little ahead, and does what the route asks where that steers.
class Walker {
public:
    Walker(const std::vector<std::uint8_t> &file, const Vec3 &feet, bool ducked = false,
        const NavBuildParams &build = NavBuildParams()) {
        std::string error;
        CHECK(map.Load(file.data(), file.size(), error));
        graph.Build(map, build);
        m_ladders = LadderBoxes(map);
        Place(feet, ducked);
    }

    void Place(const Vec3 &feet, bool ducked = false) {
        state = PlayerMover(map, params, mask, Extra()).Stand(feet, ducked);
        m_onLadder = false;
    }

    Vec3 Feet() const {
        return Vec3(state.origin.x, state.origin.y, PlayerMover::FeetZ(state));
    }

    bool OnLadder() const {
        return m_onLadder;
    }

    // Holds the player on the ladder it was placed at.
    void HoldOn() {
        m_onLadder = true;
    }

    // Standing at goal.
    bool At(const Vec3 &goal) const {
        constexpr float ArriveDistance = 32.0f;
        const Vec3 feet = Feet();
        return state.onGround && Length2D(feet - goal) <= ArriveDistance && std::fabs(feet.z - goal.z) <= 1.0f;
    }

    // Updates the route for where the player is.
    void Update() {
        input = RouteInput();
        input.feet = Feet();
        input.velocity = state.velocity;
        input.onGround = state.onGround;
        input.onLadder = m_onLadder;
        input.time = time;
        input.reach = reach;
        input.movement = params;
        input.flags = flags;
        input.eye = state.origin + Vec3(0.0f, 0.0f, state.ducked ? DuckedView : StandingView);
        if (blind) {
            constexpr float InFloor = 8.0f;
            input.eye.z = input.feet.z - InFloor;
        }

        input.pitch = view.pitch;
        input.yaw = view.yaw;
        input.knife = knife;
        input.entity = entity;
        input.team = team;
        input.staminaMs = state.staminaMs;
        input.ducked = state.ducked;
        route.Update(graph, input, output, &map, live);
        if (output.event.kind != BB_ROUTE_EVENT_NONE) {
            events.push_back(output.event);
        }
    }

    // Moves the player one frame as the route's last update asks.
    void Move() {
        MoveInput keys;
        if (output.steering) {
            keys.yaw = output.moveYaw;
            keys.forward = output.moveSpeed;
            keys.jump = output.jump;
            keys.duck = output.duck;
        } else if (output.hasPath && (followsYaw || Length2D(output.goal - input.feet) > 1.0f)) {
            const Vec3 toward = output.goal - input.feet;
            keys.yaw = followsYaw ? output.pathYaw : std::atan2(toward.y, toward.x) * DegreesPerRadian;
            keys.forward = params.maxSpeed;
            keys.duck = output.duck;
        }

        time += params.frameSeconds;
        view.Follow(output, params.frameSeconds);
        m_onLadder = ClimbStep(map, m_ladders, view, keys, params.frameSeconds, state, mask);
        if (!m_onLadder) {
            PlayerMover(map, params, mask, Extra()).Step(state, keys);
        }
    }

    // Turns the view to where the route wants it.
    void Turn() {
        constexpr float TurnSpeed = 360.0f;
        constexpr float HalfTurn = 180.0f;
        if (!output.looks) {
            return;
        }

        const Vec3 toward = output.look - input.eye;
        const float most = TurnSpeed * params.frameSeconds;
        const float wantedYaw = std::atan2(toward.y, toward.x) * DegreesPerRadian;
        const float wantedPitch = -std::atan2(toward.z, Length2D(toward)) * DegreesPerRadian;
        const float turn = std::remainder(wantedYaw - view.yaw, 2.0f * HalfTurn);
        view.yaw += std::max(-most, std::min(turn, most));
        view.pitch += std::max(-most, std::min(wantedPitch - view.pitch, most));
    }

    void Frame() {
        Update();
        Move();
    }

    // How far ahead of the player its route's goal is.
    static constexpr float UsualReach = 64.0f;
    float reach = UsualReach;
    // Where its route does not steer it, it runs along pathYaw instead of to the
    // goal, as a host moves a bot that does not walk the way itself.
    bool followsYaw = false;
    Bsp map;
    NavGraph graph;
    NavLive world;
    NavLive *live = &world;
    MovementParams params;
    Route route;
    RouteInput input;
    RouteOutput output;
    PlayerMoveState state;
    // Any time but 0: routes must not take a new one for an old one.
    float time = 100.0f;
    std::uint32_t flags = 0;
    int entity = 1;
    int team = 0;
    std::vector<bb_route_event> events;
    // What the player collides with: Broken once its breakables are gone.
    TraceMask mask = TraceMask::Movement;
    // Its view, and whether it holds a knife.
    ClimberView view;
    bool knife = false;
    // Its eye is in the floor, so it sees nothing.
    bool blind = false;
    // A brush it collides with besides the mask's, where it is now; 0 for none.
    ExtraBrush solid;

private:
    const ExtraBrush *Extra() const {
        return solid.model != 0 ? &solid : nullptr;
    }

    // The eye's height over the hull's centre.
    static constexpr float StandingView = 17.0f;
    static constexpr float DuckedView = 12.0f;
    std::vector<LadderBox> m_ladders;
    bool m_onLadder = false;
};

bool SamePoint(const Vec3 &left, const Vec3 &right) {
    return left.x == right.x && left.y == right.y && left.z == right.z;
}

// Whether two routes ask the same of their bots.
bool SameOutput(const RouteOutput &left, const RouteOutput &right) {
    return left.hasPath == right.hasPath && SamePoint(left.goal, right.goal) && left.remaining == right.remaining
        && left.pathYaw == right.pathYaw && left.steering == right.steering && left.moveYaw == right.moveYaw
        && left.moveSpeed == right.moveSpeed && left.jump == right.jump && left.duck == right.duck
        && left.aims == right.aims && left.pitch == right.pitch && left.yaw == right.yaw
        && left.looks == right.looks && left.breaking == right.breaking && left.attack == right.attack
        && left.rides == right.rides && left.use == right.use;
}

// Leads a simulated player from start to goal along a route over the map.
// Returns whether it arrived; planned and moves tell whether the route found a
// way and which moves it took. A route that knows of the world's live state,
// with nothing in it and no movement flags, must ask the same as one without.
bool FollowRoute(const std::vector<std::uint8_t> &file, const Vec3 &start, const Vec3 &goal, bool &planned,
    std::vector<NavMove> &moves, std::vector<bb_route_event> *events = nullptr) {
    constexpr int Frames = 2000;
    Walker walker(file, start);
    walker.route.SetGoal(goal);
    Route plain;
    plain.SetGoal(goal);
    planned = false;
    moves.clear();
    bool same = true;
    bool arrived = false;
    for (int frame = 0; frame < Frames && !arrived; frame++) {
        walker.Update();
        RouteOutput output;
        plain.Update(walker.graph, walker.input, output, &walker.map);
        same = same && SameOutput(output, walker.output);
        planned = planned || walker.output.hasPath;
        for (const NavWaypoint &point : walker.route.Points()) {
            if (std::find(moves.begin(), moves.end(), point.move) == moves.end()) {
                moves.push_back(point.move);
            }
        }

        walker.Move();
        arrived = walker.At(goal);
    }

    CHECK(same);
    if (events != nullptr) {
        *events = walker.events;
    }

    return arrived;
}

// On the floor in the west of the room.
constexpr Vec3 WestStart(-400.0f, -300.0f, 0.0f);

bool Took(const std::vector<NavMove> &moves, NavMove move) {
    return std::find(moves.begin(), moves.end(), move) != moves.end();
}

// A player led by a route onto a box east of the pillar: a step it walks up,
// a ledge it jumps onto, a higher one it crouch jumps onto, and one too high;
// then up two boxes and across a pit to a third it cannot climb onto.
void TestRoute() {
    constexpr float BoxNear = 150.0f;
    constexpr float BoxFar = 350.0f;
    constexpr float BoxHalfDepth = 100.0f;
    struct Case {
        float height;
        bool reachable;
        NavMove move;
    };
    constexpr float StepHeight = 16.0f;
    constexpr float JumpHeight = 40.0f;
    constexpr float CrouchJumpHeight = 56.0f;
    constexpr float WallHeight = 90.0f;
    const Case cases[] = {
        { StepHeight, true, NavMove::Walk },
        { JumpHeight, true, NavMove::Jump },
        { CrouchJumpHeight, true, NavMove::CrouchJump },
        { WallHeight, false, NavMove::Walk },
    };
    for (const Case &test : cases) {
        bool planned = false;
        std::vector<NavMove> moves;
        const std::vector<TestBox> boxes = { { BoxNear, -BoxHalfDepth, BoxFar, BoxHalfDepth, test.height } };
        const bool arrived =
            FollowRoute(BoxesMap(boxes), WestStart, Vec3(250.0f, 0.0f, test.height), planned, moves);
        CHECK(planned == test.reachable);
        CHECK(arrived == test.reachable);
        CHECK(!test.reachable || Took(moves, test.move));
    }

    // A stair of crouch jumps to a platform, an 80-unit pit 100 deep, and
    // the far platform, higher than any jump from the pit's floor. The stair is
    // a beam that leads straight along the edge that the gap jump starts from:
    // that jump does not steer against the way its player comes.
    constexpr float StairTop = 50.0f;
    constexpr float StairNear = -112.0f;
    constexpr float StairFar = -106.0f;
    constexpr float PlatformTop = 100.0f;
    const std::vector<TestBox> boxes = {
        { 100.0f, StairNear, 200.0f, StairFar, StairTop },
        { 200.0f, -BoxHalfDepth, 280.0f, BoxHalfDepth, PlatformTop },
        { 360.0f, -BoxHalfDepth, 480.0f, BoxHalfDepth, PlatformTop },
    };
    bool planned = false;
    std::vector<NavMove> moves;
    CHECK(FollowRoute(BoxesMap(boxes), WestStart, Vec3(430.0f, 0.0f, PlatformTop), planned, moves));
    CHECK(planned);
    CHECK(Took(moves, NavMove::Gap));
}

// The graph plans around a link it is told to avoid, and a route around a
// crouch jump its player failed: one who stands still at the takeoff, as a
// blocked bot does, is sent to another takeoff each time rather than the
// same one again.
void TestRouteFailure() {
    constexpr float BoxTop = 56.0f;
    constexpr int Frames = 1200;
    constexpr float Reach = 64.0f;
    constexpr float SameTakeoff = 8.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    const MovementParams params;
    const NavAbility ability = NavAbility::From(params);
    const Vec3 start(-400.0f, -300.0f, 0.0f);
    const Vec3 goal(250.0f, 0.0f, BoxTop);
    std::vector<NavStep> path;
    CHECK(graph.FindPath(start, goal, ability, path));
    const auto jump = std::find_if(
        path.begin(), path.end(), [](const NavStep &step) { return step.move == NavMove::CrouchJump; });
    CHECK(jump != path.end());
    if (jump != path.end()) {
        std::vector<NavStep> other;
        NavQuery query;
        AddDelay(query.delays, jump->key, std::numeric_limits<float>::infinity());
        CHECK(graph.FindPath(start, goal, ability, other, query));
        CHECK(std::none_of(other.begin(), other.end(), [&](const NavStep &step) {
            return Length(step.from - jump->from) < SameTakeoff && Length(step.to - jump->to) < SameTakeoff;
        }));
    }

    const PlayerMover mover(map, params);
    PlayerMoveState state = mover.Stand(start);
    Route route;
    route.SetGoal(goal);
    std::vector<Vec3> takeoffs;
    bool steering = false;
    for (int frame = 0; frame < Frames; frame++) {
        RouteInput input;
        input.feet = Vec3(state.origin.x, state.origin.y, PlayerMover::FeetZ(state));
        input.velocity = state.velocity;
        input.onGround = state.onGround;
        input.time = static_cast<float>(frame) * params.frameSeconds;
        input.reach = Reach;
        RouteOutput output;
        route.Update(graph, input, output);
        if (output.steering && !steering && route.Next() > 0 && route.Next() < route.Points().size()) {
            const Vec3 takeoff = route.Points()[route.Next() - 1].point;
            if (std::none_of(takeoffs.begin(), takeoffs.end(),
                    [&](const Vec3 &seen) { return Length(seen - takeoff) < SameTakeoff; })) {
                takeoffs.push_back(takeoff);
            }
        }

        steering = output.steering;
        MoveInput keys;
        if (!output.steering && output.hasPath) {
            keys.yaw = std::atan2(output.goal.y - input.feet.y, output.goal.x - input.feet.x) * DegreesPerRadian;
            keys.forward = params.maxSpeed;
        }

        mover.Step(state, keys);
    }

    CHECK(takeoffs.size() >= 2);
}

// Brush models of the boxes map: a wall stops each hull at its distance on
// all six sides, a ladder stops none.
void TestBrushModels() {
    constexpr float Low = 100.0f;
    constexpr float High = 140.0f;
    // Clear of the floor and the ceiling for the standing hull.
    constexpr float Reach = 60.0f;
    const TestBrush wall { { 200.0f, Low, Low }, { 240.0f, High, High }, "func_wall", "\"rendermode\" \"0\"\n" };
    const TestBrush ladder { { 200.0f, -High, Low }, { 240.0f, -Low, High }, "func_ladder", "" };
    const std::vector<std::uint8_t> file =
        BoxesMap({}, { wall, ladder }, "{\n\"classname\" \"info_target\"\n\"origin\" \"1 2 3\"\n}\n");
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    constexpr std::size_t WallEntity = 2;
    constexpr std::size_t EntityCount = 5;
    CHECK(map.Entities().size() == EntityCount);
    if (map.Entities().size() == EntityCount) {
        CHECK(map.Entities()[WallEntity].BrushModel() == 1);
        CHECK(map.Entities()[WallEntity].Find("rendermode") != nullptr);
        CHECK(map.Entities()[WallEntity + 1].BrushModel() == 2);
        CHECK(map.Entities().back().ClassName() == "info_target");
    }

    Vec3 mins;
    Vec3 maxs;
    CHECK(map.ModelBounds(1, mins, maxs));
    CHECK(Near(mins.x, wall.lo[0]) && Near(maxs.z, wall.hi[2]));

    struct HullSize {
        Hull hull;
        float width;
        float height;
    };
    const HullSize hulls[] = {
        { Hull::Point, 0.0f, 0.0f },
        { Hull::Standing, HullHalfWidth, StandingHalfHeight },
        { Hull::Ducking, HullHalfWidth, DuckingHalfHeight },
    };
    for (const HullSize &size : hulls) {
        for (int axis = 0; axis < 3; axis++) {
            for (const float side : { -1.0f, 1.0f }) {
                const Vec3 toward(axis == 0 ? side : 0.0f, axis == 1 ? side : 0.0f, axis == 2 ? side : 0.0f);
                const float gap = Reach - (axis == 2 ? size.height : size.width);
                const auto travelled = [&](const TestBrush &brush) {
                    const Vec3 low(brush.lo[0], brush.lo[1], brush.lo[2]);
                    const Vec3 high(brush.hi[0], brush.hi[1], brush.hi[2]);
                    const float half = (brush.hi[axis] - brush.lo[axis]) * 0.5f;
                    const Vec3 middle = (low + high) * 0.5f;
                    const TraceResult trace =
                        map.Trace(middle - toward * (half + Reach), middle, size.hull, TraceMask::Navigation);
                    return Dot(trace.end - middle, toward) + half + Reach;
                };
                CHECK(std::fabs(travelled(wall) - gap) < 0.1f);
                CHECK(travelled(ladder) > Reach);
            }
        }
    }
}

void TestMoveNames() {
    CHECK(std::strcmp(MoveName(NavMove::Walk), "walk") == 0);
    CHECK(std::strcmp(MoveName(NavMove::CrouchJump), "crouchjump") == 0);
    CHECK(std::strcmp(MoveName(NavMove::Ladder), "ladder") == 0);
    constexpr std::uint8_t NoMove = 255;
    CHECK(std::strcmp(MoveName(static_cast<NavMove>(NoMove)), "unknown") == 0);
}

// Delays keep key order, brushes first, and the longer of two for one key.
void TestDelays() {
    const float never = std::numeric_limits<float>::infinity();
    std::vector<NavDelay> delays;
    AddDelay(delays, { 3, 1 }, 5.0f);
    AddDelay(delays, { 3, 0 }, 1.0f);
    AddDelay(delays, { BrushArea, 7 }, 2.0f);
    AddDelay(delays, { 1, 4 }, 3.0f);
    AddDelay(delays, { 3, 1 }, 4.0f);
    AddDelay(delays, { 1, 4 }, never);
    AddDelay(delays, { 2, 2 }, 0.0f);
    AddDelay(delays, { 2, 2 }, -1.0f);
    AddDelay(delays, { 2, 2 }, std::numeric_limits<float>::quiet_NaN());
    const std::vector<NavDelay> expected = { { { BrushArea, 7 }, 2.0f }, { { 1, 4 }, never }, { { 3, 0 }, 1.0f },
        { { 3, 1 }, 5.0f } };
    CHECK(delays.size() == expected.size());
    for (std::size_t index = 0; index < std::min(delays.size(), expected.size()); index++) {
        CHECK(delays[index].key == expected[index].key);
        CHECK(delays[index].seconds == expected[index].seconds);
    }
}

bool SameKeys(const std::vector<NavStep> &left, const std::vector<NavStep> &right) {
    return std::equal(left.begin(), left.end(), right.begin(), right.end(),
        [](const NavStep &a, const NavStep &b) { return a.key == b.key; });
}

// What a delay does to a path: nothing where the player comes later than it
// ends, a way around where that is quicker, a wait where there is none, and
// no path when the only ways never open.
void TestDelayedPaths() {
    constexpr float BoxTop = 40.0f;
    constexpr float LongDelay = 20.0f;
    const float never = std::numeric_limits<float>::infinity();
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    const NavAbility ability = NavAbility::From(MovementParams());
    const Vec3 goal(250.0f, 0.0f, BoxTop);
    std::vector<NavStep> path;
    CHECK(graph.FindPath(WestStart, goal, ability, path));
    const auto jump =
        std::find_if(path.begin(), path.end(), [](const NavStep &step) { return step.move == NavMove::Jump; });
    CHECK(jump != path.end());
    if (jump == path.end()) {
        return;
    }

    // Steps name the links they take, and so do the waypoints of special moves.
    for (const NavStep &step : path) {
        const NavLink &link =
            graph.Areas()[static_cast<std::size_t>(step.key.area)].links[static_cast<std::size_t>(step.key.link)];
        CHECK(link.target == step.area && link.move == step.move && SamePoint(link.from, step.from));
    }

    std::vector<NavWaypoint> points;
    NavGraph::Smooth(WestStart, goal, path, points);
    for (const NavWaypoint &point : points) {
        CHECK(point.move == NavMove::Walk ? point.key == NavKey() : point.key == jump->key);
    }

    // A player needs over two seconds to the jump, so one that opens by then
    // costs nothing.
    constexpr float ShortDelay = 2.0f;
    CHECK(Length(jump->from - WestStart) / ability.walkSpeed > ShortDelay);
    std::vector<NavStep> delayed;
    NavQuery query;
    AddDelay(query.delays, jump->key, ShortDelay);
    CHECK(graph.FindPath(WestStart, goal, ability, delayed, query));
    CHECK(SameKeys(path, delayed));

    // One that opens much later is walked around: another takeoff.
    AddDelay(query.delays, jump->key, LongDelay);
    CHECK(graph.FindPath(WestStart, goal, ability, delayed, query));
    CHECK(std::none_of(delayed.begin(), delayed.end(), [&](const NavStep &step) { return step.key == jump->key; }));

    // Every way up opens late: the player goes to the first to open.
    NavQuery all;
    for (std::size_t area = 0; area < graph.Areas().size(); area++) {
        const std::vector<NavLink> &links = graph.Areas()[area].links;
        for (std::size_t index = 0; index < links.size(); index++) {
            if (links[index].rise > MovementParams().stepSize) {
                AddDelay(all.delays, { static_cast<int>(area), static_cast<int>(index) }, 2.0f * LongDelay);
            }
        }
    }

    NavKey first;
    for (NavDelay &delay : all.delays) {
        const bool other = !(delay.key == jump->key);
        const NavLink &link = graph.Areas()[static_cast<std::size_t>(delay.key.area)]
                                  .links[static_cast<std::size_t>(delay.key.link)];
        if (other && link.move == NavMove::Jump && first.link < 0) {
            first = delay.key;
            delay.seconds = LongDelay;
        }
    }

    CHECK(first.link >= 0);
    CHECK(graph.FindPath(WestStart, goal, ability, delayed, all));
    CHECK(std::any_of(delayed.begin(), delayed.end(), [&](const NavStep &step) { return step.key == first; }));
    for (NavDelay &delay : all.delays) {
        delay.seconds = never;
    }

    CHECK(!graph.FindPath(WestStart, goal, ability, delayed, all));

    // What names no link of the graph, or is no time, counts for nothing.
    constexpr int NoArea = 1000000;
    const float undefined = std::numeric_limits<float>::quiet_NaN();
    NavQuery nonsense;
    nonsense.delays = { { { -5, 0 }, never }, { { BrushArea, 1 }, never }, { { jump->key.area, -1 }, never },
        { jump->key, undefined }, { { jump->key.area, NoArea }, never }, { { NoArea, 0 }, never } };
    CHECK(graph.FindPath(WestStart, goal, ability, delayed, nonsense));
    CHECK(SameKeys(path, delayed));
    nonsense.delays = { { jump->key, -LongDelay } };
    CHECK(graph.FindPath(WestStart, goal, ability, delayed, nonsense));
    CHECK(SameKeys(path, delayed));
}

// A jump that lands is one event, and so is one its player does not make: it does
// not get to where the jump starts and gives up, long before the move's time is up.
void TestRouteEvents() {
    constexpr float BoxTop = 40.0f;
    constexpr float ShortestFailure = 2.0f;
    constexpr float LongestFailure = 2.5f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
    const Vec3 goal(250.0f, 0.0f, BoxTop);
    bool planned = false;
    std::vector<NavMove> moves;
    std::vector<bb_route_event> events;
    CHECK(FollowRoute(file, WestStart, goal, planned, moves, &events));
    CHECK(events.size() == 1);
    if (events.size() == 1) {
        CHECK(events[0].kind == BB_ROUTE_EVENT_LANDED);
        CHECK(events[0].move == static_cast<int>(NavMove::Jump));
        CHECK(std::fabs(events[0].from.z) < 1.0f && std::fabs(events[0].to.z - BoxTop) < 1.0f);
        CHECK(events[0].seconds > 0.1f && events[0].seconds < ShortestFailure);
    }

    // The player stops at the takeoff.
    constexpr int MostFrames = 1000;
    Walker walker(file, WestStart);
    walker.route.SetGoal(goal);
    for (int frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
        walker.Update();
        if (walker.output.steering) {
            walker.output = RouteOutput();
        }

        walker.Move();
    }

    CHECK(walker.events.size() == 1);
    if (walker.events.size() == 1) {
        const bb_route_event &event = walker.events[0];
        CHECK(event.kind == BB_ROUTE_EVENT_FAILED);
        CHECK(event.move == static_cast<int>(NavMove::Jump));
        CHECK(event.cause == BB_ROUTE_CAUSE_TIME);
        CHECK(std::fabs(event.to.z - BoxTop) < 1.0f);
        CHECK(event.seconds > ShortestFailure && event.seconds < LongestFailure);
    }

    walker.Update();
    CHECK(walker.output.event.kind == BB_ROUTE_EVENT_NONE);
}

// How a jump and a drop went that landed: one try, from where the player last stood,
// as fast as it ran and as high as it came.
void TestAttemptLands() {
    constexpr float BoxTop = 40.0f;
    constexpr int MostFrames = 3000;
    constexpr float Exact = 0.01f;
    const Vec3 up(250.0f, 0.0f, BoxTop);
    Walker walker(BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } }), WestStart);
    float standsSince = walker.time;
    for (const Vec3 &goal : { up, WestStart }) {
        walker.events.clear();
        walker.route.SetGoal(goal);
        Vec3 stood;
        Vec3 leftFrom;
        Vec3 touched;
        float speed = 0.0f;
        float rest = 0.0f;
        float highest = -1000.0f;
        float lowest = 1000.0f;
        bool grounded = true;
        for (int frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
            walker.Update();
            const Vec3 feet = walker.Feet();
            if (grounded && !walker.state.onGround) {
                leftFrom = stood;
                speed = Length2D(walker.state.velocity);
                rest = std::min(walker.time - standsSince, BB_LONG_REST);
            } else if (!grounded && walker.state.onGround) {
                touched = feet;
                standsSince = walker.time;
            }

            highest = walker.state.onGround ? highest : std::max(highest, feet.z);
            lowest = std::min(lowest, feet.z);
            grounded = walker.state.onGround;
            stood = feet;
            walker.Move();
        }

        CHECK(walker.events.size() == 1);
        if (walker.events.size() != 1) {
            return;
        }

        const bb_route_event &event = walker.events[0];
        const bb_route_attempt &attempt = event.attempt;
        const bool rises = goal.z > 0.0f;
        CHECK(event.kind == BB_ROUTE_EVENT_LANDED);
        CHECK(event.move == static_cast<int>(rises ? NavMove::Jump : NavMove::Drop));
        CHECK(attempt.known == 1 && attempt.tries == 1 && attempt.touched == 1);
        CHECK(SamePoint(ToVec3(attempt.took_off), leftFrom) && SamePoint(ToVec3(attempt.touch), touched));
        CHECK(Near(attempt.speed, speed) && speed > 50.0f);
        // Nobody saw the player come to stand where it began.
        CHECK(rises ? attempt.rest == BB_LONG_REST : std::fabs(attempt.rest - rest) < Exact);
        CHECK(std::fabs(attempt.rose - ((rises ? highest : lowest) - event.from.z)) < Exact);
        CHECK(!rises || attempt.rose > BoxTop);
        CHECK(SamePoint(ToVec3(event.at), stood));
        for (int frame = 0; frame < MostFrames && !walker.At(goal); frame++) {
            walker.Frame();
        }

        CHECK(walker.At(goal));
    }
}

// Held at the takeoff a player has made no try, whatever it did before: the event
// tells only where it is.
void TestAttemptStays() {
    constexpr float BoxTop = 40.0f;
    constexpr int MostFrames = 1000;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
    Walker walker(file, WestStart);
    walker.route.SetGoal(Vec3(250.0f, 0.0f, BoxTop));
    for (int frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
        walker.Update();
        if (walker.output.steering) {
            walker.output = RouteOutput();
        }

        walker.Move();
    }

    CHECK(walker.events.size() == 1 && walker.events[0].kind == BB_ROUTE_EVENT_FAILED);
    if (!walker.events.empty()) {
        const bb_route_attempt &attempt = walker.events[0].attempt;
        CHECK(attempt.known == 1 && attempt.tries == 0 && attempt.touched == 0 && attempt.rose == 0.0f);
        CHECK(Length(ToVec3(walker.events[0].at) - walker.Feet()) < 1.0f);
    }
}

// A route tells the next point of its way and the move there.
void TestNextPoint() {
    constexpr float BoxTop = 40.0f;
    constexpr int MostFrames = 1000;
    Walker walker(BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } }), WestStart);
    walker.Update();
    CHECK(!walker.output.hasPath && SamePoint(walker.output.next, Vec3()));
    const Vec3 goal(250.0f, 0.0f, BoxTop);
    walker.route.SetGoal(goal);
    bool jumped = false;
    for (int frame = 0; frame < MostFrames && !walker.At(goal); frame++) {
        walker.Update();
        CHECK(walker.output.hasPath);
        const std::vector<NavWaypoint> &points = walker.route.Points();
        CHECK(std::any_of(points.begin(), points.end(), [&walker](const NavWaypoint &point) {
            return SamePoint(point.point, walker.output.next) && point.move == walker.output.nextMove;
        }));
        if (walker.output.steering) {
            jumped = true;
            CHECK(walker.output.nextMove == NavMove::Jump && walker.output.next.z > BoxTop - 1.0f);
        }

        walker.Move();
    }

    CHECK(jumped);
    CHECK(walker.output.nextMove == NavMove::Walk && Length(walker.output.next - goal) < 32.0f);
}

// Whether a route's way has a special move between the ends of a failed one.
bool LeadsOver(const Route &route, const bb_route_event &failed) {
    constexpr float SamePlace = 8.0f;
    const std::vector<NavWaypoint> &points = route.Points();
    for (std::size_t index = 1; index < points.size(); index++) {
        if (points[index].move != NavMove::Walk && Length(points[index - 1].point - ToVec3(failed.from)) < SamePlace
            && Length(points[index].point - ToVec3(failed.to)) < SamePlace) {
            return true;
        }
    }

    return false;
}

// A jump that failed takes the crouch jump from the same takeoff with it, and
// both stay closed when the route gets another goal, for 20 s or until the
// next round. A route without the world's live state forgets them with its goal.
void TestRouteClosures() {
    constexpr float BoxTop = 40.0f;
    constexpr int MostFrames = 1000;
    constexpr float JustBefore = 19.9f;
    constexpr float JustAfter = 20.1f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
    const Vec3 goal(250.0f, 0.0f, BoxTop);
    for (const bool hasLive : { true, false }) {
        Walker walker(file, WestStart);
        walker.live = hasLive ? &walker.world : nullptr;
        walker.route.SetGoal(goal);
        for (int frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
            walker.Update();
            if (walker.output.steering) {
                walker.output = RouteOutput();
            }

            walker.Move();
        }

        CHECK(walker.events.size() == 1);
        if (walker.events.empty()) {
            continue;
        }

        const bb_route_event failed = walker.events[0];
        const float failedAt = walker.input.time;
        const auto planAgain = [&](float time) {
            walker.route.Clear();
            walker.time = time;
            walker.Update();
            walker.route.SetGoal(goal);
            walker.Update();
            CHECK(walker.output.hasPath);
        };
        walker.Update();
        CHECK(walker.output.hasPath);
        CHECK(!LeadsOver(walker.route, failed));
        planAgain(failedAt + 1.0f);
        CHECK(LeadsOver(walker.route, failed) == !hasLive);
        planAgain(failedAt + JustBefore);
        CHECK(LeadsOver(walker.route, failed) == !hasLive);
        planAgain(failedAt + JustAfter);
        CHECK(LeadsOver(walker.route, failed));

        // Put back to when it was closed, a new round opens it.
        if (hasLive) {
            for (int frame = 0; frame < MostFrames && walker.events.size() < 2; frame++) {
                walker.Update();
                walker.time += MovementParams().frameSeconds;
            }

            CHECK(walker.events.size() == 2);
            const bb_route_event again = walker.events.back();
            planAgain(walker.time);
            CHECK(!LeadsOver(walker.route, again));
            walker.world.NewRound();
            walker.Update();
            CHECK(LeadsOver(walker.route, again));
        }
    }
}

// Walls the ways of a room bend round, some of them turned.
std::vector<std::uint8_t> CornersMap() {
    constexpr float WallTop = 200.0f;
    return BoxesMap({
        { 80.0f, -500.0f, 120.0f, -260.0f, WallTop },
        { 180.0f, -380.0f, 320.0f, -340.0f, WallTop, 0.5f },
        { 100.0f, -160.0f, 180.0f, 60.0f, WallTop },
        { 260.0f, -220.0f, 300.0f, 100.0f, WallTop, -0.3f },
        { 380.0f, -60.0f, 510.0f, -20.0f, WallTop },
        { 160.0f, 180.0f, 300.0f, 260.0f, WallTop, 0.8f },
        { 360.0f, 140.0f, 400.0f, 440.0f, WallTop },
    });
}

// Whether a player can walk from each point of a way to the next, straight.
bool IsWayClear(const Bsp &map, const std::vector<NavWaypoint> &points) {
    bool clear = true;
    for (std::size_t index = 1; index < points.size(); index++) {
        const bool walks = points[index].move == NavMove::Walk || points[index].move == NavMove::Crouch;
        clear = clear && (!walks || IsWalkClear(map, points[index - 1].point, points[index].point));
    }

    return clear;
}

// A way pulled tight leaves a body's width to the corners it bends round, and a player
// that keeps to it, or presses a little off it, is never held up by one.
void TestCorners() {
    constexpr float Spacing = 90.0f;
    constexpr float West = 30.0f;
    constexpr float Edge = 480.0f;
    constexpr float RunSpeed = 250.0f;
    // To get going, and round the corners.
    constexpr float SpareSeconds = 2.0f;
    constexpr std::size_t PairStep = 7;
    Walker walker(CornersMap(), WestStart);
    walker.followsYaw = true;
    std::vector<Vec3> places;
    for (float x = West; x <= Edge; x += Spacing) {
        for (float y = -Edge; y <= Edge; y += Spacing) {
            const Vec3 middle(x, y, StandingHalfHeight + 1.0f);
            if (!walker.map.Trace(middle, middle, Hull::Standing, TraceMask::Navigation).startSolid) {
                places.push_back(Vec3(x, y, 0.0f));
            }
        }
    }

    const NavAbility ability = NavAbility::From(MovementParams());
    int clipped = 0;
    int cut = 0;
    int late = 0;
    std::size_t pair = 0;
    for (const Vec3 &from : places) {
        for (const Vec3 &to : places) {
            std::vector<NavStep> path;
            std::vector<NavWaypoint> blind;
            std::vector<NavWaypoint> points;
            if (pair++ % PairStep != 0 || SamePoint(from, to) || !walker.graph.FindPath(from, to, ability, path)) {
                continue;
            }

            NavGraph::Smooth(from, to, path, blind);
            NavGraph::Smooth(from, to, path, points, &walker.map);
            clipped += IsWayClear(walker.map, blind) ? 0 : 1;
            cut += IsWayClear(walker.map, points) ? 0 : 1;
            float length = 0.0f;
            for (std::size_t index = 1; index < points.size(); index++) {
                length += Length2D(points[index].point - points[index - 1].point);
            }

            walker.Place(from);
            walker.route = Route();
            walker.route.SetGoal(to);
            const float end = walker.time + length / RunSpeed + SpareSeconds;
            while (!walker.At(to) && walker.time < end) {
                walker.Frame();
            }

            late += walker.At(to) ? 0 : 1;
        }
    }

    // Without the map the lines do cut corners here.
    CHECK(clipped > 0);
    CHECK(cut == 0);
    CHECK(late == 0);
}

// What a body can walk straight over, and how far it gets.
void TestWalksStraight() {
    constexpr float Step = 18.0f;
    constexpr float Endless = 10000.0f;
    const std::vector<std::uint8_t> file = BoxesMap({
        // A steep stair: two of its steps are less than a sample apart.
        { 200.0f, 100.0f, 210.0f, 300.0f, Step },
        { 210.0f, 100.0f, 220.0f, 300.0f, 2.0f * Step },
        { 220.0f, 100.0f, 400.0f, 300.0f, 3.0f * Step },
        // A ledge no body steps up.
        { 200.0f, -300.0f, 300.0f, -200.0f, Step + 2.0f },
    });
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    const Vec3 top(350.0f, 200.0f, 3.0f * Step);
    const Vec3 foot(100.0f, 200.0f, 0.0f);
    CHECK(IsWalkClear(map, WestStart, foot));
    CHECK(IsWalkClear(map, foot, top));
    // Down the stair again, but not off its side.
    CHECK(IsWalkClear(map, top, foot));
    Vec3 end;
    CHECK(!WalksStraight(map, top, Vec3(350.0f, 450.0f, 0.0f), Endless, end));
    CHECK(end.z > 2.0f * Step && end.y < 300.0f + HullHalfWidth + 1.0f);
    const Vec3 below(250.0f, -400.0f, 0.0f);
    const Vec3 onLedge(250.0f, -250.0f, Step + 2.0f);
    CHECK(!WalksStraight(map, below, onLedge, Endless, end));
    CHECK(end.y > below.y && end.y <= -300.0f - HullHalfWidth);
    // Nothing is in the way as far as it looks.
    constexpr float Near = 60.0f;
    CHECK(WalksStraight(map, below, onLedge, Near, end));
    // Along a wall it touches.
    const Vec3 atWall(-RoomHalfWidth + HullHalfWidth, -300.0f, 0.0f);
    CHECK(IsWalkClear(map, atWall, Vec3(atWall.x, 100.0f, 0.0f)));
    // Another floor is not where it gets to.
    CHECK(!IsWalkClear(map, WestStart, Vec3(foot.x, foot.y, 100.0f)));
}

// Through a grate a body walks once that is broken, but not through the one beside it that
// is whole.
void TestWalksThroughBroken() {
    constexpr float North = 200.0f;
    constexpr float South = -200.0f;
    static constexpr float HalfWidth = 60.0f;
    static constexpr float Near = 204.0f;
    static constexpr float Far = 212.0f;
    const auto grate = [](float y) {
        return TestBrush { { Near, y - HalfWidth, 0.0f }, { Far, y + HalfWidth, RoomHeight }, "func_breakable",
            Key("health", "20") };
    };
    const std::vector<std::uint8_t> file = BoxesMap({}, { grate(North), grate(South) });
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    CHECK(map.Breakables().size() == 2);
    if (map.Breakables().size() != 2) {
        return;
    }

    const auto crosses = [&map](float y, const NavBrushes *brushes) {
        return IsWalkClear(map, Vec3(100.0f, y, 0.0f), Vec3(400.0f, y, 0.0f), brushes);
    };
    const int northern = map.Breakables()[0].mins.y > 0.0f ? map.Breakables()[0].model : map.Breakables()[1].model;
    NavBrushes brushes;
    brushes.Track({ map.Breakables()[0].model, map.Breakables()[1].model });
    CHECK(!crosses(North, nullptr) && !crosses(South, nullptr));
    CHECK(!crosses(North, &brushes) && !crosses(South, &brushes));
    NavBrushState gone;
    gone.gone = true;
    brushes.Set(northern, gone);
    CHECK(crosses(North, &brushes));
    CHECK(!crosses(South, &brushes));
    CHECK(crosses(0.0f, &brushes));
}

// Only breakables by the way cost anything: a body that a wall stops is moved as fast on a
// map with many of them, one of which is gone, as while all are whole.
void TestBrokenAreCheap() {
    constexpr int Rows = 10;
    constexpr int Columns = 9;
    constexpr float Spacing = 30.0f;
    constexpr float Size = 8.0f;
    constexpr float FirstX = -480.0f;
    constexpr float FirstY = -480.0f;
    static constexpr int Rounds = 20;
    static constexpr int Walks = 200;
    // Far less than one more trace for each of them, and more than chance makes of two.
    constexpr double MostTimes = 10.0;
    std::vector<TestBrush> brushes;
    for (int row = 0; row < Rows; row++) {
        for (int column = 0; column < Columns; column++) {
            const float x = FirstX + static_cast<float>(column) * Spacing;
            const float y = FirstY + static_cast<float>(row) * Spacing;
            brushes.push_back({ { x, y, 0.0f }, { x + Size, y + Size, Size }, "func_breakable", Key("health", "20") });
        }
    }

    const std::vector<std::uint8_t> file = BoxesMap({ { 200.0f, 100.0f, 300.0f, 300.0f, RoomHeight } }, brushes);
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    CHECK(map.Breakables().size() == brushes.size());
    if (map.Breakables().size() != brushes.size()) {
        return;
    }

    std::vector<int> models;
    for (const Breakable &breakable : map.Breakables()) {
        models.push_back(breakable.model);
    }

    NavBrushes brushStates;
    brushStates.Track(models);
    const auto least = [&map, &brushStates] {
        double best = std::numeric_limits<double>::infinity();
        for (int round = 0; round < Rounds; round++) {
            const auto start = std::chrono::steady_clock::now();
            bool clear = false;
            for (int walk = 0; walk < Walks; walk++) {
                clear = clear || IsWalkClear(map, Vec3(160.0f, 200.0f, 0.0f), Vec3(400.0f, 200.0f, 0.0f), &brushStates);
            }

            CHECK(!clear);
            best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        }

        return best;
    };
    const double whole = least();
    NavBrushState gone;
    gone.gone = true;
    brushStates.Set(models.back(), gone);
    const double broken = least();
    CHECK(broken < whole * MostTimes);
}

// A walk to nowhere ends: to a place past all bounds, or to none at all.
void TestWalksNowhere() {
    constexpr float Infinite = std::numeric_limits<float>::infinity();
    constexpr float NotANumber = std::numeric_limits<float>::quiet_NaN();
    constexpr float Huge = std::numeric_limits<float>::max();
    constexpr float Near = 64.0f;
    const std::vector<std::uint8_t> file = BoxesMap({});
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    for (const float far : { Infinite, -Infinite, NotANumber, Huge, -Huge, 1.0e18f, 1.0e30f }) {
        for (const Vec3 &place : { Vec3(far, 0.0f, 0.0f), Vec3(0.0f, far, 0.0f), Vec3(far, far, far),
                 Vec3(WestStart.x, WestStart.y, far) }) {
            CHECK(!IsWalkClear(map, WestStart, place));
            CHECK(!IsWalkClear(map, place, WestStart));
            Vec3 end;
            WalksStraight(map, WestStart, place, Near, end);
            CHECK(std::isfinite(end.x) && std::isfinite(end.y) && std::isfinite(end.z));
            CHECK(Length2D(end - WestStart) <= Near + 2.0f);
        }
    }

    // As far as it looks, nothing is in the way to a place far beyond the walls.
    Vec3 end;
    CHECK(WalksStraight(map, WestStart, Vec3(WestStart.x, 1.0e6f, 0.0f), Near, end));
}

// Players that see where their way leads only some frames later run along a wall to a doorway in
// it. None runs past it, back and past it again for good.
void TestLateThroughDoorway() {
    constexpr float Wall = 100.0f;
    constexpr float Thick = 16.0f;
    constexpr float HalfDoor = 24.0f;
    constexpr float Side = 500.0f;
    constexpr float Top = 128.0f;
    constexpr int UpdateFrames = 3;
    constexpr float MostSeconds = 5.0f;
    const std::vector<std::uint8_t> file = BoxesMap(
        { { Wall, -Side, Wall + Thick, -HalfDoor, Top }, { Wall, HalfDoor, Wall + Thick, Side, Top } });
    const Vec3 goal(Wall + Thick + 100.0f, 0.0f, 0.0f);
    for (const std::size_t late : { 0, 3, 12 }) {
        for (const Vec3 &from : { Vec3(80.0f, -160.0f, 0.0f), Vec3(80.0f, 100.0f, 0.0f), Vec3(60.0f, -100.0f, 0.0f),
                 Vec3(60.0f, 160.0f, 0.0f) }) {
            Walker walker(file, from);
            walker.followsYaw = true;
            walker.route.SetGoal(goal);
            std::vector<float> yaws;
            const float end = walker.time + MostSeconds;
            for (int frame = 0; !walker.At(goal) && walker.time < end; frame++) {
                if (frame % UpdateFrames == 0) {
                    walker.Update();
                }

                yaws.push_back(walker.output.pathYaw);
                const std::size_t seen = yaws.size() > late ? yaws.size() - 1 - late : 0;
                walker.output.pathYaw = yaws[seen];
                walker.Move();
                walker.output.pathYaw = yaws.back();
            }

            CHECK(walker.At(goal));
        }
    }
}

// A player that gets up a ledge and falls off it again and again leaves that for the longer way.
void TestFallsOffAgain() {
    constexpr float Ledge = 45.0f;
    constexpr float Top = 90.0f;
    constexpr float South = -24.0f;
    constexpr float North = 24.0f;
    constexpr float FarEast = 350.0f;
    constexpr float Step = 15.0f;
    constexpr float Tread = 32.0f;
    constexpr int Steps = 5;
    constexpr float MostSeconds = 40.0f;
    constexpr std::size_t MostLandings = 6;
    std::vector<TestBox> boxes = { { 118.0f, South, 150.0f, North, Ledge }, { 150.0f, South, FarEast, North, Top } };
    // Stairs go up along its north side to the far end.
    for (int step = 0; step < Steps; step++) {
        const float west = FarEast - Tread * static_cast<float>(Steps - step);
        boxes.push_back({ west, North, west + Tread, North + 64.0f, Step * static_cast<float>(step + 1) });
    }

    const Vec3 foot(90.0f, 0.0f, 0.0f);
    const Vec3 goal(170.0f, 0.0f, Top);
    Walker walker(BoxesMap(boxes), foot);
    walker.route.SetGoal(goal);
    const float end = walker.time + MostSeconds;
    std::size_t landings = 0;
    while (!walker.At(goal) && walker.time < end) {
        walker.Frame();
        if (walker.events.size() > landings) {
            landings = walker.events.size();
            if (walker.Feet().z > 1.0f && walker.Feet().x < 160.0f) {
                walker.Place(foot);
            }
        }
    }

    CHECK(walker.At(goal));
    CHECK(landings >= 2 && landings <= MostLandings);
}

// The only way up a ledge stays one for a player that goes to and fro over it: however often it
// landed there, it is never left without a way.
void TestOnlyWayAgain() {
    constexpr float Ledge = 45.0f;
    constexpr float HalfWidth = 32.0f;
    constexpr float Side = 500.0f;
    constexpr float Entry = 80.0f;
    constexpr float FarEast = 480.0f;
    constexpr float WallTop = 200.0f;
    constexpr float MostSeconds = 30.0f;
    constexpr int EnoughLegs = 12;
    const Vec3 below(140.0f, 0.0f, 0.0f);
    const Vec3 above(340.0f, 0.0f, Ledge);
    // A ledge at the end of a narrow passage.
    const std::vector<std::uint8_t> file = BoxesMap({
        { 240.0f, -HalfWidth, FarEast, HalfWidth, Ledge },
        { Entry, -Side, FarEast, -HalfWidth, WallTop },
        { Entry, HalfWidth, FarEast, Side, WallTop },
        { FarEast, -Side, FarEast + 16.0f, Side, WallTop },
    });
    Walker walker(file, below);
    walker.route.SetGoal(above);
    const float end = walker.time + MostSeconds;
    int legs = 0;
    int astray = 0;
    while (walker.time < end) {
        const bool up = legs % 2 == 0;
        if (walker.At(up ? above : below)) {
            legs++;
            walker.route.SetGoal(up ? below : above);
        }

        walker.Frame();
        astray += walker.output.hasPath || walker.output.steering || !walker.state.onGround ? 0 : 1;
    }

    CHECK(legs >= EnoughLegs);
    CHECK(astray == 0);
}

// Behind a teammate that runs as fast as itself a player gets no nearer, but that is no
// running to and fro: it is still led round corners as one that has just begun its way.
void TestFollowsRunner() {
    constexpr float RunSpeed = 250.0f;
    constexpr float Ahead = 150.0f;
    constexpr float UpdateSeconds = 0.03f;
    constexpr int Updates = 90;
    constexpr float Spacing = 90.0f;
    constexpr float Edge = 480.0f;
    constexpr float Beside = 1.0f;
    const std::vector<std::uint8_t> file = CornersMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    RouteInput input;
    input.feet = Vec3(-300.0f, -400.0f, 0.0f);
    input.velocity = Vec3(0.0f, RunSpeed, 0.0f);
    input.onGround = true;
    input.time = 1.0f;
    Route follower;
    RouteOutput output;
    for (int update = 0; update < Updates; update++) {
        follower.SetGoal(input.feet + Vec3(0.0f, Ahead, 0.0f));
        follower.Update(graph, input, output, &map);
        CHECK(output.hasPath);
        input.feet.y += RunSpeed * UpdateSeconds;
        input.time += UpdateSeconds;
    }

    int ways = 0;
    int others = 0;
    for (float x = 30.0f; x <= Edge; x += Spacing) {
        for (float y = -Edge; y <= Edge; y += Spacing) {
            const Vec3 middle(x, y, StandingHalfHeight + 1.0f);
            if (map.Trace(middle, middle, Hull::Standing, TraceMask::Navigation).startSolid) {
                continue;
            }

            Route late = follower;
            Route anew;
            RouteOutput expected;
            late.SetGoal(Vec3(x, y, 0.0f));
            anew.SetGoal(Vec3(x, y, 0.0f));
            late.Update(graph, input, output, &map);
            anew.Update(graph, input, expected, &map);
            ways += expected.hasPath ? 1 : 0;
            others += output.hasPath == expected.hasPath && Length(output.next - expected.next) < Beside
                    && std::fabs(output.remaining - expected.remaining) < Beside
                ? 0
                : 1;
        }
    }

    CHECK(ways > 0);
    CHECK(others == 0);
}

// A step whose face is a little off upright holds a player that stands before it, as one on de_chateau
// does: its first move ends on the face. One that runs is over that in a frame. So whoever is led
// up from a stand takes a run-up, and nobody else turns away from the step.
void TestStepFromStand() {
    constexpr float Face = 200.0f;
    constexpr float FaceDepth = 0.5f;
    constexpr float Rise = 17.0f;
    constexpr float HalfWidth = 200.0f;
    constexpr float MostSeconds = 2.0f;
    constexpr float RunSeconds = 1.5f;
    constexpr float Near = 1.0f;
    const std::vector<std::uint8_t> file = BoxesMap({
        { Face, -HalfWidth, Face + FaceDepth, HalfWidth, Rise * 0.5f, 0.0f, Rise / FaceDepth, 0.0f, Rise },
        { Face + FaceDepth, -HalfWidth, Face + 200.0f, HalfWidth, Rise },
    });
    const Vec3 goal(Face + 100.0f, 0.0f, Rise);
    for (const float side : { 0.0f, 90.0f }) {
        const Vec3 foot(Face - HullHalfWidth - Near, side, 0.0f);
        Walker walker(file, foot);
        walker.followsYaw = true;
        walker.route.SetGoal(goal);
        // It does stand there without help.
        PlayerMoveState still = walker.state;
        MoveInput ahead;
        ahead.yaw = std::atan2(goal.y - foot.y, goal.x - foot.x) * DegreesPerRadian;
        ahead.forward = walker.params.maxSpeed;
        for (int frame = 0; frame < 100; frame++) {
            PlayerMover(walker.map, walker.params).Step(still, ahead);
        }

        CHECK(std::fabs(still.origin.x - walker.state.origin.x) <= Near);
        const float end = walker.time + MostSeconds;
        while (!walker.At(goal) && walker.time < end) {
            walker.Frame();
        }

        CHECK(walker.At(goal));
    }

    // One that comes running is led straight on.
    Walker runner(file, Vec3(100.0f, 0.0f, 0.0f));
    runner.followsYaw = true;
    runner.route.SetGoal(goal);
    const float end = runner.time + RunSeconds;
    while (!runner.At(goal) && runner.time < end) {
        runner.Frame();
        CHECK(runner.At(goal) || std::fabs(runner.output.pathYaw) < 1.0f);
    }

    CHECK(runner.At(goal));
}

// A gap that takes a run-up, for players that stand anywhere near its takeoff: they run
// up from where there is room for that. Nobody is sent over one that no run-up is enough for.
void TestGapRunUp() {
    constexpr float Top = 100.0f;
    constexpr float West = 60.0f;
    constexpr float Edge = 240.0f;
    constexpr float South = 150.0f;
    constexpr float North = 350.0f;
    constexpr float FarEast = 500.0f;
    constexpr float Middle = (South + North) * 0.5f;
    constexpr float Wide = 150.0f;
    constexpr float MostSeconds = 6.0f;
    const std::vector<std::uint8_t> file =
        BoxesMap({ { West, South, Edge, North, Top }, { Edge + Wide, South, FarEast, North, Top } });
    const Vec3 goal(460.0f, Middle, Top);
    for (const Vec3 &from : { Vec3(Edge - 4.0f, Middle, Top), Vec3(Edge - 20.0f, Middle + 60.0f, Top),
             Vec3(Edge, South + 20.0f, Top), Vec3(Edge - 60.0f, Middle - 30.0f, Top), Vec3(90.0f, Middle, Top) }) {
        Walker walker(file, from);
        walker.route.SetGoal(goal);
        const float end = walker.time + MostSeconds;
        while (!walker.At(goal) && walker.time < end) {
            walker.Frame();
        }

        CHECK(walker.At(goal));
        CHECK(walker.events.size() == 1 && walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
        CHECK(!walker.events.empty() && walker.events[0].move == static_cast<int>(NavMove::Gap));
    }

    // From a stand at the edge it goes back first; where there is no room to, it does not try.
    const Vec3 takeoff(Edge + 8.0f, Middle, Top);
    const Vec3 landing(Edge + Wide - 8.0f, Middle, Top);
    const Vec3 stand(Edge - 4.0f, Middle, Top);
    GapPlan plan;
    GapProgress progress;
    int frameBudget = GapUpdateFrames;
    Walker wide(file, stand);
    CHECK(ChooseGap(wide.map, wide.state, wide.params, takeoff, landing, plan, progress, frameBudget));
    CHECK(progress.phase == GapPhase::LineUp && plan.start.x < Edge - 20.0f);
    Walker narrow(BoxesMap({ { Edge - 10.0f, South, Edge, North, Top }, { Edge + Wide, South, FarEast, North, Top } }),
        stand);
    frameBudget = GapUpdateFrames;
    CHECK(!ChooseGap(narrow.map, narrow.state, narrow.params, takeoff, landing, plan, progress, frameBudget));
}

// What it costs to find that there is no way over a gap: a player behind a wall never gets to a start, and
// does not try each for long, nor again with a duck. No choice tries more frames than it may.
void TestGapCost() {
    constexpr float Top = 100.0f;
    constexpr float Edge = 240.0f;
    constexpr float South = 150.0f;
    constexpr float North = 350.0f;
    constexpr float Middle = (South + North) * 0.5f;
    constexpr float Wide = 150.0f;
    constexpr float WallWest = 100.0f;
    constexpr float WallEast = 110.0f;
    constexpr float WallTop = 200.0f;
    // Five starts of 1.5 s each, in steps of 0.01 s, and the step that ends each.
    constexpr int MostFrames = 5 * 152;
    constexpr int Plenty = 100000;
    constexpr int Few = 40;
    Walker walker(BoxesMap({ { 0.0f, South, Edge, North, Top }, { WallWest, South, WallEast, North, WallTop },
                      { Edge + Wide, South, 500.0f, North, Top } }),
        Vec3(60.0f, Middle, Top));
    const Vec3 takeoff(Edge + 8.0f, Middle, Top);
    const Vec3 landing(Edge + Wide - 8.0f, Middle, Top);
    GapPlan plan;
    GapProgress progress;
    int frameBudget = Plenty;
    CHECK(!ChooseGap(walker.map, walker.state, walker.params, takeoff, landing, plan, progress, frameBudget));
    CHECK(frameBudget < Plenty && Plenty - frameBudget <= MostFrames);

    // From the other side of the wall it finds one, if it may try for long enough.
    const PlayerMoveState near = PlayerMover(walker.map, walker.params).Stand(Vec3(Edge - 4.0f, Middle, Top));
    frameBudget = GapUpdateFrames;
    CHECK(ChooseGap(walker.map, near, walker.params, takeoff, landing, plan, progress, frameBudget));
    CHECK(GapUpdateFrames - frameBudget > Few);
    frameBudget = Few;
    CHECK(!ChooseGap(walker.map, near, walker.params, takeoff, landing, plan, progress, frameBudget));
    CHECK(frameBudget == 0);
}

// Straight after a jump, and from wherever it stands or comes, a player crosses a gap that it has room to
// run up to.
void TestGapFromJump() {
    constexpr float Top = 100.0f;
    constexpr float Edge = 240.0f;
    constexpr float South = 150.0f;
    constexpr float North = 350.0f;
    constexpr float Middle = (South + North) * 0.5f;
    constexpr float Wide = 165.0f;
    constexpr float JustJumped = 1315.0f;
    constexpr float MostSeconds = 6.0f;
    const std::vector<std::uint8_t> file =
        BoxesMap({ { 60.0f, South, Edge, North, Top }, { Edge + Wide, South, 500.0f, North, Top } });
    const Vec3 goal(460.0f, Middle, Top);
    for (const float staminaMs : { 0.0f, JustJumped }) {
        for (const float back : { 4.0f, 10.0f, 20.0f, 40.0f }) {
            for (const float speed : { 0.0f, 100.0f }) {
                Walker walker(file, Vec3(Edge - back, Middle, Top));
                walker.state.staminaMs = staminaMs;
                walker.state.velocity.x = speed;
                walker.route.SetGoal(goal);
                const float end = walker.time + MostSeconds;
                while (!walker.At(goal) && walker.time < end) {
                    walker.Frame();
                    CHECK(walker.output.hasPath);
                }

                CHECK(walker.At(goal));
            }
        }
    }
}

// Where a wall leaves little room to run up, tired legs do not carry a player over a gap that rested ones
// cross: it rests at the takeoff and does not give the gap up. One in a fight is not held still meanwhile,
// and may jump whenever it likes: neither the end of the rest nor that of the fight in the air costs it the gap.
void TestGapRests() {
    constexpr float Top = 150.0f;
    constexpr float WallTop = 230.0f;
    constexpr float East = 200.0f;
    constexpr float HalfWidth = 16.0f;
    constexpr float Deep = 40.0f;
    constexpr float WallDeep = 20.0f;
    constexpr float Wide = 84.0f;
    constexpr float JustJumped = 1315.0f;
    constexpr float RestSeconds = 1.3f;
    constexpr float JumpHeld = 0.05f;
    constexpr float MostSeconds = 6.0f;
    const std::string spawn = "{\n\"classname\" \"info_player_start\"\n\"origin\" \"200 0 187\"\n}\n";
    const std::vector<TestBox> boxes = {
        { East - Deep, -HalfWidth, East, HalfWidth, Top },
        { East - Deep - WallDeep, -HalfWidth, East - Deep, HalfWidth, WallTop },
        { East + Wide, -150.0f, 480.0f, 150.0f, Top },
    };
    const Vec3 goal(400.0f, 0.0f, Top);
    struct Fight {
        bool fights;
        float jumpsAfter;
        float seconds;
    };
    for (const Fight &fight : { Fight { false, 0.0f, RestSeconds }, Fight { true, 0.3f, RestSeconds },
             Fight { true, 1.2f, RestSeconds }, Fight { true, 1.28f, RestSeconds }, Fight { true, 0.3f, 0.4f },
             Fight { true, 0.9f, 1.0f } }) {
        const bool fights = fight.fights;
        Walker walker(BoxesMap(boxes, {}, spawn), Vec3(East, 0.0f, Top));
        walker.state.staminaMs = JustJumped;
        walker.route.SetGoal(goal);
        const float over = walker.time + fight.seconds;
        const float jumps = walker.time + fight.jumpsAfter;
        walker.flags = fights ? BB_MOVEMENT_BUSY : 0;
        while (walker.time < over) {
            walker.Update();
            CHECK(walker.output.hasPath && walker.output.steering != fights);
            if (fights) {
                // It stands and shoots, and jumps once.
                walker.output = RouteOutput();
                walker.output.steering = true;
                walker.output.jump = walker.time >= jumps && walker.time < jumps + JumpHeld;
            }

            walker.Move();
        }

        walker.flags = 0;
        const float end = walker.time + MostSeconds;
        while (!walker.At(goal) && walker.time < end) {
            walker.Frame();
            CHECK(walker.output.hasPath);
        }

        CHECK(walker.At(goal));
    }

    // One in a fight that only presses along its way, as one that fetches the bomb does, stays up there too.
    for (const float back : { 0.0f, 12.0f, 24.0f }) {
        for (const float speed : { 0.0f, 100.0f, 200.0f }) {
            Walker walker(BoxesMap(boxes, {}, spawn), Vec3(East - back, 0.0f, Top));
            walker.followsYaw = true;
            walker.state.staminaMs = JustJumped;
            walker.state.velocity.x = speed;
            walker.flags = BB_MOVEMENT_BUSY;
            walker.route.SetGoal(goal);
            const float end = walker.time + MostSeconds;
            while (!walker.At(goal) && walker.time < end) {
                walker.Frame();
                CHECK(walker.output.hasPath && walker.state.origin.z > Top);
            }

            CHECK(walker.At(goal));
        }
    }
}

// From a sill before a wall, where there is no room to run up, a player jumps down over a gap
// from a stand.
void TestGapFromSill() {
    constexpr float SillTop = 150.0f;
    constexpr float LandingTop = 80.0f;
    constexpr float East = 200.0f;
    constexpr float HalfWidth = 16.0f;
    constexpr float Deep = 20.0f;
    constexpr float WallTop = 230.0f;
    constexpr float Wide = 44.0f;
    constexpr float MostSeconds = 4.0f;
    // A second spawn, so that the graph has places up there.
    const std::string spawn = "{\n\"classname\" \"info_player_start\"\n\"origin\" \"200 0 187\"\n}\n";
    const std::vector<TestBox> boxes = {
        { East - Deep, -HalfWidth, East, HalfWidth, SillTop },
        { East - 2.0f * Deep, -HalfWidth, East - Deep, HalfWidth, WallTop },
        { East + Wide, -150.0f, 480.0f, 150.0f, LandingTop },
    };
    const Vec3 goal(400.0f, 0.0f, LandingTop);
    Walker walker(BoxesMap(boxes, {}, spawn), Vec3(East, 0.0f, SillTop));
    walker.route.SetGoal(goal);
    const float end = walker.time + MostSeconds;
    while (!walker.At(goal) && walker.time < end) {
        walker.Frame();
    }

    CHECK(walker.At(goal));
    CHECK(walker.events.size() == 1 && walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
    CHECK(!walker.events.empty() && walker.events[0].move == static_cast<int>(NavMove::Gap));
}

// Two platforms with a pit too deep to climb out of between them, the far one
// higher than a jump lifts the feet: only a jump that lands ducked gets there.
// The stair is a beam that leads straight to where that jump starts from.
void TestGapUp() {
    constexpr float StairTop = 50.0f;
    constexpr float NearTop = 100.0f;
    constexpr float FarTop = 152.0f;
    const std::vector<std::uint8_t> file = BoxesMap({
        { 100.0f, -112.0f, 200.0f, -106.0f, StairTop },
        { 200.0f, -100.0f, 280.0f, 100.0f, NearTop },
        { 376.0f, -100.0f, 480.0f, 100.0f, FarTop },
    });
    CHECK(FarTop - NearTop > NavAbility::From(MovementParams()).JumpRise());
    bool planned = false;
    std::vector<NavMove> moves;
    CHECK(FollowRoute(file, WestStart, Vec3(430.0f, 0.0f, FarTop), planned, moves));
    CHECK(planned);
    CHECK(Took(moves, NavMove::Gap));

    // Not a player whose jump is too low for it, or that runs too slowly.
    NavLink link;
    link.move = NavMove::Gap;
    link.rise = FarTop - NearTop;
    link.span = 100.0f;
    NavAbility ability = NavAbility::From(MovementParams());
    CHECK(NavGraph::Allows(link, ability));
    const float seconds = NavGraph::LinkSeconds(link, ability);
    constexpr float ShortestArc = 0.4f;
    constexpr float LongestArc = 0.7f;
    CHECK(seconds > ShortestArc && seconds < LongestArc);
    ability.runSpeed = 0.9f * link.span / seconds;
    CHECK(!NavGraph::Allows(link, ability));
    ability = NavAbility::From(MovementParams());
    ability.jumpSpeed *= 0.8f;
    CHECK(!NavGraph::Allows(link, ability));
}

// Where the tunnel of TunnelMap ends in the west: the hull is off the edge
// once it is at the next column of samples.
constexpr float TunnelWest = 156.0f;

constexpr float TunnelHeadroom = 40.0f;
constexpr float TunnelSide = 24.0f;

// A tunnel 40 high along the x axis, that ends bottom above the floor in the
// west and in a wall in the east. Its ceiling begins at ceilingWest. The brushes
// inside come after the ceiling, which is model 1.
std::vector<std::uint8_t> TunnelMap(float bottom, float ceilingWest = TunnelWest,
    const std::vector<TestBrush> &inside = {}) {
    constexpr float East = 350.0f;
    constexpr float Outside = 60.0f;
    const std::vector<TestBox> boxes = {
        { TunnelWest, -TunnelSide, East, TunnelSide, bottom },
        { TunnelWest, -Outside, East, -TunnelSide, RoomHeight },
        { TunnelWest, TunnelSide, East, Outside, RoomHeight },
        { East, -Outside, East + TunnelSide, Outside, RoomHeight },
    };
    const TestBrush ceiling { { ceilingWest, -TunnelSide, bottom + TunnelHeadroom },
        { East, TunnelSide, RoomHeight }, "func_wall", "" };
    std::vector<TestBrush> brushes = { ceiling };
    brushes.insert(brushes.end(), inside.begin(), inside.end());
    return BoxesMap(boxes, brushes);
}

// The top speeds of players with the heaviest guns, and looking through a
// sniper rifle's scope.
constexpr float HeavySpeed = 210.0f;
constexpr float ScopedSpeed = 150.0f;

// A player crawls to the end of a tunnel and drops out of it, ducked until it
// lands.
void TestDuckedDrop() {
    constexpr float LowTunnel = 40.0f;
    constexpr float HighTunnel = 80.0f;
    constexpr float MostSeconds = 2.0f;
    constexpr int MostFrames = 2000;
    const Vec3 goal(100.0f, -200.0f, 0.0f);
    // High above the floor friction all but stops a ducked player at the edge: from a
    // standstill near it, it would creep for two seconds and more. It hops off.
    const float usual = MovementParams().maxSpeed;
    const struct {
        float bottom;
        float startX;
        float maxSpeed;
    } cases[] = {
        { LowTunnel, 300.0f, usual },
        { HighTunnel, 300.0f, usual },
        { HighTunnel, TunnelWest - 1.0f, usual },
        { HighTunnel, TunnelWest - 1.0f, HeavySpeed },
        { HighTunnel, TunnelWest + 1.0f, ScopedSpeed },
    };
    for (const auto &test : cases) {
        Walker walker(TunnelMap(test.bottom), Vec3(test.startX, 0.0f, test.bottom), true);
        walker.params.maxSpeed = test.maxSpeed;
        walker.route.SetGoal(goal);
        bool fell = false;
        bool ducked = true;
        bool arrived = false;
        for (int frame = 0; frame < MostFrames && !arrived; frame++) {
            walker.Frame();
            if (!walker.state.onGround) {
                fell = true;
                ducked = ducked && walker.state.ducked && walker.output.duck;
            }

            arrived = walker.At(goal);
        }

        CHECK(arrived);
        CHECK(fell);
        CHECK(ducked);
        CHECK(!walker.state.ducked);
        CHECK(walker.events.size() == 1);
        if (!walker.events.empty()) {
            CHECK(walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
            CHECK(walker.events[0].move == static_cast<int>(NavMove::Drop));
            CHECK(walker.events[0].seconds < MostSeconds);
        }
    }
}

// A hop off a ledge adds to the fall: nobody takes one where the landing would hurt and a fall from
// the edge does not. There a player creeps, and its ways count that.
void TestDuckedDropUnhurt() {
    // Falls hurt from 105 units on, and a hop goes up by 22.
    constexpr float Gravity = 1600.0f;
    constexpr float HopTunnel = 80.0f;
    constexpr float CreepTunnel = 100.0f;
    constexpr float LeastCreepSeconds = 1.0f;
    constexpr int MostFrames = 2000;
    const Vec3 goal(100.0f, -200.0f, 0.0f);
    float counted[] = { 0.0f, 0.0f };
    int index = 0;
    for (const float bottom : { HopTunnel, CreepTunnel }) {
        const Vec3 inside(TunnelWest - 1.0f, 0.0f, bottom);
        Walker walker(TunnelMap(bottom), inside, true);
        walker.params.gravity = Gravity;
        std::vector<NavStep> path;
        CHECK(walker.graph.FindPath(walker.Feet(), goal, NavAbility::From(walker.params), path));
        for (const NavStep &step : path) {
            if (step.move == NavMove::Drop) {
                const NavNode &from = walker.graph.Areas()[static_cast<std::size_t>(step.key.area)];
                counted[index] += NavGraph::LinkSecondsFrom(
                    from, from.links[static_cast<std::size_t>(step.key.link)], NavAbility::From(walker.params));
            }
        }

        index++;
        walker.route.SetGoal(goal);
        bool jumped = false;
        float fastest = 0.0f;
        for (int frame = 0; frame < MostFrames && !walker.At(goal); frame++) {
            walker.Frame();
            jumped = jumped || walker.output.jump;
            fastest = std::max(fastest, -walker.state.velocity.z);
        }

        CHECK(walker.At(goal));
        CHECK(jumped == (bottom == HopTunnel));
        CHECK(fastest > 0.0f && fastest <= walker.params.maxSafeFallSpeed);
    }

    CHECK(counted[0] > 0.0f && counted[1] - counted[0] > LeastCreepSeconds);
}

// A drop that began ducked gets the time to get over the edge, also from where
// a player stands up on its way there, and is over as soon as the player stands
// below its landing.
void TestDuckedDropEnds() {
    constexpr float Bottom = 80.0f;
    constexpr float StandingRoom = 14.0f;
    constexpr float MoveLimit = 2.5f;
    constexpr float MostSeconds = 13.0f;
    const Vec3 goal(100.0f, -200.0f, 0.0f);
    // The player is held where it is, first in the tunnel and then before it.
    for (const float ceilingWest : { TunnelWest, TunnelWest + StandingRoom }) {
        Walker walker(TunnelMap(Bottom, ceilingWest), Vec3(ceilingWest - 1.0f, 0.0f, Bottom), true);
        const int area = walker.graph.AreaAt(walker.Feet());
        CHECK(area >= 0 && (walker.graph.Areas()[static_cast<std::size_t>(area)].flags & NavCrouchOnly) != 0);
        walker.route.SetGoal(goal);
        const float began = walker.time;
        while (walker.events.empty() && walker.time < began + MostSeconds) {
            walker.Update();
            walker.time += walker.params.frameSeconds;
        }

        CHECK(walker.events.size() == 1);
        if (!walker.events.empty()) {
            CHECK(walker.events[0].kind == BB_ROUTE_EVENT_FAILED);
            CHECK(walker.events[0].move == static_cast<int>(NavMove::Drop));
            CHECK(walker.events[0].seconds > 2.0f * MoveLimit);
        }
    }

    Walker walker(TunnelMap(Bottom), Vec3(TunnelWest - 1.0f, 0.0f, Bottom), true);
    walker.route.SetGoal(goal);
    walker.Update();
    CHECK(walker.output.steering && walker.route.Next() < walker.route.Points().size());
    // Off the edge, and then on the ground in a pit beside its landing. Without
    // the live state so quick a fall does not count as a teleport.
    constexpr float PitDepth = 30.0f;
    const Vec3 landing = walker.output.steering ? walker.route.Points()[walker.route.Next()].point : Vec3();
    walker.state.onGround = false;
    walker.time += walker.params.frameSeconds;
    walker.Update();
    CHECK(walker.events.empty());
    walker.state.origin.x = landing.x;
    walker.state.origin.y = landing.y;
    walker.state.origin.z += landing.z - PitDepth - walker.Feet().z;
    walker.state.onGround = true;
    walker.time += walker.params.frameSeconds;
    walker.live = nullptr;
    walker.Update();
    CHECK(walker.events.size() == 1);
    CHECK(!walker.events.empty() && walker.events[0].kind == BB_ROUTE_EVENT_FAILED);
}

// A trench between high walls along the x axis, bottom above the floor and open
// at both ends unless shut in the east. Its western part has a ceiling under
// which only crouching fits.
std::vector<std::uint8_t> VentMap(float bottom, bool shut) {
    constexpr float Headroom = 40.0f;
    constexpr float VentEast = 220.0f;
    constexpr float TrenchEast = 330.0f;
    constexpr float Side = 24.0f;
    constexpr float Outside = 60.0f;
    std::vector<TestBox> boxes = {
        { TunnelWest, -Side, TrenchEast, Side, bottom },
        { TunnelWest, -Outside, TrenchEast, -Side, RoomHeight },
        { TunnelWest, Side, TrenchEast, Outside, RoomHeight },
    };
    if (shut) {
        boxes.push_back({ TrenchEast, -Outside, TrenchEast + Side, Outside, RoomHeight });
    }

    const TestBrush ceiling { { TunnelWest, -Side, bottom + Headroom }, { VentEast, Side, RoomHeight }, "func_wall",
        "" };
    return BoxesMap(boxes, { ceiling });
}

// A player at the end of a vent high above the floor hops off its edge, or goes back and
// out at the other side, where it can stand, if that is quicker. It drops out where that
// is the only way, and where the floor is so near that nothing slows it.
void TestDuckedDropCost() {
    constexpr float HighVent = 80.0f;
    constexpr float LowVent = 40.0f;
    // The way round is a little longer than it is planned: two corners at a slow start.
    constexpr float Slack = 0.5f;
    constexpr int MostFrames = 2000;
    const Vec3 goal(320.0f, -200.0f, 0.0f);
    // Seconds until it arrives, and whether it left the vent in the west.
    const auto leave = [&](float bottom, bool shut, float maxSpeed, bool &west) {
        Walker walker(VentMap(bottom, shut), Vec3(TunnelWest - 1.0f, 0.0f, bottom), true);
        walker.params.maxSpeed = maxSpeed;
        walker.route.SetGoal(goal);
        const float began = walker.time;
        bool arrived = false;
        for (int frame = 0; frame < MostFrames && !arrived; frame++) {
            walker.Frame();
            arrived = walker.At(goal);
        }

        CHECK(arrived);
        CHECK(walker.events.size() == 1);
        west = !walker.events.empty() && walker.events[0].kind == BB_ROUTE_EVENT_LANDED
            && walker.events[0].to.x < TunnelWest;
        return walker.time - began;
    };
    for (const float maxSpeed : { MovementParams().maxSpeed, HeavySpeed }) {
        bool west = true;
        const float chosen = leave(HighVent, false, maxSpeed, west);
        const float over = leave(HighVent, true, maxSpeed, west);
        CHECK(west);
        CHECK(chosen <= over + Slack);
        leave(LowVent, false, maxSpeed, west);
        CHECK(west);
    }

    // The times to a goal area count the hop as the paths do.
    const auto fromVent = [&goal](float bottom) {
        Bsp map;
        std::string error;
        const std::vector<std::uint8_t> file = VentMap(bottom, true);
        CHECK(map.Load(file.data(), file.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        std::vector<float> seconds;
        graph.TimesTo(graph.AreaAt(goal), NavAbility::From(MovementParams()), seconds);
        const int inside = graph.AreaAt(Vec3(TunnelWest + 1.0f, 0.0f, bottom));
        CHECK(inside >= 0 && static_cast<std::size_t>(inside) < seconds.size());
        return inside >= 0 ? seconds[static_cast<std::size_t>(inside)] : 0.0f;
    };
    constexpr float LeastHop = 0.4f;
    constexpr float MostHop = 1.0f;
    const float hop = fromVent(HighVent) - fromVent(LowVent);
    CHECK(hop > LeastHop && hop < MostHop);
}

// A box too high to jump onto with a ladder at its west side.
constexpr float LadderBoxTop = 168.0f;
constexpr Vec3 LadderGoal(280.0f, 0.0f, LadderBoxTop);

std::vector<std::uint8_t> LadderMap() {
    constexpr float BoxWest = 200.0f;
    constexpr float LadderDepth = 4.0f;
    const TestBrush ladder { { BoxWest - LadderDepth, -16.0f, 0.0f }, { BoxWest, 16.0f, LadderBoxTop },
        "func_ladder", "" };
    return BoxesMap({ { BoxWest, -100.0f, 350.0f, 100.0f, LadderBoxTop } }, { ladder });
}

// Leads the player up the ladder of LadderMap to half its height.
void ClimbHalfWay(Walker &walker) {
    constexpr int MostFrames = 1000;
    walker.route.SetGoal(LadderGoal);
    for (int frame = 0; frame < MostFrames && walker.Feet().z < LadderBoxTop * 0.5f; frame++) {
        walker.Frame();
    }

    CHECK(walker.OnLadder());
    CHECK(walker.output.steering && walker.output.aims);
    CHECK(walker.events.empty());
}

// A climb goes on when its goal is taken away half way up, for one update, for
// a while or for good, whatever flags say; after it there is nothing left to do
// without a goal.
void TestClimbWithoutGoal() {
    constexpr int MostFrames = 800;
    constexpr int Always = MostFrames;
    constexpr int AWhile = 10;
    const std::vector<std::uint8_t> file = LadderMap();
    const std::uint32_t otherFlags = ~static_cast<std::uint32_t>(BB_MOVEMENT_FROZEN);
    for (const std::uint32_t flags : { 0u, otherFlags }) {
        for (const int cleared : { 1, AWhile, Always }) {
            Walker walker(file, WestStart);
            walker.flags = flags;
            ClimbHalfWay(walker);
            bool steered = true;
            int frame = 0;
            for (; frame < MostFrames && walker.events.empty(); frame++) {
                if (frame < cleared) {
                    walker.route.Clear();
                } else {
                    walker.route.SetGoal(LadderGoal);
                }

                walker.Update();
                CHECK(walker.output.hasPath == (frame >= cleared));
                steered = steered && (walker.output.steering || !walker.events.empty());
                walker.Move();
            }

            CHECK(steered);
            CHECK(walker.events.size() == 1);
            if (walker.events.empty()) {
                continue;
            }

            CHECK(walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
            CHECK(walker.events[0].move == static_cast<int>(NavMove::Ladder));
            CHECK(walker.state.onGround && std::fabs(walker.Feet().z - LadderBoxTop) < 1.0f);
            if (cleared == Always) {
                CHECK(walker.route.Points().empty());
                walker.Update();
                CHECK(!walker.output.hasPath && !walker.output.steering && !walker.output.duck);
                CHECK(walker.output.event.kind == BB_ROUTE_EVENT_NONE);
            } else {
                for (; frame < MostFrames && !walker.At(LadderGoal); frame++) {
                    walker.Frame();
                }

                CHECK(walker.At(LadderGoal));
            }
        }
    }

    // A route that knows nothing of the world drops it, as any other move.
    Walker walker(file, WestStart);
    walker.live = nullptr;
    ClimbHalfWay(walker);
    walker.route.Clear();
    walker.Update();
    CHECK(!walker.output.steering);
    CHECK(walker.route.Points().empty());

    // So does one whose bot is off the ladder and on the ground.
    Walker walked(file, WestStart);
    ClimbHalfWay(walked);
    walked.route.Clear();
    walked.Place(Vec3(150.0f, 0.0f, 0.0f));
    walked.time += 0.5f;
    walked.Update();
    CHECK(!walked.output.steering);
    CHECK(walked.route.Points().empty());
}

// A climb up and one down is one try each, from the ground to the ground, with the
// time stood before it.
void TestAttemptClimbs() {
    constexpr int MostFrames = 3000;
    constexpr float StoodSeconds = 2.0f;
    // The first step up a ladder may still count as standing.
    constexpr float Step = 4.0f;
    Walker walker(LadderMap(), WestStart);
    // Falling this fast hurts, so that nobody drops instead.
    walker.params.maxSafeFallSpeed = 150.0f;
    for (const Vec3 &goal : { LadderGoal, WestStart }) {
        walker.events.clear();
        walker.route.SetGoal(goal);
        for (int frame = 0; frame < MostFrames && !walker.At(goal); frame++) {
            walker.Frame();
        }

        CHECK(walker.At(goal) && walker.events.size() == 1);
        if (walker.events.size() != 1) {
            return;
        }

        const bb_route_event &event = walker.events[0];
        const bb_route_attempt &attempt = event.attempt;
        CHECK(event.kind == BB_ROUTE_EVENT_LANDED && event.move == static_cast<int>(NavMove::Ladder));
        CHECK(attempt.known == 1 && attempt.tries == 1 && attempt.touched == 1);
        CHECK(std::fabs(attempt.took_off.z - event.from.z) < Step);
        CHECK(std::fabs(attempt.touch.z - event.to.z) < Step);
        const float height = event.to.z - event.from.z;
        CHECK(height > 0.0f ? attempt.rose >= height - 1.0f : std::fabs(attempt.rose - height) < 2.0f);
        CHECK(attempt.rest > StoodSeconds);
        for (float stood = 0.0f; stood < StoodSeconds; stood += walker.params.frameSeconds) {
            walker.route.Clear();
            walker.Frame();
        }
    }

    // A new round knows nothing of the time before it.
    walker.events.clear();
    walker.route.SetGoal(LadderGoal);
    for (int frame = 0; frame < MostFrames && !walker.OnLadder(); frame++) {
        walker.Frame();
    }

    CHECK(walker.OnLadder());
    walker.world.NewRound();
    walker.Place(Vec3(100.0f, 0.0f, 0.0f));
    for (int frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
        walker.Frame();
    }

    CHECK(walker.events.size() == 1);
    if (!walker.events.empty()) {
        CHECK(walker.events[0].attempt.tries == 1 && walker.events[0].attempt.rest == BB_LONG_REST);
    }
}

// A ladder on each side of a box, or in the open, is listed with the side a
// climber hangs on, with a floor under it or not, and its links name it.
void TestLadders() {
    constexpr float Depth = 4.0f;
    constexpr float HalfWidth = 16.0f;
    constexpr float Top = 168.0f;
    constexpr float West = 200.0f;
    constexpr float East = 350.0f;
    constexpr float Side = 75.0f;
    constexpr float Middle = (West + East) * 0.5f;
    struct Case {
        TestBrush ladder;
        bool facesX;
        int front;
    };
    for (const float bottom : { 0.0f, 24.0f }) {
        const Case cases[] = {
            { { { West - Depth, -HalfWidth, bottom }, { West, HalfWidth, Top }, "func_ladder", "" }, true, -1 },
            { { { East, -HalfWidth, bottom }, { East + Depth, HalfWidth, Top }, "func_ladder", "" }, true, 1 },
            { { { Middle - HalfWidth, -Side - Depth, bottom }, { Middle + HalfWidth, -Side, Top }, "func_ladder", "" },
                false, -1 },
            { { { Middle - HalfWidth, Side, bottom }, { Middle + HalfWidth, Side + Depth, Top }, "func_ladder", "" },
                false, 1 },
            { { { -200.0f, 200.0f, bottom }, { -168.0f, 204.0f, Top }, "func_ladder", "" }, false, 0 },
        };
        for (const Case &one : cases) {
            Bsp map;
            std::string error;
            const std::vector<std::uint8_t> file = BoxesMap({ { West, -Side, East, Side, Top } }, { one.ladder });
            CHECK(map.Load(file.data(), file.size(), error));
            NavGraph graph;
            graph.Build(map, NavBuildParams());
            CHECK(graph.Ladders().size() == 1);
            if (graph.Ladders().size() != 1) {
                continue;
            }

            const LadderShape &ladder = graph.Ladders()[0];
            CHECK(ladder.mins.x == one.ladder.lo[0] && ladder.maxs.z == one.ladder.hi[2]);
            CHECK(ladder.FacesX() == one.facesX);
            CHECK(ladder.front == one.front);
            int ladderLinks = 0;
            for (const NavNode &area : graph.Areas()) {
                for (const NavLink &link : area.links) {
                    ladderLinks += link.move == NavMove::Ladder ? 1 : 0;
                    CHECK(link.record == (link.move == NavMove::Ladder ? 0 : -1));
                }
            }

            CHECK((ladderLinks > 0) == (one.front != 0));
        }
    }
}

// Where only ducking fits a player comes over the edge above a ladder by a hop: the friction
// there would have it creep.
void TestDuckedLadderEdge() {
    constexpr float Top = 168.0f;
    constexpr float MostSeconds = 2.5f;
    constexpr float Side = 24.0f;
    const TestBrush ladder { { TunnelWest - 4.0f, -HullHalfWidth, 0.0f }, { TunnelWest, HullHalfWidth, Top },
        "func_ladder", "" };
    const TestBrush ceiling { { TunnelWest - 60.0f, -Side, Top + TunnelHeadroom }, { 350.0f, Side, RoomHeight },
        "func_wall", "" };
    const std::vector<TestBox> boxes = {
        { TunnelWest, -Side, 350.0f, Side, Top },
        { TunnelWest, -60.0f, 350.0f, -Side, RoomHeight },
        { TunnelWest, Side, 350.0f, 60.0f, RoomHeight },
    };
    for (const float from : { TunnelWest + 4.0f, TunnelWest + 40.0f }) {
        Walker walker(BoxesMap(boxes, { ladder, ceiling }), Vec3(from, 0.0f, Top), true);
        walker.route.SetGoal(Vec3(0.0f, 0.0f, 0.0f));
        const float end = walker.time + 2.0f * MostSeconds;
        while (walker.events.empty() && walker.time < end) {
            walker.Frame();
        }

        CHECK(walker.events.size() == 1);
        if (!walker.events.empty()) {
            CHECK(walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
            CHECK(walker.events[0].move == static_cast<int>(NavMove::Ladder));
            CHECK(walker.events[0].seconds < MostSeconds);
        }
    }
}

// A ladder is got onto where a body touches it, not from behind; and one in a box as thick
// as wide is climbed on the side that nothing covers.
void TestLadderSides() {
    constexpr float Top = 200.0f;
    constexpr float Half = 16.0f;
    constexpr float Face = 250.0f;
    constexpr float HalfWay = 60.0f;
    constexpr float Side = 100.0f;
    struct Case {
        std::vector<TestBox> boxes;
        TestBrush ladder;
        bool square;
    };
    // Sunk into a wall, of which only its east is free, and before one. A floor lies behind.
    const TestBox floor { Face - 200.0f, -Side, Face - 40.0f, Side, HalfWay };
    const Case cases[] = {
        { { floor, { Face - 40.0f, -Side, Face, -Half - 1.0f, Top }, { Face - 40.0f, Half + 1.0f, Face, Side, Top },
              { Face - 40.0f, -Half - 1.0f, Face - 34.0f, Half + 1.0f, Top } },
            { { Face - 2.0f * Half, -Half, 0.0f }, { Face, Half, Top }, "func_ladder", "" }, true },
        { { floor, { Face - 40.0f, -Side, Face - 36.0f, Side, Top } },
            { { Face - 36.0f, -Half, 0.0f }, { Face - 32.0f, Half, Top }, "func_ladder", "" }, false },
        // Free, up to a roof beside it.
        { { floor, { Face - 36.0f, Half + 20.0f, Face + 100.0f, 2.0f * Side, Top } },
            { { Face - 36.0f, -Half, 0.0f }, { Face - 32.0f, Half, Top }, "func_ladder", "" }, false },
    };
    for (const Case &one : cases) {
        const std::vector<std::uint8_t> file = BoxesMap(one.boxes, { one.ladder });
        Bsp map;
        std::string error;
        CHECK(map.Load(file.data(), file.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        CHECK(graph.Ladders().size() == 1);
        if (graph.Ladders().size() != 1) {
            continue;
        }

        const LadderShape &ladder = graph.Ladders()[0];
        CHECK(ladder.IsSquare() == one.square && ladder.FacesX() && ladder.front == 1);
        int below = 0;
        for (const NavNode &area : graph.Areas()) {
            for (const NavLink &link : area.links) {
                if (link.move == NavMove::Ladder && link.from.z < Top - StandingHalfHeight) {
                    below++;
                    CHECK(link.from.x > ladder.maxs.x && link.from.z < 1.0f);
                }
            }
        }

        CHECK(below > 0);
    }
}

// A ladder that leans away from its climbers, as on de_inferno: a body touches it only some
// way inside its box, 5 units on that map, and higher up hangs inside the box. A bot that
// looks elsewhere gets onto it without being thrown off again and again, and up it through an
// opening beside the ladder's middle, also when its route is asked less often than it moves.
void TestLeaningLadder() {
    constexpr float Top = 224.0f;
    constexpr float West = 250.0f;
    constexpr float East = 282.0f;
    constexpr float Half = 16.0f;
    constexpr float Lean = 28.0f;
    // Walls beside it leave a body this much room to each side of its middle.
    constexpr float Room = 30.0f;
    constexpr float Side = 100.0f;
    // The opening at the top leaves the ladder's middle covered.
    constexpr float Edge = 12.0f;
    constexpr float MostSeconds = 4.0f;
    constexpr float QuarterTurn = 90.0f;
    constexpr float FirstYaw = 22.0f;
    constexpr float OffGround = 40.0f;
    constexpr int MostTouches = 2;
    const std::vector<TestBox> boxes = {
        { West - Side, -Side, West, Side, Top },
        { West, -Side, East, -Room, LiftRoomHeight },
        { West, Room, East, Side, LiftRoomHeight },
    };
    TestBrush ladder { { West, -Half, 0.0f }, { East, Half, Top }, "func_ladder", "" };
    ladder.lean = Lean;
    const TestBrush cover { { West - Side, Edge, Top }, { East + Side, Side, LiftRoomHeight }, "func_wall", "" };
    const Vec3 goal(West - 2.0f * HullHalfWidth, -Half, Top);
    const std::vector<std::uint8_t> file = BoxesMap(boxes, { ladder, cover }, "", LiftRoomHeight);
    Walker walker(file, Vec3(East + Side, 0.0f, 0.0f));
    CHECK(walker.graph.Ladders().size() == 1);
    if (walker.graph.Ladders().size() != 1) {
        return;
    }

    const LadderShape &shape = walker.graph.Ladders()[0];
    CHECK(shape.IsSquare() && shape.FacesX() && shape.front == 1);
    CHECK(std::fabs(shape.lean - Lean) < 1.0f);
    int climbs = 0;
    int landed = 0;
    int thrown = 0;
    for (const int movesAnUpdate : { 1, 3 }) {
        for (const float out : { 30.0f, 45.0f, 80.0f }) {
            for (const float aside : { -40.0f, -10.0f, 0.0f, 15.0f, 40.0f }) {
                for (int turn = 0; turn < 4; turn++) {
                    walker.Place(Vec3(East + out, aside, 0.0f));
                    walker.route = Route();
                    walker.events.clear();
                    walker.view = ClimberView();
                    walker.view.yaw = FirstYaw + QuarterTurn * static_cast<float>(turn);
                    walker.time += MostSeconds;
                    walker.route.SetGoal(goal);
                    const float start = walker.time;
                    int touches = 0;
                    while (walker.time < start + MostSeconds && !walker.At(goal)) {
                        walker.Update();
                        for (int move = 0; move < movesAnUpdate; move++) {
                            const bool touched = walker.OnLadder();
                            walker.Move();
                            touches += !touched && walker.OnLadder() && walker.Feet().z < OffGround ? 1 : 0;
                        }
                    }

                    climbs++;
                    landed += walker.At(goal) ? 1 : 0;
                    thrown += touches > MostTouches ? 1 : 0;
                }
            }
        }
    }

    if (landed != climbs || thrown != 0) {
        std::fprintf(stderr, "leaning ladder: %d climbs, %d landed, %d thrown off again and again\n", climbs, landed,
            thrown);
    }

    CHECK(landed == climbs);
    CHECK(thrown == 0);
}

// A thin upright ladder with as much room on both its sides, up to a platform beside it: a bot
// that starts behind it goes through it onto it, not away from it.
void TestLadderFromBehind() {
    constexpr float Top = 224.0f;
    constexpr float West = 300.0f;
    constexpr float East = 302.0f;
    constexpr float Half = 24.0f;
    constexpr float Floor = 16.0f;
    // The platform begins a little beside the ladder.
    constexpr float South = 36.0f;
    constexpr float Side = 100.0f;
    constexpr float North = 200.0f;
    constexpr float Inside = 40.0f;
    constexpr float MostSeconds = 4.0f;
    const TestBrush ladder { { West, -Half, 0.0f }, { East, Half, Top }, "func_ladder", "" };
    const TestBrush platform { { West - Side, South, Top - Floor }, { West + Side, North, Top }, "func_wall", "" };
    const Vec3 goal(West, South + Inside, Top);
    const std::vector<std::uint8_t> file = BoxesMap({}, { ladder, platform }, "", LiftRoomHeight);
    Walker walker(file, Vec3(West - Side, 0.0f, 0.0f));
    CHECK(walker.graph.Ladders().size() == 1);
    if (walker.graph.Ladders().size() != 1) {
        return;
    }

    CHECK(walker.graph.Ladders()[0].front == 0 && walker.graph.Ladders()[0].lean == 0.0f);
    int climbs = 0;
    int landed = 0;
    for (const float out : { -60.0f, -36.0f, -24.0f, 24.0f, 36.0f, 60.0f }) {
        for (const float aside : { -12.0f, 0.0f, 12.0f }) {
            for (const float yaw : { 22.0f, 202.0f }) {
                walker.Place(Vec3(West + out, aside, 0.0f));
                walker.route = Route();
                walker.view = ClimberView();
                walker.view.yaw = yaw;
                walker.time += MostSeconds;
                walker.route.SetGoal(goal);
                const float end = walker.time + MostSeconds;
                while (walker.time < end && !walker.At(goal)) {
                    walker.Frame();
                }

                climbs++;
                landed += walker.At(goal) ? 1 : 0;
            }
        }
    }

    if (landed != climbs) {
        std::fprintf(stderr, "ladder from behind: %d climbs, %d landed\n", climbs, landed);
    }

    CHECK(landed == climbs);
}

// Ladders without a box of finite size are left out, and those beyond the most.
void TestLadderLimits() {
    constexpr int Lowest = 0;
    constexpr int LowestZ = 2;
    constexpr int Highest = 3;
    constexpr int HighestZ = 5;
    constexpr float TallTop = 60000.0f;
    const TestBrush brush { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, 168.0f }, "func_ladder", "" };
    const std::vector<TestBox> boxes = { { 200.0f, -100.0f, 350.0f, 100.0f, 168.0f } };
    const auto ladders = [](const std::vector<std::uint8_t> &file) {
        Bsp map;
        std::string error;
        CHECK(map.Load(file.data(), file.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        CHECK(!graph.Areas().empty());
        return graph.Ladders();
    };
    const std::vector<std::uint8_t> file = BoxesMap(boxes, { brush, brush });
    CHECK(ladders(file).size() == 2);
    struct Bound {
        int index;
        float value;
    };
    // Empty along an axis, inside out, and not finite.
    for (const Bound &bad : { Bound { Highest, 196.0f }, Bound { HighestZ, -1.0f },
             Bound { Lowest, -std::numeric_limits<float>::infinity() },
             Bound { Highest, std::numeric_limits<float>::infinity() },
             Bound { LowestZ, std::numeric_limits<float>::quiet_NaN() } }) {
        std::vector<std::uint8_t> broken = file;
        SetModelBound(broken, 1, bad.index, bad.value);
        const std::vector<LadderShape> left = ladders(broken);
        CHECK(left.size() == 1);
    }

    // A very high one is looked at in a few places only, and still has a front.
    std::vector<std::uint8_t> tall = file;
    SetModelBound(tall, 1, HighestZ, TallTop);
    const std::vector<LadderShape> found = ladders(tall);
    CHECK(found.size() == 2);
    CHECK(!found.empty() && found[0].maxs.z == TallTop && found[0].front == -1);
    // On both sides, in all.
    constexpr int MostTests = 128;
    CHECK(2 * LadderShape::Probes(TallTop) == MostTests);
    CHECK(2 * LadderShape::Probes(std::numeric_limits<float>::max()) == MostTests);
    CHECK(LadderShape::Probes(0.0f) == 1);

    std::string more;
    for (std::size_t index = 0; index < MaxLadders + 2; index++) {
        more += "{\n\"classname\" \"func_ladder\"\n\"model\" \"*1\"\n}\n";
    }

    CHECK(ladders(BoxesMap(boxes, { brush }, more)).size() == MaxLadders);
}

// Ladders with their upper landing in different places. Each is climbed up and
// down, at the frames of a fast and of a slow server, in at most 4 s.
void TestClimbing() {
    constexpr float MostSeconds = 4.0f;
    constexpr float FastFrame = 0.01f;
    constexpr float SlowFrame = 0.05f;
    constexpr float WallSide = 200.0f;
    // Too near the ceiling to stand on.
    constexpr float WallTop = 240.0f;
    constexpr float Landing = 168.0f;
    // With room to fly over the ladder's top.
    constexpr float LowLanding = 120.0f;
    constexpr float HalfWay = 88.0f;
    constexpr float Ledge = 40.0f;
    // Falling this fast hurts, so that nobody drops instead.
    constexpr float SafeFallSpeed = 150.0f;
    const auto ladder = [&](float top) {
        return TestBrush { { WallSide - 4.0f, -16.0f, 0.0f }, { WallSide, 16.0f, top }, "func_ladder", "" };
    };
    const TestBox wall { WallSide, -100.0f, 350.0f, 100.0f, WallTop };
    // A ceiling under which the climber fits onto the landing only ducked.
    const TestBrush ceiling { { 130.0f, -100.0f, Landing + 50.0f }, { 350.0f, 100.0f, Landing + 60.0f }, "func_wall",
        "" };
    const auto slab = [&](float south, float north) {
        return TestBrush { { 100.0f, south, HalfWay }, { WallSide, north, HalfWay + 8.0f }, "func_wall", "" };
    };
    struct Case {
        const char *name;
        std::vector<TestBox> boxes;
        std::vector<TestBrush> brushes;
        Vec3 top;
        Vec3 foot;
    };
    const std::vector<Case> cases = {
        { "over the top", { { WallSide, -100.0f, 350.0f, 100.0f, Landing } }, { ladder(Landing) },
            Vec3(280.0f, 0.0f, Landing), Vec3(100.0f, 0.0f, 0.0f) },
        { "beside", { wall, { 120.0f, 20.0f, WallSide, 100.0f, Landing } }, { ladder(Landing) },
            Vec3(150.0f, 70.0f, Landing), Vec3(100.0f, -60.0f, 0.0f) },
        { "in front", { wall, { 60.0f, -36.0f, 154.0f, 36.0f, LowLanding } }, { ladder(LowLanding) },
            Vec3(90.0f, 0.0f, LowLanding), Vec3(150.0f, -100.0f, 0.0f) },
        { "half way", { wall, { 120.0f, 20.0f, WallSide, 100.0f, HalfWay } }, { ladder(WallTop) },
            Vec3(150.0f, 70.0f, HalfWay), Vec3(100.0f, -60.0f, 0.0f) },
        { "under a ceiling", { { WallSide, -100.0f, 350.0f, 100.0f, Landing } }, { ladder(Landing), ceiling },
            Vec3(280.0f, 0.0f, Landing), Vec3(100.0f, 0.0f, 0.0f) },
        // A crouch-only place, where the climber gets off ducked. Its floor
        // begins right at the landing, as on maps.
        { "into a vent", { wall, { 120.0f, 23.9f, WallSide, 100.0f, Landing } }, { ladder(Landing), ceiling },
            Vec3(150.0f, 70.0f, Landing), Vec3(100.0f, -60.0f, 0.0f) },
        // A floor half way with a hole beside the ladder's middle, and one with
        // a hole that begins at its middle.
        { "through a hatch", { { WallSide, -100.0f, 350.0f, 100.0f, Landing } },
            { ladder(Landing), slab(-100.0f, -30.0f), slab(12.0f, 100.0f) }, Vec3(280.0f, 0.0f, Landing),
            Vec3(80.0f, 40.0f, 0.0f) },
        { "past an edge", { { WallSide, -100.0f, 350.0f, 100.0f, Landing } },
            { ladder(Landing), slab(-100.0f, -30.0f), slab(16.1f, 100.0f) }, Vec3(280.0f, 0.0f, Landing),
            Vec3(80.0f, 40.0f, 0.0f) },
        // Its box is thinner from south to north, and a player comes from the west.
        { "square", { { WallSide - 4.0f, -100.0f, 350.0f, 100.0f, Landing } },
            { { { WallSide - 36.0f, -15.0f, 0.0f }, { WallSide - 4.0f, 16.0f, Landing }, "func_ladder", "" } },
            Vec3(280.0f, 0.0f, Landing), Vec3(100.0f, 0.0f, 0.0f) },
        // The ledge ends before the climber's body.
        { "off a ledge",
            { { WallSide, -100.0f, 350.0f, 100.0f, Landing }, { 60.0f, -100.0f, 162.0f, 100.0f, Ledge } },
            { ladder(Landing) }, Vec3(280.0f, 0.0f, Landing), Vec3(100.0f, 0.0f, Ledge) },
    };
    for (const Case &one : cases) {
        for (const float frameSeconds : { FastFrame, SlowFrame }) {
            for (const bool up : { true, false }) {
                const Vec3 &goal = up ? one.top : one.foot;
                Walker walker(BoxesMap(one.boxes, one.brushes), up ? one.foot : one.top);
                walker.params.frameSeconds = frameSeconds;
                walker.params.maxSafeFallSpeed = SafeFallSpeed;
                walker.route.SetGoal(goal);
                constexpr float LimitSeconds = 20.0f;
                const float start = walker.time;
                while (walker.time < start + LimitSeconds && !walker.At(goal)) {
                    walker.Frame();
                }

                const bool climbed = walker.At(goal) && !walker.events.empty()
                    && std::all_of(walker.events.begin(), walker.events.end(), [](const bb_route_event &event) {
                           return event.kind == BB_ROUTE_EVENT_LANDED;
                       })
                    && std::any_of(walker.events.begin(), walker.events.end(), [&](const bb_route_event &event) {
                           return event.move == static_cast<int>(NavMove::Ladder) && event.seconds <= MostSeconds;
                       });
                if (!climbed) {
                    std::fprintf(stderr, "ladder %s, %s, frames of %.2f s: feet %.0f %.0f %.1f, %zu events\n", one.name,
                        up ? "up" : "down", static_cast<double>(frameSeconds), static_cast<double>(walker.Feet().x),
                        static_cast<double>(walker.Feet().y), static_cast<double>(walker.Feet().z),
                        walker.events.size());
                }

                CHECK(climbed);
            }
        }
    }
}

// A player on a ladder is led off it only once it hangs still for a moment, or
// goes up and down on it for long; a new start begins to count anew.
void TestHangsStill() {
    // Before the ladder of LadderMap, too far from both its ends to climb on.
    constexpr Vec3 Beside(182.0f, 0.0f, 60.0f);
    constexpr float StillSeconds = 0.5f;
    constexpr float WanderSeconds = 3.0f;
    constexpr float Slack = 0.1f;
    constexpr float SlowStep = 1.0f;
    constexpr float Swing = 30.0f;
    const auto hang = [](Walker &walker, const Vec3 &place) {
        walker.Place(place);
        walker.state.onGround = false;
        walker.output = RouteOutput();
        walker.Move();
        CHECK(walker.OnLadder());
    };
    // Seconds until the route leads the player, which move() moves.
    const auto wait = [&](Walker &walker, const auto &move) {
        const float start = walker.time;
        for (walker.Update(); !walker.output.steering && walker.time < start + 2.0f * WanderSeconds; walker.Update()) {
            move();
            walker.time += walker.params.frameSeconds;
        }

        return walker.time - start;
    };
    Walker still(LadderMap(), WestStart);
    still.route.SetGoal(LadderGoal);
    hang(still, Beside);
    CHECK(std::fabs(wait(still, [] {}) - StillSeconds) < Slack);

    Walker wanders(LadderMap(), WestStart);
    wanders.route.SetGoal(LadderGoal);
    hang(wanders, Beside);
    float step = SlowStep;
    const float wandered = wait(wanders, [&] {
        step = wanders.Feet().z > Beside.z + Swing ? -SlowStep : (wanders.Feet().z < Beside.z ? SlowStep : step);
        wanders.state.origin.z += step;
    });
    CHECK(std::fabs(wandered - WanderSeconds) < Slack);

    // Nearly long enough, then a new round with the player still there.
    Walker again(LadderMap(), WestStart);
    again.route.SetGoal(LadderGoal);
    hang(again, Beside);
    for (const float end = again.time + StillSeconds - Slack; again.time < end;) {
        again.Update();
        CHECK(!again.output.steering);
        again.time += again.params.frameSeconds;
    }

    again.world.NewRound();
    CHECK(std::fabs(wait(again, [] {}) - StillSeconds) < Slack);
}

// How a climb went.
struct Climbed {
    bool landed = false;
    // Every move of the route landed.
    bool clean = true;
    float seconds = 0.0f;
    // How far above the start, going down, and how fast it fell.
    float rise = 0.0f;
    float fallSpeed = 0.0f;
    // Where the climb ended.
    Vec3 exit;
};

// Leads the player to goal until its climb there ends.
Climbed Climb(Walker &walker, const Vec3 &goal) {
    constexpr float LimitSeconds = 12.0f;
    // Falling this fast hurts, so that nobody drops instead.
    constexpr float SafeFallSpeed = 150.0f;
    walker.params.maxSafeFallSpeed = SafeFallSpeed;
    walker.route.SetGoal(goal);
    Climbed climbed;
    const float highest = std::max(walker.Feet().z, goal.z);
    const float end = walker.time + LimitSeconds;
    while (walker.time < end && !climbed.landed && climbed.clean) {
        walker.Frame();
        climbed.rise = std::max(climbed.rise, walker.Feet().z - highest);
        climbed.fallSpeed = std::max(climbed.fallSpeed, -walker.state.velocity.z);
        for (const bb_route_event &event : walker.events) {
            climbed.clean = climbed.clean && event.kind == BB_ROUTE_EVENT_LANDED;
            climbed.landed = climbed.landed || event.move == static_cast<int>(NavMove::Ladder);
            climbed.seconds = event.seconds;
            climbed.exit = walker.input.feet;
        }
    }

    climbed.landed = climbed.landed && climbed.clean;
    return climbed;
}

// From places all around the takeoff, standing or on the run, at the frames of
// fast and slow servers, a player goes down a ladder without being thrown up by
// it or falling past it: over its top from behind, which takes a hop, and off a
// ledge in front of it.
void TestClimbsDownSafely() {
    constexpr float MostSeconds = 4.0f;
    // A ladder takes a player down at 273.
    constexpr float MostFallSpeed = 330.0f;
    constexpr float RunSpeed = 240.0f;
    constexpr float Step = 16.0f;
    constexpr float Ledge = 120.0f;
    constexpr float WallTop = 240.0f;
    struct Case {
        std::vector<std::uint8_t> file;
        // Where the player starts nearest to the ladder, and which way it is.
        Vec3 nearest;
        float way;
        float mostRise;
    };
    const Case cases[] = {
        { LadderMap(), Vec3(216.0f, 0.0f, LadderBoxTop), -1.0f, 20.0f },
        { BoxesMap({ { 200.0f, -100.0f, 350.0f, 100.0f, WallTop }, { 0.0f, -100.0f, 154.0f, 100.0f, Ledge } },
              { { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, WallTop }, "func_ladder", "" } }),
            Vec3(154.0f, 0.0f, Ledge), 1.0f, 4.0f },
    };
    for (const Case &one : cases) {
        for (const float frameSeconds : { 0.01f, 0.02f, 0.03f, 0.05f }) {
            for (float back = 0.0f; back <= 2.0f * Step; back += Step) {
                for (float side = -2.0f * Step; side <= 2.0f * Step; side += Step) {
                    for (const bool runs : { false, true }) {
                        Walker walker(one.file, one.nearest + Vec3(-one.way * back, side, 0.0f));
                        walker.params.frameSeconds = frameSeconds;
                        walker.state.velocity.x = runs ? one.way * RunSpeed : 0.0f;
                        const Climbed climbed = Climb(walker, Vec3(182.0f, 60.0f, 0.0f));
                        CHECK(climbed.landed && climbed.seconds <= MostSeconds);
                        CHECK(climbed.rise <= one.mostRise);
                        CHECK(climbed.fallSpeed <= MostFallSpeed);
                    }
                }
            }
        }
    }
}

// In nine of ten climbs people never turned up or down faster than this on a ladder,
// and to the sides faster than 731 degrees a second.
constexpr float MostLadderPitchRate = 354.0f;
constexpr float MostLadderYawRate = 600.0f;

// Whether the route turned the player's view, and no faster than that.
bool TurnsCalmly(const Walker &walker) {
    return walker.view.fastestPitch + walker.view.fastestYaw > 0.0f
        && walker.view.fastestPitch <= MostLadderPitchRate && walker.view.fastestYaw <= MostLadderYawRate;
}

// Whichever way it looked before, a player is not turned faster on a ladder than
// people turn there, looks up or down once and level again, and gets where it goes:
// its keys take it its way from every view. The keys it holds do not flicker.
void TestLooksOnLadder() {
    constexpr float MostSeconds = 2.5f;
    constexpr int MostTurns = 3;
    constexpr int MostKeyChanges = 16;
    constexpr float LeastTurn = 0.01f;
    const Vec3 foot(100.0f, 0.0f, 0.0f);
    const Vec3 top(280.0f, 0.0f, LadderBoxTop);
    for (const float frameSeconds : { 0.01f, 0.03f }) {
        for (const bool up : { true, false }) {
            for (const float pitch : { -30.0f, 0.0f, 30.0f }) {
                for (const float yaw : { 0.0f, 45.0f, 90.0f, 135.0f, 180.0f, 270.0f }) {
                    Walker walker(LadderMap(), up ? foot : top);
                    walker.params.frameSeconds = frameSeconds;
                    walker.params.maxSafeFallSpeed = 150.0f;
                    walker.view.pitch = pitch;
                    walker.view.yaw = yaw;
                    walker.route.SetGoal(up ? top : foot);
                    int turns = 0;
                    int keyChanges = 0;
                    float side = 0.0f;
                    float keys = 0.0f;
                    const float end = walker.time + 2.0f * MostSeconds;
                    while (walker.time < end && walker.events.empty()) {
                        const float before = walker.view.pitch;
                        walker.Frame();
                        const float turn = walker.view.pitch - before;
                        if (std::fabs(turn) > LeastTurn && turn * side <= 0.0f) {
                            turns++;
                            side = turn;
                        }

                        const float held = std::round(std::remainder(walker.output.moveYaw - walker.view.yaw, 360.0f));
                        keyChanges += walker.output.aims && held != keys ? 1 : 0;
                        keys = held;
                    }

                    CHECK(walker.events.size() == 1 && walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
                    CHECK(!walker.events.empty() && walker.events[0].seconds <= MostSeconds);
                    CHECK(TurnsCalmly(walker));
                    CHECK(turns <= MostTurns);
                    CHECK(keyChanges <= MostKeyChanges);
                }
            }
        }
    }
}

// Nor does the friction near the edge hold a player that stands there, where the
// ladder ends just below the floor and does not touch it yet.
void TestClimbsDownFromEdge() {
    constexpr float MostSeconds = 1.5f;
    constexpr float Wall = 200.0f;
    constexpr float BelowFloor = 2.0f;
    constexpr float BodyHalfWidth = 16.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { Wall, -100.0f, 350.0f, 100.0f, LadderBoxTop } },
        { { { Wall - 4.0f, -16.0f, 0.0f }, { Wall, 16.0f, LadderBoxTop - BelowFloor }, "func_ladder", "" } });
    for (const float frameSeconds : { 0.004f, 0.01f, 0.03f }) {
        for (float x = Wall - BodyHalfWidth + 1.0f; x < Wall + BodyHalfWidth; x += 1.0f) {
            Walker walker(file, Vec3(x, 0.0f, LadderBoxTop));
            walker.params.frameSeconds = frameSeconds;
            const Climbed climbed = Climb(walker, Vec3(182.0f, 60.0f, 0.0f));
            CHECK(climbed.landed && climbed.seconds <= MostSeconds);
        }
    }
}

// A player that went past the takeoff and stands behind the corner of a wall
// beside the ladder comes to it by way of the takeoff, instead of pushing into
// the wall; from where that is behind the wall too it plans anew.
void TestClimbsRoundCorner() {
    constexpr float MostSeconds = 4.0f;
    constexpr float Takeoff = 168.0f;
    constexpr float BodyHalfWidth = 16.0f;
    constexpr float WallSouth = -32.0f;
    constexpr float WallNorth = -26.0f;
    constexpr float WallWest = 188.0f;
    constexpr float WallTop = 240.0f;
    constexpr float UpdateSeconds = 0.05f;
    const TestBrush ladder { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, LadderBoxTop }, "func_ladder", "" };
    const std::vector<std::uint8_t> file =
        BoxesMap({ { 200.0f, -100.0f, 350.0f, 150.0f, LadderBoxTop },
                     { WallWest, WallSouth, 200.0f, WallNorth, WallTop } },
            { ladder });
    const auto stray = [&](Walker &walker, float x, float beyond) {
        walker.route.SetGoal(LadderGoal);
        walker.Update();
        walker.Place(Vec3(x, WallSouth - BodyHalfWidth - beyond, 0.0f));
        walker.time += UpdateSeconds;
        walker.Update();
    };
    const Vec3 start(Takeoff, 60.0f, 0.0f);
    for (const float frameSeconds : { 0.01f, 0.04f }) {
        // The last of them hardly pass the corner on the way to the takeoff.
        for (float x = Takeoff - 8.0f; x < WallWest - BodyHalfWidth; x += 0.5f) {
            for (const float beyond : { 1.0f, 4.0f, 7.0f }) {
                Walker walker(file, start);
                walker.params.frameSeconds = frameSeconds;
                stray(walker, x, beyond);
                CHECK(walker.output.steering);
                const Climbed climbed = Climb(walker, LadderGoal);
                CHECK(climbed.landed && climbed.seconds <= MostSeconds);
            }
        }
    }

    Walker walker(file, start);
    stray(walker, WallWest - 8.0f, 1.0f);
    CHECK(!walker.output.steering);
    walker.time += UpdateSeconds;
    walker.Update();
    CHECK(!walker.output.steering && walker.output.hasPath);
    CHECK(!walker.route.Points().empty() && SamePoint(walker.route.Points()[0].point, walker.Feet()));

    // Of two places as near to a ladder it is climbed from and to the first, on
    // every platform.
    constexpr float FirstY = -8.0f;
    for (const float south : { WallSouth, -WallNorth }) {
        const TestBox corner { WallWest, south, 200.0f, south + WallNorth - WallSouth, WallTop };
        const Walker plain(BoxesMap({ { 200.0f, -100.0f, 350.0f, 150.0f, LadderBoxTop }, corner }, { ladder }), start);
        int climbs = 0;
        for (const NavNode &area : plain.graph.Areas()) {
            for (const NavLink &link : area.links) {
                if (link.move == NavMove::Ladder && link.to.z > link.from.z) {
                    CHECK(Near(link.from.x, Takeoff) && Near(link.from.y, FirstY) && Near(link.to.y, FirstY));
                    climbs++;
                }
            }
        }

        CHECK(climbs == 1);
    }
}

// A ledge in front of the ladder, half way up it, that is hardly deeper than the
// player: from below and from above, a jump off the ladder carries it neither
// over that nor, sliding, off its other side.
void TestJumpsOntoNarrowLedge() {
    constexpr float StaySeconds = 1.0f;
    constexpr float MostSeconds = 4.0f;
    constexpr float Top = LadderBoxTop;
    constexpr float Ledge = 80.0f;
    constexpr float LedgeEast = 154.0f;
    const TestBrush ladder { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, Top }, "func_ladder", "" };
    for (const float depth : { 1.0f, 8.0f, 16.0f, 40.0f }) {
        const std::vector<std::uint8_t> file = BoxesMap({ { 200.0f, -100.0f, 350.0f, 100.0f, Top },
                                                            { LedgeEast - depth, -36.0f, LedgeEast, 36.0f, Ledge } },
            { ladder });
        for (const float frameSeconds : { 0.01f, 0.02f, 0.04f }) {
            for (const Vec3 &start : { Vec3(182.0f, -90.0f, 0.0f), Vec3(182.0f, 0.0f, 0.0f), Vec3(216.0f, 0.0f, Top),
                     Vec3(280.0f, 40.0f, Top) }) {
                Walker walker(file, start);
                walker.params.frameSeconds = frameSeconds;
                const Climbed climbed = Climb(walker, Vec3(LedgeEast - depth * 0.5f, 0.0f, Ledge));
                CHECK(climbed.landed && climbed.seconds <= MostSeconds);
                for (const float end = walker.time + StaySeconds; walker.time < end;) {
                    walker.Frame();
                }

                CHECK(walker.state.onGround && std::fabs(walker.Feet().z - Ledge) < 1.0f);
            }
        }
    }
}

// A player that fell off a climb onto a floor from which there is no way back to
// the ladder stops pushing toward it at once.
void TestCutOffFromLadder() {
    constexpr float Ledge = 60.0f;
    constexpr float LedgeWest = 120.0f;
    constexpr float MostSeconds = 0.1f;
    const std::vector<std::uint8_t> file = BoxesMap(
        { { 200.0f, -100.0f, 350.0f, 100.0f, LadderBoxTop }, { LedgeWest, -100.0f, 200.0f, 100.0f, Ledge } },
        { { { 196.0f, -16.0f, Ledge }, { 200.0f, 16.0f, LadderBoxTop }, "func_ladder", "" } });
    Walker walker(file, Vec3(150.0f, 0.0f, Ledge));
    ClimbHalfWay(walker);
    walker.Update();
    walker.Place(Vec3(LedgeWest - 20.0f, 0.0f, 0.0f));
    walker.time += MostSeconds;
    walker.Update();
    CHECK(walker.events.size() == 1);
    CHECK(!walker.events.empty() && walker.events[0].kind == BB_ROUTE_EVENT_FAILED);
    CHECK(!walker.output.steering);
}

// After a climb the player walks on by itself until it is out of the way of the
// next one, and its view, up or down the ladder until then, is level again.
void TestLeavesLadder() {
    constexpr float MostSeconds = 1.1f;
    constexpr float ClearDistance = 48.0f;
    constexpr float LevelDegrees = 10.0f;
    constexpr float TurnSeconds = 0.1f;
    for (const bool up : { true, false }) {
        Walker walker(LadderMap(), up ? WestStart : LadderGoal);
        const Climbed climbed = Climb(walker, up ? LadderGoal : Vec3(-100.0f, 0.0f, 0.0f));
        CHECK(climbed.landed);
        walker.view.pitch = up ? -60.0f : 60.0f;
        const float start = walker.time;
        bool looked = false;
        for (walker.Update(); walker.output.looks; walker.Update()) {
            looked = true;
            CHECK(!walker.output.aims);
            const Vec3 way = walker.output.look - walker.input.eye;
            const float wanted = -std::atan2(way.z, Length2D(way)) * DegreesPerRadian;
            walker.view.pitch +=
                (wanted - walker.view.pitch) * std::min(walker.params.frameSeconds / TurnSeconds, 1.0f);
            // Only what the route itself does.
            walker.output.hasPath = false;
            walker.Move();
            if (walker.time > start + MostSeconds) {
                break;
            }
        }

        CHECK(looked && walker.time <= start + MostSeconds);
        CHECK(std::fabs(walker.view.pitch) <= LevelDegrees);
        CHECK(Length2D(walker.Feet() - climbed.exit) >= ClearDistance);
    }
}

// Without its forward key a player hangs where it is.
void TestHangsWithoutKeys() {
    constexpr int Frames = 50;
    Walker walker(LadderMap(), WestStart);
    ClimbHalfWay(walker);
    const std::vector<LadderBox> ladders = LadderBoxes(walker.map);
    const Vec3 before = walker.state.origin;
    MoveInput keys;
    keys.yaw = walker.output.moveYaw;
    for (int frame = 0; frame < Frames; frame++) {
        CHECK(ClimbStep(walker.map, ladders, walker.view, keys, walker.params.frameSeconds, walker.state));
    }

    CHECK(SamePoint(walker.state.origin, before));
}

// Nobody falls past a ladder: a drop beside one goes down it and lands.
void TestDropPastLadder() {
    constexpr float Ledge = 120.0f;
    constexpr float WallTop = 240.0f;
    constexpr float MostSeconds = 2.0f;
    // It reaches past the edge the player drops from, and past its landing.
    const TestBrush ladder { { 196.0f, -40.0f, 0.0f }, { 200.0f, 60.0f, Ledge }, "func_ladder", "" };
    // A lane as wide as one sample, so that there is no other edge. The sample
    // has a hair's breadth to the wall, so that the way to it leads along the
    // ladder's face, neither toward it nor away.
    constexpr float WallWest = 200.03f;
    const std::vector<TestBox> boxes = { { WallWest, -100.0f, 350.0f, RoomHalfWidth, WallTop },
        { 100.0f, -100.0f, 156.0f, RoomHalfWidth, WallTop }, { 156.0f, 24.0f, 200.0f, RoomHalfWidth, Ledge } };
    // The graph knows no ladder, or one that nothing leads up or down, so that the
    // route drops.
    constexpr float HighFoot = 80.0f;
    const TestBrush highLadder { { 196.0f, -40.0f, HighFoot }, { 200.0f, 60.0f, Ledge }, "func_ladder", "" };
    for (const bool known : { false, true }) {
        Walker walker(BoxesMap(boxes, { ladder }), Vec3(182.0f, 40.0f, Ledge));
        const std::vector<std::uint8_t> file = known ? BoxesMap(boxes, { highLadder }) : BoxesMap(boxes);
        Bsp bare;
        std::string error;
        CHECK(bare.Load(file.data(), file.size(), error));
        walker.graph.Build(bare, NavBuildParams());
        CHECK(walker.graph.Ladders().size() == (known ? 1u : 0u));
        walker.route.SetGoal(Vec3(182.0f, -20.0f, 0.0f));
        const float start = walker.time;
        while (walker.time < start + 2.0f * MostSeconds && walker.events.empty()) {
            walker.Frame();
        }

        CHECK(walker.events.size() == 1);
        if (!walker.events.empty()) {
            CHECK(walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
            CHECK(walker.events[0].move == static_cast<int>(NavMove::Drop));
            CHECK(walker.events[0].seconds <= MostSeconds);
        }
    }
}

// Whether the route is updated again at the same time: as the server does when the
// first update gives no way, for another place or for none.
enum class Again { No, Elsewhere, Nowhere };

void UpdateAgain(Walker &walker, Again again, const Vec3 &goal) {
    constexpr Vec3 Elsewhere(-100.0f, 0.0f, 0.0f);
    if (again == Again::No || walker.output.hasPath) {
        return;
    }

    const RouteOutput first = walker.output;
    if (again == Again::Elsewhere) {
        walker.route.SetGoal(Elsewhere);
    } else {
        walker.route.Clear();
    }

    walker.Update();
    if (!walker.output.hasPath && !walker.output.steering && !walker.output.looks) {
        walker.output = first;
    }

    walker.route.SetGoal(goal);
}

// Until the player, led by its route alone, has got off the ladder it hangs on
// and stands; whether it does within seconds.
bool GetsOff(Walker &walker, float seconds, Again again = Again::No, const Vec3 &goal = LadderGoal) {
    const float end = walker.time + seconds;
    bool led = false;
    while (walker.time < end) {
        walker.Update();
        UpdateAgain(walker, again, goal);
        led = led || walker.output.aims;
        if (led && !walker.output.aims && walker.state.onGround) {
            return true;
        }

        walker.output.hasPath = false;
        walker.Move();
    }

    return false;
}

// A ledge that ends right beside the ladder's middle: a player caught over its
// edge gets down onto it, and not past it.
void TestCaughtOverEdge() {
    constexpr float Top = 168.0f;
    constexpr float Ledge = 48.0f;
    constexpr float MostSeconds = 4.0f;
    const TestBrush ladder { { 196.0f, -12.0f, Ledge }, { 200.0f, 20.0f, Top }, "func_ladder", "" };
    const std::vector<std::uint8_t> file =
        BoxesMap({ { 200.0f, -100.0f, 350.0f, 100.0f, Top }, { 100.0f, -100.0f, 200.0f, -7.9f, Ledge } }, { ladder });
    for (const float side : { -12.0f, 0.0f, 8.0f, 16.0f }) {
        Walker walker(file, WestStart);
        walker.Place(Vec3(182.0f, side, 100.0f));
        walker.state.onGround = false;
        walker.Move();
        CHECK(walker.OnLadder());
        walker.route.SetGoal(Vec3(150.0f, -60.0f, Ledge));
        CHECK(GetsOff(walker, MostSeconds));
        CHECK(walker.events.empty());
        CHECK(std::fabs(walker.Feet().z - Ledge) < 1.0f);
    }
}

// A crouch-only vent beside a ladder's top whose floor begins right at the
// landing: a player caught below it gets in, wherever it hangs.
void TestCaughtBelowVent() {
    constexpr float Landing = 168.0f;
    constexpr float MostSeconds = 4.0f;
    const TestBrush ladder { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, Landing }, "func_ladder", "" };
    const TestBrush ceiling { { 130.0f, -100.0f, Landing + 50.0f }, { 350.0f, 100.0f, Landing + 60.0f }, "func_wall",
        "" };
    const std::vector<std::uint8_t> file = BoxesMap(
        { { 200.0f, -100.0f, 350.0f, 100.0f, 240.0f }, { 120.0f, 23.9f, 200.0f, 100.0f, Landing } },
        { ladder, ceiling });
    for (float height = 90.0f; height <= 130.0f; height += 5.0f) {
        for (float side = -16.0f; side <= 4.0f; side += 4.0f) {
            Walker walker(file, WestStart);
            walker.Place(Vec3(182.0f, side, height));
            walker.state.onGround = false;
            walker.Move();
            walker.route.SetGoal(Vec3(150.0f, 70.0f, Landing));
            CHECK(GetsOff(walker, MostSeconds));
            CHECK(walker.events.empty());
            CHECK(std::fabs(walker.Feet().z - Landing) < 1.0f);
        }
    }
}

// A player that hangs on a ladder without a climb on its route, having fallen
// there, and does not move is led to the nearer end and goes on from there. That
// is no move of its way: it is not reported, and no block of the ladder ends.
void TestCaughtOnLadder() {
    constexpr float MostSeconds = 10.0f;
    // Before the ladder of LadderMap, nearer to its foot and to its top.
    constexpr float BesideX = 182.0f;
    for (const float height : { 70.0f, 110.0f }) {
        Walker walker(LadderMap(), WestStart);
        walker.Place(Vec3(BesideX, 0.0f, height));
        walker.state.onGround = false;
        walker.Move();
        CHECK(walker.OnLadder());
        walker.route.SetGoal(LadderGoal);
        const float start = walker.time;
        CHECK(GetsOff(walker, MostSeconds));
        CHECK(walker.events.empty());
        const bool nearTop = height > LadderBoxTop * 0.5f;
        CHECK(std::fabs(walker.Feet().z - (nearTop ? LadderBoxTop : 0.0f)) < 1.0f);
        while (walker.time < start + MostSeconds && !walker.At(LadderGoal)) {
            walker.Frame();
        }

        CHECK(walker.At(LadderGoal));
    }
}

// Places a player on the ladder of LadderMap this high, with a view of its own.
void HangAt(Walker &walker, float height, float pitch, float yaw) {
    constexpr float BesideX = 182.0f;
    walker.Place(Vec3(BesideX, 0.0f, height));
    walker.state.onGround = false;
    walker.Move();
    CHECK(walker.OnLadder());
    walker.view = ClimberView();
    walker.view.pitch = pitch;
    walker.view.yaw = yaw;
    walker.route.SetGoal(LadderGoal);
}

// Whichever way it looks, a player caught on a ladder gets off it as fast when its
// route is updated twice at the same time as when it is updated once, and its view
// turns no faster than people's.
void TestCaughtUpdatedTwice() {
    constexpr float MostSeconds = 3.0f;
    for (const float frameSeconds : { 0.01f, 0.03f }) {
        for (const float height : { 70.0f, 110.0f }) {
            for (const float pitch : { -45.0f, 0.0f, 45.0f }) {
                for (const float yaw : { 0.0f, 60.0f, 90.0f, 180.0f }) {
                    float once = 0.0f;
                    for (const Again again : { Again::No, Again::Elsewhere, Again::Nowhere }) {
                        Walker walker(LadderMap(), WestStart);
                        walker.params.frameSeconds = frameSeconds;
                        HangAt(walker, height, pitch, yaw);
                        const float start = walker.time;
                        CHECK(GetsOff(walker, MostSeconds, again));
                        const float seconds = walker.time - start;
                        once = again == Again::No ? seconds : once;
                        CHECK(seconds <= once + 1.5f * frameSeconds);
                        CHECK(TurnsCalmly(walker));
                    }
                }
            }
        }
    }
}

// Looking half down at the ladder's face no key takes a player down, nor half up away
// from it up: it levels its view while it turns round, and is slow for a moment only.
void TestTurnsRoundOnLadder() {
    constexpr float MostSeconds = 3.0f;
    constexpr float ShortFrame = 0.01f;
    // Half a climber's speed. Without levelling it is slower for 0.14 to 0.16 s, with it
    // for 0.09 s at most.
    constexpr float SlowSpeed = 150.0f;
    constexpr float MostSlowSeconds = 0.115f;
    constexpr float FacesAway = 180.0f;
    for (const bool up : { true, false }) {
        for (const float tilt : { 30.0f, 37.0f, 45.0f }) {
            Walker walker(LadderMap(), WestStart);
            walker.params.frameSeconds = ShortFrame;
            // Nearer to the top, looking up away from the ladder, or nearer to the foot,
            // looking down at it.
            HangAt(walker, up ? 110.0f : 70.0f, up ? -tilt : tilt, up ? FacesAway : 0.0f);
            const float end = walker.time + MostSeconds;
            float slow = 0.0f;
            while (walker.time < end && !walker.state.onGround) {
                walker.Update();
                walker.output.hasPath = false;
                walker.Move();
                const bool crawls = std::fabs(walker.state.velocity.z) < SlowSpeed;
                slow += walker.output.aims && walker.OnLadder() && crawls ? ShortFrame : 0.0f;
            }

            CHECK(walker.state.onGround);
            CHECK(slow <= MostSlowSeconds);
        }
    }
}

// Getting off a ladder is no move of a way: when it fails nobody hears of it,
// neither the caller nor the other players.
void TestStuckOnLadder() {
    constexpr float HeldSeconds = 10.0f;
    constexpr Vec3 Beside(182.0f, 0.0f, 70.0f);
    Walker walker(LadderMap(), WestStart);
    walker.flags = BB_MOVEMENT_SHARES_BLOCKS;
    walker.route.SetGoal(LadderGoal);
    bool led = false;
    walker.Place(Beside);
    walker.state.onGround = false;
    walker.HoldOn();
    for (const float end = walker.time + HeldSeconds; walker.time < end; walker.time += walker.params.frameSeconds) {
        walker.Update();
        led = led || walker.output.steering;
        CHECK(walker.output.event.kind == BB_ROUTE_EVENT_NONE);
    }

    CHECK(led);
    CHECK(walker.world.blocks.All().empty());
}

// A jump ends with its goal, without an event.
void TestJumpWithoutGoal() {
    constexpr float BoxTop = 40.0f;
    constexpr int MostFrames = 1000;
    const Vec3 goal(250.0f, 0.0f, BoxTop);
    Walker walker(BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } }), WestStart);
    walker.route.SetGoal(goal);
    for (int frame = 0; frame < MostFrames && walker.state.onGround; frame++) {
        walker.Frame();
    }

    CHECK(!walker.state.onGround);
    CHECK(walker.output.steering);
    walker.route.Clear();
    walker.Update();
    CHECK(!walker.output.steering && !walker.output.hasPath);
    CHECK(walker.route.Points().empty());
    CHECK(walker.events.empty());
}

// A player that is suddenly somewhere else in the middle of a climb is led
// from there, and nothing failed: put there by a new round, far away at once,
// or without updates for a while. With no goal there is nothing to do.
void TestRouteStartsAfresh() {
    enum class Cause {
        Round,
        Jump,
        Silence,
    };
    constexpr float SilentSeconds = 2.0f;
    const std::vector<std::uint8_t> file = LadderMap();
    const Vec3 spawn(-400.0f, 0.0f, 0.0f);
    // Near enough for the player to have fallen there.
    const Vec3 nearby(150.0f, 0.0f, LadderBoxTop * 0.5f - 40.0f);
    for (const Cause cause : { Cause::Round, Cause::Jump, Cause::Silence }) {
        for (const bool hasGoal : { true, false }) {
            Walker walker(file, WestStart);
            ClimbHalfWay(walker);
            if (!hasGoal) {
                walker.route.Clear();
            }

            const Vec3 place = cause == Cause::Round ? nearby : spawn;
            walker.Place(place);
            if (cause == Cause::Round) {
                walker.world.NewRound();
            } else if (cause == Cause::Silence) {
                walker.time += SilentSeconds;
            }

            walker.Update();
            CHECK(walker.output.hasPath == hasGoal);
            CHECK(walker.events.empty());
            if (hasGoal) {
                CHECK(!walker.route.Points().empty() && SamePoint(walker.route.Points()[0].point, walker.Feet()));
            } else {
                CHECK(!walker.output.steering);
                CHECK(walker.route.Points().empty());
            }
        }
    }

    // A clock that goes back is a new start too, however little it does and
    // wherever the player is: here on its way to the ladder's foot.
    constexpr float ClockStep = 0.02f;
    constexpr int MostFrames = 1000;
    Walker walker(file, WestStart);
    walker.route.SetGoal(LadderGoal);
    for (int frame = 0; frame < MostFrames && !walker.output.steering; frame++) {
        walker.Frame();
    }

    walker.Update();
    CHECK(walker.output.steering && !SamePoint(walker.route.Points()[0].point, walker.Feet()));
    walker.time -= ClockStep;
    walker.Update();
    CHECK(walker.output.hasPath && walker.events.empty());
    CHECK(!walker.route.Points().empty() && SamePoint(walker.route.Points()[0].point, walker.Feet()));
}

// Holds a player that stands on the ground in the middle of a move, as to plant or to
// throw, and then sends it to a goal: it walks there at once, and the move is over
// without an event.
void HoldAfterMove(Walker &walker, const Vec3 &goal, float seconds) {
    constexpr float MostTurn = 45.0f;
    constexpr float FullTurn = 360.0f;
    constexpr int MostFrames = 1000;
    const float step = walker.params.frameSeconds;
    walker.time += step;
    walker.Update();
    CHECK(walker.state.onGround && walker.output.steering && walker.events.empty());
    walker.flags |= BB_MOVEMENT_FROZEN;
    for (float waited = 0.0f; waited < seconds; waited += step) {
        walker.time += step;
        walker.Update();
        CHECK(!walker.output.steering);
    }

    walker.flags &= ~static_cast<std::uint32_t>(BB_MOVEMENT_FROZEN);
    walker.route.SetGoal(goal);
    walker.time += step;
    walker.Update();
    const Vec3 toward = goal - walker.Feet();
    const float yaw = std::atan2(toward.y, toward.x) * DegreesPerRadian;
    CHECK(walker.output.hasPath && !walker.output.steering);
    CHECK(std::fabs(std::remainder(walker.output.pathYaw - yaw, FullTurn)) < MostTurn);
    for (int frame = 0; frame < MostFrames && !walker.At(goal); frame++) {
        walker.Frame();
        CHECK(!walker.output.steering);
    }

    CHECK(walker.At(goal) && walker.events.empty());
}

// A player that drops off a ledge comes down past the landing, where it is held. After
// that it does not go back to the foot of the ledge, neither when it is sent elsewhere
// nor when it is to go on.
void HoldPastLanding() {
    constexpr float Top = 100.0f;
    constexpr float West = 180.0f;
    constexpr float PlantSeconds = 3.0f;
    constexpr float ThrowSeconds = 1.0f;
    constexpr float LandingDistance = 48.0f;
    constexpr int MostFrames = 300;
    const Vec3 goal(-300.0f, 0.0f, 0.0f);
    const Vec3 elsewhere(0.0f, -350.0f, 0.0f);
    const std::vector<std::uint8_t> file = BoxesMap({ { 100.0f, -100.0f, 350.0f, 100.0f, Top } });
    for (const float seconds : { PlantSeconds, ThrowSeconds }) {
        for (const Vec3 &next : { elsewhere, goal }) {
            Walker walker(file, Vec3(120.0f, 0.0f, Top));
            walker.route.SetGoal(goal);
            for (int frame = 0; frame < MostFrames && walker.state.onGround; frame++) {
                walker.Frame();
            }

            walker.Update();
            const std::size_t index = walker.route.Next();
            CHECK(!walker.state.onGround && walker.output.steering && walker.output.nextMove == NavMove::Drop);
            if (index >= walker.route.Points().size()) {
                return;
            }

            const Vec3 landing = walker.route.Points()[index].point;
            for (int frame = 0; frame < MostFrames && !walker.state.onGround; frame++) {
                walker.Update();
                walker.output.moveYaw = West;
                walker.output.moveSpeed = walker.params.maxSpeed;
                walker.Move();
            }

            CHECK(Length2D(walker.Feet() - landing) > LandingDistance);
            HoldAfterMove(walker, next, seconds);
        }
    }
}

// While the game holds the player still beside a takeoff its route shows the
// way and begins nothing; a move begins in the next update, and the time of
// one under way stands still.
void TestFrozen() {
    constexpr float FrozenSeconds = 10.0f;
    constexpr float BoxTop = 40.0f;
    const float step = MovementParams().frameSeconds;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
    // The takeoff of the way up.
    const Vec3 takeoff(120.0f, 24.0f, 0.0f);
    Walker walker(file, takeoff);
    walker.route.SetGoal(Vec3(250.0f, 0.0f, BoxTop));
    walker.flags = BB_MOVEMENT_FROZEN;
    for (float waited = 0.0f; waited < FrozenSeconds; waited += step) {
        walker.Update();
        CHECK(walker.output.hasPath && !walker.output.steering);
        walker.time += step;
    }

    CHECK(walker.events.empty());
    walker.flags = 0;
    walker.Update();
    CHECK(walker.output.steering);

    walker.flags = BB_MOVEMENT_FROZEN;
    for (float waited = 0.0f; waited < FrozenSeconds; waited += step) {
        walker.time += step;
        walker.Update();
        CHECK(walker.output.hasPath && !walker.output.steering);
    }

    walker.flags = 0;
    walker.time += step;
    walker.Update();
    CHECK(walker.output.steering);
    CHECK(walker.events.empty());

    // Sent elsewhere meanwhile, it leaves the jump that it had lined up for.
    walker.flags = BB_MOVEMENT_FROZEN;
    walker.route.SetGoal(WestStart);
    walker.time += step;
    walker.Update();
    walker.flags = 0;
    walker.time += step;
    walker.Update();
    CHECK(walker.output.hasPath && !walker.output.steering);
    CHECK(walker.events.empty());

    // In the air it goes on with it, unless it comes down while it is held.
    walker.route.SetGoal(Vec3(250.0f, 0.0f, BoxTop));
    for (float waited = 0.0f; waited < FrozenSeconds && walker.state.onGround; waited += step) {
        walker.Frame();
    }

    walker.flags = BB_MOVEMENT_FROZEN;
    walker.Update();
    CHECK(!walker.state.onGround && !walker.output.steering);
    walker.flags = 0;
    walker.time += step;
    walker.Update();
    CHECK(walker.output.steering && walker.events.empty());
    walker.Place(takeoff);
    HoldAfterMove(walker, WestStart, FrozenSeconds);
    HoldPastLanding();

    // Without the world's live state the flag means nothing.
    Walker plain(file, takeoff);
    plain.live = nullptr;
    plain.flags = BB_MOVEMENT_FROZEN;
    plain.route.SetGoal(Vec3(250.0f, 0.0f, BoxTop));
    plain.Update();
    CHECK(plain.output.steering);
}

// Hostages cannot climb, crawl, take a gap or jump onto what is 40 units high and
// more: a player some follow goes around where there is a way, and by such a move where
// there is none.
void TestEscortWays() {
    constexpr float West = 150.0f;
    constexpr float East = 350.0f;
    constexpr float Side = 100.0f;
    constexpr float HighTop = 56.0f;
    constexpr float LowTop = 32.0f;
    constexpr float StepRise = 14.0f;
    constexpr float StepDepth = 40.0f;
    const Vec3 start(-60.0f, -200.0f, 0.0f);
    // Steps up to a box from its north, away from the start.
    const auto withSteps = [&](float top) {
        std::vector<TestBox> boxes = { { West, -Side, East, Side, top } };
        float north = Side;
        for (float height = top - StepRise; height > 0.0f; height -= StepRise) {
            boxes.push_back({ West, north, East, north + StepDepth, height });
            north += StepDepth;
        }

        return boxes;
    };
    const auto moves = [&](const std::vector<std::uint8_t> &file, const Vec3 &goal, bool escorts) {
        Bsp map;
        std::string error;
        CHECK(map.Load(file.data(), file.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        NavAbility ability = NavAbility::From(MovementParams());
        ability.escorts = escorts;
        std::vector<NavStep> path;
        CHECK(graph.FindPath(start, goal, ability, path));
        std::vector<NavMove> taken;
        for (const NavStep &step : path) {
            taken.push_back(step.move);
        }

        return taken;
    };
    const auto walks = [](const std::vector<NavMove> &taken) {
        return !taken.empty()
            && std::all_of(taken.begin(), taken.end(), [](NavMove move) { return move == NavMove::Walk; });
    };
    // Up the steps from their side, a hop of two of them is one they make too.
    const auto climbs = [](const std::vector<NavMove> &taken) { return Took(taken, NavMove::Ladder); };

    const Vec3 highGoal(200.0f, -50.0f, HighTop);
    const std::vector<std::uint8_t> stepped = BoxesMap(withSteps(HighTop));
    CHECK(Took(moves(stepped, highGoal, false), NavMove::CrouchJump));
    CHECK(walks(moves(stepped, highGoal, true)));
    const std::vector<std::uint8_t> bare = BoxesMap({ { West, -Side, East, Side, HighTop } });
    CHECK(Took(moves(bare, highGoal, true), NavMove::CrouchJump));

    // They follow up a low one.
    const Vec3 lowGoal(200.0f, -50.0f, LowTop);
    for (const bool escorts : { false, true }) {
        CHECK(Took(moves(BoxesMap(withSteps(LowTop)), lowGoal, escorts), NavMove::Jump));
    }

    // A ladder at the box's west, with and without steps.
    constexpr float LadderTop = 112.0f;
    constexpr float LadderDepth = 4.0f;
    const TestBrush ladder { { West - LadderDepth, -66.0f, 0.0f }, { West, -34.0f, LadderTop }, "func_ladder", "" };
    const Vec3 ladderGoal(200.0f, -50.0f, LadderTop);
    const std::vector<std::uint8_t> both = BoxesMap(withSteps(LadderTop), { ladder });
    const std::vector<std::uint8_t> alone = BoxesMap({ { West, -Side, East, Side, LadderTop } }, { ladder });
    CHECK(climbs(moves(both, ladderGoal, false)));
    CHECK(!climbs(moves(both, ladderGoal, true)));
    CHECK(!Took(moves(both, ladderGoal, true), NavMove::CrouchJump));
    CHECK(climbs(moves(alone, ladderGoal, true)));

    // A route whose bot gets hostages, or loses them, plans anew at once.
    Walker walker(stepped, start);
    walker.route.SetGoal(highGoal);
    const auto jumps = [&]() {
        walker.Update();
        CHECK(walker.output.hasPath);
        const std::vector<NavWaypoint> &points = walker.route.Points();
        return std::any_of(points.begin(), points.end(),
            [](const NavWaypoint &point) { return point.move == NavMove::CrouchJump; });
    };
    CHECK(jumps());
    walker.time += walker.params.frameSeconds;
    walker.flags = BB_MOVEMENT_ESCORTS;
    CHECK(!jumps());
    walker.time += walker.params.frameSeconds;
    walker.flags = 0;
    CHECK(jumps());
}

constexpr float GrateHealth = 20.0f;
// A wall across the room between these x values, and how wide its openings are.
constexpr float WallNear = 200.0f;
constexpr float WallFar = 216.0f;
constexpr float OpeningHalfWidth = 32.0f;

TestBrush BreakableBox(const Vec3 &lo, const Vec3 &hi, float health = GrateHealth, const std::string &keys = "") {
    return { { lo.x, lo.y, lo.z }, { hi.x, hi.y, hi.z }, "func_breakable",
        Key("health", std::to_string(static_cast<int>(health))) + keys };
}

// What fills an opening of the wall at y, between two x values.
TestBrush Grate(float y, float nearX = 204.0f, float farX = 212.0f, float health = GrateHealth,
    const std::string &keys = "") {
    return BreakableBox(Vec3(nearX, y - OpeningHalfWidth, 0.0f), Vec3(farX, y + OpeningHalfWidth, RoomHeight), health,
        keys);
}

// The room with the wall, with openings centred on these places, ascending.
std::vector<std::uint8_t> WallMap(const std::vector<float> &openings, const std::vector<TestBrush> &brushes) {
    std::vector<TestBox> boxes;
    float from = -RoomHalfWidth;
    for (const float opening : openings) {
        boxes.push_back({ WallNear, from, WallFar, opening - OpeningHalfWidth, RoomHeight });
        from = opening + OpeningHalfWidth;
    }

    if (from < RoomHalfWidth) {
        boxes.push_back({ WallNear, from, WallFar, RoomHalfWidth, RoomHeight });
    }

    return BoxesMap(boxes, brushes);
}

NavBrushState WholeState(float health = GrateHealth) {
    NavBrushState state;
    state.breakable = true;
    state.health = health;
    return state;
}

NavBrushState GoneState() {
    NavBrushState state;
    state.gone = true;
    return state;
}

// A map with its graph, and its breakables whole and breakable at the map's
// health.
struct BreakableWorld {
    explicit BreakableWorld(const std::vector<std::uint8_t> &file, const NavBuildParams &params = NavBuildParams()) {
        std::string error;
        CHECK(map.Load(file.data(), file.size(), error));
        graph.Build(map, params);
        brushes = graph.WholeBrushes();
        ability.breaks = true;
        query.brushes = &brushes;
    }

    BreakableWorld(const BreakableWorld &) = delete;
    BreakableWorld &operator=(const BreakableWorld &) = delete;

    bool Finds(const Vec3 &start, const Vec3 &goal) {
        return graph.FindPath(start, goal, ability, path, query);
    }

    // Whether the last path breaks a model, or, for 0, any.
    bool Breaks(int model = 0) const {
        return std::any_of(path.begin(), path.end(), [model](const NavStep &step) {
            return model == 0 ? step.breaks[0] != 0
                              : std::find(step.breaks.begin(), step.breaks.end(), model) != step.breaks.end();
        });
    }

    Bsp map;
    NavGraph graph;
    NavBrushes brushes;
    NavAbility ability = NavAbility::From(MovementParams());
    NavQuery query;
    std::vector<NavStep> path;
};

// Breakables stop what the other masks trace and nothing with Broken, unless
// traced as the extra brush, which can also be moved. What no player's weapon
// breaks stops everything.
void TestBreakableTraces() {
    constexpr float Low = 100.0f;
    constexpr float High = 140.0f;
    const Vec3 lo(200.0f, Low, 0.0f);
    const Vec3 hi(240.0f, High, High);
    const Vec3 start(150.0f, 120.0f, 60.0f);
    const Vec3 end(300.0f, 120.0f, 60.0f);
    const std::vector<std::uint8_t> file = BoxesMap({}, { BreakableBox(lo, hi) });
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    CHECK(map.Breakables().size() == 1);
    if (map.Breakables().size() == 1) {
        const Breakable &breakable = map.Breakables()[0];
        CHECK(breakable.model == 1 && breakable.health == GrateHealth && !breakable.explodes);
        CHECK(Near(breakable.mins.x, lo.x) && Near(breakable.maxs.z, hi.z));
    }

    const ExtraBrush whole { 1, Vec3() };
    constexpr float Shift = 20.0f;
    const ExtraBrush moved { 1, Vec3(Shift, 0.0f, 0.0f) };
    constexpr int NoModel = 9;
    const ExtraBrush unknown { NoModel, Vec3() };
    for (const Hull hull : { Hull::Point, Hull::Standing, Hull::Ducking }) {
        const float width = hull == Hull::Point ? 0.0f : HullHalfWidth;
        const auto stop = [&](TraceMask mask, const ExtraBrush *extra) {
            return map.Trace(start, end, hull, mask, extra).end.x;
        };
        constexpr float Slack = 0.1f;
        CHECK(std::fabs(stop(TraceMask::Movement, nullptr) - (lo.x - width)) < Slack);
        CHECK(std::fabs(stop(TraceMask::Navigation, nullptr) - (lo.x - width)) < Slack);
        CHECK(stop(TraceMask::Broken, nullptr) == end.x);
        CHECK(std::fabs(stop(TraceMask::Broken, &whole) - (lo.x - width)) < Slack);
        CHECK(std::fabs(stop(TraceMask::Broken, &moved) - (lo.x + Shift - width)) < Slack);
        CHECK(stop(TraceMask::Broken, &unknown) == end.x);
    }

    // The floor under the box, and the box's top, by the ducking hull.
    const auto spans = [&](TraceMask mask, const ExtraBrush *extra, float x) {
        return map.ClearSpans(x, 120.0f, 0.0f, RoomHeight, Hull::Ducking, mask, extra);
    };
    const auto bottom = [](const std::vector<std::pair<float, float>> &found) {
        return found.size() == 1 ? found[0].first : -1.0f;
    };
    constexpr float InBox = 220.0f;
    constexpr float PastBox = 270.0f;
    CHECK(Near(bottom(spans(TraceMask::Navigation, nullptr, InBox)), High + DuckingHalfHeight));
    CHECK(Near(bottom(spans(TraceMask::Broken, nullptr, InBox)), DuckingHalfHeight));
    CHECK(Near(bottom(spans(TraceMask::Broken, &whole, InBox)), High + DuckingHalfHeight));
    CHECK(Near(bottom(spans(TraceMask::Broken, &whole, PastBox)), DuckingHalfHeight));
    CHECK(Near(bottom(spans(TraceMask::Broken, &moved, PastBox)), High + DuckingHalfHeight));

    // Broken only by a trigger, of unbreakable glass, or of no health.
    const std::string unbreakable[] = { Key("spawnflags", "1"), Key("material", "7"), Key("health", "inf"),
        Key("health", "-5") };
    for (const std::string &keys : unbreakable) {
        TestBrush brush = BreakableBox(lo, hi);
        brush.keys = keys;
        const std::vector<std::uint8_t> other = BoxesMap({}, { brush });
        CHECK(map.Load(other.data(), other.size(), error));
        CHECK(map.Breakables().empty());
        for (const TraceMask mask : { TraceMask::Movement, TraceMask::Navigation, TraceMask::Broken }) {
            CHECK(map.Trace(start, end, Hull::Point, mask).fraction < 1.0f);
        }
    }
}

// The only opening of a wall is shut by a breakable: only a player that
// breaks it, or one after it broke, gets through.
void TestPathThroughBreakable() {
    const Vec3 start(100.0f, 0.0f, 0.0f);
    const Vec3 goal(400.0f, 0.0f, 0.0f);
    const float never = std::numeric_limits<float>::infinity();
    BreakableWorld world(WallMap({ 0.0f }, { Grate(0.0f) }));
    CHECK(world.Finds(start, goal));
    CHECK(world.Breaks(1));
    std::vector<NavWaypoint> points;
    NavGraph::Smooth(start, goal, world.path, points);
    const auto obstacle =
        std::find_if(points.begin(), points.end(), [](const NavWaypoint &point) { return point.breaks[0] != 0; });
    CHECK(obstacle != points.end());
    if (obstacle != points.end()) {
        CHECK(obstacle->breaks[0] == 1 && obstacle->breaks[1] == 0);
        CHECK((obstacle - 1)->point.x < WallNear && obstacle->point.x > (obstacle - 1)->point.x);
        CHECK(std::count_if(points.begin(), points.end(),
                  [](const NavWaypoint &point) { return point.breaks[0] != 0; })
            == 1);
    }

    // Nothing known, nothing told, no wish to break it.
    world.query.brushes = nullptr;
    CHECK(!world.Finds(start, goal));
    NavBrushes untold;
    untold.Track({ 1 });
    world.query.brushes = &untold;
    CHECK(!world.Finds(start, goal));
    world.query.brushes = &world.brushes;
    world.ability.breaks = false;
    CHECK(!world.Finds(start, goal));
    world.ability.breaks = true;

    // Too much health, and none that a player can take.
    world.brushes.Set(1, WholeState(MaxBreakHealth));
    CHECK(world.Finds(start, goal));
    world.brushes.Set(1, WholeState(MaxBreakHealth + 1.0f));
    CHECK(!world.Finds(start, goal));
    NavBrushState solid;
    solid.health = GrateHealth;
    world.brushes.Set(1, solid);
    CHECK(!world.Finds(start, goal));
    world.brushes.Set(1, WholeState());

    // Its delay: worth waiting for, but not for ever.
    constexpr float Delay = 20.0f;
    AddDelay(world.query.delays, { BrushArea, 1 }, Delay);
    CHECK(world.Finds(start, goal));
    AddDelay(world.query.delays, { BrushArea, 1 }, never);
    CHECK(!world.Finds(start, goal));

    // Gone, it is in nobody's way, whatever its delay.
    world.brushes.Set(1, GoneState());
    world.ability.breaks = false;
    CHECK(world.Finds(start, goal));
    CHECK(!world.Breaks());

    BreakableWorld explosive(WallMap({ 0.0f }, { Grate(0.0f, 204.0f, 212.0f, GrateHealth,
                                                   Key("explodemagnitude", "50")) }));
    CHECK(!explosive.Finds(start, goal));
    explosive.brushes.Set(1, GoneState());
    CHECK(explosive.Finds(start, goal));
}

// Two breakables one behind the other are both named and both paid for, three
// in one place are too many. Breaking has a price beyond its time.
void TestBreakPrice() {
    constexpr float Gate = -300.0f;
    constexpr float Open = 480.0f;
    const Vec3 start(100.0f, Gate, 0.0f);
    const Vec3 goal(400.0f, Gate, 0.0f);
    const TestBrush front = Grate(Gate, 202.0f, 206.0f);
    const TestBrush back = Grate(Gate, 210.0f, 214.0f);
    BreakableWorld both(WallMap({ Gate }, { front, back }));
    CHECK(both.Finds(start, goal));
    CHECK(both.Breaks(1) && both.Breaks(2));
    both.brushes.Set(2, GoneState());
    CHECK(both.Finds(start, goal));
    CHECK(both.Breaks(1) && !both.Breaks(2));

    BreakableWorld three(WallMap({ Gate }, { Grate(Gate), Grate(Gate), Grate(Gate) }));
    CHECK(!three.Finds(start, goal));

    // Around the wall takes 4.9 s longer than through it, a grate costs 3.
    BreakableWorld one(WallMap({ Gate, Open }, { Grate(Gate) }));
    CHECK(one.Finds(start, goal));
    CHECK(one.Breaks());
    constexpr float TwiceHealth = 2.0f * GrateHealth;
    BreakableWorld two(WallMap(
        { Gate, Open }, { Grate(Gate, 202.0f, 206.0f, TwiceHealth), Grate(Gate, 210.0f, 214.0f, TwiceHealth) }));
    CHECK(two.Finds(start, goal));
    CHECK(!two.Breaks());
    two.brushes.Set(1, GoneState());
    CHECK(two.Finds(start, goal));
    CHECK(two.Breaks(2));

    // A second's walk is better than being heard.
    constexpr float NearGate = 300.0f;
    BreakableWorld close(WallMap({ NearGate, Open }, { Grate(NearGate) }));
    CHECK(close.Finds(Vec3(100.0f, NearGate, 0.0f), Vec3(400.0f, NearGate, 0.0f)));
    CHECK(!close.Breaks());
}

// A crate is ground while it is whole, and the floor under it once it is not.
void TestBreakableGround() {
    constexpr float CrateTop = 40.0f;
    constexpr float StepTop = 16.0f;
    const Vec3 lo(200.0f, -48.0f, 0.0f);
    const Vec3 hi(296.0f, 48.0f, CrateTop);
    const Vec3 onTop(248.0f, 0.0f, CrateTop);
    const Vec3 below(248.0f, 0.0f, 0.0f);
    BreakableWorld crate(BoxesMap({}, { BreakableBox(lo, hi) }));
    const int top = crate.graph.AreaAt(onTop, &crate.brushes);
    CHECK(top >= 0 && crate.graph.Areas()[static_cast<std::size_t>(std::max(top, 0))].support == 1);
    CHECK(crate.Finds(WestStart, onTop));
    CHECK(!crate.path.empty() && crate.path.back().area == top);
    CHECK(crate.graph.AreaAt(below, &crate.brushes) < 0);

    crate.brushes.Set(1, GoneState());
    const int floor = crate.graph.AreaAt(below, &crate.brushes);
    CHECK(floor >= 0 && crate.graph.Areas()[static_cast<std::size_t>(std::max(floor, 0))].needs[0] == 1);
    CHECK(crate.graph.AreaAt(onTop, &crate.brushes) == floor);
    CHECK(crate.Finds(WestStart, onTop));
    CHECK(std::none_of(crate.path.begin(), crate.path.end(), [&](const NavStep &step) {
        return crate.graph.Areas()[static_cast<std::size_t>(step.area)].support != 0;
    }));

    // Straight through where it stood.
    const Vec3 west(120.0f, 0.0f, 0.0f);
    const Vec3 east(400.0f, 0.0f, 0.0f);
    CHECK(crate.Finds(west, east));
    std::vector<NavWaypoint> points;
    NavGraph::Smooth(west, east, crate.path, points);
    float length = 0.0f;
    for (std::size_t index = 1; index < points.size(); index++) {
        length += Length(points[index].point - points[index - 1].point);
    }

    CHECK(std::fabs(length - Length(east - west)) < 1.0f);

    // A crate low enough to step on: its top is within a step of the floor.
    BreakableWorld low(BoxesMap({}, { BreakableBox(lo, Vec3(hi.x, hi.y, StepTop)) }));
    low.brushes.Set(1, GoneState());
    CHECK(low.Finds(below, WestStart));
    CHECK(low.Finds(WestStart, below));
}

// Whether every link leads to an area of the graph.
bool TargetsExist(const NavGraph &graph) {
    const int areas = static_cast<int>(graph.Areas().size());
    return std::all_of(graph.Areas().begin(), graph.Areas().end(), [areas](const NavNode &area) {
        return std::all_of(area.links.begin(), area.links.end(),
            [areas](const NavLink &link) { return link.target >= 0 && link.target < areas; });
    });
}

// Ground only a breakable leads to is kept when a player comes back from it,
// and flagged.
void TestConditionalGround() {
    const Vec3 behind(400.0f, 0.0f, 0.0f);
    BreakableWorld room(WallMap({ 0.0f }, { Grate(0.0f) }));
    const int area = room.graph.AreaAt(behind);
    CHECK(area >= 0);
    for (const NavNode &node : room.graph.Areas()) {
        const bool conditional = (node.flags & NavConditional) != 0;
        CHECK(conditional == (node.center.x > WallNear - HullHalfWidth));
    }

    // From a place in the void beside it nobody is taken into the room.
    constexpr float Reach = 100.0f;
    CHECK(room.graph.NearestArea(behind + Vec3(0.0f, 0.0f, RoomHeight), Reach) < 0);
    CHECK(room.graph.NearestArea(behind, Reach) == area);
    const int beside = room.graph.NearestArea(Vec3(208.0f, 100.0f, 0.0f), Reach);
    CHECK(beside >= 0
        && (room.graph.Areas()[static_cast<std::size_t>(std::max(beside, 0))].flags & NavConditional) == 0);

    // A crate that fills a pit deeper than a player jumps, or not.
    struct Case {
        float depth;
        bool kept;
    };
    constexpr float Top = 100.0f;
    constexpr float StairTop = 50.0f;
    for (const Case &test : { Case { Top, false }, Case { StairTop, true } }) {
        std::vector<TestBox> boxes = {
            { 100.0f, -200.0f, 180.0f, 200.0f, StairTop },
            { 180.0f, -200.0f, 260.0f, 200.0f, Top },
            { 340.0f, -200.0f, 420.0f, 200.0f, Top },
            { 260.0f, -200.0f, 340.0f, -40.0f, Top },
            { 260.0f, 40.0f, 340.0f, 200.0f, Top },
        };
        if (test.depth < Top) {
            boxes.push_back({ 260.0f, -40.0f, 340.0f, 40.0f, Top - test.depth });
        }

        const Vec3 bottom(300.0f, 0.0f, Top - test.depth);
        BreakableWorld pit(
            BoxesMap(boxes, { BreakableBox(Vec3(260.0f, -40.0f, bottom.z), Vec3(340.0f, 40.0f, Top)) }));
        const int lid = pit.graph.AreaAt(Vec3(300.0f, 0.0f, Top), &pit.brushes);
        CHECK(lid >= 0 && pit.graph.Areas()[static_cast<std::size_t>(std::max(lid, 0))].support == 1);
        pit.brushes.Set(1, GoneState());
        const int ground = pit.graph.AreaAt(bottom, &pit.brushes);
        CHECK((ground >= 0) == test.kept);
        CHECK(ground < 0
            || (pit.graph.Areas()[static_cast<std::size_t>(ground)].flags & NavConditional) != 0);
        // Links to dropped ground go with it.
        CHECK(TargetsExist(pit.graph));
        CHECK(!pit.Finds(WestStart, bottom - Vec3(0.0f, 0.0f, Top)));
    }
}

// A graph's samples and their links as text, without what breakables add.
std::vector<std::string> PlainLinks(const NavGraph &graph) {
    std::vector<std::string> lines;
    for (const NavNode &area : graph.Areas()) {
        if ((area.flags & NavConditional) != 0 || area.needs[0] != 0) {
            continue;
        }

        for (const NavLink &link : area.links) {
            if (link.breaks[0] == 0) {
                char line[160];
                std::snprintf(line, sizeof(line), "%.3f %.3f %.3f %.3f %.3f %.3f %s", static_cast<double>(link.from.x),
                    static_cast<double>(link.from.y), static_cast<double>(link.from.z), static_cast<double>(link.to.x),
                    static_cast<double>(link.to.y), static_cast<double>(link.to.z), MoveName(link.move));
                lines.push_back(line);
            }
        }
    }

    std::sort(lines.begin(), lines.end());
    return lines;
}

// What breakables add leaves alone what is there with all of them whole: the
// same map with walls in their place has the same links, one by one.
void TestLinksBesideBreakables() {
    // A crate beside a ladder, a pane beside a gap, and a grate.
    const std::vector<TestBox> boxes = {
        { 100.0f, -200.0f, 180.0f, -80.0f, 50.0f },
        { 180.0f, -200.0f, 260.0f, -80.0f, 100.0f },
        { 340.0f, -200.0f, 420.0f, -80.0f, 100.0f },
        { 300.0f, 200.0f, 512.0f, 400.0f, 128.0f },
        { WallNear, 0.0f, WallFar, 60.0f, RoomHeight },
        { WallNear, 124.0f, WallFar, 180.0f, RoomHeight },
    };
    const TestBrush ladder { { 292.0f, 280.0f, 0.0f }, { 300.0f, 320.0f, 128.0f }, "func_ladder", "" };
    std::vector<TestBrush> brushes = {
        ladder,
        BreakableBox(Vec3(240.0f, 330.0f, 0.0f), Vec3(290.0f, 380.0f, 40.0f)),
        BreakableBox(Vec3(260.0f, -76.0f, 0.0f), Vec3(340.0f, -72.0f, 160.0f)),
        BreakableBox(Vec3(204.0f, 60.0f, 0.0f), Vec3(212.0f, 124.0f, RoomHeight)),
    };
    NavBuildParams params;
    params.maxAreaCells = 1;
    const BreakableWorld world(BoxesMap(boxes, brushes), params);
    for (TestBrush &brush : brushes) {
        brush.className = brush.className == "func_breakable" ? "func_wall" : brush.className;
    }

    const BreakableWorld walls(BoxesMap(boxes, brushes), params);
    CHECK(world.map.Breakables().size() == 3 && walls.map.Breakables().empty());
    const std::vector<std::string> links = PlainLinks(world.graph);
    CHECK(links == PlainLinks(walls.graph));
    for (const char *move : { "gap", "ladder", "jump", "drop" }) {
        CHECK(std::any_of(links.begin(), links.end(),
            [move](const std::string &line) { return line.find(move) != std::string::npos; }));
    }

    std::size_t added = 0;
    for (const NavNode &area : world.graph.Areas()) {
        added += static_cast<std::size_t>(std::count_if(area.links.begin(), area.links.end(),
            [](const NavLink &link) { return link.breaks[0] != 0; }));
    }

    CHECK(added > 0);
}

// The version tells what changes ways, and only that.
void TestBrushVersions() {
    NavBrushes brushes;
    brushes.Track({ 2, 5 });
    CHECK(brushes.Find(2) == nullptr && !brushes.Gone(2) && !brushes.AnyGone());
    std::uint32_t version = brushes.Version();
    const auto changed = [&]() {
        const bool other = brushes.Version() != version;
        version = brushes.Version();
        return other;
    };
    brushes.Set(5, WholeState());
    CHECK(changed());
    NavBrushState state = WholeState(1.0f);
    state.origin = Vec3(1.0f, 2.0f, 3.0f);
    state.velocity = Vec3(0.0f, 0.0f, 9.0f);
    brushes.Set(5, state);
    CHECK(!changed());
    CHECK(brushes.Find(5) != nullptr && brushes.Find(5)->health == 1.0f && brushes.Find(5)->origin.z == 3.0f);
    brushes.Set(5, GoneState());
    CHECK(changed());
    CHECK(brushes.Gone(5) && !brushes.Gone(2) && brushes.AnyGone());
    brushes.Set(5, WholeState());
    CHECK(changed());
    CHECK(!brushes.AnyGone());
    brushes.Set(3, GoneState());
    CHECK(!changed());
    CHECK(brushes.Find(3) == nullptr && !brushes.AnyGone());

    // A map without breakables plans the same whatever is told.
    BreakableWorld plain(RoomMap());
    const Vec3 east(250.0f, 0.0f, 0.0f);
    CHECK(plain.Finds(WestStart, east));
    const std::vector<NavStep> path = plain.path;
    plain.brushes.Set(1, GoneState());
    CHECK(plain.Finds(WestStart, east));
    CHECK(SameKeys(path, plain.path));
}

// A player at a grate in the south of the wall, on its way through it; the
// wall's other opening is far off. It turns to where the route has it look and
// attacks when told to.
constexpr float GateY = -300.0f;
constexpr float OpenY = 480.0f;
constexpr Vec3 GateStart(-100.0f, GateY, 0.0f);
constexpr Vec3 GateGoal(400.0f, GateY, 0.0f);

class Breaker : public Walker {
public:
    explicit Breaker(const std::vector<std::uint8_t> &file = WallMap({ GateY, OpenY }, { Grate(GateY) }),
        const Vec3 &feet = GateStart, const Vec3 &goal = GateGoal, const NavBuildParams &build = NavBuildParams())
        : Walker(file, feet, false, build) {
        world.brushes = graph.WholeBrushes();
        for (const int model : world.brushes.Tracked()) {
            if (world.brushes.Find(model)->breakable) {
                m_models.push_back(model);
            }
        }

        flags = BB_MOVEMENT_BREAKS;
        view.yaw = 90.0f;
        route.SetGoal(goal);
    }

    void Frame() {
        Update();
        breakSeconds += output.breaking ? params.frameSeconds : 0.0f;
        Attack();
        Turn();
        Move();
    }

    // Until the player stands at goal or seconds have passed; whether it does.
    bool Reach(const Vec3 &goal, float seconds) {
        const float end = time + seconds;
        while (time < end && !At(goal)) {
            Frame();
        }

        return At(goal);
    }

    // Until the route has the player break something.
    bool Begin() {
        constexpr float MostSeconds = 10.0f;
        const float end = time + MostSeconds;
        while (time < end && !output.breaking) {
            Frame();
        }

        return output.breaking;
    }

    bool LeadsThroughBreakable() const {
        const std::vector<NavWaypoint> &points = route.Points();
        return std::any_of(
            points.begin(), points.end(), [](const NavWaypoint &point) { return point.breaks[0] != 0; });
    }

    // How much an attack takes of the brush.
    float shotDamage = 34.0f;
    float slashDamage = 15.0f;
    // What the player did.
    int attacks = 0;
    int astray = 0;
    float breakSeconds = 0.0f;

private:
    // The model an attack along the view hits within range, or 0.
    int Aimed(float range) const {
        const float tilt = input.pitch / DegreesPerRadian;
        const float turn = input.yaw / DegreesPerRadian;
        const Vec3 along(std::cos(tilt) * std::cos(turn), std::cos(tilt) * std::sin(turn), -std::sin(tilt));
        const Vec3 end = input.eye + along * range;
        int aimed = 0;
        float nearest = map.Trace(input.eye, end, Hull::Point, TraceMask::Broken).fraction;
        for (const int model : m_models) {
            const ExtraBrush whole { model, Vec3() };
            const float fraction = map.Trace(input.eye, end, Hull::Point, TraceMask::Broken, &whole).fraction;
            if (!world.brushes.Gone(model) && fraction < nearest) {
                aimed = model;
                nearest = fraction;
            }
        }

        return aimed;
    }

    // Fires once each time the button goes down, or slashes while it is held.
    void Attack() {
        constexpr float ShotRange = 1000.0f;
        constexpr float SlashRange = 48.0f;
        constexpr float SlashSeconds = 0.4f;
        const bool pressed = output.attack && !m_attacked;
        m_attacked = output.attack;
        if (!output.attack) {
            return;
        }

        const int aimed = Aimed(knife ? SlashRange : ShotRange);
        astray += aimed == 0 ? 1 : 0;
        attacks += pressed ? 1 : 0;
        const bool strikes = knife ? time - m_slashedAt >= SlashSeconds : pressed;
        if (aimed == 0 || !strikes) {
            return;
        }

        m_slashedAt = time;
        NavBrushState brush = *world.brushes.Find(aimed);
        brush.health -= knife ? slashDamage : shotDamage;
        world.brushes.Set(aimed, brush.health > 0.0f ? brush : GoneState());
        const bool allGone = std::all_of(
            m_models.begin(), m_models.end(), [this](int model) { return world.brushes.Gone(model); });
        mask = allGone ? TraceMask::Broken : TraceMask::Movement;
    }

    std::vector<int> m_models;
    bool m_attacked = false;
    float m_slashedAt = 0.0f;
};

// Whether exactly one event came, of breaking something.
bool OneBreak(const std::vector<bb_route_event> &events, bb_route_event_kind kind, bb_route_cause cause) {
    return events.size() == 1 && events[0].move == BreakMove && events[0].kind == kind && events[0].cause == cause;
}

constexpr float TripSeconds = 20.0f;
constexpr float GrateLimit = 3.0f + 2.0f * GrateHealth / 37.5f;

// A player shoots or cuts a grate in its way open and goes on through it.
void TestBreaking() {
    for (const bool knife : { false, true }) {
        Breaker player;
        player.knife = knife;
        CHECK(player.Reach(GateGoal, TripSeconds));
        CHECK(OneBreak(player.events, BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME));
        CHECK(player.attacks > 0 && player.astray == 0);
        // It takes a gun's one shot or a knife's second slash.
        CHECK(player.events.empty() || player.events[0].seconds < 2.0f);
        CHECK(player.events.empty()
            || (player.events[0].from.x < WallNear && player.events[0].to.x > player.events[0].from.x));
    }

    // Both of two, the nearer first, whatever their numbers.
    const TestBrush nearer = Grate(GateY, 202.0f, 206.0f);
    const TestBrush farther = Grate(GateY, 210.0f, 214.0f);
    for (const bool ascending : { false, true }) {
        Breaker both(WallMap({ GateY },
            ascending ? std::vector<TestBrush> { nearer, farther } : std::vector<TestBrush> { farther, nearer }));
        const int first = ascending ? 1 : 2;
        CHECK(both.Begin());
        CHECK(both.output.look.x < 208.0f);
        while (both.events.empty() && both.breakSeconds < GrateLimit) {
            both.Frame();
        }

        CHECK(both.world.brushes.Gone(first) && !both.world.brushes.Gone(3 - first));
        CHECK(both.Reach(GateGoal, TripSeconds));
        CHECK(both.events.size() == 2 && both.astray == 0);
    }

    // Another way opens while it is on its way: somebody else broke it.
    Breaker other;
    CHECK(other.Begin());
    other.world.brushes.Set(1, GoneState());
    other.mask = TraceMask::Broken;
    CHECK(other.Reach(GateGoal, TripSeconds));
    CHECK(OneBreak(other.events, BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME));

    // Without the wish to break it, or the map to look at, it goes around.
    Breaker polite;
    polite.flags = 0;
    CHECK(polite.Reach(GateGoal, TripSeconds));
    CHECK(polite.attacks == 0 && polite.events.empty());
}

// A grate that does not break is given up in time, however often the plan is
// made anew, and the player goes around.
void TestBreakingGivenUp() {
    // The way round is a little longer than it is planned: two corners at a slow start.
    constexpr float Slack = 0.5f;
    Breaker player;
    player.shotDamage = 0.0f;
    CHECK(player.Reach(GateGoal, TripSeconds));
    CHECK(OneBreak(player.events, BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME));
    CHECK(player.events.empty() || std::fabs(player.events[0].seconds - GrateLimit) < Slack);

    Breaker restless;
    restless.shotDamage = 0.0f;
    CHECK(restless.Begin());
    constexpr int ClearEvery = 50;
    constexpr int MostFrames = 1000;
    for (int frame = 1; frame <= MostFrames && restless.events.empty(); frame++) {
        if (frame % ClearEvery == 0) {
            restless.route.Clear();
            restless.Update();
            restless.time += restless.params.frameSeconds;
            restless.route.SetGoal(GateGoal);
        }

        restless.Frame();
    }

    CHECK(OneBreak(restless.events, BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME));
    CHECK(restless.breakSeconds < GrateLimit + 2.0f * Slack);
    restless.route.Clear();
    restless.Update();
    restless.time += restless.params.frameSeconds;
    restless.route.SetGoal(GateGoal);
    restless.Frame();
    CHECK(restless.output.hasPath && !restless.LeadsThroughBreakable());

    // One that cannot be broken any more is given up at once.
    Breaker hardened;
    CHECK(hardened.Begin());
    NavBrushState solid;
    solid.health = GrateHealth;
    hardened.world.brushes.Set(1, solid);
    hardened.Frame();
    CHECK(OneBreak(hardened.events, BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME));
    CHECK(hardened.Reach(GateGoal, TripSeconds));
}

// What keeps a player from breaking something: a fight, a teammate in its
// line of fire, and losing the wish or the means.
void TestBreakingInterrupted() {
    constexpr float BusySeconds = 10.0f;
    Breaker fighter;
    CHECK(fighter.Begin());
    const int before = fighter.attacks;
    fighter.flags |= BB_MOVEMENT_BUSY;
    for (float waited = 0.0f; waited < BusySeconds; waited += fighter.params.frameSeconds) {
        fighter.Frame();
        CHECK(fighter.output.hasPath && !fighter.output.steering && !fighter.output.breaking
            && !fighter.output.looks);
    }

    CHECK(fighter.attacks == before && fighter.events.empty());
    fighter.flags = BB_MOVEMENT_BREAKS;
    CHECK(fighter.Reach(GateGoal, TripSeconds));
    CHECK(OneBreak(fighter.events, BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME));

    struct Case {
        float seconds;
        bool breaks;
    };
    for (const Case &test : { Case { 4.0f, true }, Case { 6.0f, false } }) {
        Breaker patient;
        const float damage = patient.shotDamage;
        patient.shotDamage = 0.0f;
        CHECK(patient.Begin());
        patient.flags |= BB_MOVEMENT_NO_SHOT;
        for (float waited = 0.0f; waited < test.seconds; waited += patient.params.frameSeconds) {
            patient.Frame();
        }

        patient.flags = BB_MOVEMENT_BREAKS;
        patient.shotDamage = damage;
        CHECK(patient.Reach(GateGoal, TripSeconds));
        CHECK(patient.world.brushes.Gone(1) == test.breaks);
        CHECK(test.breaks ? OneBreak(patient.events, BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME)
                          : OneBreak(patient.events, BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED));
    }

    Breaker disarmed;
    disarmed.shotDamage = 0.0f;
    CHECK(disarmed.Begin());
    disarmed.flags = 0;
    disarmed.Frame();
    disarmed.flags = BB_MOVEMENT_BREAKS;
    disarmed.Frame();
    CHECK(disarmed.output.hasPath && !disarmed.LeadsThroughBreakable());
    CHECK(disarmed.Reach(GateGoal, TripSeconds));
    CHECK(disarmed.events.empty() && !disarmed.world.brushes.Gone(1));

    // An empty clip: a knife reaches this grate.
    Breaker empty;
    empty.knife = true;
    CHECK(empty.Begin());
    CHECK(empty.output.knifeReaches);
    CHECK(Length2D(empty.Feet() - Vec3(WallNear, GateY, 0.0f)) < 80.0f);
}

// A grate at the mouth of a vent 40 above the floor, that a player gets into by a
// crouch jump. Ducking in front of it, as the vent asks, hides it.
constexpr float VentBottom = 40.0f;
constexpr Vec3 VentStart(60.0f, -200.0f, 0.0f);
constexpr Vec3 VentGoal(300.0f, 0.0f, VentBottom);

std::vector<std::uint8_t> RaisedVentMap() {
    constexpr float GrateNear = 160.0f;
    constexpr float GrateFar = 168.0f;
    return TunnelMap(VentBottom, TunnelWest,
        { BreakableBox(Vec3(GrateNear, -TunnelSide, VentBottom),
            Vec3(GrateFar, TunnelSide, VentBottom + TunnelHeadroom)) });
}

void TestBreakingRaisedGrate() {
    // Long enough to stand right in front of it when the fight is over.
    constexpr float BusySeconds = 6.0f;
    for (const bool knife : { false, true }) {
        for (const float busy : { 0.0f, BusySeconds }) {
            Breaker player(RaisedVentMap(), VentStart, VentGoal);
            player.knife = knife;
            player.flags |= BB_MOVEMENT_BUSY;
            for (float waited = 0.0f; waited < busy; waited += player.params.frameSeconds) {
                player.Frame();
            }

            CHECK(player.events.empty());
            player.flags = BB_MOVEMENT_BREAKS;
            CHECK(player.Reach(VentGoal, TripSeconds));
            CHECK(player.events.size() == 2 && player.astray == 0);
            CHECK(!player.events.empty() && player.events[0].move == BreakMove
                && player.events[0].kind == BB_ROUTE_EVENT_LANDED);
        }
    }

    // A ducked player right in front of it stands up to see it.
    Breaker low(RaisedVentMap(), Vec3(TunnelWest - 17.0f, 0.0f, 0.0f), VentGoal);
    low.Place(low.Feet(), true);
    CHECK(low.state.ducked);
    CHECK(low.Reach(VentGoal, TripSeconds));
    CHECK(low.events.size() == 2 && low.astray == 0);
}

// A player that has come to a grate and gets no view of it gives it up in time.
// A fight does not count.
void TestBreakingWithoutView() {
    constexpr float HiddenLimit = 3.0f;
    constexpr float BusySeconds = 10.0f;
    // The way round is a little longer than it is planned: two corners at a slow start.
    constexpr float Slack = 0.5f;
    for (const bool knife : { false, true }) {
        Breaker player;
        player.knife = knife;
        player.blind = true;
        player.flags |= BB_MOVEMENT_BUSY;
        for (float waited = 0.0f; waited < BusySeconds; waited += player.params.frameSeconds) {
            player.Frame();
        }

        CHECK(player.events.empty() && player.LeadsThroughBreakable());
        player.flags = BB_MOVEMENT_BREAKS;
        const float since = player.time;
        while (player.events.empty() && player.time - since < TripSeconds) {
            player.Frame();
        }

        CHECK(OneBreak(player.events, BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME));
        CHECK(std::fabs(player.time - since - HiddenLimit) < Slack);
        CHECK(player.events.empty() || std::fabs(player.events[0].seconds - HiddenLimit) < Slack);
        CHECK(player.Reach(GateGoal, TripSeconds));
        CHECK(player.attacks == 0 && player.events.size() == 1);
    }

    // Seeing it again in time, it breaks it.
    Breaker late;
    late.blind = true;
    late.knife = true;
    for (float waited = 0.0f; waited < HiddenLimit; waited += late.params.frameSeconds) {
        late.Frame();
    }

    CHECK(late.events.empty());
    late.blind = false;
    CHECK(late.Reach(GateGoal, TripSeconds));
    CHECK(OneBreak(late.events, BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME));
}

// Two posts with a gap a shot passes and a player does not: the middle of their
// box is empty, so the player has to look at one of them.
void TestBreakingAroundGap() {
    constexpr float Gap = 16.0f;
    constexpr float PostHealth = 40.0f;
    for (const bool knife : { false, true }) {
        TestBrush posts = Grate(GateY, 204.0f, 212.0f, PostHealth);
        posts.gap = Gap;
        Breaker player(WallMap({ GateY, OpenY }, { posts }));
        player.knife = knife;
        CHECK(player.Reach(GateGoal, TripSeconds));
        CHECK(OneBreak(player.events, BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME));
        CHECK(player.attacks > 0 && player.astray == 0);
    }
}

// A player that leans on a breakable its way does not lead through goes the
// way it would beside a wall, and attacks nothing.
void TestLeaningOnBreakable() {
    const Vec3 goal(-400.0f, 300.0f, 0.0f);
    struct Case {
        TestBrush brush;
        Vec3 feet;
        std::vector<float> openings;
    };
    const Vec3 crateLow(100.0f, -48.0f, 0.0f);
    const Vec3 paneLow(100.0f, -48.0f, 40.0f);
    const auto cases = [&](float health, const std::string &keys) {
        return std::vector<Case> {
            { Grate(GateY, 204.0f, 212.0f, health, keys), Vec3(187.0f, GateY, 0.0f), { GateY } },
            { BreakableBox(crateLow, Vec3(164.0f, 48.0f, 60.0f), health, keys), Vec3(181.0f, 0.0f, 0.0f), {} },
            { BreakableBox(paneLow, Vec3(108.0f, 48.0f, 120.0f), health, keys), Vec3(125.0f, 0.0f, 0.0f), {} },
        };
    };
    struct Kind {
        float health;
        std::string keys;
        std::uint32_t flags;
    };
    const Kind kinds[] = {
        { GrateHealth, "", BB_MOVEMENT_BREAKS },
        { GrateHealth, "", 0 },
        { GrateHealth, "", BB_MOVEMENT_BREAKS | BB_MOVEMENT_BUSY },
        { GrateHealth, Key("explodemagnitude", "50"), BB_MOVEMENT_BREAKS },
        { MaxBreakHealth + 1.0f, "", BB_MOVEMENT_BREAKS },
    };
    for (const Kind &kind : kinds) {
        for (const Case &test : cases(kind.health, kind.keys)) {
            const auto file = [&test](const TestBrush &brush) {
                return test.openings.empty() ? BoxesMap({}, { brush }) : WallMap(test.openings, { brush });
            };
            TestBrush wall = test.brush;
            wall.className = "func_wall";
            Breaker player(file(test.brush), test.feet, goal);
            Breaker plain(file(wall), test.feet, goal);
            player.flags = kind.flags;
            player.Frame();
            plain.Frame();
            const std::vector<NavWaypoint> &points = player.route.Points();
            CHECK(!points.empty());
            CHECK(std::equal(points.begin(), points.end(), plain.route.Points().begin(), plain.route.Points().end(),
                [](const NavWaypoint &left, const NavWaypoint &right) {
                    return Length(left.point - right.point) < 1.0f && left.move == right.move;
                }));
            CHECK(player.Reach(goal, TripSeconds));
            CHECK(player.attacks == 0 && player.breakSeconds == 0.0f);
        }
    }
}

// Reports of blocked ways: whose count, for how long, and what is remembered.
void TestBlocks() {
    constexpr int First = 1;
    constexpr int Second = 2;
    constexpr float JustAfter = 0.1f;
    constexpr float Tolerance = 0.01f;
    constexpr NavKey Way = { 5, 1 };
    float time = 100.0f;
    NavBlocks blocks;
    // Nobody confirms himself.
    constexpr int OwnReports = 10;
    for (int report = 0; report < OwnReports; report++) {
        CHECK(blocks.Report(Way, First, time) == nullptr);
        CHECK(blocks.Find(Way, time) == nullptr);
        time += 1.0f;
    }

    CHECK(blocks.All().size() == 1 && blocks.All()[0].strikes == 0);
    std::vector<NavDelay> delays;
    blocks.Delays(time, delays);
    CHECK(delays.empty());

    // Somebody else does, and from then on anybody makes it longer, but not
    // while it is closed.
    int strikes = 0;
    int entity = Second;
    for (const float seconds : { 20.0f, 40.0f, 80.0f, 160.0f, 160.0f }) {
        const NavBlock *block = blocks.Report(Way, entity, time);
        strikes++;
        CHECK(block != nullptr);
        if (block == nullptr) {
            return;
        }

        CHECK(block->key == Way && block->strikes == strikes && block->entity == entity);
        CHECK(std::fabs(block->opensAt - time - seconds) < Tolerance);
        const float half = time + seconds * 0.5f;
        CHECK(blocks.Report(Way, First, half) == nullptr && blocks.Report(Way, Second, half) == nullptr);
        CHECK(blocks.Find(Way, half) != nullptr && blocks.Find(Way, half)->strikes == strikes);
        delays.clear();
        blocks.Delays(half, delays);
        CHECK(delays.size() == 1 && delays[0].key == Way);
        CHECK(!delays.empty() && std::fabs(delays[0].seconds - seconds * 0.5f) < Tolerance);
        time += seconds + JustAfter;
        CHECK(blocks.Find(Way, time) == nullptr);
        entity = First;
    }

    // It is remembered for as long as it lasted, a first report for 160 s.
    constexpr float FirstSeconds = 20.0f;
    constexpr float FirstMemory = 160.0f;
    for (const bool late : { false, true }) {
        NavBlocks memory;
        const float margin = late ? JustAfter : -JustAfter;
        CHECK(memory.Report(Way, First, time) == nullptr);
        CHECK((memory.Report(Way, Second, time + FirstMemory + margin) != nullptr) == !late);
        memory.Clear();
        CHECK(memory.All().empty());
        memory.Report(Way, First, time);
        CHECK(memory.Report(Way, Second, time) != nullptr);
        const NavBlock *again = memory.Report(Way, First, time + 2.0f * FirstSeconds + margin);
        CHECK(late ? again == nullptr : again != nullptr && again->strikes == 2);
    }

    // Somebody who gets through opens it for all, and clears a first report.
    blocks.Clear();
    blocks.Report(Way, First, time);
    blocks.Pass(Way);
    CHECK(blocks.All().empty());
    CHECK(blocks.Report(Way, Second, time) == nullptr);
    CHECK(blocks.Report(Way, First, time) != nullptr);
    blocks.Pass({ Way.area, Way.link + 1 });
    CHECK(blocks.Find(Way, time) != nullptr);
    blocks.Pass(Way);
    CHECK(blocks.Find(Way, time) == nullptr && blocks.All().empty());

    // What a clock that went back has not seen yet does not count.
    blocks.Report(Way, First, time);
    blocks.Report(Way, Second, time);
    CHECK(blocks.Find(Way, time - 1.0f) == nullptr);
    delays.clear();
    blocks.Delays(time - 1.0f, delays);
    CHECK(delays.empty());
    CHECK(blocks.Report(Way, First, time - 1.0f) == nullptr);
    CHECK(blocks.All().size() == 1 && blocks.All()[0].strikes == 0);

    // No key, no block.
    blocks.Clear();
    CHECK(blocks.Report(NavKey(), First, time) == nullptr && blocks.All().empty());

    // A full table drops what opens first, of equals the lowest key, and stays
    // in order, brushes first.
    constexpr int Most = 128;
    constexpr int Early = 40;
    const auto close = [&](const NavKey &key, float at) {
        blocks.Report(key, First, at);
        CHECK(blocks.Report(key, Second, at) != nullptr);
    };
    close({ Early + 1, 0 }, time);
    close({ Early, 0 }, time);
    for (int index = Most - 1; index > 0; index--) {
        if (index != Early && index != Early + 1) {
            close({ index, 0 }, time + 1.0f);
        }
    }

    close({ BrushArea, 3 }, time + 1.0f);

    CHECK(blocks.All().size() == static_cast<std::size_t>(Most));
    CHECK(blocks.Report({ Most, 0 }, First, time + 2.0f) == nullptr);
    CHECK(blocks.All().size() == static_cast<std::size_t>(Most));
    CHECK(blocks.Find({ Early, 0 }, time + 2.0f) == nullptr);
    CHECK(blocks.Find({ Early + 1, 0 }, time + 2.0f) != nullptr);
    delays.clear();
    blocks.Delays(time + 2.0f, delays);
    CHECK(delays.size() == static_cast<std::size_t>(Most - 1));
    CHECK(!delays.empty() && delays[0].key == (NavKey { BrushArea, 3 }));
    CHECK(std::is_sorted(delays.begin(), delays.end(),
        [](const NavDelay &left, const NavDelay &right) { return left.key < right.key; }));
}

// Straight across the room, and what stands there in the tests.
constexpr Vec3 PushStart(-400.0f, -300.0f, 0.0f);
constexpr Vec3 PushGoal(400.0f, -300.0f, 0.0f);
constexpr TestBox MiddleWall = { WallNear, -500.0f, WallFar, -100.0f, RoomHeight };
constexpr TestBox LongWall = { WallNear, -RoomHalfWidth, WallFar, 400.0f, RoomHeight };
constexpr TestBox WholeWall = { WallNear, -RoomHalfWidth, WallFar, RoomHalfWidth, RoomHeight };
constexpr float PushClock = 100.0f;
// Behind these walls and the border of the graph's areas that they are blamed
// on.
constexpr Vec3 BehindBorder(300.0f, -300.0f, 0.0f);

// A player led across a room by a graph that knows only some of the boxes in
// it, none by default. It pushes along its way and tells its route what that
// came to.
class Pusher : public Walker {
public:
    Pusher(const std::vector<TestBox> &boxes, NavLive &common, int number, const Vec3 &feet = PushStart,
        const Vec3 &goal = PushGoal, const std::vector<TestBox> &known = {})
        : Walker(BoxesMap(known), feet) {
        const std::vector<std::uint8_t> file = BoxesMap(boxes);
        std::string error;
        CHECK(m_room.Load(file.data(), file.size(), error));
        entity = number;
        live = &common;
        flags = BB_MOVEMENT_SHARES_BLOCKS;
        route.SetGoal(goal);
    }

    void Frame() {
        Update();
        MoveInput keys;
        if (output.hasPath) {
            keys.yaw = output.pathYaw;
            keys.forward = params.maxSpeed;
        }

        Push(keys.yaw, keys.forward);
        PlayerMover(m_room, params).Step(state, keys);
        time += params.frameSeconds;
    }

    // As Frame, for a player that stays where it is and moves at speed along
    // its keys, which it turns away from the way.
    void Hold(float seconds, float turn, float keys, float speed = 0.0f) {
        for (const float end = time + seconds; time < end; time += params.frameSeconds) {
            const float yawWay = output.pathYaw + turn;
            state.velocity =
                Vec3(std::cos(yawWay / DegreesPerRadian), std::sin(yawWay / DegreesPerRadian), 0.0f) * speed;
            Update();
            Push(output.pathYaw + turn, keys);
        }
    }

    // Brings the player to feet through whatever stands between, in steps too
    // short for its route to start afresh. It presses nothing.
    void Bring(const Vec3 &feet) {
        constexpr float StepLength = 32.0f;
        const Vec3 start = Feet();
        const int steps = static_cast<int>(std::ceil(Length2D(feet - start) / StepLength));
        for (int step = 1; step <= steps; step++) {
            Place(start + (feet - start) * (static_cast<float>(step) / static_cast<float>(steps)));
            Hold(params.frameSeconds, 0.0f, 0.0f);
        }
    }

    bool Push(float yawKeys, float speed) {
        constexpr float ProbeDistance = 16.0f;
        const Vec3 toward(std::cos(yawKeys / DegreesPerRadian), std::sin(yawKeys / DegreesPerRadian), 0.0f);
        const Vec3 end = state.origin + toward * ProbeDistance;
        const bool hit =
            obstacleAnywhere || m_room.Trace(state.origin, end, Hull::Standing, TraceMask::Movement).fraction < 1.0f;
        RoutePush push;
        push.yaw = yawKeys;
        push.speed = speed;
        push.moving = hit && obstacle == BB_OBSTACLE_MOVING;
        push.person = !push.moving && (!hit || obstacle != BB_OBSTACLE_MAP);
        NavBlock found;
        if (!route.Push(graph, input, push, *live, found)) {
            return false;
        }

        block = found;
        stops++;
        shared += block.strikes > 0 ? 1 : 0;
        stoppedAt = time;
        return true;
    }

    // What stands where something does, and whether something does everywhere.
    int obstacle = BB_OBSTACLE_MAP;
    bool obstacleAnywhere = false;
    // How often the route said that the player is stuck, how often that began or
    // prolonged a block for all, and when and where it last was.
    int stops = 0;
    int shared = 0;
    float stoppedAt = 0.0f;
    NavBlock block;

private:
    Bsp m_room;
};

// One of several players on their way at the same time.
struct Trip {
    // When it sets out, and how long it took; negative: it did not arrive.
    float start = 0.0f;
    float seconds = -1.0f;
    int stops = 0;
    int shared = 0;
};

// Sends players across a room with these boxes, on one clock.
std::vector<Trip> SendAcross(const std::vector<TestBox> &boxes, const std::vector<float> &starts, NavLive &live,
    int obstacle = BB_OBSTACLE_MAP) {
    constexpr float MostSeconds = 60.0f;
    std::vector<Trip> trips;
    std::vector<std::unique_ptr<Pusher>> players;
    for (const float start : starts) {
        trips.push_back({ start });
        players.push_back(std::make_unique<Pusher>(boxes, live, static_cast<int>(players.size()) + 1));
        players.back()->obstacle = obstacle;
    }

    const int frames = static_cast<int>(MostSeconds / MovementParams().frameSeconds);
    for (int frame = 0; frame < frames; frame++) {
        const float now = static_cast<float>(frame) * MovementParams().frameSeconds;
        for (std::size_t index = 0; index < players.size(); index++) {
            Pusher &player = *players[index];
            Trip &trip = trips[index];
            if (now < trip.start || trip.seconds >= 0.0f) {
                continue;
            }

            player.time = PushClock + now;
            player.Frame();
            trip.seconds = player.At(PushGoal) ? now - trip.start : -1.0f;
            trip.stops = player.stops;
            trip.shared = player.shared;
        }
    }

    return trips;
}

bool Arrived(const Trip &trip, float seconds) {
    return trip.seconds >= 0.0f && trip.seconds <= seconds;
}

int ClosedOnce(const NavLive &live) {
    return static_cast<int>(std::count_if(live.blocks.All().begin(), live.blocks.All().end(),
        [](const NavBlock &block) { return block.strikes > 0; }));
}

// Walls the graph does not know of: one bot finds the way around alone and
// closes nothing, a second one closes what it finds blocked too, and those after
// it go around at once.
void TestBlockedWays() {
    struct Case {
        TestBox wall;
        // When the second and the third set out: that one before what the second
        // closed opens again.
        float second;
        float third;
        float finds;
        float knows;
    };
    for (const Case &test :
        { Case { MiddleWall, 2.0f, 12.0f, 10.0f, 5.0f }, Case { LongWall, 2.0f, 17.0f, 25.0f, 8.0f } }) {
        NavLive alone;
        const std::vector<Trip> one = SendAcross({ test.wall }, { 0.0f }, alone);
        CHECK(Arrived(one[0], test.finds) && one[0].stops > 0 && one[0].shared == 0);
        CHECK(!alone.blocks.All().empty() && ClosedOnce(alone) == 0);

        NavLive live;
        const std::vector<Trip> trips = SendAcross({ test.wall }, { 0.0f, test.second, test.third }, live);
        CHECK(Arrived(trips[0], test.finds) && trips[0].shared == 0);
        CHECK(Arrived(trips[1], test.finds) && trips[1].shared > 0);
        CHECK(Arrived(trips[2], test.knows) && trips[2].stops == 0);
        CHECK(ClosedOnce(live) > 0);

        // Both ways over a border, and none that lies before the wall: a bot
        // whose way runs along a border there is not stopped by that.
        const Pusher map({}, live, 1);
        for (const NavBlock &block : live.blocks.All()) {
            const NavNode &area = map.graph.Areas()[static_cast<std::size_t>(block.key.area)];
            const NavLink &link = area.links[static_cast<std::size_t>(block.key.link)];
            CHECK(std::max(link.edgeA.x, link.edgeB.x) > WallNear);
            CHECK(std::any_of(live.blocks.All().begin(), live.blocks.All().end(), [&](const NavBlock &back) {
                const NavNode &there = map.graph.Areas()[static_cast<std::size_t>(back.key.area)];
                return back.key.area == link.target && back.strikes == block.strikes
                    && there.links[static_cast<std::size_t>(back.key.link)].target == block.key.area;
            }));
        }

        // The same calls give the same table.
        NavLive again;
        const std::vector<Trip> repeated = SendAcross({ test.wall }, { 0.0f, test.second, test.third }, again);
        CHECK(repeated[2].seconds == trips[2].seconds);
        CHECK(live.blocks.All().size() == again.blocks.All().size());
        CHECK(std::equal(live.blocks.All().begin(), live.blocks.All().end(), again.blocks.All().begin(),
            again.blocks.All().end(), [](const NavBlock &left, const NavBlock &right) {
                return left.key == right.key && left.strikes == right.strikes && left.entity == right.entity
                    && left.reportedAt == right.reportedAt && left.opensAt == right.opensAt;
            }));
    }

    // A crate it comes to at an angle and slides past.
    constexpr float Straight = 4.5f;
    NavLive live;
    const Vec3 corner(-400.0f, -400.0f, 0.0f);
    const Vec3 far(400.0f, 0.0f, 0.0f);
    Pusher player({ { WallNear, -330.0f, WallFar, -266.0f, RoomHeight } }, live, 1, corner, far);
    const float start = player.time;
    bool slowed = false;
    while (player.time < start + Straight && !player.At(far)) {
        player.Frame();
        constexpr float SlowSpeed = 150.0f;
        slowed = slowed || (player.Feet().x > 0.0f && Length2D(player.state.velocity) < SlowSpeed);
    }

    CHECK(player.At(far) && slowed);
    CHECK(player.stops == 0 && live.blocks.All().empty());
}

// The walks between two areas, both ways.
std::vector<NavKey> WalksBetween(const NavGraph &graph, int first, int second) {
    std::vector<NavKey> keys;
    for (const auto &[from, to] : { std::make_pair(first, second), std::make_pair(second, first) }) {
        const std::vector<NavLink> &links = graph.Areas()[static_cast<std::size_t>(from)].links;
        for (std::size_t index = 0; index < links.size(); index++) {
            const NavMove move = links[index].move;
            if (links[index].target == to && (move == NavMove::Walk || move == NavMove::Crouch)) {
                keys.push_back({ from, static_cast<int>(index) });
            }
        }
    }

    return keys;
}

// A bot that gets through opens the way it took for all, in both directions,
// and forgets how long it pushed there.
void TestWalksThroughBlock() {
    constexpr float Run = 250.0f;
    // Near enough to be there before the route is planned again.
    const Vec3 goal(200.0f, PushStart.y, 0.0f);
    NavLive live;
    Pusher runner({}, live, 1, PushStart, goal);
    runner.Frame();
    std::vector<NavStep> path;
    CHECK(runner.graph.FindPath(runner.input.feet, goal, NavAbility::From(runner.params), path));
    constexpr float FullSpeed = 240.0f;
    while (Length2D(runner.state.velocity) < FullSpeed && runner.time < PushClock + 1.0f) {
        runner.Frame();
    }

    // The way to its first border still lies before it.
    CHECK(!path.empty() && runner.graph.AreaAt(runner.Feet()) == path[0].key.area);
    std::size_t closed = 0;
    for (const NavStep &step : path) {
        CHECK(step.move == NavMove::Walk);
        for (const NavKey &key : WalksBetween(runner.graph, step.key.area, step.area)) {
            live.blocks.Report(key, 2, runner.time);
            CHECK(live.blocks.Report(key, 3, runner.time) != nullptr);
            closed++;
        }
    }

    CHECK(path.size() > 1 && closed >= 2 * path.size() && live.blocks.All().size() == closed);
    const NavKey aside { path.empty() ? 0 : path.back().area, 1000 };
    live.blocks.Report(aside, 2, runner.time);
    std::size_t before = closed + 1;
    int openings = 0;
    while (!runner.At(goal) && runner.time < PushClock + 3.0f) {
        runner.Frame();
        const std::size_t left = live.blocks.All().size();
        CHECK(left <= before);
        openings += left < before ? 1 : 0;
        before = left;
    }

    // One border after the other, and nothing it did not cross.
    CHECK(runner.At(goal) && runner.stops == 0);
    CHECK(openings > 1);
    CHECK(live.blocks.All().size() == 1 && live.blocks.All()[0].key == aside);

    // Nearly stuck, past the wall, and back: the second begins again.
    constexpr float Nearly = 0.9f;
    constexpr float Rest = 0.3f;
    const Vec3 beforeWall(WallNear - HullHalfWidth, PushStart.y, 0.0f);
    const Vec3 behindWall(WallFar + HullHalfWidth, PushStart.y, 0.0f);
    for (const bool passes : { false, true }) {
        NavLive world;
        Pusher player({ MiddleWall }, world, 1, beforeWall);
        player.Hold(Nearly, 0.0f, Run);
        player.Bring(passes ? BehindBorder : behindWall);
        player.Bring(beforeWall);
        player.Hold(Rest, 0.0f, Run);
        CHECK(player.stops == (passes ? 0 : 1));
        CHECK(world.blocks.All().empty() == passes);
        player.Hold(passes ? Nearly : 0.0f, 0.0f, Run);
        CHECK(player.stops == 1);
    }
}

// Where the wall leaves no way at all the bots keep one, try again, and find it
// blocked once each time it opens. That holds for a wall with many borders of
// the graph along it and for a gap in one that the graph knows, which has a
// single one.
void TestOnlyWayBlocked() {
    constexpr float MostSeconds = 60.0f;
    constexpr float GapLow = -316.0f;
    constexpr float GapHigh = -276.0f;
    const std::vector<TestBox> gap = {
        { WallNear, -RoomHalfWidth, WallFar, GapLow, RoomHeight },
        { WallNear, GapHigh, WallFar, RoomHalfWidth, RoomHeight },
    };
    std::vector<TestBox> shutGap = gap;
    shutGap.push_back({ WallNear, GapLow, WallFar, GapHigh, RoomHeight });
    struct Case {
        std::vector<TestBox> known;
        std::vector<TestBox> room;
        // Each of the borders the bots could cross counts once in the time it
        // is closed.
        int mostStops;
    };
    for (const Case &test : { Case { {}, { WholeWall }, 35 }, Case { gap, shutGap, 6 } }) {
        NavLive live;
        Pusher first(test.room, live, 1, PushStart, PushGoal, test.known);
        Pusher second(test.room, live, 2, PushStart, PushGoal, test.known);
        bool leads = true;
        int strikes = 0;
        const float start = first.time;
        while (first.time < start + MostSeconds) {
            for (Pusher *player : { &first, &second }) {
                player->Frame();
                leads = leads && player->output.hasPath;
            }

            for (const NavBlock &block : live.blocks.All()) {
                strikes = std::max(strikes, block.strikes);
            }
        }

        CHECK(leads);
        CHECK(strikes >= 1 && strikes <= 2);
        CHECK(first.stops > 0 && first.stops <= test.mostStops);
        CHECK(second.stops > 0 && second.stops <= test.mostStops);
    }
}

// A bot that found a border blocked does not come back over it from the other
// side either.
void TestBlockedBothWays() {
    constexpr float Run = 250.0f;
    constexpr float Second = 1.05f;
    const Vec3 beforeWall(WallNear - HullHalfWidth, PushStart.y, 0.0f);
    for (const bool stuck : { false, true }) {
        NavLive live;
        Pusher player({ MiddleWall }, live, 1, beforeWall);
        player.Hold(Second, 0.0f, stuck ? Run : 0.0f);
        CHECK(player.stops == (stuck ? 1 : 0));
        CHECK(ClosedOnce(live) == 0);
        player.Bring(BehindBorder);
        player.route.SetGoal(beforeWall);
        player.Update();
        CHECK(player.output.hasPath);
        CHECK((player.route.Points()[player.route.Next()].point.y == PushStart.y) == !stuck);
    }
}

// Pushes that are none against a wall on the way.
void TestNotStuck() {
    constexpr float LongSeconds = 5.0f;
    constexpr float Run = 250.0f;
    const Vec3 beforeWall(WallNear - HullHalfWidth, -300.0f, 0.0f);
    const auto stops = [&](float turn, float keys, float speed) {
        NavLive live;
        Pusher player({ MiddleWall }, live, 1, beforeWall);
        player.Update();
        player.Hold(LongSeconds, turn, keys, speed);
        CHECK((player.stops > 0) == !live.blocks.All().empty());
        return player.stops;
    };
    CHECK(stops(0.0f, Run, 0.0f) > 0);
    CHECK(stops(0.0f, 0.0f, 0.0f) == 0);
    CHECK(stops(60.0f, Run, 0.0f) == 0);
    CHECK(stops(-60.0f, Run, 0.0f) == 0);
    CHECK(stops(30.0f, Run, 0.0f) > 0);
    // A ducked player moves at a third of its speed; half a hull's push at a
    // walking key is measured against that key.
    CHECK(stops(0.0f, Run, Run * MovementParams().duckSpeedFactor) == 0);
    CHECK(stops(0.0f, Run, Run * 0.2f) > 0);
    CHECK(stops(0.0f, Run * 0.5f, Run * 0.2f) == 0);

    // In the air, on a ladder, held by the game, or without a wish to share.
    enum class Kind {
        Air,
        Ladder,
        Frozen,
        Alone,
    };
    for (const Kind kind : { Kind::Air, Kind::Ladder, Kind::Frozen, Kind::Alone }) {
        NavLive live;
        Pusher player({ MiddleWall }, live, 1, beforeWall);
        player.flags = kind == Kind::Alone ? 0u : player.flags;
        player.flags |= kind == Kind::Frozen ? static_cast<std::uint32_t>(BB_MOVEMENT_FROZEN) : 0u;
        for (const float end = player.time + LongSeconds; player.time < end; player.time += 0.01f) {
            player.Update();
            player.input.onGround = kind != Kind::Air;
            player.input.onLadder = kind == Kind::Ladder;
            player.Push(player.output.pathYaw, Run);
        }

        CHECK(player.stops == 0 && live.blocks.All().empty());
    }

    // From a stand to the goal, and standing in the goal's area.
    NavLive live;
    Pusher runner({}, live, 1);
    const float start = runner.time;
    while (runner.time < start + LongSeconds && !runner.At(PushGoal)) {
        runner.Frame();
    }

    CHECK(runner.At(PushGoal) && runner.stops == 0);
    runner.obstacleAnywhere = true;
    runner.Place(PushGoal - Vec3(60.0f, 0.0f, 0.0f));
    runner.Hold(LongSeconds, 0.0f, Run);
    CHECK(runner.output.hasPath && runner.stops == 0 && live.blocks.All().empty());

    // A jump has its own time.
    constexpr float BoxTop = 40.0f;
    constexpr float JumpSeconds = 2.0f;
    Walker jumper(BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } }), Vec3(120.0f, 24.0f, 0.0f));
    jumper.flags = BB_MOVEMENT_SHARES_BLOCKS;
    jumper.route.SetGoal(Vec3(250.0f, 0.0f, BoxTop));
    for (const float end = jumper.time + JumpSeconds; jumper.time < end; jumper.time += 0.01f) {
        jumper.Update();
        CHECK(jumper.output.steering);
        NavBlock block;
        CHECK(!jumper.route.Push(jumper.graph, jumper.input, { jumper.output.pathYaw, Run }, jumper.world, block));
    }

    CHECK(jumper.world.blocks.All().empty());

    // So has a breakable, also while a fight keeps the player from it.
    Breaker fighter;
    CHECK(fighter.Begin());
    fighter.flags |= BB_MOVEMENT_BUSY | BB_MOVEMENT_SHARES_BLOCKS;
    fighter.Place(Vec3(WallNear - HullHalfWidth, GateY, 0.0f));
    for (const float end = fighter.time + LongSeconds; fighter.time < end;) {
        fighter.Frame();
        NavBlock block;
        CHECK(!fighter.route.Push(fighter.graph, fighter.input, { fighter.output.pathYaw, Run }, fighter.world, block));
    }

    CHECK(fighter.world.blocks.All().empty());
}

// A bot is found stuck wherever its next step is a walk, also at the border
// before a jump or something to break: those have a time limit of their own
// only once they have begun.
void TestStuckBeforeMoves() {
    constexpr float BoxTop = 40.0f;
    constexpr float Run = 250.0f;
    constexpr float Spacing = 4.0f;
    constexpr float Border = 8.0f;
    constexpr int Frames = 120;
    struct Case {
        std::vector<std::uint8_t> file;
        Vec3 start;
        Vec3 goal;
        std::uint32_t flags;
    };
    const Case cases[] = {
        { BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } }), WestStart, Vec3(250.0f, 0.0f, BoxTop), 0 },
        { WallMap({ GateY, OpenY }, { Grate(GateY) }), Vec3(0.0f, -300.0f, 0.0f), GateGoal,
            BB_MOVEMENT_BREAKS | BB_MOVEMENT_BUSY },
    };
    for (const Case &test : cases) {
        Breaker player(test.file, test.start, test.goal);
        player.flags = test.flags | BB_MOVEMENT_SHARES_BLOCKS;
        player.Update();
        CHECK(player.output.hasPath);
        const std::vector<NavWaypoint> points = player.route.Points();
        NavAbility ability = NavAbility::From(player.params);
        ability.breaks = (test.flags & BB_MOVEMENT_BREAKS) != 0;
        NavQuery query;
        query.brushes = &player.world.brushes;
        // Places where the walk to blame ends right before the other move.
        int last = 0;
        for (std::size_t index = 1; index < points.size() && points[index].move == NavMove::Walk; index++) {
            const Vec3 &from = points[index - 1].point;
            const Vec3 way = points[index].point - from;
            const float length = Length2D(way);
            for (float along = 0.0f; along < length; along += Spacing) {
                player.Place(from + way * (along / length));
                player.time += 1.0f;
                player.route = Route();
                player.route.SetGoal(test.goal);
                player.world.blocks.Clear();
                std::vector<NavStep> path;
                player.graph.FindPath(player.Feet(), test.goal, ability, path, query);
                if (path.size() < 2 || path[0].move != NavMove::Walk || path[0].breaks[0] != 0) {
                    continue;
                }

                bool steers = false;
                bool stuck = false;
                for (int frame = 0; frame < Frames; frame++) {
                    player.Update();
                    steers = steers || player.output.steering;
                    NavBlock block;
                    if (player.route.Push(
                            player.graph, player.input, { player.output.pathYaw, Run }, player.world, block)) {
                        const NavNode &area = player.graph.Areas()[static_cast<std::size_t>(block.key.area)];
                        const NavLink &blamed = area.links[static_cast<std::size_t>(block.key.link)];
                        CHECK(blamed.move == NavMove::Walk && blamed.breaks[0] == 0);
                        stuck = true;
                    }

                    player.time += player.params.frameSeconds;
                }

                CHECK(stuck || steers);
                const Vec3 edge = path[0].edgeB - path[0].edgeA;
                const float across = Length2D(edge) > 0.0f
                    ? Dot(player.Feet() - path[0].edgeA, edge) / Dot(edge, edge)
                    : 0.0f;
                const Vec3 nearest = path[0].edgeA + edge * std::clamp(across, 0.0f, 1.0f);
                const bool near = Length2D(nearest - player.Feet()) <= Border;
                last += near && !steers && (path[1].move != NavMove::Walk || path[1].breaks[0] != 0) ? 1 : 0;
            }
        }

        CHECK(last > 0);
    }
}

// How long a bot has to push: hitches count little, pauses do not start it
// again, and it forgets after ten seconds.
void TestStuckClocks() {
    constexpr float Run = 250.0f;
    constexpr float Nearly = 0.9f;
    constexpr float Rest = 0.3f;
    const Vec3 beforeWall(WallNear - HullHalfWidth, -300.0f, 0.0f);
    for (const float pause : { 5.0f, 11.0f }) {
        NavLive live;
        Pusher player({ MiddleWall }, live, 1, beforeWall);
        player.Hold(Nearly, 0.0f, Run);
        player.Hold(pause, 0.0f, 0.0f);
        CHECK(player.stops == 0);
        player.Hold(Rest, 0.0f, Run);
        CHECK(player.stops == (pause < 10.0f ? 1 : 0));
    }

    // Commands half a second apart.
    constexpr float Hitch = 0.5f;
    constexpr int Hitches = 9;
    NavLive live;
    Pusher player({ MiddleWall }, live, 1, beforeWall);
    for (int push = 0; push < Hitches; push++) {
        player.Update();
        CHECK(!player.Push(player.output.pathYaw, Run));
        player.time += Hitch;
    }

    player.Hold(Rest, 0.0f, Run);
    CHECK(player.stops == 1);

    // Put somewhere else and back, as by a new round, it begins again.
    {
        NavLive world;
        Pusher moved({ MiddleWall }, world, 1, beforeWall);
        moved.Hold(Nearly, 0.0f, Run);
        moved.Place(PushStart);
        moved.Hold(moved.params.frameSeconds, 0.0f, 0.0f);
        moved.Place(beforeWall);
        moved.Hold(Rest, 0.0f, Run);
        CHECK(moved.stops == 0 && world.blocks.All().empty());
    }

    // Its own closure keeps it from reporting the same again, and a new round
    // forgets both.
    const NavKey blamed = player.block.key;
    CHECK(player.block.strikes == 0 && player.block.opensAt > player.time);
    const auto leadsOver = [&blamed](const Pusher &bot) {
        const std::vector<NavLink> &links = bot.graph.Areas()[static_cast<std::size_t>(blamed.area)].links;
        const NavLink &link = links[static_cast<std::size_t>(blamed.link)];
        const Vec3 &to = bot.route.Points()[bot.route.Next()].point;
        return to.y == PushGoal.y && link.edgeA.x == link.edgeB.x;
    };
    player.Update();
    CHECK(player.output.hasPath && !leadsOver(player));
    live.NewRound();
    CHECK(live.blocks.All().empty());
    player.Update();
    CHECK(player.output.hasPath && leadsOver(player));
}

// A route planned before others found its way blocked is told of that at its
// first push in vain, once.
void TestHearsOfBlock() {
    constexpr float Run = 250.0f;
    constexpr float Moment = 0.05f;
    const Vec3 beforeWall(WallNear - HullHalfWidth, -300.0f, 0.0f);
    NavLive live;
    Pusher player({ MiddleWall }, live, 1, beforeWall);
    player.Hold(Moment, 0.0f, Run);
    CHECK(player.stops == 0);
    Pusher scout({ MiddleWall }, live, 2, beforeWall);
    scout.Hold(1.0f + Moment, 0.0f, Run);
    CHECK(scout.stops == 1);
    live.blocks.Report(scout.block.key, 3, player.time);
    CHECK(live.blocks.Find(scout.block.key, player.time) == nullptr);

    // The scout's clock ran ahead; begin again on one clock.
    live.blocks.Clear();
    live.blocks.Report(scout.block.key, 2, player.time);
    live.blocks.Report(scout.block.key, 3, player.time);
    player.Hold(Moment, 0.0f, Run);
    CHECK(player.stops == 1 && player.shared == 0);
    CHECK(player.block.key == scout.block.key && player.block.opensAt > player.time);
    CHECK(live.blocks.All().size() == 1 && live.blocks.All()[0].strikes == 1);
}

// People and doors in the way are nobody else's business: only the bot itself
// goes another way, after three seconds.
void TestPeopleInTheWay() {
    constexpr float Run = 250.0f;
    constexpr float Patience = 3.0f;
    constexpr float Slack = 0.1f;
    const Vec3 beforeWall(WallNear - HullHalfWidth, -300.0f, 0.0f);
    for (const int obstacle : { BB_OBSTACLE_PERSON, BB_OBSTACLE_MOVING, BB_OBSTACLE_NONE }) {
        NavLive live;
        for (const int number : { 1, 2 }) {
            Pusher player({ MiddleWall }, live, number, beforeWall);
            player.obstacle = obstacle;
            const float start = player.time;
            const auto straight = [&player]() {
                return player.route.Points()[player.route.Next()].point.y == PushGoal.y;
            };
            player.Hold(Patience - Slack, 0.0f, Run);
            CHECK(player.stops == 0 && straight());
            player.Hold(2.0f * Slack, 0.0f, Run);
            CHECK(player.stops == 1 && player.shared == 0 && !straight());
            CHECK(player.stoppedAt > start + Patience - Slack && player.stoppedAt < start + Patience + Slack);
            CHECK(live.blocks.All().empty());

            // They are gone after ten seconds; the route thinks again every
            // three.
            constexpr float StillThere = 6.5f;
            constexpr float Gone = 13.0f;
            player.Hold(StillThere, 0.0f, 0.0f);
            CHECK(!straight());
            player.Hold(Gone - StillThere, 0.0f, 0.0f);
            CHECK(straight());
        }
    }

    // Two that shove somebody along ahead of them.
    for (const int obstacle : { BB_OBSTACLE_PERSON, BB_OBSTACLE_NONE }) {
        NavLive live;
        for (const int number : { 1, 2 }) {
            for (const float speed : { 30.0f, 50.0f }) {
                Pusher player({}, live, number);
                player.obstacle = obstacle;
                player.obstacleAnywhere = true;
                player.Hold(2.0f * Patience, 0.0f, Run, speed);
                CHECK(player.stops > 0 && player.shared == 0);
            }
        }

        CHECK(live.blocks.All().empty());
    }
}

constexpr float FailureSecondsOfRoutes = 20.0f;

// Has a player fail the special move its route begins, by standing still.
bb_route_event FailMove(Walker &walker) {
    constexpr int MostFrames = 1500;
    const std::size_t before = walker.events.size();
    for (int frame = 0; frame < MostFrames && walker.events.size() == before; frame++) {
        walker.Update();
        if (walker.output.steering) {
            walker.output = RouteOutput();
        }

        walker.Move();
    }

    CHECK(walker.events.size() == before + 1);
    return walker.events.empty() ? bb_route_event {} : walker.events.back();
}

// A jump that one bot failed stays open for the others, one that two failed does
// not, and one that lands opens it.
void TestFailedMovesShared() {
    constexpr float BoxTop = 56.0f;
    constexpr float AfterClosure = 21.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, BoxTop } });
    const Vec3 goal(250.0f, 0.0f, BoxTop);
    NavLive live;
    const auto send = [&](int number, float time, std::uint32_t flags) {
        auto walker = std::make_unique<Walker>(file, WestStart);
        walker->live = &live;
        walker->entity = number;
        walker->flags = flags;
        walker->time = time;
        walker->route.SetGoal(goal);
        return walker;
    };

    // Without the flag nobody hears of it.
    FailMove(*send(1, 100.0f, 0));
    CHECK(live.blocks.All().empty());

    // The first one fails twice at the same place.
    const std::uint32_t shares = BB_MOVEMENT_SHARES_BLOCKS;
    const auto first = send(1, 100.0f, shares);
    const bb_route_event failed = FailMove(*first);
    CHECK(live.blocks.All().size() == 1);
    CHECK(failed.move == static_cast<int>(NavMove::CrouchJump));
    const auto stubborn = send(1, first->time + AfterClosure, shares);
    const bb_route_event again = FailMove(*stubborn);
    CHECK(Length(ToVec3(again.from) - ToVec3(failed.from)) < 1.0f);
    CHECK(live.blocks.All().size() == 1 && ClosedOnce(live) == 0);
    const auto other = send(2, stubborn->time, shares);
    other->Update();
    CHECK(LeadsOver(other->route, failed));

    // The second one's failure closes it for a third, though not for one that
    // does not listen.
    FailMove(*other);
    CHECK(ClosedOnce(live) == 1);
    const auto third = send(3, other->time, shares);
    third->Update();
    CHECK(third->output.hasPath && !LeadsOver(third->route, failed));
    const auto deaf = send(4, other->time, 0);
    deaf->Update();
    CHECK(LeadsOver(deaf->route, failed));

    // Special moves are not closed the other way, nor with their neighbours.
    CHECK(live.blocks.All().size() == 1);

    // Somebody whose plan is older takes it.
    const auto lander = send(5, other->time, 0);
    constexpr int MostFrames = 1000;
    for (int frame = 0; frame < MostFrames && !lander->output.steering; frame++) {
        lander->Frame();
    }

    lander->flags = shares;
    CHECK(ClosedOnce(live) == 1);
    for (int frame = 0; frame < MostFrames && lander->events.empty(); frame++) {
        lander->Frame();
    }

    CHECK(lander->events.size() == 1 && lander->events[0].kind == BB_ROUTE_EVENT_LANDED);
    CHECK(live.blocks.All().empty());
}

// A grate that two bots could not break is a wall for the others too, but not
// one that a teammate stood before.
void TestUnbrokenShared() {
    constexpr NavKey GrateKey = { BrushArea, 1 };
    constexpr float WaitSeconds = 6.0f;
    NavBlocks blocks;
    for (const int number : { 1, 1, 2 }) {
        Breaker player;
        player.world.blocks = blocks;
        player.entity = number;
        player.flags |= BB_MOVEMENT_SHARES_BLOCKS;
        player.shotDamage = 0.0f;
        CHECK(player.Reach(GateGoal, TripSeconds));
        CHECK(OneBreak(player.events, BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME));
        blocks = player.world.blocks;
        CHECK(blocks.All().size() == 1 && blocks.All()[0].key == GrateKey);
        CHECK(blocks.All().size() == 1 && blocks.All()[0].strikes == (number == 2 ? 1 : 0));
    }

    if (blocks.All().size() == 1) {
        Breaker warned;
        warned.world.blocks = blocks;
        warned.time = blocks.All()[0].reportedAt;
        warned.flags |= BB_MOVEMENT_SHARES_BLOCKS;
        warned.Update();
        CHECK(warned.output.hasPath && !warned.LeadsThroughBreakable());
    }

    // One it gets no view of counts as well.
    Breaker blind;
    blind.flags |= BB_MOVEMENT_SHARES_BLOCKS;
    blind.blind = true;
    CHECK(blind.Reach(GateGoal, TripSeconds));
    CHECK(blind.world.blocks.All().size() == 1 && blind.world.blocks.All()[0].key == GrateKey);

    Breaker patient;
    patient.flags |= BB_MOVEMENT_SHARES_BLOCKS;
    patient.shotDamage = 0.0f;
    CHECK(patient.Begin());
    patient.flags |= BB_MOVEMENT_NO_SHOT;
    for (float waited = 0.0f; waited < WaitSeconds; waited += patient.params.frameSeconds) {
        patient.Frame();
    }

    CHECK(OneBreak(patient.events, BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED));
    CHECK(patient.world.blocks.All().empty());
}

// A place on the line over the gap of WayBoxes, at a height.
Vec3 AlongWay(float beyond, float aside = 0.0f, float height = WayTop) {
    Vec3 place;
    PlaceAlong(beyond, aside, place.x, place.y);
    place.z = height;
    return place;
}

constexpr float WayTakeoff = 4.0f;
constexpr float WayLanding = WayGap + 30.0f;

NavWay WayOver(float takeoff = WayTakeoff, float landing = WayLanding, float landingHeight = WayTop) {
    NavWay way;
    way.takeoff = AlongWay(takeoff);
    way.landing = AlongWay(landing, 0.0f, landingHeight);
    way.style = WayStyle::Jump;
    way.people = 3;
    return way;
}

// Over the gap to the third platform.
NavWay WayBeside() {
    NavWay way;
    PlaceBeside(WayTakeoff, way.takeoff.x, way.takeoff.y);
    PlaceBeside(WayLanding, way.landing.x, way.landing.y);
    way.takeoff.z = WayTop;
    way.landing.z = WayTop;
    way.style = WayStyle::Jump;
    way.people = 3;
    return way;
}

std::uint32_t BitsOf(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// All of a graph's areas and links, bit for bit, but for the flags without.
std::vector<std::uint32_t> Contents(const NavGraph &graph, std::uint32_t without = 0) {
    std::vector<std::uint32_t> values;
    const auto add = [&values](const Vec3 &place) {
        values.insert(values.end(), { BitsOf(place.x), BitsOf(place.y), BitsOf(place.z) });
    };
    for (const NavNode &area : graph.Areas()) {
        add(area.lo);
        add(area.hi);
        add(Vec3(area.baseZ, area.slopeX, area.slopeY));
        values.push_back(area.flags & ~without);
        for (const int value : { area.support, area.needs[0], area.needs[1], static_cast<int>(area.links.size()) }) {
            values.push_back(static_cast<std::uint32_t>(value));
        }

        for (const NavLink &link : area.links) {
            add(link.from);
            add(link.to);
            add(link.edgeA);
            add(link.edgeB);
            add(Vec3(link.rise, link.fall, link.span));
            add(Vec3(link.headroom, link.seconds, link.minSpeed));
            for (const int value : { link.target, static_cast<int>(link.move), link.record, link.breaks[0],
                     link.breaks[1], link.jumps ? 1 : 0, static_cast<int>(link.hopStart) }) {
                values.push_back(static_cast<std::uint32_t>(value));
            }
        }
    }

    return values;
}

// A box beside a ramp that rises along it: only from the upper end of the ramp a
// player gets up there, not from the floor behind that.
constexpr float RampSlope = 0.25f;
constexpr float RampTop = 40.0f;
constexpr float BesideRampTop = 128.0f;
constexpr float BehindRampTop = 64.5f;

std::vector<std::uint8_t> RampMap() {
    return BoxesMap({ { 60.0f, -120.0f, 150.0f, 60.0f, RampTop, 0.0f, 0.0f, RampSlope },
        { 60.0f, 60.0f, 150.0f, 200.0f, BehindRampTop }, { 150.0f, -120.0f, 350.0f, 200.0f, BesideRampTop } });
}

// The times between a bot's commands: many, as usual, and few.
constexpr float HopFrames[] = { 0.01f, 1.0f / 30.0f, 0.04f };

// The first hop of a graph that leads to a place this high, as good as any.
const NavLink *HopUpTo(const NavGraph &graph, float top) {
    const NavLink *best = nullptr;
    for (const NavNode &area : graph.Areas()) {
        for (const NavLink &link : area.links) {
            if (IsHop(link.move) && std::fabs(link.to.z - top) < 1.0f && link.seconds > 0.0f
                && (best == nullptr || link.seconds < best->seconds)) {
                best = &link;
            }
        }
    }

    CHECK(best != nullptr);
    return best;
}

// What a player did on its first special move.
struct HopTrip {
    bool landed = false;
    bool failed = false;
    float seconds = 0.0f;
    int jumps = 0;
    // Until the first of them, and the lowest ground it jumped from.
    float firstJump = 0.0f;
    float lowest = 1000.0f;
    // How long it was ducked on the ground.
    float ducked = 0.0f;
};

HopTrip TakeHop(Walker &walker, const Vec3 &goal) {
    constexpr float MostSeconds = 8.0f;
    HopTrip trip;
    walker.route.SetGoal(goal);
    const float start = walker.time;
    while (walker.events.empty() && walker.time < start + MostSeconds) {
        walker.Update();
        if (walker.output.jump && walker.state.onGround) {
            trip.firstJump = trip.jumps == 0 ? walker.time - start : trip.firstJump;
            trip.lowest = std::min(trip.lowest, walker.Feet().z);
            trip.jumps++;
        }

        trip.ducked += walker.state.onGround && walker.state.ducked ? walker.params.frameSeconds : 0.0f;
        walker.Move();
    }

    trip.landed = !walker.events.empty() && walker.events[0].kind == BB_ROUTE_EVENT_LANDED;
    trip.failed = !walker.events.empty() && walker.events[0].kind == BB_ROUTE_EVENT_FAILED;
    trip.seconds = walker.events.empty() ? 0.0f : walker.events[0].seconds;
    return trip;
}

// Whether a player that presses nothing for so long is still at this height.
bool StaysUp(Walker &walker, float top, float seconds) {
    const PlayerMover mover(walker.map, walker.params, walker.mask);
    for (float stood = 0.0f; stood < seconds; stood += walker.params.frameSeconds) {
        mover.Step(walker.state, MoveInput());
    }

    return walker.state.onGround && std::fabs(walker.Feet().z - top) < 1.0f;
}

// The ground at this place, if a player gets from there to where a hop starts.
bool HopGround(const Bsp &map, const Vec3 &place, const Vec3 &takeoff, Vec3 &feet) {
    constexpr float Step = 18.0f;
    const Vec3 middle = place + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const TraceResult ground = map.Trace(middle + Vec3(0.0f, 0.0f, Step), middle - Vec3(0.0f, 0.0f, Step),
        Hull::Standing, TraceMask::Navigation);
    feet = ground.end - Vec3(0.0f, 0.0f, StandingHalfHeight);
    const Vec3 raised(0.0f, 0.0f, 2.0f * Step);
    const TraceResult way = map.Trace(feet + raised, takeoff + raised, Hull::Ducking, TraceMask::Navigation);
    return !ground.startSolid && ground.fraction < 1.0f && !way.startSolid && way.fraction >= 1.0f;
}

// Up a ledge that only the upper end of a ramp is high enough for, from all
// around the takeoff, standing and running past it: it lands within its tries and
// stays up, and does not jump from where it is in vain.
void TestHopBesideRamp() {
    constexpr float Circle = 6.2831853f;
    constexpr float Slant = 0.6f;
    constexpr float RunSpeed = 240.0f;
    constexpr float MostRise = 62.0f;
    constexpr int Places = 8;
    Walker walker(RampMap(), WestStart);
    const NavLink *link = HopUpTo(walker.graph, BesideRampTop);
    if (link == nullptr) {
        return;
    }

    const Vec3 goal(250.0f, 50.0f, BesideRampTop);
    int tried = 0;
    for (const float frame : HopFrames) {
        walker.params.frameSeconds = frame;
        for (int number = 0; number < 4 * Places; number++) {
            const float distance = number % 2 == 0 ? 16.0f : 40.0f;
            const float angle = Circle * static_cast<float>(number / 4) / static_cast<float>(Places);
            const bool runs = number % 4 >= 2;
            Vec3 feet;
            if (!HopGround(walker.map, link->from + Vec3(std::cos(angle), std::sin(angle), 0.0f) * distance, link->from,
                    feet)) {
                continue;
            }

            walker.route = Route();
            walker.events.clear();
            walker.Place(feet);
            const float across = angle + Slant;
            walker.state.velocity =
                Vec3(-std::cos(across), -std::sin(across), 0.0f) * (runs ? RunSpeed : 0.0f);
            const HopTrip trip = TakeHop(walker, goal);
            tried++;
            CHECK(trip.landed && trip.jumps <= HopTries);
            CHECK(BesideRampTop - trip.lowest < MostRise);
            CHECK(StaysUp(walker, BesideRampTop, 0.5f));
        }
    }

    CHECK(tried > Places);
}

// With a jump just behind it a player rests before one onto something high, and
// not before a low one.
void TestHopRests() {
    constexpr float JustJumped = 1315.0f;
    constexpr float LowTop = 30.0f;
    constexpr float HighTop = 58.0f;
    for (const float top : { LowTop, HighTop }) {
        const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, top } });
        for (const float frame : HopFrames) {
            float waits[2] = {};
            for (const bool tired : { false, true }) {
                Walker walker(file, WestStart);
                walker.params.frameSeconds = frame;
                const NavLink *link = HopUpTo(walker.graph, top);
                if (link == nullptr) {
                    return;
                }

                walker.Place(link->from - Vec3(16.0f, 0.0f, 0.0f));
                walker.state.staminaMs = tired ? JustJumped : 0.0f;
                const HopTrip trip = TakeHop(walker, Vec3(250.0f, link->to.y, top));
                CHECK(trip.landed && trip.jumps == 1);
                CHECK(trip.ducked < 0.1f);
                CHECK(StaysUp(walker, top, 0.5f));
                waits[tired ? 1 : 0] = trip.firstJump;
            }

            // Tired legs also run slower, and the more so the more commands there are.
            constexpr float MostSlower = 0.45f;
            const float rest = HopRestSeconds(MovementParams(), top);
            CHECK(waits[1] >= rest - frame);
            CHECK(top == HighTop ? rest > 1.0f : rest == 0.0f && waits[1] - waits[0] < MostSlower);
        }
    }
}

// While somebody else takes the jumps away, as with a grenade in hand, the player
// lines up again until one gets it off the ground: a jump that does not is no try.
void TestHopWithoutJumps() {
    constexpr float Top = 32.0f;
    constexpr float MostSeconds = 8.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, Top } });
    for (const float frame : HopFrames) {
        for (const float without : { 0.4f, 0.8f, 1.2f, 1.6f, 2.0f }) {
            Walker walker(file, WestStart);
            walker.params.frameSeconds = frame;
            const NavLink *link = HopUpTo(walker.graph, Top);
            if (link == nullptr) {
                return;
            }

            walker.Place(link->from - Vec3(40.0f, 0.0f, 0.0f));
            walker.route.SetGoal(Vec3(250.0f, link->to.y, Top));
            const float start = walker.time;
            int lost = 0;
            while (walker.events.empty() && walker.time < start + MostSeconds) {
                walker.Update();
                if (walker.time < start + without) {
                    lost += walker.output.jump ? 1 : 0;
                    walker.output.jump = false;
                    walker.output.duck = false;
                }

                walker.Move();
            }

            CHECK(lost > 0);
            CHECK(walker.events.size() == 1 && walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
            CHECK(!walker.events.empty() && walker.events[0].attempt.tries == 1);
            CHECK(walker.At(link->to) || std::fabs(walker.Feet().z - Top) < 1.0f);
        }
    }
}

// A bot that comes running at a slant at a low ledge jumps onto it as it comes. For a
// high one it lines up.
void TestHopInPassing() {
    constexpr float LowTop = 30.0f;
    constexpr float HighTop = 58.0f;
    constexpr float Slant = 0.6f;
    constexpr float Distance = 40.0f;
    constexpr float Speed = 240.0f;
    // The distance takes less without a stop.
    constexpr float RunningSeconds = 0.25f;
    for (const float top : { LowTop, HighTop }) {
        const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, top } });
        for (const float frame : HopFrames) {
            for (const float angle : { -Slant, Slant }) {
                Walker walker(file, WestStart);
                walker.params.frameSeconds = frame;
                const NavLink *link = HopUpTo(walker.graph, top);
                if (link == nullptr) {
                    return;
                }

                const Vec3 along = link->to - link->from;
                const float course = std::atan2(along.y, along.x) + angle;
                const Vec3 way(std::cos(course), std::sin(course), 0.0f);
                walker.Place(link->from - way * Distance);
                walker.state.velocity = way * Speed;
                const HopTrip trip = TakeHop(walker, link->to + Vec3(along.x, along.y, 0.0f));
                CHECK(trip.landed && trip.jumps == 1);
                CHECK(StaysUp(walker, top, 0.5f));
                CHECK((trip.firstJump < RunningSeconds) == (top == LowTop));
            }
        }
    }
}

// One that comes at a very small top like that brakes in the air and comes down on it.
void TestHopBrakes() {
    constexpr float Top = 20.0f;
    constexpr float Slant = 0.9f;
    constexpr float Distance = 40.0f;
    constexpr float Speed = 240.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 248.0f, -2.0f, 252.0f, 2.0f, Top } });
    Walker walker(file, WestStart);
    const NavLink *link = HopUpTo(walker.graph, Top);
    if (link == nullptr) {
        return;
    }

    HopPlan plan;
    CHECK(PlanHop(&walker.map, link->from, link->to, link->hopStart, link->move == NavMove::CrouchJump, plan));
    const Vec3 along = link->to - link->from;
    for (const float frame : HopFrames) {
        for (const float angle : { -Slant, Slant }) {
            walker.params.frameSeconds = frame;
            const PlayerMover mover(walker.map, walker.params);
            const float course = std::atan2(along.y, along.x) + angle;
            const Vec3 way(std::cos(course), std::sin(course), 0.0f);
            PlayerMoveState state = mover.Stand(link->from - way * Distance);
            state.velocity = way * Speed;
            HopProgress progress;
            HopOutcome outcome = HopOutcome::UnderWay;
            for (float time = 0.0f; outcome == HopOutcome::UnderWay && time < HopSeconds; time += frame) {
                HopSteps steps;
                outcome = SteerHop(plan, state, walker.params, frame, HopTries, progress, steps);
                MoveInput input;
                input.yaw = steps.yaw;
                input.forward = steps.speed;
                input.jump = steps.jump;
                input.duck = steps.duck;
                mover.Step(state, input);
            }

            CHECK(outcome == HopOutcome::Landed && progress.tries == 0);
            CHECK(std::fabs(PlayerMover::FeetZ(state) - Top) < 1.0f);
        }
    }
}

// A bot that is on its way up already when a hop begins goes on to the ledge without
// another jump.
void TestHopInTheAir() {
    constexpr float Top = 30.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, Top } });
    for (const float frame : HopFrames) {
        Walker walker(file, WestStart);
        walker.params.frameSeconds = frame;
        const NavLink *link = HopUpTo(walker.graph, Top);
        if (link == nullptr) {
            return;
        }

        const Vec3 along = link->to - link->from;
        const float speed = 200.0f / Length2D(along);
        walker.Place(link->from - Vec3(along.x, along.y, 0.0f));
        walker.state.origin.z += 4.0f;
        walker.state.velocity = Vec3(along.x * speed, along.y * speed, 240.0f);
        walker.state.onGround = false;
        walker.state.staminaMs = 1280.0f;
        const HopTrip trip = TakeHop(walker, link->to + Vec3(along.x, along.y, 0.0f));
        CHECK(trip.landed && trip.jumps == 0);
        CHECK(StaysUp(walker, Top, 0.5f));
        // Nobody saw where it jumped from.
        CHECK(!walker.events.empty() && walker.events[0].attempt.tries == 0);
    }
}

// One that only runs over the top of a ramp there has not jumped: both its tries are
// left. The same speed up is a jump to who jumped just now.
void TestHopOverCrest() {
    constexpr float Known = 56.0f;
    constexpr float Higher = 70.0f;
    constexpr float CrestRise = 67.0f;
    constexpr float JustJumped = 1300.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, Known } });
    const std::vector<std::uint8_t> real = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, Higher } });
    for (const bool jumped : { false, true }) {
        Walker walker(file, WestStart);
        std::string error;
        CHECK(walker.map.Load(real.data(), real.size(), error));
        const NavLink *link = HopUpTo(walker.graph, Known);
        if (link == nullptr) {
            return;
        }

        walker.Place(link->from);
        walker.state.origin.z += 1.0f;
        walker.state.velocity = Vec3(0.0f, 0.0f, CrestRise);
        walker.state.onGround = false;
        walker.state.staminaMs = jumped ? JustJumped : 0.0f;
        const HopTrip trip = TakeHop(walker, Vec3(250.0f, link->to.y, Known));
        CHECK(trip.failed && trip.jumps == (jumped ? HopTries - 1 : HopTries));
    }

    PlayerMoveState player;
    player.velocity = Vec3(0.0f, 0.0f, CrestRise);
    MovementParams params;
    CHECK(!HasJumped(player, params));
    player.staminaMs = JustJumped;
    CHECK(HasJumped(player, params));
    player.onGround = true;
    CHECK(!HasJumped(player, params));
    // Without stamina only its speed tells.
    player.onGround = false;
    params.stamina = false;
    CHECK(!HasJumped(player, params));
    player.velocity.z = 200.0f;
    CHECK(HasJumped(player, params));
    player.velocity.z = -CrestRise;
    CHECK(!HasJumped(player, params));
}

// Where a ladder stands on the ledge the player catches it in the air. That is as
// good as the ledge: it climbs on from there.
void TestHopOntoLadder() {
    constexpr float Ledge = 48.0f;
    constexpr float Top = 200.0f;
    constexpr float Wall = 164.0f;
    constexpr float MostSeconds = 2.0f;
    const TestBrush ladder { { Wall - 4.0f, -100.0f, Ledge }, { Wall, 100.0f, Top }, "func_ladder", "" };
    const std::vector<std::uint8_t> file =
        BoxesMap({ { 150.0f, -100.0f, Wall, 100.0f, Ledge }, { Wall, -100.0f, 350.0f, 100.0f, Top } }, { ladder });
    const Vec3 goal(250.0f, 0.0f, Top);
    for (const float frame : HopFrames) {
        Walker walker(file, WestStart);
        walker.params.frameSeconds = frame;
        const HopTrip trip = TakeHop(walker, goal);
        CHECK(trip.landed && trip.seconds < MostSeconds);
        const float start = walker.time;
        while (!walker.At(goal) && walker.time < start + 10.0f) {
            walker.Frame();
        }

        CHECK(walker.At(goal));
        CHECK(std::none_of(walker.events.begin(), walker.events.end(),
            [](const bb_route_event &event) { return event.kind == BB_ROUTE_EVENT_FAILED; }));
    }
}

// A ledge along a wall with a part of it gone. A player gets up the wall from what is
// left on both sides.
constexpr float BrokenLedge = 60.0f;
constexpr float BrokenLedgeWall = BrokenLedge + 40.0f;

std::vector<std::uint8_t> BrokenLedgeMap() {
    return BoxesMap({ { 150.0f, -100.0f, 170.0f, -5.0f, BrokenLedge }, { 150.0f, 60.0f, 170.0f, 68.0f, BrokenLedge },
        { 170.0f, -100.0f, 350.0f, 100.0f, BrokenLedgeWall } });
}

// Has a walker that stands at feet plan its way to a goal up a jump; where that begins.
Vec3 PlanJump(Walker &walker, const Vec3 &feet, const Vec3 &goal) {
    walker.route.SetGoal(goal);
    walker.flags = BB_MOVEMENT_FROZEN;
    walker.Place(feet);
    walker.Update();
    walker.flags = 0;
    const std::vector<NavWaypoint> &points = walker.route.Points();
    const auto hop = std::find_if(
        points.begin(), points.end(), [](const NavWaypoint &point) { return IsHop(point.move); });
    CHECK(hop != points.begin() && hop != points.end());
    return hop != points.begin() && hop != points.end() ? (hop - 1)->point : Vec3();
}

// The same up the wall from the far part of that ledge, where the walker comes to the
// jump but does not begin yet.
Vec3 ComeToJump(Walker &walker) {
    const Vec3 feet(152.0f, 60.0f, BrokenLedge);
    const Vec3 takeoff = PlanJump(walker, feet, Vec3(250.0f, feet.y, BrokenLedgeWall));
    walker.flags = BB_MOVEMENT_FROZEN;
    walker.Place(takeoff);
    walker.Update();
    walker.flags = 0;
    CHECK(IsHop(walker.output.nextMove));
    return takeoff;
}

// A bot that a hop begins for on one side of the hole, with the start on the other,
// jumps from its own instead of walking over the edge.
void TestHopFromNarrowLedge() {
    constexpr float Near = 47.0f;
    for (const float frame : HopFrames) {
        Walker walker(BrokenLedgeMap(), WestStart);
        walker.params.frameSeconds = frame;
        const Vec3 there = ComeToJump(walker);
        const Vec3 here = there - Vec3(0.0f, Near, 0.0f);
        walker.Place(here);
        const HopTrip trip = TakeHop(walker, walker.route.Points().back().point);
        CHECK(trip.landed && trip.jumps == 1 && trip.lowest > BrokenLedge - 1.0f);
        CHECK(StaysUp(walker, BrokenLedgeWall, 0.5f));

        // The plan is left alone where it works, and where nothing does.
        const PlayerMover mover(walker.map, walker.params);
        const Vec3 up(168.0f, there.y, BrokenLedgeWall);
        HopPlan plan;
        CHECK(PlanHop(&walker.map, there, up, HopStart::AtWall, false, plan));
        for (const Vec3 &place : { there, WestStart }) {
            const bool lands = ChooseStart(walker.map, mover.Stand(place), walker.params, plan);
            CHECK(lands == (Length(place - there) < 1.0f));
            CHECK(Length(plan.start - there) < 0.1f && Length(plan.takeoff - there) < 0.1f);
        }
    }
}

// A bot that falls past a takeoff begins no jump, and none fails. It plans from where it
// comes down.
void TestHopNotWhileFalling() {
    constexpr float Aside = 22.0f;
    Walker walker(BrokenLedgeMap(), WestStart);
    const Vec3 takeoff = ComeToJump(walker);
    walker.Place(Vec3(takeoff.x - Aside, takeoff.y, 0.0f));
    walker.state.origin.z += BrokenLedge - 1.0f;
    walker.state.onGround = false;
    while (!walker.state.onGround) {
        walker.Frame();
        CHECK(!walker.output.steering && walker.events.empty());
    }

    // The way it had is dear for a while, but the only one.
    walker.Update();
    CHECK(walker.output.hasPath && walker.events.empty());
    CHECK(!walker.route.Points().empty() && walker.route.Points()[0].point.z < BrokenLedge - 1.0f);
}

// A bot on the floor right under a takeoff, where its way was to be up steps to that,
// begins no jump from there. It looks for another way soon, and nothing has failed.
void TestHopFromBelowTakeoff() {
    constexpr float Low = 32.0f;
    // Too high from the floor.
    constexpr float High = Low + 56.0f;
    constexpr float Aside = 20.0f;
    // Less than a route waits until it is planned anew by itself.
    constexpr float SoonSeconds = 2.5f;
    const Vec3 goal(250.0f, 0.0f, High);
    const std::vector<std::uint8_t> file =
        BoxesMap({ { 150.0f, -100.0f, 170.0f, 100.0f, Low }, { 170.0f, -100.0f, 350.0f, 100.0f, High } });
    for (const float frame : HopFrames) {
        Walker walker(file, WestStart);
        walker.params.frameSeconds = frame;
        const Vec3 takeoff = PlanJump(walker, Vec3(152.0f, 36.0f, Low), goal);
        CHECK(walker.output.nextMove == NavMove::Walk);
        walker.Place(Vec3(takeoff.x - Aside, takeoff.y, 0.0f));
        const float start = walker.time;
        float jumped = 0.0f;
        while (!walker.At(goal) && walker.time < start + 10.0f) {
            walker.Frame();
            jumped = jumped == 0.0f && walker.output.jump ? walker.time - start : jumped;
        }

        CHECK(walker.At(goal) && walker.events.size() == 2);
        CHECK(jumped > 0.0f && jumped < SoonSeconds);
        CHECK(std::all_of(walker.events.begin(), walker.events.end(),
            [](const bb_route_event &event) { return event.kind == BB_ROUTE_EVENT_LANDED; }));
    }
}

// A bot that something holds under the takeoff of the only way there is does not plan
// that again and again: the route soon has none, as after a jump that failed, and has
// it again later.
void TestHopKeptFromTakeoff() {
    constexpr float Step = 18.0f;
    constexpr float High = 2.0f * Step + 56.0f;
    constexpr float FrameSeconds = 1.0f / 30.0f;
    constexpr float HeldSeconds = 5.0f;
    constexpr float ClosedSeconds = 20.0f;
    const Vec3 goal(250.0f, 0.0f, High);
    Walker walker(BoxesMap({ { 150.0f, -100.0f, 160.0f, 100.0f, Step },
                      { 160.0f, -100.0f, 180.0f, 100.0f, 2.0f * Step },
                      { 180.0f, -100.0f, 350.0f, 100.0f, High } }),
        WestStart);
    walker.params.frameSeconds = FrameSeconds;
    const Vec3 takeoff = PlanJump(walker, Vec3(100.0f, 0.0f, 0.0f), goal);
    const Vec3 under(133.0f, takeoff.y, 0.0f);
    CHECK(takeoff.z > Step && Length2D(takeoff - under) < 24.0f);
    const float start = walker.time;
    float lastPath = 0.0f;
    while (walker.time < start + HeldSeconds) {
        walker.Place(under);
        walker.Frame();
        lastPath = walker.output.hasPath ? walker.time - start : lastPath;
    }

    CHECK(lastPath > 0.0f && lastPath < 1.0f && walker.events.empty());
    walker.Place(under);
    while (!walker.At(goal) && walker.time < start + ClosedSeconds + HeldSeconds) {
        walker.Frame();
    }

    CHECK(walker.At(goal));
}

// A hop ends one way or the other whatever happens to the player: held in the air it
// fails after its time, pushed off its start at once.
void TestHopLimits() {
    constexpr float Top = 56.0f;
    constexpr float MostSeconds = 8.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, Top } });
    const std::vector<std::uint8_t> higher = BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, Top + 14.0f } });
    for (const float frame : HopFrames) {
        Walker held(file, WestStart);
        held.params.frameSeconds = frame;
        const NavLink *link = HopUpTo(held.graph, Top);
        if (link == nullptr) {
            return;
        }

        const Vec3 start(link->from.x - 16.0f, link->from.y, 0.0f);
        const Vec3 goal(250.0f, link->to.y, Top);
        const auto jump = [&](Walker &walker) {
            walker.Place(start);
            walker.route.SetGoal(goal);
            const float begun = walker.time;
            while (walker.state.onGround && walker.time < begun + MostSeconds) {
                walker.Frame();
            }

            CHECK(!walker.state.onGround);
        };
        jump(held);
        const float jumped = held.time;
        while (held.events.empty() && held.time < jumped + MostSeconds) {
            held.Update();
            held.time += frame;
        }

        CHECK(held.events.size() == 1 && held.events[0].kind == BB_ROUTE_EVENT_FAILED);
        CHECK(!held.events.empty() && std::fabs(held.events[0].seconds - HopSeconds) <= 2.0f * frame);

        // Nobody led it for a moment as it was in the air: that was a try.
        Walker left(file, WestStart);
        left.params.frameSeconds = frame;
        std::string error;
        CHECK(left.map.Load(higher.data(), higher.size(), error));
        jump(left);
        constexpr float Gap = 0.3f;
        left.time += Gap;
        const HopTrip trip = TakeHop(left, goal);
        CHECK(trip.failed && trip.jumps == HopTries - 2);
    }
}

// The steering by itself: one that slips off the ledge as it goes in is in the air
// again, one that fell from its start gives up at once, and one that somebody keeps from
// the aim has landed where it is.
void TestHopSlips() {
    constexpr float Top = 48.0f;
    constexpr float Frame = 0.01f;
    const MovementParams params;
    HopPlan plan;
    CHECK(PlanHop(nullptr, Vec3(), Vec3(16.0f, 0.0f, Top), HopStart::AtWall, true, plan));
    plan.aim.x += 16.0f;
    const auto at = [](float x, float z, bool onGround) {
        PlayerMoveState player;
        player.origin = Vec3(x, 0.0f, z + StandingHalfHeight);
        player.onGround = onGround;
        return player;
    };
    HopSteps steps;
    HopProgress progress;
    progress.phase = HopPhase::Settle;
    CHECK(SteerHop(plan, at(14.0f, Top - 4.0f, false), params, Frame, 1, progress, steps) == HopOutcome::UnderWay);
    CHECK(progress.phase == HopPhase::Settle);
    CHECK(SteerHop(plan, at(14.0f, Top - 10.0f, false), params, Frame, 1, progress, steps) == HopOutcome::UnderWay);
    CHECK(progress.phase == HopPhase::Air && progress.slipped);
    CHECK(SteerHop(plan, at(14.0f, 0.0f, true), params, 0.1f, 1, progress, steps) == HopOutcome::Failed);

    progress = HopProgress();
    CHECK(SteerHop(plan, at(-4.0f, -17.0f, true), params, Frame, HopTries, progress, steps) == HopOutcome::UnderWay);
    CHECK(SteerHop(plan, at(-4.0f, -19.0f, true), params, Frame, HopTries, progress, steps) == HopOutcome::Failed);

    constexpr float MostSeconds = 1.2f;
    progress = HopProgress();
    progress.phase = HopPhase::Settle;
    float seconds = 0.0f;
    HopOutcome outcome = HopOutcome::UnderWay;
    while (outcome == HopOutcome::UnderWay && seconds < HopSeconds) {
        seconds += Frame;
        outcome = SteerHop(plan, at(14.0f, Top, true), params, Frame, 1, progress, steps);
    }

    CHECK(outcome == HopOutcome::Landed && seconds > 1.0f && seconds < MostSeconds);
}

// The place to land on is at the ledge's very edge: the player goes on in and
// stands there, also when nobody leads it any more.
void TestHopLeavesLip() {
    constexpr float Top = 48.0f;
    // One unit of the hull of a player at x = 136 is over it.
    constexpr float Edge = 151.0f;
    constexpr float FarIn = 8.0f;
    for (const float frame : HopFrames) {
        Walker walker(BoxesMap({ { Edge, -100.0f, 350.0f, 100.0f, Top } }), WestStart);
        walker.params.frameSeconds = frame;
        const NavLink *link = HopUpTo(walker.graph, Top);
        if (link == nullptr) {
            return;
        }

        const HopTrip trip = TakeHop(walker, Vec3(250.0f, 0.0f, Top));
        CHECK(trip.landed);
        CHECK(walker.Feet().x > Edge - HullHalfWidth + FarIn && !walker.state.ducked);
        CHECK(StaysUp(walker, Top, 1.0f));
    }
}

// From a top hardly larger than the player on to another one.
void TestHopOnSmallTop() {
    constexpr float FirstTop = 50.0f;
    constexpr float SecondTop = 84.0f;
    constexpr std::size_t Hops = 2;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -20.0f, 190.0f, 20.0f, FirstTop },
        { 190.0f, -20.0f, 230.0f, 20.0f, SecondTop } });
    const Vec3 goal(210.0f, 0.0f, SecondTop);
    for (const float frame : HopFrames) {
        Walker walker(file, WestStart);
        walker.params.frameSeconds = frame;
        walker.route.SetGoal(goal);
        const float start = walker.time;
        while (walker.events.size() < Hops && walker.time < start + 12.0f) {
            walker.Frame();
        }

        CHECK(walker.events.size() == Hops);
        CHECK(std::all_of(walker.events.begin(), walker.events.end(),
            [](const bb_route_event &event) { return event.kind == BB_ROUTE_EVENT_LANDED; }));
        CHECK(StaysUp(walker, SecondTop, 0.5f));
    }
}

// Where the ledge is higher than the graph knows a player jumps twice and gives
// up; where the ground before it is lower than that, so that no jump gets up, it
// gives up without one.
void TestHopGivesUp() {
    constexpr float Known = 56.0f;
    constexpr float Higher = 70.0f;
    constexpr float Floor = 10.0f;
    constexpr float LongestSeconds = 4.5f;
    const TestBox floor = { 40.0f, -100.0f, 150.0f, 100.0f, Floor };
    for (const float frame : HopFrames) {
        for (const bool lower : { false, true }) {
            const float base = lower ? Floor : 0.0f;
            std::vector<TestBox> boxes = { { 150.0f, -100.0f, 350.0f, 100.0f, Known + base } };
            const std::vector<std::uint8_t> real =
                BoxesMap({ { 150.0f, -100.0f, 350.0f, 100.0f, lower ? Known + base : Higher } });
            if (lower) {
                boxes.push_back(floor);
            }

            Walker walker(BoxesMap(boxes), WestStart);
            std::string error;
            CHECK(walker.map.Load(real.data(), real.size(), error));
            const NavLink *link = HopUpTo(walker.graph, Known + base);
            if (link == nullptr) {
                return;
            }

            walker.params.frameSeconds = frame;
            walker.Place(Vec3(link->from.x - 16.0f, link->from.y, 0.0f));
            const HopTrip trip = TakeHop(walker, Vec3(250.0f, link->to.y, Known + base));
            CHECK(trip.failed && walker.events[0].cause == BB_ROUTE_CAUSE_TIME);
            CHECK(trip.seconds < LongestSeconds);
            CHECK(trip.jumps == (lower ? 0 : HopTries));
            if (walker.events.empty()) {
                continue;
            }

            // Of two jumps as high the first is told of, which came down on the floor
            // again. One that the route never asked for is no try.
            const bb_route_event &event = walker.events[0];
            const bb_route_attempt &attempt = event.attempt;
            CHECK(attempt.known == 1 && attempt.tries == trip.jumps);
            CHECK(Length(ToVec3(event.at) - walker.input.feet) < 0.01f);
            if (!lower) {
                CHECK(attempt.touched == 1);
                CHECK(std::fabs(attempt.took_off.z) < 1.0f && std::fabs(attempt.touch.z) < 1.0f);
                CHECK(attempt.rose > 30.0f && attempt.rose < Higher - 1.0f);
                CHECK(attempt.rest == BB_LONG_REST);
            }
        }
    }
}

// A bot that falls off the edge it lines up on has not tried the jump, and one that
// falls short over a gap tells where it came to stand below.
void TestAttemptFalls() {
    constexpr float Top = 100.0f;
    constexpr float Ledge = 140.0f;
    constexpr int MostFrames = 2000;
    // Without a stair nobody gets up there.
    constexpr float StairTop = 50.0f;
    const TestBox stair { 100.0f, -112.0f, 200.0f, -106.0f, StairTop };
    const std::vector<std::uint8_t> file = BoxesMap({ stair, { 200.0f, -100.0f, 280.0f, 100.0f, Top },
        { 280.0f, -100.0f, 380.0f, 100.0f, Ledge } });
    Walker walker(file, Vec3(220.0f, 0.0f, Top));
    walker.route.SetGoal(Vec3(330.0f, 0.0f, Ledge));
    for (int frame = 0; frame < MostFrames && !walker.output.steering; frame++) {
        walker.Frame();
    }

    CHECK(walker.output.steering && walker.events.empty());
    // It is pushed over the side as it lines up.
    constexpr float PushSpeed = 200.0f;
    bool fell = false;
    for (int frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
        walker.Update();
        walker.output.jump = false;
        walker.output.moveYaw = 90.0f;
        walker.output.moveSpeed = fell ? 0.0f : PushSpeed;
        walker.Move();
        fell = fell || !walker.state.onGround;
    }

    CHECK(fell && walker.events.size() == 1);
    if (!walker.events.empty()) {
        CHECK(walker.events[0].kind == BB_ROUTE_EVENT_FAILED && walker.events[0].attempt.known == 1);
        CHECK(walker.events[0].attempt.tries == 0);
    }

    // Over a gap at half its speed.
    constexpr float FarTop = 152.0f;
    Walker walked(BoxesMap({ stair, { 200.0f, -100.0f, 280.0f, 100.0f, Top },
                      { 376.0f, -100.0f, 480.0f, 100.0f, FarTop } }),
        Vec3(220.0f, 0.0f, Top));
    walked.route.SetGoal(Vec3(430.0f, 0.0f, FarTop));
    bool missed = false;
    for (int frame = 0; frame < MostFrames && !missed; frame++) {
        walked.Update();
        if (!walked.state.onGround) {
            walked.output.moveSpeed = 0.0f;
            walked.state.velocity.x = std::min(walked.state.velocity.x, 100.0f);
        }

        walked.Move();
        missed = !walked.events.empty();
    }

    CHECK(missed);
    if (missed) {
        const bb_route_event &event = walked.events[0];
        CHECK(event.kind == BB_ROUTE_EVENT_FAILED && event.move == static_cast<int>(NavMove::Gap));
        CHECK(event.attempt.tries == 1 && event.attempt.touched == 1);
        CHECK(std::fabs(event.attempt.took_off.z - Top) < 1.0f && event.attempt.touch.z < 1.0f);
    }
}

// How many hops of a graph that lead this high nobody landed.
std::size_t UnfitHops(const NavGraph &graph, float top) {
    std::size_t count = 0;
    for (const NavNode &area : graph.Areas()) {
        count += static_cast<std::size_t>(
            std::count_if(area.links.begin(), area.links.end(), [top](const NavLink &link) {
                return IsHop(link.move) && std::fabs(link.to.z - top) < 1.0f && link.seconds >= HopUnfitSeconds;
            }));
    }

    return count;
}

// The graph tries its hops: it leaves out those nobody lands if there is another
// way, and else says that they cost much.
void TestHopsTested() {
    constexpr float Top = 56.0f;
    constexpr float Third = 16.0f;
    const TestBox box = { 150.0f, -100.0f, 350.0f, 100.0f, Top };
    const std::vector<std::uint8_t> alone = BoxesMap({ box });
    const std::vector<std::uint8_t> withStair = BoxesMap({ box, { 150.0f, 100.0f, 350.0f, 140.0f, 3.0f * Third },
        { 150.0f, 140.0f, 350.0f, 180.0f, 2.0f * Third }, { 150.0f, 180.0f, 350.0f, 220.0f, Third } });
    // Players that cannot steer in the air stay below any ledge they touch.
    NavBuildParams stiff;
    stiff.movement.airAccelerate = 0.0f;
    const Vec3 goal(250.0f, 0.0f, Top);
    const NavAbility ability = NavAbility::From(MovementParams());
    const Walker kept(alone, WestStart, false, stiff);
    const NavHopCounts &counts = kept.graph.HopCounts();
    CHECK(counts.never > 0 && counts.always == 0 && counts.sometimes == 0 && counts.erased == 0);
    CHECK(UnfitHops(kept.graph, Top) == static_cast<std::size_t>(counts.never));
    std::vector<NavStep> path;
    CHECK(kept.graph.FindPath(WestStart, goal, ability, path));
    CHECK(std::any_of(path.begin(), path.end(), [](const NavStep &step) { return step.move == NavMove::CrouchJump; }));

    const Walker erased(withStair, WestStart, false, stiff);
    CHECK(erased.graph.HopCounts().never > 0);
    CHECK(erased.graph.HopCounts().erased == erased.graph.HopCounts().never);
    CHECK(UnfitHops(erased.graph, Top) == 0);
    CHECK(erased.graph.FindPath(WestStart, goal, ability, path));
    CHECK(std::none_of(path.begin(), path.end(), [](const NavStep &step) { return IsHop(step.move); }));

    // Who can steer lands them all, and the link costs what that takes.
    const Walker usual(alone, WestStart);
    CHECK(usual.graph.HopCounts().always > 0 && usual.graph.HopCounts().never == 0);
    const NavLink *link = HopUpTo(usual.graph, Top);
    CHECK(link != nullptr && link->seconds > 0.5f && link->seconds < 2.0f);
    CHECK(link != nullptr && NavGraph::LinkSeconds(*link, ability) == link->seconds);

    // Without frames to spend nothing is tried, and with too few not all.
    NavBuildParams poor;
    poor.hopFrameBudget = 0;
    const Walker untried(alone, WestStart, false, poor);
    CHECK(untried.graph.HopCounts().frames == 0 && untried.graph.HopCounts().always == 0);
    for (const NavNode &area : untried.graph.Areas()) {
        CHECK(std::all_of(area.links.begin(), area.links.end(),
            [](const NavLink &hop) { return hop.seconds == 0.0f; }));
    }

    poor.hopFrameBudget = usual.graph.HopCounts().frames / 2;
    const Walker some(alone, WestStart, false, poor);
    CHECK(some.graph.HopCounts().frames <= poor.hopFrameBudget);
    CHECK(some.graph.HopCounts().always > 0 && some.graph.HopCounts().always < usual.graph.HopCounts().always);

    // Beside the ramp every hop starts where it is high enough. The same map makes
    // the same graph.
    const Walker ramp(RampMap(), WestStart);
    const NavLink *up = HopUpTo(ramp.graph, BesideRampTop);
    CHECK(up != nullptr && up->rise + HopSpare < HopReach(MovementParams(), 0.0f, true) && up->seconds < 2.0f);
    const Walker again(RampMap(), WestStart);
    CHECK(Contents(ramp.graph) == Contents(again.graph));
}

// Of the places for a hop the graph takes one beside a learned way, where nobody who
// jumps up stands before one that comes running along that.
void TestHopsBesideWay() {
    constexpr float Top = 32.0f;
    static constexpr float Beside = 48.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -120.0f, 350.0f, 120.0f, Top } });
    const auto hopsInWay = [](const NavGraph &graph) {
        int count = 0;
        for (const NavNode &area : graph.Areas()) {
            count += static_cast<int>(std::count_if(area.links.begin(), area.links.end(), [](const NavLink &link) {
                return IsHop(link.move) && link.to.x > link.from.x && link.from.x < 150.0f
                    && std::fabs(link.from.y) < Beside;
            }));
        }

        return count;
    };
    const Walker without(file, WestStart);
    CHECK(hopsInWay(without.graph) > 0);

    NavBuildParams build;
    NavWay way;
    way.takeoff = Vec3(100.0f, 0.0f, 0.0f);
    way.landing = Vec3(220.0f, 0.0f, Top);
    way.style = WayStyle::JumpDuck;
    build.ways = { way };
    const Walker with(file, WestStart, false, build);
    CHECK(hopsInWay(with.graph) == 0);
    CHECK(HopUpTo(with.graph, Top) != nullptr);
    // One on another floor is in nobody's way.
    build.ways[0].takeoff.z = 200.0f;
    const Walker above(file, WestStart, false, build);
    CHECK(hopsInWay(above.graph) == hopsInWay(without.graph));
}

// A learned way that runs up in the way of another one costs more than a hop to the same
// place; one that nobody else runs through costs what it takes.
void TestWayInWay() {
    constexpr float Top = 32.0f;
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, -120.0f, 350.0f, 120.0f, Top } });
    NavWay over;
    over.takeoff = Vec3(100.0f, 0.0f, 0.0f);
    over.landing = Vec3(220.0f, 0.0f, Top);
    over.style = WayStyle::JumpDuck;
    NavWay across = over;
    across.takeoff = Vec3(126.0f, 20.0f, 0.0f);
    across.runUp = 24.0f;
    across.landing = Vec3(170.0f, 36.0f, Top);
    // What that way costs, and the dearest hop between its areas.
    struct Costs {
        float way = 0.0f;
        float hop = 0.0f;
    };
    const auto costs = [&](const std::vector<NavWay> &ways) {
        NavBuildParams build;
        build.ways = ways;
        const Walker walker(file, WestStart, false, build);
        CHECK(walker.graph.Ways().size() == ways.size());
        const NavAbility ability = NavAbility::From(MovementParams());
        Costs found;
        for (const NavNode &area : walker.graph.Areas()) {
            const auto way = std::find_if(area.links.begin(), area.links.end(), [&across](const NavLink &link) {
                return link.move == NavMove::Way && Length2D(link.to - across.landing) == 0.0f;
            });
            if (way == area.links.end()) {
                continue;
            }

            found.way = NavGraph::LinkSeconds(*way, ability);
            for (const NavLink &link : area.links) {
                if (IsHop(link.move) && link.target == way->target) {
                    found.hop = std::max(found.hop, NavGraph::LinkSeconds(link, ability));
                }
            }
        }

        return found;
    };
    const Costs alone = costs({ across });
    CHECK(alone.way > 0.0f && alone.hop > alone.way);
    const Costs both = costs({ over, across });
    CHECK(both.hop > 0.0f && both.way > both.hop);
}

// Where players fall otherwise than usual nothing is known of the hops: none is tried
// and none left out. Nor is one left out that nobody lands but that is the only way back
// out of a pit.
void TestHopsKept() {
    constexpr float Top = 56.0f;
    constexpr float Third = 16.0f;
    constexpr float Low = 400.0f;
    const TestBox stairs[] = { { 150.0f, 200.0f, 350.0f, 240.0f, 3.0f * Third },
        { 150.0f, 240.0f, 350.0f, 280.0f, 2.0f * Third }, { 150.0f, 280.0f, 350.0f, 320.0f, Third } };
    const std::vector<std::uint8_t> file = BoxesMap({ { 150.0f, 100.0f, 350.0f, 200.0f, Top },
        { 150.0f, -200.0f, 350.0f, -100.0f, Top }, { 100.0f, -200.0f, 150.0f, 200.0f, Top },
        { 350.0f, -200.0f, 400.0f, 200.0f, Top }, stairs[0], stairs[1], stairs[2] });
    NavBuildParams params;
    params.movement.gravity = Low;
    const Walker light(file, WestStart, false, params);
    const NavHopCounts &counts = light.graph.HopCounts();
    CHECK(counts.frames == 0 && counts.always == 0 && counts.sometimes == 0 && counts.never == 0);
    CHECK(counts.erased == 0);
    CHECK(std::any_of(light.graph.Areas().begin(), light.graph.Areas().end(), [](const NavNode &area) {
        return std::any_of(area.links.begin(), area.links.end(), [](const NavLink &link) { return IsHop(link.move); });
    }));

    NavBuildParams stiff;
    stiff.movement.airAccelerate = 0.0f;
    const Walker pit(file, WestStart, false, stiff);
    CHECK(pit.graph.HopCounts().erased > 0 && pit.graph.HopCounts().erased < pit.graph.HopCounts().never);
    const NavAbility ability = NavAbility::From(MovementParams());
    std::vector<NavStep> path;
    CHECK(pit.graph.FindPath(Vec3(250.0f, 0.0f, 0.0f), WestStart, ability, path));
    CHECK(std::any_of(path.begin(), path.end(), [](const NavStep &step) { return IsHop(step.move); }));
}

// What a path costs up to its goal, without the rests between its hops and what
// those are.
struct PathCost {
    float seconds = 0.0f;
    float rests = 0.0f;
    int hops = 0;
};

PathCost CostOf(const NavGraph &graph, const Vec3 &start, const Vec3 &goal) {
    const NavAbility ability = NavAbility::From(MovementParams());
    std::vector<NavStep> path;
    CHECK(graph.FindPath(start, goal, ability, path));
    PathCost cost;
    Vec3 place = start;
    const NavLink *into = nullptr;
    for (const NavStep &step : path) {
        const NavNode &node = graph.Areas()[static_cast<std::size_t>(step.key.area)];
        const NavLink &link = node.links[static_cast<std::size_t>(step.key.link)];
        cost.seconds += Length(step.from - place) / ability.walkSpeed + NavGraph::LinkSecondsFrom(node, link, ability);
        cost.rests += into != nullptr ? NavGraph::RestSeconds(*into, link, ability) : 0.0f;
        cost.hops += IsHop(link.move) ? 1 : 0;
        into = &link;
        place = step.to;
    }

    cost.seconds += Length(goal - place) / ability.walkSpeed;
    return cost;
}

// A second high hop right after a first one costs the rest between them too: a
// stair that is quicker than that, but not without the rest, is taken.
void TestPlanCountsRest() {
    constexpr float Rise = 58.0f;
    constexpr float Third = 16.0f;
    constexpr int Steps = 7;
    std::vector<TestBox> boxes = { { 150.0f, -40.0f, 200.0f, 40.0f, Rise },
        { 200.0f, -40.0f, 300.0f, 40.0f, 2.0f * Rise } };
    const Walker hops(BoxesMap(boxes), WestStart);
    for (int step = 0; step < Steps; step++) {
        constexpr float Depth = 24.0f;
        const float near = 40.0f + Depth * static_cast<float>(step);
        boxes.push_back({ 200.0f, near, 300.0f, near + Depth, 2.0f * Rise - Third * static_cast<float>(step + 1) });
    }

    const Walker stairs(BoxesMap(boxes), WestStart);
    const Vec3 start(60.0f, -30.0f, 0.0f);
    const Vec3 goal(250.0f, 0.0f, 2.0f * Rise);
    const PathCost over = CostOf(hops.graph, start, goal);
    CHECK(over.hops == 2);
    // The two are a few steps apart, and the flight counts.
    const float rest = HopRestSeconds(MovementParams(), Rise);
    CHECK(over.rests > 0.3f && over.rests < rest - 0.5f);
    const PathCost around = CostOf(stairs.graph, start, goal);
    CHECK(around.hops == 0 && around.rests == 0.0f);
    CHECK(over.seconds < around.seconds && around.seconds < over.seconds + over.rests);

    // After a drop or a walk a player is rested, and a low hop needs no rest.
    NavLink first;
    first.move = NavMove::CrouchJump;
    first.rise = Rise;
    NavLink second = first;
    const NavAbility ability = NavAbility::From(MovementParams());
    CHECK(NavGraph::RestSeconds(first, second, ability) > 0.3f);
    second.rise = 40.0f;
    CHECK(NavGraph::RestSeconds(first, second, ability) == 0.0f);
    second.rise = Rise;
    second.from = Vec3(250.0f, 0.0f, 0.0f);
    CHECK(NavGraph::RestSeconds(first, second, ability) == 0.0f);
    second.from = Vec3();
    for (const NavMove move : { NavMove::Walk, NavMove::Drop, NavMove::Ladder, NavMove::Way }) {
        first.move = move;
        CHECK(NavGraph::RestSeconds(first, second, ability) == 0.0f);
    }
}

// How high a jump gets is what the simulated player gets, whatever is left of
// its last one.
void TestHopReach() {
    constexpr float Tolerance = 1.0f;
    const std::vector<std::uint8_t> file = BoxesMap({});
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    const MovementParams params;
    const PlayerMover mover(map, params);
    for (const float staminaMs : { 0.0f, 650.0f, 1315.0f }) {
        for (const bool ducks : { false, true }) {
            PlayerMoveState state = mover.Stand(WestStart);
            state.staminaMs = staminaMs;
            float highest = 0.0f;
            for (int frame = 0; frame < 100; frame++) {
                MoveInput input;
                input.jump = frame == 0;
                input.duck = ducks && frame > 0;
                mover.Step(state, input);
                highest = std::max(highest, PlayerMover::FeetZ(state));
            }

            CHECK(std::fabs(HopReach(params, staminaMs, ducks) - highest) < Tolerance);
        }
    }

    // The rest is as long as the reach needs, never negative, and all of it for
    // what no jump reaches. Where nobody tires or falls there is none.
    for (const float rise : { 45.0f, 50.0f, 55.0f, 60.0f }) {
        const float rest = HopRestSeconds(params, rise);
        CHECK(rest > 0.0f);
        CHECK(std::fabs(HopReach(params, 1315.789f - rest * 1000.0f, true) - rise - HopSpare) < 0.1f);
    }

    CHECK(HopRestSeconds(params, 30.0f) == 0.0f && HopRestSeconds(params, -100.0f) == 0.0f);
    CHECK(std::fabs(HopRestSeconds(params, 100.0f) - 1.3158f) < 0.001f);
    MovementParams tireless;
    tireless.stamina = false;
    CHECK(HopRestSeconds(tireless, 60.0f) == 0.0f);
    CHECK(HopReach(tireless, 1315.0f, false) == HopReach(params, 0.0f, false));
    MovementParams weightless;
    weightless.gravity = 0.0f;
    CHECK(HopRestSeconds(weightless, 60.0f) == 0.0f && std::isinf(HopReach(weightless, 0.0f, false)));
}

// The map that the file of TestWayFile is for.
constexpr std::uint32_t WayFileCrc = 0x1234ABCDu;

void TestWayFile() {
    constexpr std::uint32_t Crc = WayFileCrc;
    constexpr std::size_t HeaderBytes = 64;
    constexpr std::size_t WayBytes = 40;
    constexpr std::size_t VersionAt = 8;
    constexpr std::size_t CountAt = 16;
    // Within the second way.
    constexpr std::size_t SecondWay = HeaderBytes + WayBytes;
    constexpr std::size_t LandingAt = SecondWay + 12;
    constexpr std::size_t RunUpAt = SecondWay + 24;
    constexpr std::size_t SpeedAt = SecondWay + 28;
    constexpr std::size_t StyleAt = SecondWay + 32;
    std::vector<NavWay> ways = { WayOver(), WayOver() };
    ways[1].style = WayStyle::JumpDuck;
    ways[1].runUp = 24.0f;
    ways[1].minSpeed = 180.0f;
    ways[1].people = 60;
    const std::vector<std::uint8_t> file = SerializeWays(Crc, 200, ways);
    CHECK(file.size() == HeaderBytes + 2 * WayBytes);
    CHECK(std::memcmp(file.data(), "BBWAYS\0", VersionAt) == 0);
    std::vector<NavWay> read;
    std::string error;
    CHECK(LoadWays(file.data(), file.size(), Crc, read, error));
    CHECK(read.size() == 2 && SerializeWays(Crc, 200, read) == file);
    CHECK(read.size() == 2 && read[1].people == 60 && read[1].style == WayStyle::JumpDuck
        && read[1].minSpeed == 180.0f && read[1].runUp == 24.0f && SamePoint(read[1].landing, ways[1].landing));

    // Refused as a whole, with nothing read and a reason.
    const auto refuses = [&](const std::vector<std::uint8_t> &data, std::uint32_t crc = WayFileCrc) {
        std::vector<NavWay> none = ways;
        std::string reason;
        return !LoadWays(data.data(), data.size(), crc, none, reason) && none.empty() && !reason.empty();
    };
    CHECK(refuses(file, Crc + 1));
    CHECK(refuses(std::vector<std::uint8_t>(file.begin(), file.end() - 1)));
    CHECK(refuses(std::vector<std::uint8_t>(file.begin(), file.begin() + HeaderBytes - 1)));
    std::vector<std::uint8_t> changed = file;
    changed.push_back(0);
    CHECK(refuses(changed));
    CHECK(!LoadWays(nullptr, 0, Crc, read, error) && read.empty());
    const auto refusesWord = [&](std::size_t place, std::uint32_t value) {
        std::vector<std::uint8_t> bytes = file;
        for (std::size_t index = 0; index < sizeof(value); index++) {
            constexpr std::size_t ByteBits = 8;
            bytes[place + index] = static_cast<std::uint8_t>(value >> (index * ByteBits));
        }

        return refuses(bytes);
    };
    CHECK(refusesWord(0, 0));
    CHECK(refusesWord(VersionAt, 2));
    CHECK(refusesWord(CountAt, 0));
    CHECK(refusesWord(CountAt, 0xFFFFFFFFu));
    CHECK(refusesWord(LandingAt, BitsOf(std::numeric_limits<float>::quiet_NaN())));
    CHECK(refusesWord(LandingAt, BitsOf(std::numeric_limits<float>::infinity())));
    CHECK(refusesWord(LandingAt, BitsOf(40000.0f)));
    CHECK(refusesWord(SecondWay, BitsOf(-40000.0f)));
    CHECK(refusesWord(RunUpAt, BitsOf(0.0f)));
    CHECK(refusesWord(RunUpAt, BitsOf(49.0f)));
    CHECK(refusesWord(RunUpAt, BitsOf(std::numeric_limits<float>::quiet_NaN())));
    CHECK(refusesWord(SpeedAt, BitsOf(0.5f)));
    CHECK(refusesWord(SpeedAt, BitsOf(251.0f)));
    CHECK(refusesWord(StyleAt, 3));
    CHECK(!refusesWord(StyleAt, 2));

    // As many as fit, and one more.
    CHECK(!refuses(SerializeWays(Crc, 1, std::vector<NavWay>(MaxNavWays, WayOver()))));
    CHECK(refuses(SerializeWays(Crc, 1, std::vector<NavWay>(MaxNavWays + 1, WayOver()))));
    CHECK(refuses(SerializeWays(Crc, 1, {})));
}

// How a player crossed a way.
struct WayTrip {
    bool arrived = false;
    // How often the route moved it over the way.
    int landed = 0;
    // The slowest it was from the way's begin to the jump, and how near the
    // start it then was.
    float slowest = std::numeric_limits<float>::infinity();
    float stoppedFrom = 0.0f;
    // Whether the route let it duck on the way.
    bool ducked = false;
};

WayTrip CrossWay(Walker &walker, const Vec3 &goal, const Vec3 &velocity) {
    constexpr int MostFrames = 600;
    WayTrip trip;
    walker.flags = BB_MOVEMENT_WAYS;
    walker.state.velocity = velocity;
    walker.route.SetGoal(goal);
    bool jumped = false;
    for (int frame = 0; frame < MostFrames && !(trip.arrived && !walker.events.empty()); frame++) {
        walker.Update();
        const float speed = Length2D(walker.state.velocity);
        if (walker.output.steering && !jumped && speed < trip.slowest) {
            trip.slowest = speed;
            trip.stoppedFrom = Length2D(walker.Feet() - walker.graph.Ways()[0].start);
        }

        trip.ducked = trip.ducked || (walker.output.steering && walker.output.duck);
        jumped = jumped || walker.output.jump;
        walker.Move();
        trip.arrived = trip.arrived || walker.At(goal);
    }

    for (const bb_route_event &event : walker.events) {
        const bool landed = event.kind == BB_ROUTE_EVENT_LANDED && event.move == static_cast<int>(NavMove::Way);
        trip.landed += landed ? 1 : 0;
    }

    return trip;
}

// A gap that lies in none of the generator's directions: no way over it but the
// learned one, which a player crosses from everywhere around.
void TestLearnedWay() {
    constexpr int Directions = 8;
    constexpr float Around = 46.0f;
    constexpr float RunUpFrom = 64.0f;
    const std::vector<std::uint8_t> file = BoxesMap(WayBoxes(), {}, WaySpawn);
    const Vec3 middle(WestMiddle[0], WestMiddle[1], WayTop);
    const Vec3 goal = AlongWay(WayGap + WestHalf[0]);
    const Vec3 along(std::cos(WayTurn), std::sin(WayTurn), 0.0f);
    const Vec3 across(-along.y, along.x, 0.0f);
    std::vector<NavStep> path;
    NavAbility ability = NavAbility::From(MovementParams());
    ability.ways = true;
    const Walker without(file, middle);
    CHECK(without.graph.Ways().empty() && !without.graph.FindPath(middle, goal, ability, path));

    NavBuildParams build;
    build.ways = { WayOver() };
    const Walker with(file, middle, false, build);
    CHECK(with.graph.Ways().size() == 1);
    if (with.graph.Ways().size() != 1) {
        return;
    }

    const WayPlan plan = with.graph.Ways()[0];
    CHECK(plan.runsIn && !plan.crouched);
    CHECK(Length2D(plan.start - AlongWay(WayTakeoff - plan.way.runUp)) < 0.1f);
    CHECK(with.graph.FindPath(middle, goal, ability, path));
    const auto way =
        std::find_if(path.begin(), path.end(), [](const NavStep &step) { return step.move == NavMove::Way; });
    CHECK(way != path.end() && SamePoint(way->from, plan.start) && SamePoint(way->to, plan.way.landing));
    ability.ways = false;
    CHECK(!with.graph.FindPath(middle, goal, ability, path));

    for (int index = 0; index < Directions; index++) {
        const float angle = static_cast<float>(index) / static_cast<float>(Directions) * 360.0f / DegreesPerRadian;
        const Vec3 aside(std::cos(angle), std::sin(angle), 0.0f);
        for (const float speed : { 0.0f, MovementParams().maxSpeed }) {
            Walker walker(file, plan.start + aside * Around, false, build);
            const WayTrip trip = CrossWay(walker, goal, aside * -speed);
            CHECK(trip.arrived && trip.landed == 1);
        }
    }

    // Ground all round the start leaves room to begin beside it. One that stands
    // farther off gets going with all it has, as a slow one creeps near an edge,
    // and brakes where it is quick.
    CHECK(with.graph.Ways()[0].reach > WayStartReach);
    constexpr float Off = 32.0f;
    constexpr float NearOff = 6.0f;
    constexpr float QuickSpeed = 120.0f;
    const float maxSpeed = MovementParams().maxSpeed;
    WayProgress progress;
    WaySteps steps;
    CHECK(SteerWay(plan, plan.start + across * Off, Vec3(), true, maxSpeed, progress, steps)
        == WayOutcome::UnderWay);
    CHECK(!progress.running && !steps.jump && steps.speed == maxSpeed);
    CHECK(SteerWay(plan, plan.start + across * NearOff, across * -QuickSpeed, true, maxSpeed, progress, steps)
        == WayOutcome::UnderWay);
    CHECK(!progress.running && steps.speed < QuickSpeed);

    // It runs through where it comes along the way, and slows down first where
    // it comes across it.
    constexpr float RunSpeed = 200.0f;
    constexpr float StopSpeed = 70.0f;
    // How far one still slides when it is where it may stop.
    constexpr float StopSlide = 8.0f;
    // One that has the start before it, or is near enough, only slows down so far.
    constexpr float SlowSpeed = 100.0f;
    Walker runner(file, plan.start - along * RunUpFrom, false, build);
    const WayTrip run = CrossWay(runner, goal, along * MovementParams().maxSpeed);
    CHECK(run.arrived && run.landed == 1 && run.slowest >= RunSpeed);
    Walker crosser(file, plan.start + across * RunUpFrom, false, build);
    const WayTrip turn = CrossWay(crosser, goal, across * -MovementParams().maxSpeed);
    CHECK(turn.arrived && turn.landed == 1 && turn.slowest <= SlowSpeed
        && turn.stoppedFrom <= with.graph.Ways()[0].reach + StopSlide);

    // One that comes along it too near the takeoff has not the whole run-up.
    Walker late(file, plan.start + along * RunUpFrom * 0.5f, false, build);
    const WayTrip back = CrossWay(late, goal, along * 120.0f);
    CHECK(back.arrived && back.landed == 1 && back.slowest <= StopSpeed);

    // Where the ground about the start is for ducking, but not the start itself,
    // it runs up as it was checked.
    Walker low(file, plan.start, false, build);
    for (const NavNode &area : low.graph.Areas()) {
        const_cast<NavNode &>(area).flags |= NavCrouchOnly;
    }

    const WayTrip upright = CrossWay(low, goal, Vec3());
    CHECK(upright.arrived && upright.landed == 1 && !upright.ducked);

    // A block by the line that a run a little across it meets: it stops, too.
    std::vector<TestBox> boxes = WayBoxes();
    constexpr float BlockHalf[2] = { 16.0f, 10.0f };
    constexpr float BlockTop = 200.0f;
    const Vec3 block = AlongWay(-24.0f, 33.0f);
    boxes.push_back({ block.x - BlockHalf[0], block.y - BlockHalf[1], block.x + BlockHalf[0], block.y + BlockHalf[1],
        BlockTop, WayTurn });
    Walker narrow(BoxesMap(boxes, {}, WaySpawn), plan.start - along * RunUpFrom, false, build);
    CHECK(narrow.graph.Ways().size() == 1);
    if (narrow.graph.Ways().size() == 1) {
        CHECK(!narrow.graph.Ways()[0].runsIn);
        const WayTrip stop = CrossWay(narrow, goal, along * MovementParams().maxSpeed);
        CHECK(stop.arrived && stop.landed == 1 && stop.slowest <= SlowSpeed);
    }
}

// The audit's search for a run-up: as long as it may be and the slowest speed
// that still crosses, and shorter where there is no room for that.
void TestRunUp() {
    Bsp map;
    std::string error;
    std::vector<std::uint8_t> file = BoxesMap(WayBoxes(), {}, WaySpawn);
    CHECK(map.Load(file.data(), file.size(), error));
    NavWay way = WayOver();
    way.runUp = 1.0f;
    CHECK(FindRunUp(map, way) && way.runUp == WayRunUp && way.minSpeed >= 150.0f && way.minSpeed < WaySpeed);
    way.style = WayStyle::WalkOff;
    CHECK(!FindRunUp(map, way));

    // On a post there is ground only for the shorter one; and at no speed for
    // one that begins in the air.
    constexpr float PostHalf = 8.0f;
    const Vec3 post = AlongWay(-PostHalf);
    std::vector<TestBox> boxes = WayBoxes();
    boxes[0] = { post.x - PostHalf, post.y - PostHalf, post.x + PostHalf, post.y + PostHalf, WayTop, WayTurn };
    file = BoxesMap(boxes);
    CHECK(map.Load(file.data(), file.size(), error));
    way = WayOver();
    CHECK(FindRunUp(map, way) && way.runUp == WayRunUp * 0.5f);
    way = WayOver(WayGap * 0.5f + WayRunUp, WayLanding);
    CHECK(!FindRunUp(map, way));

    // Up and far, it works from the start and close around it only.
    constexpr float FarGap = 160.0f;
    constexpr float Rise = 20.0f;
    file = BoxesMap(WayBoxes(-Rise, FarGap), {}, WaySpawn);
    CHECK(map.Load(file.data(), file.size(), error));
    way = WayOver(WayTakeoff, FarGap + WayLanding - WayGap, WayTop + Rise);
    way.style = WayStyle::JumpDuck;
    WayPlan plan;
    float seconds = 0.0f;
    int frameBudget = WayFrameBudget;
    CHECK(CheckWay(map, way, plan, seconds, frameBudget) && plan.reach == WayStartReach);
}

// A run-up under a ceiling that only a ducking player fits below: it starts
// ducked and stays so until it lands.
void TestDuckedRunUp() {
    constexpr float Lower = 60.0f;
    constexpr float Headroom = 60.0f;
    constexpr float CeilingHalf = 12.0f;
    const Vec3 start = AlongWay(WayTakeoff - WayRunUp);
    const TestBrush ceiling { { start.x - CeilingHalf, start.y - CeilingHalf, WayTop + Headroom },
        { start.x + CeilingHalf, start.y + CeilingHalf, WayTop + Headroom + 8.0f }, "func_wall", "" };
    const std::vector<std::uint8_t> file = BoxesMap(WayBoxes(Lower), { ceiling }, WaySpawn);
    NavWay way = WayOver(WayTakeoff, WayGap, WayTop - Lower);
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    WayPlan plan;
    float seconds = 0.0f;
    int frameBudget = WayFrameBudget;
    CHECK(CheckWay(map, way, plan, seconds, frameBudget) && plan.crouched);
    WayProgress progress;
    WaySteps steps;
    CHECK(SteerWay(plan, plan.start, Vec3(), true, WaySpeed, progress, steps) == WayOutcome::UnderWay && steps.duck);

    NavBuildParams build;
    build.ways = { way };
    Walker walker(file, plan.start, true, build);
    CHECK(walker.graph.Ways().size() == 1);
    if (walker.graph.Ways().size() == 1) {
        const WayTrip trip = CrossWay(walker, AlongWay(WayGap + WestHalf[0], 0.0f, WayTop - Lower), Vec3());
        CHECK(trip.arrived && trip.landed == 1 && trip.ducked);
    }
}

// A check takes its frames from what is left for the map's ways, and once that is
// used up, no more ways are taken.
void TestWayBudget() {
    constexpr float Lower = 100.0f;
    const std::vector<std::uint8_t> file = BoxesMap(WayBoxes(Lower), {}, WaySpawn);
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavWay way = WayOver(WayTakeoff, WayLanding, WayTop - Lower);
    CHECK(FindRunUp(map, way));
    WayPlan plan;
    float seconds = 0.0f;
    int frameBudget = WayFrameBudget;
    CHECK(CheckWay(map, way, plan, seconds, frameBudget));
    const int needed = WayFrameBudget - frameBudget;
    CHECK(needed > 0 && needed * static_cast<int>(MaxNavWays) > WayFrameBudget);
    frameBudget = needed;
    CHECK(!CheckWay(map, way, plan, seconds, frameBudget) && frameBudget == 0);
    frameBudget = needed + 1;
    CHECK(CheckWay(map, way, plan, seconds, frameBudget) && frameBudget == 1);

    NavBuildParams build;
    build.ways.assign(MaxNavWays, way);
    NavGraph graph;
    graph.Build(map, build);
    CHECK(static_cast<int>(graph.Ways().size()) == (WayFrameBudget - 1) / needed);
}

// Ways the map does not bear out are left out, and leave nothing behind.
void TestWaysLeftOut() {
    struct Case {
        const char *what;
        std::vector<TestBox> boxes;
        NavWay way;
    };
    constexpr float WallTop = 250.0f;
    constexpr float FarGap = 300.0f;
    // One up 80 units, under the room's ceiling.
    constexpr float LowTop = 100.0f;
    constexpr float HighTop = 180.0f;
    std::vector<TestBox> stairs = WayBoxes();
    stairs[0].top = LowTop;
    stairs[1].top = HighTop;
    NavWay up = WayOver();
    up.takeoff.z = LowTop;
    up.landing.z = HighTop;
    up.style = WayStyle::JumpDuck;
    const Vec3 wall = AlongWay(WayGap * 0.5f);
    std::vector<TestBox> walled = WayBoxes();
    walled.push_back({ wall.x - 4.0f, wall.y - 200.0f, wall.x + 4.0f, wall.y + 200.0f, WallTop, WayTurn });
    NavWay far;
    far.takeoff = Vec3(140.0f, 0.0f, WayTop);
    far.landing = Vec3(140.0f + FarGap, 0.0f, WayTop);
    far.style = WayStyle::Jump;
    NavWay flat;
    flat.takeoff = Vec3(-300.0f, -300.0f, 0.0f);
    flat.landing = Vec3(-250.0f, -300.0f, 0.0f);
    NavWay straightUp = WayOver();
    straightUp.landing = straightUp.takeoff + Vec3(0.5f, 0.0f, 0.0f);
    NavWay slow = WayOver();
    slow.minSpeed = 20.0f;
    // Down so far that landing takes health, the height of the jump included.
    constexpr float HurtingDrop = 120.0f;
    constexpr float HarmlessDrop = 100.0f;
    // So far that it only lands from the very start of its run-up, not from all
    // places a bot may begin at.
    constexpr float BarelyGap = 176.0f;
    constexpr float WellGap = 170.0f;
    constexpr float BarelyDrop = 20.0f;
    const auto over = [&](float gap) {
        return WayOver(WayTakeoff, gap + WayLanding - WayGap, WayTop - BarelyDrop);
    };
    // Jumped at the last moment, so that a server's longer frames make it late.
    constexpr float LateTakeoff = 12.0f;
    constexpr float LateGap = 157.0f;
    constexpr float EarlyGap = 153.0f;
    const auto late = [&](float gap) {
        return WayOver(LateTakeoff, gap + WayLanding - WayGap, WayTop);
    };
    const std::vector<Case> cases = {
        { "for short frames only", WayBoxes(0.0f, LateGap), late(LateGap) },
        { "that barely lands", WayBoxes(BarelyDrop, BarelyGap), over(BarelyGap) },
        { "that hurts", WayBoxes(HurtingDrop), WayOver(WayTakeoff, WayLanding, WayTop - HurtingDrop) },
        { "too long", { { 60.0f, -60.0f, 140.0f, 60.0f, WayTop }, { 440.0f, -60.0f, 496.0f, 60.0f, WayTop } }, far },
        { "too high", stairs, up },
        { "through a wall", walled, WayOver() },
        { "from the air", WayBoxes(), WayOver(WayGap + 2.0f, WayGap + 62.0f) },
        { "in one area", WayBoxes(), flat },
        { "without a direction", WayBoxes(), straightUp },
        { "slower than it can be crossed", WayBoxes(), slow },
    };
    for (const Case &test : cases) {
        const std::vector<std::uint8_t> file = BoxesMap(test.boxes, {}, WaySpawn);
        const Vec3 start(WestMiddle[0], WestMiddle[1], WayTop);
        const Walker plain(file, start);
        NavBuildParams build;
        build.ways = { test.way };
        const Walker given(file, start, false, build);
        const bool same = given.graph.Ways().empty() && Contents(given.graph) == Contents(plain.graph);
        if (!same) {
            std::fprintf(stderr, "a way %s was taken\n", test.what);
        }

        CHECK(same);
    }

    // A good one after them is still taken.
    NavBuildParams build;
    build.ways = { flat, slow, WayOver(), straightUp };
    const Walker mixed(BoxesMap(WayBoxes(), {}, WaySpawn), Vec3(), false, build);
    CHECK(mixed.graph.Ways().size() == 1);
    build.ways = { WayOver(WayTakeoff, WayLanding, WayTop - HarmlessDrop) };
    const Walker down(BoxesMap(WayBoxes(HarmlessDrop), {}, WaySpawn), Vec3(), false, build);
    CHECK(down.graph.Ways().size() == 1);
    build.ways = { over(WellGap) };
    const Walker well(BoxesMap(WayBoxes(BarelyDrop, WellGap), {}, WaySpawn), Vec3(), false, build);
    CHECK(well.graph.Ways().size() == 1);
    build.ways = { late(EarlyGap) };
    const Walker early(BoxesMap(WayBoxes(0.0f, EarlyGap), {}, WaySpawn), Vec3(), false, build);
    CHECK(early.graph.Ways().size() == 1);
    const int area = mixed.graph.AreaAt(flat.takeoff);
    CHECK(area >= 0 && area == mixed.graph.AreaAt(flat.landing));
}

// A way is only for a player like those it was learned from.
void TestWayAbility() {
    constexpr float Lower = 60.0f;
    NavBuildParams build;
    build.ways = { WayOver(WayTakeoff, WayLanding, WayTop - Lower) };
    build.ways[0].minSpeed = 200.0f;
    const Walker walker(BoxesMap(WayBoxes(Lower), {}, WaySpawn), Vec3(), false, build);
    const NavLink *link = nullptr;
    for (const NavNode &area : walker.graph.Areas()) {
        for (const NavLink &candidate : area.links) {
            link = candidate.move == NavMove::Way ? &candidate : link;
        }
    }

    CHECK(link != nullptr);
    if (link == nullptr) {
        return;
    }

    CHECK(link->record == 0 && link->jumps && link->minSpeed == 200.0f && Near(link->fall, Lower));
    CHECK(link->seconds > 0.5f && link->seconds < WaySeconds);
    NavAbility usual = NavAbility::From(MovementParams());
    CHECK(!NavGraph::Allows(*link, usual));
    usual.ways = true;
    CHECK(NavGraph::Allows(*link, usual));
    const auto allows = [&usual](const NavLink &way, float NavAbility::*value, float set) {
        NavAbility ability = usual;
        ability.*value = set;
        return NavGraph::Allows(way, ability);
    };
    CHECK(!allows(*link, &NavAbility::gravity, 400.0f));
    CHECK(allows(*link, &NavAbility::gravity, 805.0f));
    CHECK(!allows(*link, &NavAbility::runSpeed, 199.0f));
    CHECK(allows(*link, &NavAbility::runSpeed, 200.0f));
    CHECK(!allows(*link, &NavAbility::jumpSpeed, 240.0f));
    CHECK(!allows(*link, &NavAbility::maxFall, Lower - 1.0f));
    NavLink walkOff = *link;
    walkOff.jumps = false;
    CHECK(allows(walkOff, &NavAbility::jumpSpeed, 240.0f));

    CHECK(NavGraph::LinkSeconds(*link, usual) == link->seconds);
    NavAbility slow = usual;
    slow.walkSpeed = 125.0f;
    CHECK(Near(NavGraph::LinkSeconds(*link, slow), link->seconds * 2.0f));
    slow.walkSpeed = 300.0f;
    CHECK(NavGraph::LinkSeconds(*link, slow) == link->seconds);
}

// Ground only a way leads to is kept when a player comes back from it, and
// flagged; keepUnreached keeps all.
void TestWayGround() {
    const Vec3 goal = AlongWay(WayGap + WestHalf[0]);
    const std::vector<std::uint8_t> open = BoxesMap(WayBoxes(), {}, WaySpawn);
    NavBuildParams build;
    build.ways = { WayOver() };
    const Walker without(open, Vec3());
    CHECK(without.graph.AreaAt(goal) < 0);
    const Walker kept(open, Vec3(), false, build);
    const int area = kept.graph.AreaAt(goal);
    CHECK(area >= 0 && (kept.graph.Areas()[static_cast<std::size_t>(std::max(area, 0))].flags & NavConditional) != 0);
    const int west = kept.graph.AreaAt(Vec3(WestMiddle[0], WestMiddle[1], WayTop));
    CHECK(west >= 0 && (kept.graph.Areas()[static_cast<std::size_t>(std::max(west, 0))].flags & NavConditional) == 0);

    // Walls around the lower platform, with a lip on the side of the way that is
    // too high to climb from within. That can be stood on, so the generator must
    // look for no gaps.
    build.maxGap = 0.0f;
    constexpr float Lower = 40.0f;
    constexpr float LipTop = WayTop - Lower + 66.0f;
    constexpr float WallTop = RoomHeight;
    constexpr float HalfWall = 8.0f;
    std::vector<TestBox> boxes = WayBoxes(Lower);
    const auto addWall = [&boxes](float beyond, float aside, float halfX, float halfY, float top) {
        const Vec3 middle = AlongWay(beyond, aside);
        boxes.push_back({ middle.x - halfX, middle.y - halfY, middle.x + halfX, middle.y + halfY, top, WayTurn });
    };
    const float farEdge = WayGap + 2.0f * WestHalf[0];
    addWall(WayGap + HalfWall, 0.0f, HalfWall, WestHalf[1], LipTop);
    addWall(farEdge, 0.0f, HalfWall, WestHalf[1] + HalfWall, WallTop);
    addWall(WayGap + WestHalf[0], WestHalf[1], WestHalf[0] + HalfWall, HalfWall, WallTop);
    addWall(WayGap + WestHalf[0], -WestHalf[1], WestHalf[0] + HalfWall, HalfWall, WallTop);
    const std::vector<std::uint8_t> shut = BoxesMap(boxes, {}, WaySpawn);
    const Vec3 inside = AlongWay(WayGap + WestHalf[0], 0.0f, WayTop - Lower);
    build.ways = { WayOver(WayTakeoff, WayGap + WestHalf[0], WayTop - Lower) };
    const Walker dropped(shut, Vec3(), false, build);
    CHECK(dropped.graph.AreaAt(inside) < 0 && dropped.graph.Ways().empty() && TargetsExist(dropped.graph));

    // One after it keeps its link, by which a route finds the way it is.
    boxes.push_back(SideBox());
    NavBuildParams both = build;
    both.ways.push_back(WayBeside());
    Walker second(BoxesMap(boxes, {}, WaySpawn), Vec3(WestMiddle[0], WestMiddle[1], WayTop), false, both);
    CHECK(second.graph.AreaAt(inside) < 0 && second.graph.Ways().size() == 1);
    int links = 0;
    bool named = true;
    for (const NavNode &node : second.graph.Areas()) {
        for (const NavLink &link : node.links) {
            links += link.move == NavMove::Way ? 1 : 0;
            named = named && (link.move != NavMove::Way || link.record == 0);
        }
    }

    CHECK(links == 1 && named);
    if (second.graph.Ways().size() == 1 && named) {
        CHECK(SamePoint(second.graph.Ways()[0].way.landing, WayBeside().landing));
        Vec3 beside(0.0f, 0.0f, WayTop);
        PlaceBeside(WayGap + SideHalf, beside.x, beside.y);
        const WayTrip trip = CrossWay(second, beside, Vec3());
        CHECK(trip.arrived && trip.landed == 1);
    }

    // The way itself is good: with nothing dropped it is there.
    build.keepUnreached = true;
    Walker all(shut, Vec3(), false, build);
    CHECK(all.graph.AreaAt(inside) >= 0 && all.graph.Ways().size() == 1);

    // Added after the build, which flags the ground, it is the same link, and
    // goes again.
    build.ways.clear();
    Walker later(shut, Vec3(), false, build);
    const std::vector<std::uint32_t> before = Contents(later.graph);
    WayPlan plan;
    float seconds = 0.0f;
    CHECK(PlanWay(later.map, WayOver(WayTakeoff, WayGap + WestHalf[0], WayTop - Lower), plan));
    CHECK(CrossesWay(later.map, plan, MovementParams(), seconds, plan.runsIn));
    CHECK(later.graph.AddWay(plan, seconds) && later.graph.Ways().size() == 1);
    CHECK(Contents(later.graph, NavConditional) == Contents(all.graph, NavConditional));
    later.graph.RemoveLastWay();
    CHECK(later.graph.Ways().empty() && Contents(later.graph) == before);
    plan.way.landing = plan.start;
    CHECK(!later.graph.AddWay(plan, seconds) && Contents(later.graph) == before);
}

// Bots of a team that come to the same way together: one goes, the other takes
// another way if there is one worth it, else follows.
void TestWayTurns() {
    constexpr float Soon = 0.1f;
    constexpr float Late = 1.0f;
    const Vec3 start(10.0f, 20.0f, 30.0f);
    const Vec3 elsewhere = start + Vec3(100.0f, 0.0f, 0.0f);
    WayTurns turns;
    CHECK(turns.Take(1, 1, start, 1.0f) && turns.Take(1, 1, start, 1.0f + Soon));
    CHECK(!turns.Take(2, 1, start, 1.0f + Soon) && turns.Take(3, 2, start, 1.0f + Soon));
    CHECK(turns.Take(2, 1, elsewhere, 1.0f + Soon));
    CHECK(turns.Take(2, 1, start, 1.0f + Late));
    CHECK(!turns.Take(1, 1, start, 1.0f + Late));
    turns.Release(2);
    CHECK(turns.Take(1, 1, start, 1.0f + Late));
    turns.Clear();
    CHECK(turns.Take(2, 1, start, 1.0f + Late));
    NavLive live;
    CHECK(live.ways.Take(1, 1, start, 1.0f) && !live.ways.Take(2, 1, start, 1.0f));
    live.NewRound();
    CHECK(live.ways.Take(2, 1, start, 1.0f));

    // Onto a lower platform there is a way over the floor, too.
    constexpr float Lower = 80.0f;
    constexpr int MostFrames = 1200;
    const Vec3 middle(WestMiddle[0], WestMiddle[1], WayTop);
    const auto takesWay = [&](float lower, int otherTeam) {
        NavBuildParams build;
        build.ways = { WayOver(WayTakeoff, WayLanding, WayTop - lower) };
        const Vec3 goal = AlongWay(WayGap + WestHalf[0], 0.0f, WayTop - lower);
        Walker walker(BoxesMap(WayBoxes(lower), {}, WaySpawn), middle, false, build);
        CHECK(walker.graph.Ways().size() == 1);
        walker.flags = BB_MOVEMENT_WAYS;
        walker.route.SetGoal(goal);
        for (int frame = 0; frame < MostFrames && !walker.At(goal) && !walker.graph.Ways().empty(); frame++) {
            walker.world.ways.Take(walker.entity + 1, otherTeam, walker.graph.Ways()[0].start, walker.time);
            walker.Frame();
        }

        CHECK(walker.At(goal));
        return std::any_of(walker.events.begin(), walker.events.end(), [](const bb_route_event &event) {
            return event.move == static_cast<int>(NavMove::Way);
        });
    };
    constexpr int OwnTeam = 0;
    CHECK(takesWay(Lower, OwnTeam + 1));
    CHECK(!takesWay(Lower, OwnTeam));
    CHECK(takesWay(0.0f, OwnTeam));
}

// One that something keeps from the start goes on from where it stands.
void TestWayHeld() {
    const Vec3 goal = AlongWay(WayGap + WestHalf[0]);
    NavBuildParams build;
    build.ways = { WayOver() };
    const std::vector<std::uint8_t> file = BoxesMap(WayBoxes(), {}, WaySpawn);
    Walker walker(file, Vec3(), false, build);
    CHECK(walker.graph.Ways().size() == 1);
    if (walker.graph.Ways().size() != 1) {
        return;
    }

    const WayPlan plan = walker.graph.Ways()[0];
    const Vec3 across(-std::sin(WayTurn), std::cos(WayTurn), 0.0f);
    constexpr float Beside = 40.0f;
    constexpr float HeldSeconds = 1.0f;
    walker.Place(plan.start + across * Beside);
    walker.flags = BB_MOVEMENT_WAYS;
    walker.route.SetGoal(goal);
    // As if somebody stood at the start: it does not move, however it pushes.
    const PlayerMoveState blocked = walker.state;
    const float since = walker.time;
    while (walker.time - since < HeldSeconds) {
        walker.Frame();
        walker.state = blocked;
    }

    walker.Update();
    CHECK(walker.output.steering && walker.output.moveSpeed == walker.params.maxSpeed);
    const float toStart =
        std::atan2(plan.start.y - walker.Feet().y, plan.start.x - walker.Feet().x) * DegreesPerRadian;
    constexpr float FullTurn = 360.0f;
    constexpr float LeastTurn = 15.0f;
    CHECK(std::fabs(std::remainder(walker.output.moveYaw - toStart, FullTurn)) > LeastTurn);
}

// A bot that something else moves for a while gives up its run-up, which is no
// failure, but not a jump it has made.
void TestWayGivenUp() {
    constexpr int MostFrames = 300;
    const Vec3 middle(WestMiddle[0], WestMiddle[1], WayTop);
    const Vec3 goal = AlongWay(WayGap + WestHalf[0]);
    NavBuildParams build;
    build.ways = { WayOver() };
    const std::vector<std::uint8_t> file = BoxesMap(WayBoxes(), {}, WaySpawn);
    for (const bool jumps : { false, true }) {
        Walker walker(file, middle, false, build);
        walker.flags = BB_MOVEMENT_WAYS;
        walker.route.SetGoal(goal);
        int frame = 0;
        while (frame < MostFrames && !(walker.output.steering && walker.state.onGround != jumps)) {
            walker.Frame();
            frame++;
        }

        CHECK(frame < MostFrames && walker.events.empty());
        walker.flags = 0;
        walker.Update();
        CHECK(walker.output.steering == jumps && walker.events.empty());
        for (frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
            walker.Frame();
            CHECK(jumps || !walker.output.steering);
        }

        CHECK(walker.events.size() == (jumps ? 1u : 0u));
        CHECK(!jumps || walker.events.empty() || walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
        if (jumps) {
            continue;
        }

        // It takes the way again once it may.
        walker.flags = BB_MOVEMENT_WAYS;
        for (frame = 0; frame < 2 * MostFrames && walker.events.empty(); frame++) {
            walker.Frame();
        }

        CHECK(walker.events.size() == 1 && walker.events[0].kind == BB_ROUTE_EVENT_LANDED);
    }
}

// A way that a bot failed is left out of its plans for a while.
void TestWayFailure() {
    constexpr float WallTop = 250.0f;
    constexpr int MostFrames = 600;
    NavBuildParams build;
    build.ways = { WayOver() };
    const Vec3 middle(WestMiddle[0], WestMiddle[1], WayTop);
    const Vec3 goal = AlongWay(WayGap + WestHalf[0]);
    Walker walker(BoxesMap(WayBoxes(), {}, WaySpawn), middle, false, build);
    walker.flags = BB_MOVEMENT_WAYS;
    // A wall in the gap the graph does not know of.
    std::vector<TestBox> boxes = WayBoxes();
    const Vec3 wall = AlongWay(WayGap * 0.5f);
    boxes.push_back({ wall.x - 4.0f, wall.y - 200.0f, wall.x + 4.0f, wall.y + 200.0f, WallTop, WayTurn });
    const std::vector<std::uint8_t> file = BoxesMap(boxes, {}, WaySpawn);
    std::string error;
    CHECK(walker.map.Load(file.data(), file.size(), error));
    walker.route.SetGoal(goal);
    for (int frame = 0; frame < MostFrames && walker.events.empty(); frame++) {
        walker.Frame();
    }

    CHECK(walker.events.size() == 1);
    if (walker.events.size() != 1) {
        return;
    }

    // It stands before the wall and gives up before a way's time is over.
    constexpr float MostSeconds = 2.0f;
    const bb_route_event failed = walker.events[0];
    const float failedAt = walker.input.time;
    CHECK(failed.seconds <= MostSeconds);
    CHECK(failed.kind == BB_ROUTE_EVENT_FAILED && failed.move == static_cast<int>(NavMove::Way)
        && failed.cause == BB_ROUTE_CAUSE_TIME && failed.seconds <= WaySeconds + 0.05f);
    constexpr float JustBefore = 19.9f;
    constexpr float JustAfter = 20.1f;
    for (const float after : { 1.0f, JustBefore, JustAfter }) {
        walker.Place(middle);
        walker.route.Clear();
        walker.time = failedAt + after;
        walker.Update();
        walker.route.SetGoal(goal);
        walker.Update();
        CHECK(walker.output.hasPath == (after > FailureSecondsOfRoutes));
    }

    // One that stands still has only so long.
    Walker still(BoxesMap(WayBoxes(), {}, WaySpawn), middle, false, build);
    still.flags = BB_MOVEMENT_WAYS;
    still.route.SetGoal(goal);
    const bb_route_event late = FailMove(still);
    CHECK(late.move == static_cast<int>(NavMove::Way) && std::fabs(late.seconds - WaySeconds) < 0.05f);
}

constexpr Vec3 LiftStart(-100.0f, -300.0f, 0.0f);
constexpr Vec3 LiftGoal(420.0f, 0.0f, LedgeTop);
// More than the way without the lift takes.
constexpr float LongWaySeconds = 40.0f;

// A cage open to the west, over a pit, from one floor to another above it. A
// player drops off the upper one, but gets up there only by lift.
constexpr float CageFloor = 40.0f;
constexpr float UpperFloor = 180.0f;
// Far enough for one player behind another.
constexpr float CageEnd = 340.0f;
constexpr Vec3 CageStart(120.0f, 150.0f, CageFloor);
constexpr Vec3 CageGoal(120.0f, 150.0f, UpperFloor);

std::vector<std::uint8_t> CageMap(const std::vector<TestBrush> &more = {}) {
    const std::vector<TestBox> boxes = {
        { 60.0f, -200.0f, 200.0f, 200.0f, CageFloor },
        { 200.0f, -200.0f, CageEnd, -60.0f, CageFloor },
        { 200.0f, 60.0f, CageEnd, 200.0f, CageFloor },
        { CageEnd, -200.0f, 380.0f, 200.0f, CageFloor },
    };
    TestBrush cage = Lift({ { 200.0f, -60.0f, 30.0f }, { CageEnd, 60.0f, 134.0f } }, UpperFloor - CageFloor);
    cage.parts = {
        { { 200.0f, -60.0f, 30.0f }, { CageEnd, 60.0f, CageFloor } },
        { { 200.0f, -60.0f, 130.0f }, { CageEnd, 60.0f, 134.0f } },
        { { 200.0f, -60.0f, 30.0f }, { CageEnd, -56.0f, 134.0f } },
        { { 200.0f, 56.0f, 30.0f }, { CageEnd, 60.0f, 134.0f } },
        { { CageEnd - 4.0f, -60.0f, 30.0f }, { CageEnd, 60.0f, 134.0f } },
    };
    std::vector<TestBrush> brushes = { cage, Button({ { 196.0f, 70.0f, 80.0f }, { 200.0f, 80.0f, 96.0f } }),
        Button({ { 196.0f, 70.0f, 220.0f }, { 200.0f, 80.0f, 236.0f } }),
        { { 60.0f, -200.0f, UpperFloor - 10.0f }, { 200.0f, 200.0f, UpperFloor }, "func_wall", "" } };
    brushes.insert(brushes.end(), more.begin(), more.end());
    return BoxesMap(boxes, brushes,
        "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"120 -150 76\"\n}\n", LiftRoomHeight);
}

int CountLinks(const NavGraph &graph, NavMove move) {
    int count = 0;
    for (const NavNode &area : graph.Areas()) {
        count += static_cast<int>(std::count_if(
            area.links.begin(), area.links.end(), [move](const NavLink &link) { return link.move == move; }));
    }

    return count;
}

NavBrushState MoverState(const NavMover &mover, float offset, float speed = 0.0f) {
    NavBrushState state;
    state.origin = mover.mapOrigin + Vec3(0.0f, 0.0f, offset);
    state.velocity.z = speed;
    return state;
}

// The doors a map file makes lifts of.
void TestReadMovers() {
    struct Case {
        std::string keys;
        bool found = true;
        float first = 0.0f;
        float second = 100.0f;
        float seconds = 1.0f;
        bool stays = false;
        // A slab, or a cage's height.
        float low = 0.0f;
        float high = LiftThickness;
    };
    const std::string lip = Key("lip", "-92");
    const std::string up = Key("angles", AngleUp);
    const std::vector<Case> cases = {
        { up + lip },
        { Key("angle", "-1") + lip },
        { Key("angles", "0 -1 0") + lip },
        { up + lip + Key("speed", "50"), true, 0.0f, 100.0f, 2.0f },
        { up + lip + Key("spawnflags", "33"), true, 100.0f, 0.0f, 1.0f, true },
        { Key("angle", "-2") + lip, true, 0.0f, -100.0f, 1.0f, false, 200.0f, 200.0f + LiftThickness },
        { Key("angles", "0 -2 0") + lip, true, 0.0f, -100.0f, 1.0f, false, 200.0f, 200.0f + LiftThickness },
        { Key("angles", "90 0 0") + lip, true, 0.0f, -100.0f, 1.0f, false, 200.0f, 200.0f + LiftThickness },
        // Values that are no numbers count as 0, which is 100 for a speed.
        { up + lip + Key("speed", "fast") },
        { up + lip + Key("speed", "nan") + Key("spawnflags", "x") },
        { up + lip + Key("speed", "-3") },
        // The keys of cs_siege's lift, here a slab as thick as that is high, and of
        // as_oilrig's, which begins at its lower end.
        { up + Key("speed", "120") + Key("lip", "-504") + Key("wait", "-1") + Key("spawnflags", "36"), true, 0.0f,
            640.0f, 640.0f / 120.0f, true, 0.0f, 136.0f },
        { Key("angle", "-2") + Key("speed", "100") + Key("lip", "-485") + Key("wait", "5") + Key("spawnflags", "1")
                + Key("dmg", "200"),
            true, -507.0f, 0.0f, 5.07f, false, 600.0f, 622.0f },
        { lip, false },
        { Key("angles", "-80 0 0") + lip, false },
        { up + lip + Key("spawnflags", "8"), false },
        { up + lip + Key("master", "gate"), false },
        { up + Key("lip", "-52"), false },
        { up + Key("lip", "far"), false },
        { up + Key("lip", "nan"), false },
        { up + Key("lip", "-1e30"), false },
        { up + Key("lip", "-5000"), false },
        { up + lip, false, 0.0f, 0.0f, 0.0f, false, 10.0f, 10.0f },
    };
    constexpr float HighRoom = 1000.0f;
    for (const Case &test : cases) {
        Bsp map;
        std::string error;
        const std::vector<std::uint8_t> file = BoxesMap(
            {}, { Door({ { 200.0f, -80.0f, test.low }, { 360.0f, 80.0f, test.high } }, test.keys) }, "", HighRoom);
        CHECK(map.Load(file.data(), file.size(), error));
        const std::vector<NavMover> movers = FindMovers(map);
        CHECK(movers.size() == (test.found ? 1u : 0u));
        if (movers.size() != (test.found ? 1u : 0u)) {
            std::fprintf(stderr, "keys: %s\n", test.keys.c_str());
        }

        if (movers.size() != 1) {
            continue;
        }

        const NavMover &mover = movers[0];
        CHECK(mover.model == 1 && mover.stays == test.stays);
        CHECK(Near(mover.stops[0].offset, test.first) && Near(mover.stops[1].offset, test.second));
        CHECK(Near(mover.travelSeconds, test.seconds));
        for (const NavStop &stop : mover.stops) {
            CHECK(std::fabs(stop.floorZ - (test.high + stop.offset)) < 0.1f);
        }

        CHECK(mover.IsOver(mover.ride, RideInset));
        CHECK(Length2D(mover.ride - Vec3(280.0f, 0.0f, 0.0f)) < 16.0f);
        CHECK(mover.LowerStop() == (test.second < test.first ? 1u : 0u));
    }

    // Its entity may have an origin, and one too narrow to stand on is none.
    Bsp map;
    std::string error;
    std::vector<std::uint8_t> file = BoxesMap({},
        { Door({ { 0.0f, 0.0f, 0.0f }, { 160.0f, 160.0f, 8.0f } }, up + lip + Key("origin", "200 40 0")) });
    CHECK(map.Load(file.data(), file.size(), error));
    const std::vector<NavMover> moved = FindMovers(map);
    CHECK(moved.size() == 1 && Near(moved[0].mapOrigin.x, 200.0f) && Near(moved[0].mins.x, 200.0f));
    file = BoxesMap({}, { Door({ { 200.0f, 0.0f, 0.0f }, { 230.0f, 160.0f, 8.0f } }, up + lip) });
    CHECK(map.Load(file.data(), file.size(), error));
    CHECK(FindMovers(map).empty());

    // No more than the limit.
    std::vector<TestBrush> many(MaxMovers + 3, Door({ { 200.0f, 0.0f, 0.0f }, { 300.0f, 100.0f, 8.0f } }, up + lip));
    file = BoxesMap({}, many);
    CHECK(map.Load(file.data(), file.size(), error));
    CHECK(FindMovers(map).size() == MaxMovers);

    // Nor are many doors looked at that nobody can ride, here for a beam above them.
    const TestBrush beam { { 150.0f, -100.0f, 90.0f }, { 350.0f, 200.0f, 96.0f }, "func_wall", "" };
    const TestBrush lift = Door({ { -300.0f, 0.0f, 0.0f }, { -200.0f, 100.0f, 8.0f } }, up + lip);
    for (const std::size_t doors : { 4 * MaxMovers - 1, 4 * MaxMovers }) {
        many.resize(doors, many[0]);
        many.push_back(lift);
        many.push_back(beam);
        file = BoxesMap({}, many);
        CHECK(map.Load(file.data(), file.size(), error));
        CHECK(FindMovers(map).size() == (doors < 4 * MaxMovers ? 1u : 0u));
        many.resize(1);
    }

    // Those that share the model of an earlier one count too: each takes a look
    // through the entities.
    const std::string copy = "}\n{\n\"classname\" \"func_door\"\n\"model\" \"*1\"\n" + up + lip;
    for (const std::size_t doors : { 4 * MaxMovers - 1, 4 * MaxMovers }) {
        TestBrush copied = many[0];
        for (std::size_t door = 1; door < doors; door++) {
            copied.keys += copy;
        }

        file = BoxesMap({}, { copied, lift, beam });
        CHECK(map.Load(file.data(), file.size(), error));
        CHECK(FindMovers(map).size() == (doors < 4 * MaxMovers ? 1u : 0u));
    }
}

// Which lifts are ridden, and which way.
void TestRideLinks() {
    const TestBrush low = Button(LowButton);
    const TestBrush high = Button(HighButton);
    const auto ridesFrom = [](const std::vector<TestBrush> &brushes, std::size_t stop) {
        Bsp map;
        std::string error;
        const std::vector<std::uint8_t> file = LedgeMap(brushes, true);
        CHECK(map.Load(file.data(), file.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        CHECK(graph.Movers().size() == 1);
        int rides = 0;
        for (const NavNode &area : graph.Areas()) {
            for (const NavLink &link : area.links) {
                if (link.move != NavMove::Ride) {
                    continue;
                }

                CHECK(link.record == 0 && link.stop <= 1);
                CHECK((link.stop == 0) == (link.from.z < link.to.z));
                // Not from where the lift is between the player and the button.
                CHECK(link.stop != 0 || link.from.y < LiftLow[1]);
                CHECK(std::fabs(link.seconds - (0.5f + LiftDelay + 192.0f / 120.0f + 1.0f)) < 0.01f);
                rides += link.stop == stop ? 1 : 0;
            }
        }

        return rides;
    };
    CHECK(ridesFrom({ LedgeLift(), low, high }, 0) > 0);
    CHECK(ridesFrom({ LedgeLift(), low, high }, 1) > 0);
    CHECK(ridesFrom({ LedgeLift(), low }, 0) > 0);
    CHECK(ridesFrom({ LedgeLift(), low }, 1) == 0);
    CHECK(ridesFrom({ LedgeLift(), high }, 0) == 0);
    CHECK(ridesFrom({ LedgeLift(), high }, 1) > 0);

    // It returns by itself, or goes once a round.
    const auto rides = [&ridesFrom](const std::vector<TestBrush> &brushes) {
        return ridesFrom(brushes, 0) + ridesFrom(brushes, 1);
    };
    CHECK(rides({ LedgeLift(""), low, high }) == 0);
    TestBrush once = LedgeLift("");
    once.keys += Key("wait", "-1");
    CHECK(rides({ once, low, high }) == 0);
    // Buttons worked by touch, for somebody, by shots, once, on the lift, too far
    // off, through a wall, with too little time to get on, or none's.
    const std::string bad[] = { Key("spawnflags", "257"), Key("master", "gate"), Key("health", "10") };
    for (const std::string &keys : bad) {
        CHECK(rides({ LedgeLift(), Button(LowButton, keys), Button(HighButton, keys) }) == 0);
    }

    const auto with = [&rides](const std::string &from, const std::string &to) {
        TestBrush button = Button(LowButton);
        button.keys.replace(button.keys.find(from), from.size(), to);
        return rides({ LedgeLift(), button });
    };
    CHECK(with(Key("wait", Text(LiftWait)), Key("wait", "-1")) == 0);
    CHECK(with(Key("delay", Text(LiftDelay)), Key("delay", "0.2")) == 0);
    CHECK(with(Key("delay", Text(LiftDelay)), Key("delay", "1000")) == 0);
    CHECK(with(Key("target", "lift"), Key("target", "gate")) == 0);
    CHECK(rides({ LedgeLift(), Button({ { 190.0f, -5.0f, 40.0f }, { 200.0f, 5.0f, 56.0f } }) }) == 0);
    CHECK(rides({ LedgeLift(), Button({ { 246.0f, 440.0f, 40.0f }, { 250.0f, 450.0f, 56.0f } }) }) == 0);
    CHECK(rides({ LedgeLift(), Button({ { 262.0f, 84.0f, 40.0f }, { 266.0f, 94.0f, 56.0f } }) }) == 0);

    // A floor with nothing but a lift to it is kept, as there is a way back.
    BreakableWorld world(LedgeMap({ LedgeLift(), low, high }));
    CHECK(world.graph.Movers().size() == 1);
    CHECK(!world.Finds(LiftStart, LiftGoal));
    world.ability.rides = true;
    CHECK(world.Finds(LiftStart, LiftGoal));
    const int up = world.graph.AreaAt(LiftGoal);
    CHECK(up >= 0 && (world.graph.Areas()[static_cast<std::size_t>(up)].flags & NavConditional) != 0);
    CHECK(TargetsExist(world.graph));
    for (const NavStop &stop : world.graph.Movers()[0].stops) {
        CHECK(!stop.boardings.empty());
        for (const NavBoarding &boarding : stop.boardings) {
            CHECK(boarding.area == world.graph.AreaAt(boarding.feet));
        }
    }

    // Nothing the search does not count on: no lift with TimesTo.
    std::vector<float> seconds;
    world.graph.TimesTo(up, world.ability, seconds);
    const int start = world.graph.AreaAt(LiftStart);
    CHECK(start >= 0 && std::isinf(seconds[static_cast<std::size_t>(start)]));
}

// A cage is boarded from its open side alone, nobody goes into its pit but out
// of it, and a beam in the shaft makes it no lift.
void TestCage() {
    BreakableWorld world(CageMap());
    world.ability.rides = true;
    CHECK(world.graph.Movers().size() == 1);
    if (world.graph.Movers().size() != 1) {
        return;
    }

    const NavMover &mover = world.graph.Movers()[0];
    CHECK(std::fabs(mover.stops[0].floorZ - CageFloor) < 1.0f && std::fabs(mover.stops[1].floorZ - UpperFloor) < 1.0f);
    for (const NavStop &stop : mover.stops) {
        CHECK(stop.button.model != 0 && !stop.boardings.empty());
        for (const NavBoarding &boarding : stop.boardings) {
            CHECK(boarding.feet.x <= mover.mins.x - 17.0f);
        }
    }

    CHECK(world.Finds(CageStart, CageGoal));
    CHECK(world.Finds(CageGoal, CageStart));
    const Vec3 pit(250.0f, 0.0f, 0.0f);
    const int bottom = world.graph.AreaAt(pit);
    CHECK(bottom >= 0);
    CHECK(bottom < 0 || (world.graph.Areas()[static_cast<std::size_t>(bottom)].flags & NavUnderMover) != 0);
    CHECK(bottom < 0 || world.graph.Areas()[static_cast<std::size_t>(bottom)].under == 0);
    CHECK(!world.Finds(CageStart, pit));
    CHECK(world.Finds(pit, CageStart));
    world.query.brushes = nullptr;
    CHECK(!world.Finds(CageStart, pit));
    CHECK(world.Finds(pit, CageStart));
    // Beside it is no pit.
    const int beside = world.graph.AreaAt(CageStart);
    CHECK(beside >= 0 && world.graph.Areas()[static_cast<std::size_t>(beside)].under < 0);

    Bsp map;
    std::string error;
    const std::vector<std::uint8_t> beam =
        CageMap({ { { 180.0f, -60.0f, 230.0f }, { 380.0f, 60.0f, 236.0f }, "func_wall", "" } });
    CHECK(map.Load(beam.data(), beam.size(), error));
    CHECK(FindMovers(map).empty());

    // A floor between a cellar and the lift keeps that off.
    const std::vector<std::uint8_t> above = BoxesMap({ { 60.0f, -200.0f, 100.0f, 200.0f, 200.0f } },
        { Lift({ { 200.0f, -60.0f, 100.0f }, { 300.0f, 60.0f, 108.0f } }, 100.0f),
            { { 100.0f, -200.0f, 90.0f }, { 500.0f, 200.0f, 100.0f }, "func_wall", "" },
            { { 100.0f, -200.0f, 190.0f }, { 200.0f, 200.0f, 200.0f }, "func_wall", "" } },
        "", LiftRoomHeight);
    NavBuildParams params;
    params.keepUnreached = true;
    CHECK(map.Load(above.data(), above.size(), error));
    NavGraph graph;
    graph.Build(map, params);
    CHECK(graph.Movers().size() == 1);
    const int cellar = graph.AreaAt(Vec3(250.0f, 0.0f, 0.0f));
    CHECK(cellar >= 0 && graph.Areas()[static_cast<std::size_t>(cellar)].under < 0);
    const int covered = graph.AreaAt(Vec3(250.0f, 0.0f, 100.0f));
    CHECK(covered >= 0 && graph.Areas()[static_cast<std::size_t>(covered)].under == 0);
    CHECK(covered < 0 || (graph.Areas()[static_cast<std::size_t>(covered)].flags & NavUnderMover) == 0);
}

// Nobody is sent under a lift that is away, whether or not lifts are taken.
void TestUnderMover() {
    BreakableWorld world(LedgeMap({ LedgeLift(Key("wait", "5") + Key("dmg", "200")) }, true));
    CHECK(world.graph.Movers().size() == 1);
    if (world.graph.Movers().size() != 1) {
        return;
    }

    const NavMover &mover = world.graph.Movers()[0];
    const Vec3 under(195.0f, 0.0f, 0.0f);
    const Vec3 west(100.0f, 0.0f, 0.0f);
    const int ground = world.graph.AreaAt(under);
    CHECK(ground >= 0 && world.graph.Areas()[static_cast<std::size_t>(ground)].under == 0);
    CHECK(world.Finds(west, under));
    const auto crosses = [&world] {
        return std::any_of(world.path.begin(), world.path.end(), [&world](const NavStep &step) {
            return world.graph.Areas()[static_cast<std::size_t>(step.area)].under >= 0;
        });
    };
    const Vec3 south(220.0f, -100.0f, 0.0f);
    const Vec3 north(220.0f, 100.0f, 0.0f);
    CHECK(world.Finds(south, north));
    CHECK(crosses());
    struct Case {
        float offset;
        float speed;
        bool open;
    };
    const float top = mover.stops[1].offset;
    for (const Case &test : { Case { top, 0.0f, false }, Case { top * 0.5f, -120.0f, false },
             Case { 0.0f, 120.0f, false }, Case { 0.0f, 0.0f, true } }) {
        world.brushes.Set(mover.model, MoverState(mover, test.offset, test.speed));
        CHECK(world.Finds(west, under) == test.open);
        CHECK(world.Finds(south, north));
        CHECK(crosses() == test.open);
        // Out of there one always gets.
        CHECK(world.Finds(under, west));
    }

    world.brushes.Set(mover.model, MoverState(mover, top));
    world.query.brushes = nullptr;
    CHECK(world.Finds(west, under));
    world.query.brushes = &world.brushes;
    world.brushes.Set(mover.model, GoneState());
    CHECK(world.Finds(west, under));
}

// What a ride costs with the lift there, on its way and away, and when it is not
// taken.
void TestRideCosts() {
    BreakableWorld world(TwoButtonMap(true));
    CHECK(world.graph.Movers().size() == 1);
    if (world.graph.Movers().size() != 1) {
        return;
    }

    const NavMover mover = world.graph.Movers()[0];
    const float top = mover.stops[1].offset;
    const float travel = top / 120.0f;
    const auto wait = [&mover](std::size_t stop, float offset, float speed) {
        const NavBrushState state = MoverState(mover, offset, speed);
        return RideWait(mover, stop, &state);
    };
    const auto isAbout = [](float value, float expected) { return std::fabs(value - expected) < 0.01f; };
    CHECK(isAbout(RideSeconds(mover, 0), 3.5f + travel));
    CHECK(wait(0, 0.0f, 0.0f) == 0.0f);
    CHECK(isAbout(wait(0, top, 0.0f), 2.5f + travel));
    CHECK(isAbout(wait(0, top * 0.25f, -120.0f), 0.25f * travel));
    CHECK(isAbout(wait(0, top * 0.25f, 120.0f), 0.75f * travel + 2.5f + travel));
    CHECK(wait(1, top, 0.0f) == 0.0f);
    CHECK(isAbout(wait(1, 0.0f, 0.0f), 2.5f + travel));
    CHECK(isAbout(wait(1, top * 0.25f, 120.0f), 0.75f * travel));
    CHECK(std::isinf(RideWait(mover, 0, nullptr)));
    const NavBrushState gone = GoneState();
    CHECK(std::isinf(RideWait(mover, 0, &gone)));

    const Vec3 start(200.0f, -300.0f, 0.0f);
    const auto takesLift = [&world, &start](const Vec3 &goal) {
        CHECK(world.Finds(start, goal));
        return std::any_of(world.path.begin(), world.path.end(),
            [](const NavStep &step) { return step.move == NavMove::Ride; });
    };
    CHECK(!takesLift(LiftGoal));
    world.ability.rides = true;
    CHECK(takesLift(LiftGoal));
    const NavKey key { BrushArea, mover.model };
    AddDelay(world.query.delays, key, 1.0f);
    CHECK(takesLift(LiftGoal));
    world.query.delays.clear();
    // On its way down it is soon there, on its way up not soon enough. The delay
    // is most of what the lift saves.
    AddDelay(world.query.delays, key, 6.0f);
    world.brushes.Set(mover.model, MoverState(mover, 0.25f * top, -120.0f));
    CHECK(takesLift(LiftGoal));
    world.brushes.Set(mover.model, MoverState(mover, 0.1f * top, 120.0f));
    CHECK(!takesLift(LiftGoal));
    world.brushes.Set(mover.model, MoverState(mover, 0.0f));
    world.query.delays.clear();
    AddDelay(world.query.delays, key, 60.0f);
    CHECK(!takesLift(LiftGoal));
    world.query.delays.clear();
    AddDelay(world.query.delays, key, std::numeric_limits<float>::infinity());
    CHECK(!takesLift(LiftGoal));
    world.query.delays.clear();
    world.brushes.Set(mover.model, GoneState());
    CHECK(!takesLift(LiftGoal));
    world.brushes.Track({ mover.model });
    CHECK(!takesLift(LiftGoal));
    world.query.brushes = nullptr;
    CHECK(!takesLift(LiftGoal));
}

// A lift by the rules of the game's doors and buttons, with the players on it: a
// press starts it after its delay, sends it to its other end, and counts for
// nothing while it moves. It takes along who stands on it, and hurts who is in
// its way, which stops it.
class SimulatedMover {
public:
    explicit SimulatedMover(const NavGraph &graph, bool atEnd = false)
        : m_mover(graph.Movers()[0]), m_offset(m_mover.stops[atEnd ? 1 : 0].offset) {
    }

    const NavMover &Mover() const {
        return m_mover;
    }

    float Offset() const {
        return m_offset;
    }

    bool Moves() const {
        return m_speed != 0.0f;
    }

    bool IsAt(std::size_t stop) const {
        return !Moves() && m_offset == m_mover.stops[stop].offset;
    }

    NavBrushState State() const {
        return MoverState(m_mover, m_offset, m_speed);
    }

    float FloorZ() const {
        return m_mover.stops[0].floorZ + m_offset - m_mover.stops[0].offset;
    }

    // Somebody uses the button by a stop.
    void Use(std::size_t stop, float time) {
        const NavButton &button = m_mover.stops[stop].button;
        if (time < m_usableAt[stop]) {
            return;
        }

        m_usableAt[stop] = time + button.wait;
        m_startsAt.push_back(time + button.delay);
    }

    void Step(const std::vector<Walker *> &players, float time, float seconds) {
        for (std::size_t index = 0; index < m_startsAt.size();) {
            if (time < m_startsAt[index]) {
                index++;
                continue;
            }

            m_startsAt.erase(m_startsAt.begin() + static_cast<std::ptrdiff_t>(index));
            if (!broken && !Moves()) {
                m_target = m_offset == m_mover.stops[0].offset ? 1 : 0;
                const float way = m_mover.stops[m_target].offset - m_offset;
                m_speed = std::copysign(
                    std::fabs(m_mover.stops[1].offset - m_mover.stops[0].offset) / m_mover.travelSeconds, way);
                trips++;
            }
        }

        if (!Moves()) {
            return;
        }

        const float left = m_mover.stops[m_target].offset - m_offset;
        const float most = m_speed * seconds;
        const bool arrives = std::fabs(most) >= std::fabs(left);
        const float next = arrives ? m_mover.stops[m_target].offset : m_offset + most;
        if (!Carry(players, next)) {
            return;
        }

        m_offset = next;
        const float gone = std::fabs(m_offset - m_mover.stops[1 - m_target].offset);
        if (arrives || (haltsAfter > 0.0f && gone >= haltsAfter)) {
            m_speed = 0.0f;
        }
    }

    // It does nothing when it is called, or halts after so many units.
    bool broken = false;
    float haltsAfter = 0.0f;
    int trips = 0;
    int hurt = 0;

private:
    // Moves the players on it or in its way; false, and somebody is hurt, when
    // one of them cannot.
    bool Carry(const std::vector<Walker *> &players, float next) {
        const ExtraBrush now { m_mover.model, Vec3(0.0f, 0.0f, m_offset) };
        const ExtraBrush then { m_mover.model, Vec3(0.0f, 0.0f, next) };
        constexpr float Lift = 0.03125f;
        const Vec3 move(0.0f, 0.0f, next - m_offset);
        std::vector<std::pair<Walker *, Vec3>> places;
        for (Walker *player : players) {
            const PlayerMoveState &state = player->state;
            const Hull hull = state.ducked ? Hull::Ducking : Hull::Standing;
            const Vec3 below = state.origin - Vec3(0.0f, 0.0f, 1.0f);
            const auto stands = [&](const ExtraBrush *extra) {
                return player->map.Trace(state.origin, below, hull, player->mask, extra).fraction < 1.0f;
            };
            const bool rides = state.onGround && stands(&now) && !stands(nullptr);
            const bool inWay = player->map.Trace(state.origin, state.origin, hull, player->mask, &then).startSolid;
            if (!rides && !inWay) {
                continue;
            }

            Vec3 place = state.origin + move;
            if (player->map.Trace(place, place, hull, player->mask, &then).startSolid) {
                // Rounding put it a hair into the floor, from where the game lifts
                // players.
                place.z += Lift;
            }

            const TraceResult way = player->map.Trace(state.origin, place, hull, player->mask);
            if (way.startSolid || way.fraction < 1.0f) {
                hurt++;
                return false;
            }

            places.emplace_back(player, place);
        }

        for (const auto &[player, place] : places) {
            player->state.origin = place;
        }

        return true;
    }

    NavMover m_mover;
    float m_offset = 0.0f;
    float m_speed = 0.0f;
    std::size_t m_target = 0;
    std::array<float, 2> m_usableAt {};
    std::vector<float> m_startsAt;
};

// Players of one team at one lift, led by their routes.
class LiftWorld {
public:
    LiftWorld(const std::vector<std::uint8_t> &file, const std::vector<Vec3> &starts, const Vec3 &goal,
        bool atEnd = false) {
        for (const Vec3 &start : starts) {
            players.push_back(std::make_unique<Walker>(file, start));
            Walker &player = *players.back();
            player.mask = TraceMask::Navigation;
            player.entity = static_cast<int>(players.size());
            player.team = BB_TEAM_CT;
            player.flags = BB_MOVEMENT_RIDES;
            player.live = &players[0]->world;
            player.route.SetGoal(goal);
            m_all.push_back(&player);
        }

        CHECK(players[0]->graph.Movers().size() == 1);
        lift = std::make_unique<SimulatedMover>(players[0]->graph, atEnd);
        players[0]->world.brushes = players[0]->graph.WholeBrushes();
        Tell();
        for (Walker *player : m_all) {
            player->Place(player->Feet());
        }
    }

    Walker &First() {
        return *players[0];
    }

    void Frame() {
        const NavMover &mover = lift->Mover();
        Tell();
        std::vector<bb_player_state> states;
        for (const Walker *player : m_all) {
            bb_player_state state {};
            state.entity_index = player->entity;
            state.team = player->team;
            state.flags = BB_PLAYER_ALIVE | (player->state.ducked ? BB_PLAYER_DUCKING : 0u);
            state.origin = { player->state.origin.x, player->state.origin.y, player->state.origin.z };
            state.velocity = { player->state.velocity.x, player->state.velocity.y, player->state.velocity.z };
            states.push_back(state);
        }

        players[0]->world.lifts.SetPlayers(players[0]->graph.Movers(), states.data(), states.size(), First().time);
        for (Walker *player : m_all) {
            player->Update();
            const RouteOutput &output = player->output;
            if (output.use) {
                CHECK(output.rides && output.looks && !lift->Moves());
                presses++;
                pressedAt.push_back(player->time);
                const std::size_t stop =
                    std::fabs(output.look.z - mover.stops[0].button.point.z) < 1.0f ? 0 : 1;
                CHECK(Length(output.look - mover.stops[stop].button.point) < 1.0f);
                lift->Use(stop, player->time);
            }

            CHECK(!output.rides || output.steering);
            player->Turn();
            const Vec3 before = player->state.origin;
            player->Move();
            KeepApart(*player, before);
        }

        lift->Step(m_all, First().time, First().params.frameSeconds);
        Watch();
    }

    void Run(float seconds) {
        const float end = First().time + seconds;
        while (First().time < end) {
            Frame();
        }
    }

    // Until all players stand at goal, or seconds have passed; whether they do.
    // With more than one, they stand near it.
    bool Arrive(const Vec3 &goal, float seconds) {
        const float end = First().time + seconds;
        const auto arrived = [this, &goal] {
            return std::all_of(m_all.begin(), m_all.end(), [this, &goal](const Walker *player) {
                constexpr float Crowd = 100.0f;
                const Vec3 feet = player->Feet();
                return m_all.size() == 1 ? player->At(goal)
                                         : Length2D(feet - goal) <= Crowd && std::fabs(feet.z - goal.z) <= 1.0f;
            });
        };
        while (First().time < end && !arrived()) {
            Frame();
        }

        return arrived();
    }

    // Until the condition holds, or seconds have passed; whether it does.
    template <typename Condition>
    bool Until(const Condition &condition, float seconds) {
        const float end = First().time + seconds;
        while (First().time < end && !condition()) {
            Frame();
        }

        return condition();
    }

    // The first player is on the lift, all of its hull.
    bool Rides() {
        constexpr float HalfWidth = 16.0f;
        const Vec3 feet = First().Feet();
        return lift->Mover().IsOver(feet, HalfWidth) && std::fabs(feet.z - lift->FloorZ()) <= 4.0f;
    }

    std::vector<std::unique_ptr<Walker>> players;
    std::unique_ptr<SimulatedMover> lift;
    int presses = 0;
    std::vector<float> pressedAt;
    // Frames in which a player was under the lift, or on it but not with all of
    // its hull while it moved.
    int under = 0;
    int astride = 0;

private:
    void Tell() {
        const ExtraBrush solid { lift->Mover().model, Vec3(0.0f, 0.0f, lift->Offset()) };
        players[0]->world.brushes.Set(lift->Mover().model, lift->State());
        for (Walker *player : m_all) {
            player->solid = solid;
        }
    }

    // Players do not walk into each other.
    void KeepApart(Walker &player, const Vec3 &before) const {
        const auto isFree = [this, &player](const Vec3 &origin) {
            constexpr float Width = 32.0f;
            constexpr float Height = 72.0f;
            return std::none_of(m_all.begin(), m_all.end(), [&](const Walker *other) {
                const Vec3 gap = origin - other->state.origin;
                return other != &player && std::fabs(gap.x) < Width && std::fabs(gap.y) < Width
                    && std::fabs(gap.z) < Height;
            });
        };
        const Vec3 after = player.state.origin;
        if (isFree(after) || !isFree(Vec3(before.x, before.y, after.z))) {
            return;
        }

        const Vec3 alongX(after.x, before.y, after.z);
        const Vec3 alongY(before.x, after.y, after.z);
        Vec3 &velocity = player.state.velocity;
        if (isFree(alongX)) {
            player.state.origin = alongX;
            velocity.y = 0.0f;
        } else if (isFree(alongY)) {
            player.state.origin = alongY;
            velocity.x = 0.0f;
        } else {
            player.state.origin = Vec3(before.x, before.y, after.z);
            velocity = Vec3(0.0f, 0.0f, velocity.z);
        }
    }

    void Watch() {
        constexpr float HalfWidth = 16.0f;
        constexpr float Slack = 0.01f;
        constexpr float Step = 18.0f;
        for (const Walker *player : m_all) {
            const Vec3 feet = player->Feet();
            const NavMover &mover = lift->Mover();
            const float above = feet.z - lift->FloorZ();
            under += mover.IsOver(feet, -HalfWidth + Slack) && above < -Step ? 1 : 0;
            const bool on = mover.IsOver(feet, 0.0f) && std::fabs(above) <= Step;
            astride += on && lift->Moves() && !mover.IsOver(feet, HalfWidth) ? 1 : 0;
        }
    }

    std::vector<Walker *> m_all;
};

bool OneRide(const Walker &player, bb_route_event_kind kind) {
    return player.events.size() == 1 && player.events[0].move == static_cast<int>(NavMove::Ride)
        && player.events[0].kind == kind && player.events[0].cause == BB_ROUTE_CAUSE_TIME;
}

// A player rides up and down, with the lift there, away, or sent away while it
// comes.
void TestRide() {
    enum class Place { There, Away, SentAway };
    struct Case {
        std::vector<std::uint8_t> file;
        Vec3 low;
        Vec3 high;
    };
    const Case cases[] = { { TwoButtonMap(), LiftStart, LiftGoal }, { CageMap(), CageStart, CageGoal } };
    for (const Case &test : cases) {
        for (const bool up : { true, false }) {
            for (const Place place : { Place::There, Place::Away, Place::SentAway }) {
                const Vec3 &start = up ? test.low : test.high;
                const Vec3 &goal = up ? test.high : test.low;
                const std::size_t stop = up ? 0 : 1;
                LiftWorld world(test.file, { start }, goal, (place == Place::Away) == up);
                Walker &player = world.First();
                if (!up) {
                    // A drop is quicker down.
                    player.params.maxSafeFallSpeed = 100.0f;
                }

                if (place == Place::SentAway) {
                    world.lift->Use(stop, player.time);
                    CHECK(world.Until([&world] { return world.lift->Moves(); }, 5.0f));
                }

                constexpr float MostSeconds = 25.0f;
                const bool arrives = world.Arrive(goal, MostSeconds);
                CHECK(arrives);
                CHECK(OneRide(player, BB_ROUTE_EVENT_LANDED));
                // It may also just catch the one somebody else sent off.
                CHECK(world.presses == (place == Place::There ? 1 : 2)
                    || (place == Place::SentAway && world.presses == 1));
                // The one somebody else sends off leaves without a warning.
                constexpr int MostFrames = 30;
                CHECK(world.under == 0 && world.lift->hurt == 0);
                CHECK(world.astride <= (place == Place::SentAway ? MostFrames : 0));
                CHECK(player.route.Next() >= player.route.Points().size() || !player.output.rides);
                if (!arrives) {
                    const Vec3 feet = player.Feet();
                    std::fprintf(stderr, "ride up %d place %d ends at %g %g %g\n", up, static_cast<int>(place), feet.x,
                        feet.y, feet.z);
                }
            }
        }
    }
}

// Several players share a lift, from one floor or both, or take the next: they get
// there, nobody is hurt or across its edge while it moves, and who is in another's
// way stands. Of a crowd that needs a third trip the last may go another way.
void TestRideTogether() {
    struct Case {
        bool cage;
        bool away;
        std::size_t low;
        std::size_t high;
        std::size_t givesUp = 0;
    };
    const Case cases[] = { { false, false, 2, 0 }, { false, true, 2, 0 }, { true, false, 2, 0 },
        { true, true, 2, 0 }, { false, false, 3, 0 }, { false, true, 3, 0 }, { true, false, 3, 0 },
        { true, true, 3, 0 }, { false, false, 4, 0 }, { true, false, 4, 0 }, { true, true, 4, 0 },
        { false, false, 5, 0, 1 }, { false, false, 0, 4 }, { false, true, 0, 4, 1 }, { false, false, 1, 1 },
        { false, true, 1, 1 }, { true, false, 1, 1 }, { true, true, 1, 1 }, { false, false, 2, 1 },
        { false, true, 2, 1 }, { true, false, 2, 1 }, { true, true, 2, 1 }, { false, false, 2, 2, 1 },
        { false, true, 2, 2 } };
    for (const Case &test : cases) {
        const Vec3 &low = test.cage ? CageStart : LiftStart;
        const Vec3 &high = test.cage ? CageGoal : LiftGoal;
        const std::size_t count = test.low + test.high;
        std::vector<Vec3> starts;
        for (std::size_t index = 0; index < count; index++) {
            const bool up = index < test.low;
            const float back = 40.0f * static_cast<float>(up ? index : index - test.low);
            starts.push_back((up ? low : high) - Vec3(0.0f, back, 0.0f));
        }

        LiftWorld world(test.cage ? CageMap() : TwoButtonMap(), starts, high, test.away);
        for (std::size_t index = 0; index < count; index++) {
            // A drop is quicker down.
            world.players[index]->params.maxSafeFallSpeed = 100.0f;
            world.players[index]->route.SetGoal(index < test.low ? high : low);
        }

        // How long each has pushed on a lift that rests without getting on.
        std::vector<float> pushes(count, 0.0f);
        float longest = 0.0f;
        const auto done = [&world] {
            return std::all_of(world.players.begin(), world.players.end(),
                [](const std::unique_ptr<Walker> &player) { return !player->events.empty(); });
        };
        constexpr float MostSeconds = 60.0f;
        const bool all = world.Until([&] {
            for (std::size_t index = 0; index < count; index++) {
                const Walker &player = *world.players[index];
                const bool on = world.lift->Mover().IsOver(player.Feet(), 16.0f)
                    && std::fabs(player.Feet().z - world.lift->FloorZ()) < 4.0f;
                const bool pushing = on && !world.lift->IsAt(index < test.low ? 1 : 0)
                    && player.output.moveSpeed > 0.0f && Length2D(player.state.velocity) < 5.0f;
                pushes[index] = pushing ? pushes[index] + player.params.frameSeconds : 0.0f;
                longest = std::max(longest, pushes[index]);
            }

            return done();
        }, MostSeconds);
        const bool safe = world.lift->hurt == 0 && world.under == 0 && world.astride == 0;
        const auto landed = std::count_if(world.players.begin(), world.players.end(),
            [](const std::unique_ptr<Walker> &player) { return OneRide(*player, BB_ROUTE_EVENT_LANDED); });
        const bool good = all && safe && longest <= 0.5f
            && landed + static_cast<std::ptrdiff_t>(test.givesUp) >= static_cast<std::ptrdiff_t>(count);
        CHECK(good);
        if (!good) {
            std::fprintf(stderr, "cage %d away %d low %zu high %zu: landed %td, hurt %d, under %d, astride %d,"
                " push %g\n", test.cage, test.away, test.low, test.high, landed, world.lift->hurt, world.under,
                world.astride, longest);
        }
    }
}

// Somebody else sends the lift off, whenever that is: nobody comes under it, and who
// is caught across its edge gets off that at once.
void TestLiftSentOff() {
    constexpr float Step = 0.1f;
    constexpr int Steps = 30;
    constexpr int MostFrames = 30;
    for (const bool cage : { false, true }) {
        const std::vector<std::uint8_t> file = cage ? CageMap() : TwoButtonMap();
        const Vec3 &low = cage ? CageStart : LiftStart;
        const Vec3 &high = cage ? CageGoal : LiftGoal;
        for (const bool up : { true, false }) {
            for (int step = 0; step < Steps; step++) {
                LiftWorld world(file, { up ? low : high }, up ? high : low, !up);
                Walker &player = world.First();
                player.params.maxSafeFallSpeed = 100.0f;
                world.Run(Step * static_cast<float>(step));
                world.lift->Use(up ? 0 : 1, player.time);
                CHECK(world.Arrive(up ? high : low, 30.0f));
                CHECK(OneRide(player, BB_ROUTE_EVENT_LANDED));
                CHECK(world.under == 0 && world.astride <= MostFrames && world.lift->hurt <= MostFrames / 2);
            }
        }
    }
}

// A lift that does not move is given up after three presses for the way around,
// and one that halts between its stops after that.
void TestRideGivenUp() {
    LiftWorld broken(TwoButtonMap(true), { LiftStart }, LiftGoal);
    broken.lift->broken = true;
    CHECK(broken.Until([&broken] { return !broken.First().events.empty(); }, 30.0f));
    CHECK(OneRide(broken.First(), BB_ROUTE_EVENT_FAILED));
    CHECK(broken.presses == 3);
    // Two and a half seconds each, and the walks back to the button.
    constexpr float Walks = 1.5f;
    const float took = broken.pressedAt.empty() ? 0.0f : broken.First().time - broken.pressedAt[0];
    CHECK(took > 7.4f && took < 7.5f + Walks);
    CHECK(broken.Arrive(LiftGoal, LongWaySeconds));
    CHECK(broken.presses == 3);
    // Longer than any way around the lift is closed.
    broken.First().route.SetGoal(LiftStart + Vec3(0.0f, 100.0f, 0.0f));
    broken.First().params.maxSafeFallSpeed = 100.0f;
    broken.Run(5.0f);
    CHECK(broken.presses == 3);

    // It halts half way with the player on it.
    LiftWorld halts(TwoButtonMap(), { LiftStart }, LiftGoal);
    halts.lift->haltsAfter = 90.0f;
    CHECK(halts.Until([&halts] { return halts.lift->Moves(); }, 20.0f));
    CHECK(halts.Rides());
    CHECK(halts.Until([&halts] { return !halts.lift->Moves(); }, 5.0f));
    CHECK(halts.Rides() && halts.First().events.empty());
    CHECK(halts.Until([&halts] { return !halts.First().events.empty(); }, 5.0f));
    CHECK(halts.Rides());
    CHECK(OneRide(halts.First(), BB_ROUTE_EVENT_FAILED));

    // One that is on it when its time is over stands until it stops. Then it
    // finds its way from there.
    LiftWorld late(TwoButtonMap(true), { LiftStart }, LiftGoal);
    CHECK(late.Until([&late] { return late.lift->Moves(); }, 20.0f));
    NavBrushState stuck = late.lift->State();
    Walker &rider = late.First();
    const Vec3 held = rider.Feet();
    // One that is on the lift has the time of one more trip, and to get off.
    const float limit = 5.0f + 2.0f * (1.6f + LiftDelay) + 1.6f + 1.6f + 3.0f;
    int moved = 0;
    float failedFor = 0.0f;
    for (float seconds = 0.0f; seconds < limit + 1.0f && failedFor < 1.0f; seconds += rider.params.frameSeconds) {
        failedFor += rider.events.empty() ? 0.0f : rider.params.frameSeconds;
        rider.world.brushes.Set(late.lift->Mover().model, stuck);
        rider.Update();
        moved += rider.output.moveSpeed > 0.0f ? 1 : 0;
        CHECK(rider.output.rides);
        rider.Move();
    }

    CHECK(moved == 0 && Length2D(rider.Feet() - held) < 1.0f);
    CHECK(OneRide(rider, BB_ROUTE_EVENT_FAILED));
    CHECK(late.Arrive(LiftGoal, 20.0f));
    CHECK(rider.events.size() == 1);

    // Its state is lost.
    LiftWorld lost(TwoButtonMap(true), { LiftStart }, LiftGoal);
    CHECK(lost.Until([&lost] { return lost.First().output.rides; }, 20.0f));
    lost.First().world.brushes.Set(lost.lift->Mover().model, GoneState());
    lost.First().Update();
    CHECK(OneRide(lost.First(), BB_ROUTE_EVENT_FAILED));
    CHECK(!lost.First().output.rides);
}

// What happens to a ride when the bot is sent elsewhere, fights or is put
// somewhere else.
void TestRideInterrupted() {
    // The goal goes away in the middle of it, for an update, for a while and for
    // good, in a fight and without one.
    constexpr float ForGood = 1000.0f;
    for (const float away : { 0.0f, 5.0f, ForGood }) {
        for (const bool busy : { false, true }) {
            LiftWorld world(TwoButtonMap(), { LiftStart }, LiftGoal);
            Walker &player = world.First();
            CHECK(world.Until([&world] { return world.lift->Moves(); }, 20.0f));
            world.Run(0.5f);
            player.flags |= busy ? BB_MOVEMENT_BUSY : 0u;
            player.route.Clear();
            const float clearedAt = player.time;
            bool stands = true;
            bool leads = true;
            while (world.lift->Moves()) {
                world.Frame();
                stands = stands && world.Rides();
                leads = leads && (!world.lift->Moves() || (player.output.steering && player.output.moveSpeed == 0.0f));
                leads = leads && (player.route.HasGoal() || !player.output.hasPath);
                if (player.time - clearedAt > away) {
                    player.route.SetGoal(LiftGoal);
                }
            }

            CHECK(stands && leads);
            // In a fight the policy has the bot now; here that only stands.
            player.flags = BB_MOVEMENT_RIDES;
            CHECK(world.Until([&player] { return !player.events.empty(); }, 5.0f));
            CHECK(OneRide(player, BB_ROUTE_EVENT_LANDED));
            CHECK(!world.lift->Mover().IsOver(player.Feet(), 0.0f));
            if (away == ForGood) {
                world.Run(1.0f);
                CHECK(!player.output.steering && !player.output.rides && !player.output.hasPath);
                CHECK(player.route.Points().empty());
                continue;
            }

            if (player.time - clearedAt <= away) {
                world.Run(away);
                player.route.SetGoal(LiftGoal);
            }

            CHECK(world.Arrive(LiftGoal, 5.0f));
        }
    }

    // In a fight on a lift that rests the policy has the bot.
    LiftWorld fights(TwoButtonMap(), { LiftStart }, LiftGoal);
    CHECK(fights.Until([&fights] { return fights.Rides(); }, 20.0f));
    CHECK(!fights.lift->Moves());
    fights.First().flags |= BB_MOVEMENT_BUSY;
    fights.First().Update();
    CHECK(!fights.First().output.steering && !fights.First().output.rides && fights.First().events.empty());
    fights.First().flags = BB_MOVEMENT_RIDES;
    CHECK(fights.Arrive(LiftGoal, 20.0f));

    // Sent back to where it comes from, it gets off at the other stop and rides
    // back.
    LiftWorld back(TwoButtonMap(), { LiftStart }, LiftGoal);
    back.First().params.maxSafeFallSpeed = 100.0f;
    CHECK(back.Until([&back] { return back.lift->Moves(); }, 20.0f));
    back.First().route.SetGoal(LiftStart);
    CHECK(back.Until([&back] { return !back.First().events.empty(); }, 10.0f));
    CHECK(back.First().Feet().z > LedgeTop - 1.0f);
    CHECK(back.Arrive(LiftStart, 25.0f));
    CHECK(back.First().events.size() == 2 && back.astride == 0 && back.under == 0);

    // While it waits beside the shaft: in a fight it does as it likes, in the same
    // update, and sent elsewhere it goes there at once.
    for (const bool busy : { true, false }) {
        LiftWorld waits(TwoButtonMap(), { LiftStart }, LiftGoal, true);
        Walker &player = waits.First();
        CHECK(waits.Until([&waits] { return waits.lift->Moves(); }, 20.0f));
        CHECK(player.output.rides && player.output.steering);
        const Vec3 other(-300.0f, 300.0f, 0.0f);
        if (busy) {
            player.flags |= BB_MOVEMENT_BUSY;
        } else {
            player.route.SetGoal(other);
        }

        player.Update();
        CHECK(!player.output.rides && !player.output.steering && player.output.hasPath && player.events.empty());
        player.flags = BB_MOVEMENT_RIDES;
        CHECK(waits.Arrive(busy ? LiftGoal : other, 25.0f));
    }

    // One that no longer takes lifts gives it up too, but not on it.
    LiftWorld stops(TwoButtonMap(true), { LiftStart }, LiftGoal, true);
    CHECK(stops.Until([&stops] { return stops.lift->Moves(); }, 20.0f));
    stops.First().flags = 0;
    stops.First().Update();
    CHECK(!stops.First().output.rides && !stops.First().output.steering);
    CHECK(stops.Arrive(LiftGoal, LongWaySeconds));
    CHECK(stops.First().events.empty()
        || std::none_of(stops.First().events.begin(), stops.First().events.end(),
            [](const bb_route_event &event) { return event.move == static_cast<int>(NavMove::Ride); }));
    LiftWorld goesOn(TwoButtonMap(), { LiftStart }, LiftGoal);
    CHECK(goesOn.Until([&goesOn] { return goesOn.lift->Moves(); }, 20.0f));
    goesOn.First().flags = 0;
    CHECK(goesOn.Until([&goesOn] { return !goesOn.First().events.empty(); }, 10.0f));
    CHECK(OneRide(goesOn.First(), BB_ROUTE_EVENT_LANDED));

    // Put at a spawn, by a new round, or by whatever moves players.
    const Vec3 spawn(-400.0f, 0.0f, 0.0f);
    for (const bool newRound : { true, false }) {
        LiftWorld moved(TwoButtonMap(), { LiftStart }, LiftGoal);
        Walker &player = moved.First();
        player.flags |= BB_MOVEMENT_SHARES_BLOCKS;
        CHECK(moved.Until([&moved] { return moved.lift->Moves(); }, 20.0f));
        moved.Run(0.3f);
        if (newRound) {
            player.world.NewRound();
        }

        player.Place(spawn);
        player.Update();
        CHECK(player.output.hasPath && !player.output.rides && !player.output.steering);
        CHECK(!player.route.Points().empty() && Length(player.route.Points()[0].point - player.Feet()) < 1.0f);
        CHECK(player.events.empty() && player.world.blocks.All().empty());
    }
}

// A player that is hit at any moment on its way from the button onto the lift, and
// stands still in the fight without a goal, may be caught across the edge when the
// lift leaves. It never stays there, and gets to its goal soon after the fight.
void TestHitWhileBoarding() {
    constexpr float BoardingSeconds = 0.9f;
    constexpr float HitStep = 0.03f;
    constexpr float MostSeconds = 30.0f;
    // For how many updates it may be hurt after the fight, half a second.
    constexpr int MostHurt = 50;
    // One stands wedged at the corner of the lift that has come back, and gives the
    // ride up.
    constexpr int MostLate = 1;
    int late = 0;
    for (const bool up : { true, false }) {
        for (const float fight : { 1.0f, 2.0f, 3.0f }) {
            for (float hitAfter = 0.0f; hitAfter < BoardingSeconds; hitAfter += HitStep) {
                const Vec3 &start = up ? CageStart : CageGoal;
                const Vec3 &goal = up ? CageGoal : CageStart;
                LiftWorld world(CageMap(), { start }, goal, !up);
                Walker &player = world.First();
                // A drop is quicker down.
                player.params.maxSafeFallSpeed = 100.0f;
                CHECK(world.Until([&world] { return world.presses > 0; }, 20.0f));
                world.Run(hitAfter);
                player.flags |= BB_MOVEMENT_BUSY;
                player.route.Clear();
                world.Run(fight);
                player.flags = BB_MOVEMENT_RIDES;
                player.route.SetGoal(goal);
                const int before = world.lift->hurt;
                const bool arrives = world.Arrive(goal, MostSeconds);
                const int hurt = world.lift->hurt - before;
                CHECK(hurt <= MostHurt);
                late += arrives ? 0 : 1;
                if (!arrives && late > MostLate) {
                    const Vec3 feet = player.Feet();
                    std::fprintf(stderr, "up %d, hit after %.2f s for %.0f s: ends at %.0f %.0f %.0f, hurt %d\n", up,
                        static_cast<double>(hitAfter), static_cast<double>(fight), static_cast<double>(feet.x),
                        static_cast<double>(feet.y), static_cast<double>(feet.z), hurt);
                }
            }
        }
    }

    CHECK(late <= MostLate);
}

// A player that fights beside a lift that is away, and walks toward its route's
// goal or along its pathYaw meanwhile, gets neither under the lift nor into its
// shaft; and its route does not plan again and again.
void TestFightBesideLift() {
    constexpr float FarReach = 250.0f;
    constexpr float FightSeconds = 1.5f;
    constexpr float LiftSeconds = 6.0f;
    // How far it is pushed about.
    constexpr float Push = 1.0f;
    constexpr int MostUnderAtFirst = 10;
    struct Case {
        std::vector<std::uint8_t> file;
        Vec3 low;
        Vec3 high;
    };
    struct Pace {
        float reach;
        bool followsYaw;
    };
    const Pace paces[] = { { Walker::UsualReach, false }, { FarReach, false }, { Walker::UsualReach, true } };
    const Case cases[] = { { TwoButtonMap(), LiftStart, LiftGoal }, { CageMap(), CageStart, CageGoal } };
    for (const Case &test : cases) {
        for (const bool up : { true, false }) {
            for (const Pace &pace : paces) {
                LiftWorld world(test.file, { up ? test.low : test.high }, up ? test.high : test.low, up);
                Walker &player = world.First();
                // A drop is quicker down.
                player.params.maxSafeFallSpeed = 100.0f;
                player.reach = pace.reach;
                player.followsYaw = pace.followsYaw;
                const auto ridesNext = [&player] {
                    const std::vector<NavWaypoint> &points = player.route.Points();
                    return player.route.Next() < points.size()
                        && points[player.route.Next()].move == NavMove::Ride;
                };
                CHECK(world.Until(ridesNext, 20.0f));
                const float height = player.Feet().z;
                player.flags |= BB_MOVEMENT_BUSY;
                world.Run(FightSeconds);
                CHECK(ridesNext());
                // At a run its hull may cross the lift's edge as it comes, but not later.
                CHECK(world.under <= (pace.followsYaw ? MostUnderAtFirst : 0));
                world.under = 0;

                // A plan begins where the player is, so it shows when that moves.
                int plans = 0;
                const Vec3 stands = player.state.origin;
                const float end = player.time + 1.0f;
                for (bool east = false; player.time < end; east = !east) {
                    player.state.origin = stands + Vec3(east ? Push : -Push, 0.0f, 0.0f);
                    player.Update();
                    player.time += player.params.frameSeconds;
                    plans += SamePoint(player.route.Points()[0].point, player.Feet()) ? 1 : 0;
                    CHECK(!player.output.steering && player.output.hasPath);
                }

                CHECK(plans <= 1);
                player.state.origin = stands;

                // Somebody else calls the lift.
                world.lift->Use(up ? 0 : 1, player.time);
                world.Run(LiftSeconds);
                CHECK(world.lift->trips == 1 && world.lift->IsAt(up ? 0 : 1));
                CHECK(world.under == 0 && world.lift->hurt == 0 && player.Feet().z == height);

                // After the fight it rides.
                player.flags = BB_MOVEMENT_RIDES;
                CHECK(world.Arrive(up ? test.high : test.low, 25.0f));
            }
        }
    }
}

// A player that is on a lift that rests finds its way from there.
void TestPlanFromMover() {
    for (const bool up : { false, true }) {
        const Vec3 start(250.0f, 0.0f, up ? UpperFloor : CageFloor);
        for (const Vec3 &goal : { CageStart, CageGoal }) {
            LiftWorld world(CageMap(), { start }, goal, up);
            world.First().params.maxSafeFallSpeed = 100.0f;
            world.First().Update();
            CHECK(world.First().output.hasPath);
            CHECK(world.Arrive(goal, 25.0f));
            CHECK(world.under == 0 && world.astride == 0);
        }
    }

    // While it moves there is none.
    LiftWorld moving(CageMap(), { Vec3(250.0f, 0.0f, CageFloor) }, CageStart);
    moving.First().world.brushes.Set(moving.lift->Mover().model, MoverState(moving.lift->Mover(), 1.0f, 120.0f));
    moving.First().Update();
    CHECK(!moving.First().output.hasPath);
}

// Bots tell each other what lift is closed, and that one works.
void TestRideShared() {
    LiftWorld world(TwoButtonMap(true), { LiftStart }, LiftGoal);
    Walker &player = world.First();
    player.flags |= BB_MOVEMENT_SHARES_BLOCKS;
    world.lift->broken = true;
    const NavKey key { BrushArea, world.lift->Mover().model };
    CHECK(world.Until([&player] { return !player.events.empty(); }, 30.0f));
    CHECK(player.world.blocks.All().size() == 1 && player.world.blocks.All()[0].key == key);
    CHECK(player.world.blocks.Find(key, player.time) == nullptr);
    player.world.blocks.Report(key, player.entity + 1, player.time);
    CHECK(player.world.blocks.Find(key, player.time) != nullptr);

    LiftWorld works(TwoButtonMap(true), { LiftStart }, LiftGoal);
    works.First().flags |= BB_MOVEMENT_SHARES_BLOCKS;
    works.First().world.blocks.Report(key, 2, works.First().time);
    CHECK(works.Arrive(LiftGoal, 25.0f));
    CHECK(OneRide(works.First(), BB_ROUTE_EVENT_LANDED));
    CHECK(works.First().world.blocks.All().empty());
}

// Who asks for room on a lift, and when.
constexpr int RoomSelf = 1;
constexpr float RoomTime = 100.0f;

// Nobody steps onto a lift where a living teammate stands.
void TestRoomOnLift() {
    constexpr int Other = 2;
    constexpr float Time = RoomTime;
    constexpr float Beside = 34.0f;
    const Walker walker(TwoButtonMap(), LiftStart);
    const std::vector<NavMover> &movers = walker.graph.Movers();
    CHECK(movers.size() == 1);
    if (movers.size() != 1) {
        return;
    }

    // Each has a place of its own on it, and nobody waits where one gets off. A post
    // beside the way onto it leaves no room there.
    const NavMover &lift = movers[0];
    CHECK(lift.spots.size() >= 3 && lift.stops[0].waits.size() >= 3 && lift.stops[1].waits.size() >= 3);
    const auto isApart = [](const std::vector<Vec3> &places) {
        for (std::size_t index = 0; index < places.size(); index++) {
            for (std::size_t other = 0; other < index; other++) {
                if (Apart(places[index], places[other]) < PlayerSpacing) {
                    return false;
                }
            }
        }

        return true;
    };
    CHECK(isApart(lift.spots));
    for (const NavStop &stop : lift.stops) {
        CHECK(isApart(stop.waits));
        for (const Vec3 &wait : stop.waits) {
            CHECK(!lift.IsOver(wait, -PlayerSpacing * 0.5f) && Length2D(wait - stop.button.feet) >= PlayerSpacing);
        }
    }

    const Vec3 gate(280.0f, -8.0f, LedgeTop);
    const TestBrush post { { 264.0f, -38.0f, LedgeTop }, { 270.0f, -32.0f, LedgeTop + 80.0f }, "func_wall", "" };
    CHECK(Boards(walker.map, lift, 1, gate) && HasSideRoom(walker.map, lift, 1, gate));
    const Walker narrow(LedgeMap({ LedgeLift(), Button(LowButton), Button(HighButton), post }), LiftStart);
    CHECK(narrow.graph.Movers().size() == 1);
    CHECK(Boards(narrow.map, lift, 1, gate) && !HasSideRoom(narrow.map, lift, 1, gate));

    const Vec3 place(movers[0].ride.x, movers[0].ride.y, movers[0].stops[0].floorZ);
    bb_player_state other {};
    other.entity_index = Other;
    other.team = BB_TEAM_CT;
    other.flags = BB_PLAYER_ALIVE;
    other.origin = { place.x, place.y, place.z + StandingHalfHeight };
    MoverUse use;
    const auto hasRoom = [&](const Vec3 &feet, float time = RoomTime, int team = BB_TEAM_CT, int entity = RoomSelf) {
        return use.HasRoom(entity, team, feet, time);
    };
    CHECK(hasRoom(place));
    use.SetPlayers(movers, &other, 1, Time);
    CHECK(!hasRoom(place) && !hasRoom(place + Vec3(Beside - 4.0f, 0.0f, 0.0f)));
    CHECK(hasRoom(place + Vec3(Beside, 0.0f, 0.0f)) && hasRoom(place + Vec3(0.0f, 0.0f, LedgeTop)));
    CHECK(hasRoom(place, Time, BB_TEAM_TERRORIST) && hasRoom(place, Time, BB_TEAM_CT, Other));
    // What was told long ago says nothing.
    CHECK(!hasRoom(place, Time + 0.4f) && hasRoom(place, Time + 0.6f) && hasRoom(place, Time - 1.0f));

    other.flags = 0;
    use.SetPlayers(movers, &other, 1, Time);
    CHECK(hasRoom(place));
    other.flags = BB_PLAYER_ALIVE | BB_PLAYER_DUCKING;
    other.origin.x += 2.0f * RoomHalfWidth;
    use.SetPlayers(movers, &other, 1, Time);
    CHECK(hasRoom(place + Vec3(2.0f * RoomHalfWidth, 0.0f, 0.0f)));

    // A player waits beside a lift with a teammate in its place.
    LiftWorld world(TwoButtonMap(), { LiftStart, Vec3(-100.0f, 300.0f, 0.0f) }, LiftGoal);
    Walker &blocker = *world.players[1];
    blocker.route.Clear();
    const NavLink *ride = nullptr;
    for (const NavNode &area : world.First().graph.Areas()) {
        for (const NavLink &link : area.links) {
            ride = ride == nullptr && link.move == NavMove::Ride && link.stop == 0 ? &link : ride;
        }
    }

    CHECK(ride != nullptr);
    if (ride == nullptr) {
        return;
    }

    const Vec3 inside = movers[0].Inside(ride->from);
    blocker.Place(Vec3(inside.x, inside.y, movers[0].stops[0].floorZ));
    bool stepped = false;
    world.Until([&] {
        stepped = stepped || movers[0].IsOver(world.First().Feet(), 0.0f);
        return world.lift->trips > 0;
    }, 20.0f);
    CHECK(world.lift->trips == 1 && !stepped);
}

std::string Target(const std::string &name, const Vec3 &origin) {
    return "{\n\"classname\" \"info_teleport_destination\"\n" + Key("targetname", name)
        + Key("origin", Text(origin.x) + " " + Text(origin.y) + " " + Text(origin.z)) + "}\n";
}

// Teleports are ways, and nobody walks into one on its way past it.
void TestTeleports() {
    const Vec3 start(100.0f, -300.0f, 0.0f);
    const Vec3 goal(400.0f, 100.0f, LedgeTop);
    const TestPart box = { { 200.0f, -300.0f, 0.0f }, { 260.0f, -240.0f, 80.0f } };
    const auto file = [&box](const std::string &keys, const Vec3 &to) {
        const TestBrush trigger { { box.lo[0], box.lo[1], box.lo[2] }, { box.hi[0], box.hi[1], box.hi[2] },
            "trigger_teleport", keys };
        return LedgeMap({ trigger }, false, Target("up", to) + Target("up", Vec3(-300.0f, 0.0f, 10.0f)));
    };
    const Vec3 exit(350.0f, 0.0f, LedgeTop + 30.0f);
    const std::string leads = Key("target", "up");
    Walker player(file(leads, exit), start);
    player.route.SetGoal(goal);
    CHECK(CountLinks(player.graph, NavMove::Teleport) > 0);
    int teleported = 0;
    constexpr int Frames = 1500;
    for (int frame = 0; frame < Frames && !player.At(goal); frame++) {
        player.Frame();
        const Vec3 feet = player.Feet();
        if (feet.x > box.lo[0] - 16.0f && feet.x < box.hi[0] + 16.0f && feet.y > box.lo[1] - 16.0f
            && feet.y < box.hi[1] + 16.0f && feet.z < box.hi[2]) {
            player.state.origin = exit + Vec3(0.0f, 0.0f, StandingHalfHeight + 1.0f);
            player.state.velocity = Vec3();
            player.state.onGround = false;
            teleported++;
        }
    }

    CHECK(player.At(goal) && teleported == 1);
    CHECK(player.events.size() == 1 && player.events[0].kind == BB_ROUTE_EVENT_LANDED
        && player.events[0].move == static_cast<int>(NavMove::Teleport));

    // Past it, not through it.
    const auto passes = [&box](const NavGraph &graph) {
        std::vector<NavStep> path;
        const Vec3 west(100.0f, -270.0f, 0.0f);
        const Vec3 east(400.0f, -270.0f, 0.0f);
        CHECK(graph.FindPath(west, east, NavAbility::From(MovementParams()), path));
        std::vector<NavWaypoint> points;
        NavGraph::Smooth(west, east, path, points);
        bool touches = false;
        for (std::size_t index = 1; index < points.size(); index++) {
            constexpr int Parts = 100;
            for (int part = 0; part <= Parts; part++) {
                const float along = static_cast<float>(part) / static_cast<float>(Parts);
                const Vec3 at = points[index - 1].point + (points[index].point - points[index - 1].point) * along;
                touches = touches
                    || (at.x > box.lo[0] - 16.0f && at.x < box.hi[0] + 16.0f && at.y > box.lo[1] - 16.0f
                        && at.y < box.hi[1] + 16.0f);
            }
        }

        return !touches;
    };
    CHECK(passes(player.graph));

    // One that leads nowhere known has no link, and is kept from all the same;
    // one that leaves players alone is no teleport.
    const std::pair<std::string, Vec3> closed[] = { { leads + Key("master", "gate"), exit }, { "", exit },
        { Key("target", "nowhere"), exit }, { leads, Vec3(350.0f, 0.0f, LedgeTop + 90.0f) },
        { leads, Vec3(350.0f, 0.0f, 100.0f) }, { leads, Vec3(9000.0f, 0.0f, 0.0f) } };
    for (const auto &[keys, to] : closed) {
        Bsp map;
        std::string error;
        const std::vector<std::uint8_t> other = file(keys, to);
        CHECK(map.Load(other.data(), other.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        CHECK(CountLinks(graph, NavMove::Teleport) == 0);
        CHECK(passes(graph));
        const int area = graph.AreaAt(Vec3(230.0f, -270.0f, 0.0f));
        CHECK(area < 0 || graph.Areas()[static_cast<std::size_t>(area)].links.empty());
    }

    Bsp map;
    std::string error;
    const std::vector<std::uint8_t> harmless = file(leads + Key("spawnflags", "2"), exit);
    CHECK(map.Load(harmless.data(), harmless.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    CHECK(CountLinks(graph, NavMove::Teleport) == 0 && !passes(graph));
}

// A map without lifts has the graph it would have without the doors, and nothing
// of what lifts need.
void TestNoMovers() {
    const auto contents = [](const std::vector<TestBrush> &brushes) {
        Bsp map;
        std::string error;
        const std::vector<std::uint8_t> file = LedgeMap(brushes, true);
        CHECK(map.Load(file.data(), file.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        CHECK(graph.Movers().empty());
        CHECK(std::all_of(graph.Areas().begin(), graph.Areas().end(), [](const NavNode &area) {
            return area.under == -1 && (area.flags & NavUnderMover) == 0;
        }));
        return Contents(graph);
    };
    const std::vector<std::uint32_t> plain = contents({});
    // A door to the side, one that opens upward in a frame, one with nothing beside
    // it up there, and buttons.
    const TestPart box = { { LiftLow[0], LiftLow[1], 0.0f }, { LiftHigh[0], LiftHigh[1], LiftThickness } };
    CHECK(contents({ Door(box, Key("angles", "0 90 0")) }) == plain);
    CHECK(contents({ Lift({ { 140.0f, -60.0f, 0.0f }, { 148.0f, 60.0f, 100.0f } }, 100.0f) }) == plain);
    CHECK(contents({ Lift(box, 120.0f), Button(LowButton) }) == plain);
}

// A walled yard with a grate before it, in it a ladder onto the first of the two
// platforms with the learned way, and on the second one a lift to a ledge. The gap
// can be jumped elsewhere too, but takes longer there; for the others there is no
// other way.
constexpr float YardGateY = -360.0f;
constexpr Vec3 AllStart(-100.0f, YardGateY, 0.0f);
constexpr float HighLedge = WayTop + LiftThickness + 120.0f;
constexpr Vec3 AllGoal(400.0f, 400.0f, HighLedge);

std::vector<std::uint8_t> AllMap() {
    constexpr float Wall = LiftRoomHeight;
    constexpr float LadderSouth = -230.0f;
    std::vector<TestBox> boxes = WayBoxes();
    boxes.push_back({ 60.0f, LadderSouth, 160.0f, -130.0f, WayTop });
    boxes.push_back({ 30.0f, -430.0f, 40.0f, YardGateY - OpeningHalfWidth, Wall });
    boxes.push_back({ 30.0f, YardGateY + OpeningHalfWidth, 40.0f, -228.0f, Wall });
    boxes.push_back({ 30.0f, -240.0f, 64.0f, -228.0f, Wall });
    boxes.push_back({ 30.0f, -430.0f, 230.0f, -420.0f, Wall });
    boxes.push_back({ 220.0f, -430.0f, 230.0f, -150.0f, Wall });
    boxes.push_back({ 330.0f, 60.0f, 505.0f, 290.0f, WayTop });
    boxes.push_back({ 330.0f, 290.0f, 505.0f, 500.0f, HighLedge });
    const TestBrush ladder { { 94.0f, LadderSouth - 4.0f, 0.0f }, { 126.0f, LadderSouth, WayTop }, "func_ladder", "" };
    const TestBrush lift = Lift({ { 340.0f, 180.0f, WayTop }, { 450.0f, 290.0f, WayTop + LiftThickness } },
        HighLedge - WayTop - LiftThickness);
    const TestBrush button = Button({ { 334.0f, 96.0f, WayTop + 40.0f }, { 338.0f, 106.0f, WayTop + 56.0f } });
    const TestBrush grate = BreakableBox(Vec3(32.0f, YardGateY - OpeningHalfWidth, 0.0f),
        Vec3(38.0f, YardGateY + OpeningHalfWidth, Wall));
    return BoxesMap(boxes, { grate, ladder, lift, button }, "", LiftRoomHeight);
}

// What became of a player on its way over AllMap.
struct AllTrip {
    bool arrived = false;
    float seconds = 0.0f;
    Vec3 feet;
    int hurt = 0;
    std::vector<bb_route_event> events;
};

AllTrip CrossAll(const std::vector<std::uint8_t> &file, std::uint32_t flags) {
    constexpr float MostSeconds = 60.0f;
    NavBuildParams build;
    build.ways = { WayOver() };
    Breaker walker(file, AllStart, AllGoal, build);
    CHECK(walker.graph.Movers().size() == 1 && walker.graph.Ways().size() == 1);
    AllTrip trip;
    if (walker.graph.Movers().size() != 1) {
        return trip;
    }

    walker.flags = flags;
    SimulatedMover lift(walker.graph);
    const float start = walker.time;
    while (walker.time < start + MostSeconds && !walker.At(AllGoal)) {
        const int model = lift.Mover().model;
        walker.world.brushes.Set(model, lift.State());
        // The masks know the lift only while the grate is whole.
        if (walker.mask == TraceMask::Broken) {
            walker.solid = { model, Vec3(0.0f, 0.0f, lift.Offset()) };
        }

        walker.Frame();
        if (walker.output.use) {
            lift.Use(0, walker.time);
        }

        lift.Step({ &walker }, walker.time, walker.params.frameSeconds);
    }

    trip.arrived = walker.At(AllGoal);
    trip.seconds = walker.time - start;
    trip.feet = walker.Feet();
    trip.hurt = lift.hurt;
    trip.events = walker.events;
    return trip;
}

void TestAllOn() {
    constexpr std::uint32_t All = BB_MOVEMENT_BREAKS | BB_MOVEMENT_SHARES_BLOCKS | BB_MOVEMENT_LADDER_TURNS
        | BB_MOVEMENT_WAYS | BB_MOVEMENT_RIDES;
    const std::vector<std::uint8_t> file = AllMap();
    const AllTrip first = CrossAll(file, All);
    CHECK(first.arrived && first.hurt == 0);
    std::vector<int> landed;
    for (const bb_route_event &event : first.events) {
        CHECK(event.kind == BB_ROUTE_EVENT_LANDED);
        landed.push_back(event.move);
    }

    CHECK(landed == std::vector<int>({ BreakMove, static_cast<int>(NavMove::Ladder), static_cast<int>(NavMove::Way),
                        static_cast<int>(NavMove::Ride) }));

    const AllTrip second = CrossAll(file, All);
    CHECK(second.arrived && second.seconds == first.seconds && SamePoint(second.feet, first.feet));
    CHECK(second.events.size() == first.events.size());
    for (std::size_t index = 0; index < std::min(first.events.size(), second.events.size()); index++) {
        const bb_route_event &left = first.events[index];
        const bb_route_event &right = second.events[index];
        CHECK(left.kind == right.kind && left.move == right.move && left.cause == right.cause
            && left.seconds == right.seconds);
    }

    for (const std::uint32_t without : { BB_MOVEMENT_BREAKS, BB_MOVEMENT_RIDES }) {
        NavBuildParams build;
        build.ways = { WayOver() };
        Breaker walker(file, AllStart, AllGoal, build);
        walker.flags = All & ~without;
        walker.Update();
        CHECK(!walker.output.hasPath);
    }
}

} // namespace

int main() {
    TestLoading();
    TestMapCrc();
    TestTraces();
    TestVisibility();
    TestNavigation();
    TestWorldBounds();
    TestClearSpans();
    TestMovement();
    TestNavAbility();
    TestNavGraph();
    TestRoute();
    TestRouteFailure();
    TestHopReach();
    TestHopBesideRamp();
    TestHopRests();
    TestHopWithoutJumps();
    TestHopInPassing();
    TestHopBrakes();
    TestHopInTheAir();
    TestHopOverCrest();
    TestHopOntoLadder();
    TestHopFromNarrowLedge();
    TestHopNotWhileFalling();
    TestHopFromBelowTakeoff();
    TestHopKeptFromTakeoff();
    TestHopLimits();
    TestHopSlips();
    TestHopLeavesLip();
    TestHopOnSmallTop();
    TestHopGivesUp();
    TestAttemptFalls();
    TestHopsTested();
    TestHopsBesideWay();
    TestWayInWay();
    TestHopsKept();
    TestPlanCountsRest();
    TestBrushModels();
    TestMoveNames();
    TestDelays();
    TestDelayedPaths();
    TestRouteEvents();
    TestAttemptLands();
    TestAttemptStays();
    TestNextPoint();
    TestRouteClosures();
    TestCorners();
    TestWalksStraight();
    TestWalksThroughBroken();
    TestBrokenAreCheap();
    TestWalksNowhere();
    TestLateThroughDoorway();
    TestStepFromStand();
    TestFallsOffAgain();
    TestOnlyWayAgain();
    TestFollowsRunner();
    TestGapUp();
    TestGapRunUp();
    TestGapCost();
    TestGapFromJump();
    TestGapRests();
    TestGapFromSill();
    TestDuckedDrop();
    TestDuckedDropUnhurt();
    TestDuckedDropEnds();
    TestDuckedDropCost();
    TestAttemptClimbs();
    TestLadders();
    TestDuckedLadderEdge();
    TestLadderSides();
    TestLeaningLadder();
    TestLadderFromBehind();
    TestLadderLimits();
    TestClimbing();
    TestHangsStill();
    TestLooksOnLadder();
    TestClimbsDownSafely();
    TestClimbsDownFromEdge();
    TestClimbsRoundCorner();
    TestJumpsOntoNarrowLedge();
    TestCutOffFromLadder();
    TestLeavesLadder();
    TestHangsWithoutKeys();
    TestDropPastLadder();
    TestCaughtOverEdge();
    TestCaughtBelowVent();
    TestCaughtOnLadder();
    TestCaughtUpdatedTwice();
    TestTurnsRoundOnLadder();
    TestStuckOnLadder();
    TestClimbWithoutGoal();
    TestJumpWithoutGoal();
    TestRouteStartsAfresh();
    TestFrozen();
    TestEscortWays();
    TestBreakableTraces();
    TestPathThroughBreakable();
    TestBreakPrice();
    TestBreakableGround();
    TestConditionalGround();
    TestLinksBesideBreakables();
    TestBrushVersions();
    TestBreaking();
    TestBreakingGivenUp();
    TestBreakingInterrupted();
    TestBreakingRaisedGrate();
    TestBreakingWithoutView();
    TestBreakingAroundGap();
    TestLeaningOnBreakable();
    TestBlocks();
    TestBlockedWays();
    TestWalksThroughBlock();
    TestOnlyWayBlocked();
    TestBlockedBothWays();
    TestNotStuck();
    TestStuckBeforeMoves();
    TestStuckClocks();
    TestHearsOfBlock();
    TestPeopleInTheWay();
    TestFailedMovesShared();
    TestUnbrokenShared();
    TestWayFile();
    TestLearnedWay();
    TestRunUp();
    TestDuckedRunUp();
    TestWayBudget();
    TestWaysLeftOut();
    TestWayAbility();
    TestWayGround();
    TestWayTurns();
    TestWayHeld();
    TestWayGivenUp();
    TestWayFailure();
    TestReadMovers();
    TestRideLinks();
    TestCage();
    TestUnderMover();
    TestRideCosts();
    TestRide();
    TestRideTogether();
    TestLiftSentOff();
    TestRideGivenUp();
    TestRideInterrupted();
    TestHitWhileBoarding();
    TestFightBesideLift();
    TestPlanFromMover();
    TestRideShared();
    TestRoomOnLift();
    TestTeleports();
    TestNoMovers();
    TestAllOn();

    if (g_failures != 0) {
        std::fprintf(stderr, "%d map check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("map: all checks passed");
    return 0;
}
