// Map loading checks on a synthetic version 30 BSP: a walled room with a
// pillar, a glass wall brush entity and two visibility leaves; and the
// movement simulation and navigation generated in it.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "map/bsp.h"
#include "map/movement.h"
#include "map/nav.h"
#include "map/navgraph.h"
#include "map/route.h"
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

// Leads a simulated player from the west of the room to goal along a route
// over the boxes: walking toward the route's goal a little ahead, and as the
// route steers through special moves. Returns whether it arrived; planned
// and moves tell whether the route found a way and which moves it took.
bool FollowRoute(const std::vector<TestBox> &boxes, const Vec3 &goal, bool &planned, std::vector<NavMove> &moves) {
    constexpr float Reach = 64.0f;
    constexpr int Frames = 2000;
    constexpr float ArriveDistance = 32.0f;
    constexpr float DegreesPerRadian = 57.2957795f;
    const std::vector<std::uint8_t> file = BoxesMap(boxes);
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    const MovementParams params;
    const PlayerMover mover(map, params);
    PlayerMoveState state = mover.Stand(Vec3(-400.0f, -300.0f, 0.0f));
    Route route;
    route.SetGoal(goal);
    planned = false;
    moves.clear();
    for (int frame = 0; frame < Frames; frame++) {
        RouteInput input;
        input.feet = Vec3(state.origin.x, state.origin.y, PlayerMover::FeetZ(state));
        input.velocity = state.velocity;
        input.onGround = state.onGround;
        input.time = static_cast<float>(frame) * params.frameSeconds;
        input.reach = Reach;
        const bool there = Length2D(input.feet - goal) <= ArriveDistance && std::fabs(input.feet.z - goal.z) <= 1.0f;
        if (state.onGround && there) {
            return true;
        }

        RouteOutput output;
        route.Update(graph, input, output);
        planned = planned || output.hasPath;
        for (const NavWaypoint &point : route.Points()) {
            if (std::find(moves.begin(), moves.end(), point.move) == moves.end()) {
                moves.push_back(point.move);
            }
        }

        MoveInput keys;
        if (output.steering) {
            keys.yaw = output.moveYaw;
            keys.forward = output.moveSpeed;
            keys.jump = output.jump;
            keys.duck = output.duck;
        } else if (output.hasPath && Length2D(output.goal - input.feet) > 1.0f) {
            keys.yaw = std::atan2(output.goal.y - input.feet.y, output.goal.x - input.feet.x) * DegreesPerRadian;
            keys.forward = params.maxSpeed;
            keys.duck = output.duck;
        }

        mover.Step(state, keys);
    }

    return false;
}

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
        const bool arrived = FollowRoute(boxes, Vec3(250.0f, 0.0f, test.height), planned, moves);
        CHECK(planned == test.reachable);
        CHECK(arrived == test.reachable);
        CHECK(!test.reachable || Took(moves, test.move));
    }

    // A stair of crouch jumps to a platform, an 80-unit pit 100 deep, and
    // the far platform, higher than any jump from the pit's floor.
    constexpr float StairTop = 50.0f;
    constexpr float PlatformTop = 100.0f;
    const std::vector<TestBox> boxes = {
        { 100.0f, -BoxHalfDepth, 200.0f, BoxHalfDepth, StairTop },
        { 200.0f, -BoxHalfDepth, 280.0f, BoxHalfDepth, PlatformTop },
        { 360.0f, -BoxHalfDepth, 480.0f, BoxHalfDepth, PlatformTop },
    };
    bool planned = false;
    std::vector<NavMove> moves;
    CHECK(FollowRoute(boxes, Vec3(430.0f, 0.0f, PlatformTop), planned, moves));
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
    constexpr float DegreesPerRadian = 57.2957795f;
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
        CHECK(graph.FindPath(start, goal, ability, other, { { jump->from, jump->to } }));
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

    if (g_failures != 0) {
        std::fprintf(stderr, "%d map check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("map: all checks passed");
    return 0;
}
