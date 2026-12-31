#include "map/navgraph.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <queue>
#include <string>
#include <tuple>
#include <utility>

#include "map/gaps.h"

namespace cse::botbrain {

namespace {

// FNV-1a over numbers, low byte first, so that it is the same on every machine.
class IdSum {
public:
    void Whole(std::int32_t value) {
        constexpr std::uint32_t Prime = 16777619u;
        constexpr int ByteBits = 8;
        constexpr std::uint32_t ByteMask = 0xFFu;
        std::uint32_t rest = static_cast<std::uint32_t>(value);
        for (std::size_t index = 0; index < sizeof(value); index++) {
            m_value = (m_value ^ (rest & ByteMask)) * Prime;
            rest >>= ByteBits;
        }
    }

    // In eighths, which hides what the last bits of a float differ by.
    void Number(float value) {
        constexpr float Parts = 8.0f;
        constexpr float Bound = 1.0e6f;
        Whole(static_cast<std::int32_t>(std::lround(Parts * std::clamp(value, -Bound, Bound))));
    }

    void Place(const Vec3 &place) {
        Number(place.x);
        Number(place.y);
        Number(place.z);
    }

    std::uint32_t Value() const {
        return m_value;
    }

private:
    static constexpr std::uint32_t Start = 2166136261u;
    std::uint32_t m_value = Start;
};

constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;
// Ducking in the air lifts the feet by the difference of the hulls.
constexpr float DuckLift = StandingHalfHeight - DuckingHalfHeight;
constexpr float PlayerHeight = 2.0f * StandingHalfHeight;
// Spawn points are this far above the ground they stand on, at most.
constexpr float SpawnReach = 40.0f;
constexpr float MinGroundNormal = 0.7f;
// Players rest this far above the ground (the engine's DIST_EPSILON); a hull
// exactly on a clip plane starts solid.
constexpr float RestHeight = 0.03125f;
// Feet within this of a sample's height stand on it.
constexpr float LandTolerance = 2.0f;
// Cells of one area lie within this of its plane.
constexpr float PlaneTolerance = 1.0f;
// Clear room a jump needs above the height it reaches.
constexpr float JumpClearance = 1.0f;
// Floors by a ladder are looked for this far around it, and this far below
// its bottom and above its top.
constexpr float LadderReach = 40.0f;
constexpr float LadderBelow = 24.0f;
// Floors along a ladder are at least this far apart, and a sample sees the
// ladder when a line to its middle ends this near it.
constexpr float LadderFloorGap = 36.0f;
constexpr float LadderSightSlack = 4.0f;
// Where a route leads one that gets onto a ladder: this far before its box.
constexpr float LadderMountInset = 12.0f;
// Players climb ladders at most this fast (MAX_CLIMB_SPEED).
constexpr float LadderSpeed = 200.0f;
// Getting onto and off a ladder, and gathering for a jump, take a moment.
constexpr float LadderMountSeconds = 0.5f;
constexpr float JumpPrepareSeconds = 0.1f;
constexpr float CrouchJumpExtraSeconds = 0.05f;
constexpr float TeleportSeconds = 0.1f;
// Friction doubles where the ground ahead lies deeper than this below a
// ducked player's feet, and all but stops it: it hops off such a ledge, which
// takes it this much longer than to walk and fall (0.58 s over 178 such drops
// of 25 maps, by the simulated player). Where the height of the hop would make the
// landing hurt it creeps over the edge, for about this long at the default speed and
// slower players for longer.
constexpr float LedgeDepth = 34.0f + DuckingHalfHeight;
constexpr float LedgeHopSeconds = 0.6f;
constexpr float LedgeCreepSeconds = 2.0f;
// Of the places to hop from one area to another so many are tried, those with a
// rise in steps of this from the least first.
constexpr std::size_t HopCandidates = 3;
constexpr float HopRiseStep = 4.0f;
// The same for gaps and what they span. Trying those takes more frames.
constexpr float GapSpanStep = 8.0f;
constexpr int GapFrameShare = 4;
// Whoever hops this near the line of a learned way gets in the way of one that comes
// running up to that: more than two bodies side by side are wide.
constexpr float HopWayDistance = 48.0f;
// So much dearer than a hop between the same areas is a learned way that runs up in the
// way of another one.
constexpr float WayInWaySeconds = 0.1f;
// What it costs a player to miss a hop: about what two tries in vain took bots.
constexpr float HopMissSeconds = 3.0f;
// The longest simulated gap jump, and how many run-up speeds are tried.
constexpr int GapFrames = 300;
constexpr int GapSpeedSearches = 6;
// A gap landing must clear the gap: land no nearer than this short of the
// sample landed on.
constexpr float GapLandingSlack = 8.0f;
// The lowest a gap jump may land below its takeoff.
constexpr float MaxGapFall = 320.0f;
constexpr float Unreachable = std::numeric_limits<float>::infinity();
constexpr int ContentsWater = -3;
constexpr int ContentsLava = -5;
constexpr float DegreesPerRadian = 57.2957795f;
// Columns are sampled at their centre and this fraction of a cell off it
// along each axis.
constexpr float NudgeDivisor = 3.0f;
constexpr std::size_t NudgeCount = 5;
// Columns this near a breakable are looked at again with it gone: the hull's
// half width, a link's length and what samples lie off their columns' centres.
constexpr float HullHalfWidth = 16.0f;
constexpr float BreakMargin = HullHalfWidth + 16.0f + 8.0f;
// The most samples of ground behind breakables, far more than any map has.
constexpr std::size_t MaxOpenedCells = 16384;
// Turning a quarter around to a breakable takes this long.
constexpr float BreakTurnSeconds = 0.5f;
// What a bot walks further for rather than be heard breaking something.
constexpr float BreakNoiseSeconds = 2.0f;
// Learned ways were seen and checked with the default gravity and jump; a
// server's may differ from those by this share.
constexpr float WayTolerance = 0.01f;
// Buttons are looked for this far from where one gets onto a lift. The way from
// there is walked at this speed, a run of 250 less a fifth for turning and
// getting going.
constexpr float ButtonDistance = 256.0f;
constexpr float ButtonWalkSpeed = 200.0f;
constexpr float ButtonLineLift = 2.0f;
// Places to wait for a lift are looked for this far from there, and at least this
// far beside the line on which others get off, which ends this far beyond there: a
// player's width and room to pass.
constexpr float WaitDistance = 160.0f;
constexpr float WaitAside = 48.0f;
constexpr float LeaveLength = 64.0f;
// The most buttons of a lift that are looked at.
constexpr std::size_t MaxMoverButtons = 16;
// A lift that takes longer from stop to stop, to start or until it can be called
// again is not ridden: every ride has to end some time.
constexpr float MaxMoverSeconds = 60.0f;
// Ground this far below the place where a teleport puts a player is under it.
constexpr float TeleportFall = PlayerHeight;

constexpr int DirectionCount = 8;
constexpr std::array<int, DirectionCount> DirX = { 1, 1, 0, -1, -1, -1, 0, 1 };
constexpr std::array<int, DirectionCount> DirY = { 0, 1, 1, 1, 0, -1, -1, -1 };
constexpr int DirectionEast = 0;
constexpr int DirectionNorth = 2;

int Opposite(int direction) {
    return (direction + DirectionCount / 2) % DirectionCount;
}

struct Cell {
    int column = 0;
    Vec3 feet;
    // How far the ducking hull's origin can rise above its resting height.
    float clear = 0.0f;
    std::uint8_t flags = 0;
    int area = -1;
    // Per direction: the sample walked to, or -1.
    std::array<int, DirectionCount> walk {};
    // As a node's.
    int support = 0;
    NavModels needs {};
    int under = -1;
    // The teleport a player that stands here is in, or -1.
    int teleport = -1;
};

struct CellLink {
    int from = -1;
    int to = -1;
    NavMove move = NavMove::Walk;
    float rise = 0.0f;
    float fall = 0.0f;
    float span = 0.0f;
    float headroom = 0.0f;
    Vec3 fromFeet;
    Vec3 toFeet;
    NavModels breaks {};
    int record = -1;
};

// What a test of a move collides with.
struct Solids {
    TraceMask mask = TraceMask::Navigation;
    const ExtraBrush *extra = nullptr;
};

// A move from a sample to one of a neighbouring column.
struct Move {
    int target = -1;
    NavMove move = NavMove::Walk;
    float rise = 0.0f;
    float fall = 0.0f;
};

bool Names(const NavModels &models, int model) {
    return std::find(models.begin(), models.end(), model) != models.end();
}

// Whether models names any; they are ascending, but for the 0s after them.
bool NamesAny(const NavModels &models) {
    return models[0] != 0;
}

// Adds model after the others; false when there is no place left for it.
bool AddModel(NavModels &models, int model) {
    for (int &place : models) {
        if (place == 0) {
            place = model;
            return true;
        }
    }

    return false;
}

// How long a gap jump is in the air until its feet are drop units below its
// start (negative: above). Onto ground higher than a jump lifts the feet it
// lands ducked, which lifts them the rest.
float ArcSeconds(const NavAbility &ability, float drop) {
    const float standing = ability.AirSeconds(drop);
    return standing < 0.0f ? ability.AirSeconds(drop + DuckLift) : standing;
}

// Whether a server's value is the one learned ways were made with.
bool IsUsual(float value, float usual) {
    return std::fabs(value - usual) <= usual * WayTolerance;
}

// The delay for a brush model, 0 for none. Brushes sort before areas.
float BrushDelay(const std::vector<NavDelay> &delays, int model) {
    const NavKey key { BrushArea, model };
    const auto delay =
        std::find_if(delays.begin(), delays.end(), [&key](const NavDelay &value) { return !(value.key < key); });
    return delay != delays.end() && delay->key == key && delay->seconds > 0.0f ? delay->seconds : 0.0f;
}

// The column or row of cells that a place along one axis lies in. A caller's place may
// be anywhere: far off any map, or no number, it is in none.
int CellOf(float place, float origin, float size) {
    constexpr float MostCells = 1048576.0f;
    constexpr int NoCell = -static_cast<int>(MostCells);
    const float cell = std::floor((place - origin) / size);
    return cell > -MostCells && cell < MostCells ? static_cast<int>(cell) : NoCell;
}

// Whether a place is less than so far from a line, on the ground plane.
bool IsNearLine(const Vec3 &place, const Vec3 &from, const Vec3 &to, float distance) {
    const Vec3 line(to.x - from.x, to.y - from.y, 0.0f);
    const Vec3 offset(place.x - from.x, place.y - from.y, 0.0f);
    const float along = std::clamp(Dot(offset, line) / std::max(Dot(line, line), 1.0f), 0.0f, 1.0f);
    return Length2D(offset - line * along) < distance;
}

// Whether a bot at a place stands in the way of one that runs up and jumps over a
// learned way.
bool IsInWay(const NavWay &way, const Vec3 &place) {
    const Vec3 across(way.landing.x - way.takeoff.x, way.landing.y - way.takeoff.y, 0.0f);
    const float length = Length2D(across);
    if (!(length > 0.0f) || std::fabs(place.z - way.takeoff.z) >= PlayerHeight) {
        return false;
    }

    return IsNearLine(place, way.takeoff - across * (way.runUp / length), way.landing, HopWayDistance);
}

// Whether a move takes a jump that tires, other than a learned way's.
bool IsJump(NavMove move) {
    return IsHop(move) || move == NavMove::Gap;
}

// Whether feet are behind a ladder, on the side it is not climbed on.
bool IsBehind(const LadderShape &ladder, const Vec3 &feet) {
    const Vec3 away = feet - (ladder.mins + ladder.maxs) * 0.5f;
    return ladder.front != 0 && (ladder.FacesX() ? away.x : away.y) * static_cast<float>(ladder.front) <= 0.0f;
}

// Whether a link is a jump that no simulated player landed.
bool IsUnfit(const NavLink &link) {
    return IsJump(link.move) && link.seconds >= HopUnfitSeconds;
}

bool Standable(const Cell &cell) {
    return (cell.flags & NavCrouchOnly) == 0;
}

class Generator {
public:
    Generator(const Bsp &map, const NavBuildParams &params)
        : m_map(map), m_params(params), m_mover(map, params.movement, TraceMask::Navigation) {
    }

    void SampleGround();
    void LinkNeighbours();
    void LinkGaps();
    void FindLadders();
    void LinkLadders();
    // Adds the ground and the ways that are there once breakables are gone,
    // and tells which ground goes with them. Leaves alone what the others
    // found, so it comes after them.
    void OpenBreakables();
    // Finds the lifts that players get onto and off at both stops, and marks the
    // ground under them and in teleports. After OpenBreakables: that adds ground.
    void FindLifts();
    // Turns the links from teleports into one each, to where it leads.
    void LinkTeleports();
    // Finds the places to get onto the lifts from, and their buttons. The cells
    // have their areas by then.
    void FindBoardings();

    std::vector<Cell> cells;
    std::vector<CellLink> links;
    std::vector<LadderShape> ladders;
    std::vector<NavMover> movers;
    std::vector<NavTeleport> teleports;
    std::vector<std::vector<int>> columnCells;
    float originX = 0.0f;
    float originY = 0.0f;
    int width = 0;
    int height = 0;

    int ColumnIndex(int x, int y) const {
        return x < 0 || y < 0 || x >= width || y >= height ? -1 : y * width + x;
    }

    // A column's centre, at height zero.
    Vec3 ColumnCenter(int column) const {
        return Vec3(originX + (static_cast<float>(column % width) + 0.5f) * m_params.cellSize,
            originY + (static_cast<float>(column / width) + 0.5f) * m_params.cellSize, 0.0f);
    }

    // The sample of a column whose feet are nearest z within tolerance, or
    // -1. Ground that is only there with something broken counts if opened.
    int SampleNear(int column, float z, float tolerance, bool opened = false) const;

private:
    // Where a column's ducking hull rests, and how high it is clear up to.
    struct Candidate {
        Vec3 rest;
        float high = 0.0f;
    };

    // A column by a breakable, and the breakable's number.
    using NearBreakable = std::pair<int, int>;

    void FindHurts();
    int LadderRoom(const LadderShape &ladder, bool alongX, int side, float distance) const;
    void FaceLadder(LadderShape &ladder) const;
    float LadderLean(const LadderShape &ladder, int model) const;
    bool GetsOn(const LadderShape &ladder, const Vec3 &feet) const;
    void FindFloors(int column, TraceMask mask, std::vector<Candidate> &floors) const;
    bool AddSample(int column, const Candidate &floor, TraceMask mask, const NavModels &needs = {});
    void FindMoves(int index, int direction, TraceMask mask, std::vector<Move> &moves) const;
    bool Walks(const Cell &from, const Cell &to, NavMove &move, const Solids &solids) const;
    int Drops(const Cell &from, int column, float &fall, const Solids &solids) const;
    bool Hops(const Cell &from, const Cell &to, bool duckAtTop, const Solids &solids) const;
    bool Takes(int index, const Move &move, const Solids &solids) const;
    std::vector<NearBreakable> ColumnsByBreakables() const;
    void OpenColumn(int column, const NearBreakable *nearby, std::size_t count);
    void OpenMoves(int index, const NearBreakable *nearby, std::size_t count, std::size_t firstLinks);
    bool InTheWay(int index, const Move &move, const NearBreakable *nearby, std::size_t count,
        NavModels &breaks) const;
    bool GapLands(const Cell &from, const Vec3 &direction, float speed, const Cell &to, float along) const;
    // Calls action with the number of each sample whose place is over a box, or
    // so far beyond its sides, in ascending order of columns.
    template <typename Action>
    void ForEachNear(const Vec3 &mins, const Vec3 &maxs, float margin, const Action &action) const;
    bool IsWaitingPlace(const Cell &cell) const;
    // Whether a player walks straight from one place to another over ground all
    // the way, none of it under a lift, but for what is less than a hull before the end.
    bool HasGroundBetween(const Vec3 &from, const Vec3 &to) const;
    std::vector<int> BoardingCells(const NavMover &mover, std::size_t stop) const;
    // Whether that is a straight walk, about level and with nothing in the way.
    bool IsStraightWalk(const Vec3 &from, const Vec3 &to) const;
    // How long a player takes from a stop's button to a mover by way of a boarding,
    // or Unreachable where it gets there too late or not in a straight walk.
    float SecondsFrom(const NavButton &button, const Vec3 &feet, const NavMover &mover,
        const NavBoarding &boarding) const;
    void FindButton(const NavMover &mover, NavStop &stop) const;
    // Finds where to wait beside a stop.
    void FindWaits(const NavMover &mover, NavStop &stop) const;
    void Add(int from, int to, NavMove move, float rise, float fall, float span);

    const Bsp &m_map;
    const NavBuildParams &m_params;
    PlayerMover m_mover;
    // Hurt triggers, as boxes.
    std::vector<std::pair<Vec3, Vec3>> m_hurts;
    // For each mover and stop the samples one gets onto it from, nearest to
    // where one stands on it first.
    std::vector<std::array<std::vector<int>, 2>> m_boardings;
    std::size_t m_opened = 0;
};

void Generator::Add(int from, int to, NavMove move, float rise, float fall, float span) {
    CellLink link;
    link.from = from;
    link.to = to;
    link.move = move;
    link.rise = rise;
    link.fall = fall;
    link.span = span;
    link.headroom = cells[static_cast<std::size_t>(from)].clear;
    link.fromFeet = cells[static_cast<std::size_t>(from)].feet;
    link.toFeet = cells[static_cast<std::size_t>(to)].feet;
    links.push_back(link);
}

int Generator::SampleNear(int column, float z, float tolerance, bool opened) const {
    if (column < 0) {
        return -1;
    }

    int best = -1;
    float bestGap = tolerance;
    for (int index : columnCells[static_cast<std::size_t>(column)]) {
        const Cell &cell = cells[static_cast<std::size_t>(index)];
        const float gap = std::fabs(cell.feet.z - z);
        if (gap <= bestGap && (opened || !NamesAny(cell.needs))) {
            best = index;
            bestGap = gap;
        }
    }

    return best;
}

void Generator::FindHurts() {
    m_hurts.clear();
    for (const BspEntity &entity : m_map.Entities()) {
        Vec3 low;
        Vec3 high;
        if (entity.ClassName() == "trigger_hurt" && m_map.ModelBounds(entity.BrushModel(), low, high)) {
            m_hurts.emplace_back(low + entity.Origin(), high + entity.Origin());
        }
    }
}

// Finds the floors of a column. Where the hull fits only off its centre, as in
// corridors little wider than a player, or stands only off it, as beside an
// overhang, it is sampled there instead.
void Generator::FindFloors(int column, TraceMask mask, std::vector<Candidate> &floors) const {
    const float nudge = m_params.cellSize / NudgeDivisor;
    const std::array<std::pair<float, float>, NudgeCount> offsets = { { { 0.0f, 0.0f }, { nudge, 0.0f },
        { -nudge, 0.0f }, { 0.0f, nudge }, { 0.0f, -nudge } } };
    const float lowest = m_map.WorldMins().z;
    const float highest = m_map.WorldMaxs().z;
    const Vec3 center = ColumnCenter(column);
    floors.clear();
    for (const auto &[offsetX, offsetY] : offsets) {
        const float sampleX = center.x + offsetX;
        const float sampleY = center.y + offsetY;
        const auto spans = m_map.ClearSpans(sampleX, sampleY, lowest, highest, Hull::Ducking, mask);
        for (const auto &[low, high] : spans) {
            // The bottom of the world is not ground.
            if (low <= lowest + LandTolerance) {
                continue;
            }

            // Of samples of one floor, the one nearest the centre is
            // kept unless only a later one has room to stand.
            const Candidate candidate { Vec3(sampleX, sampleY, low), high };
            const auto same = std::find_if(floors.begin(), floors.end(), [&candidate](const Candidate &other) {
                return candidate.rest.z <= other.high && other.rest.z <= candidate.high;
            });
            if (same == floors.end()) {
                floors.push_back(candidate);
            } else if (same->high - same->rest.z < DuckLift * 2.0f && high - low >= DuckLift * 2.0f) {
                *same = candidate;
            }
        }
    }
}

void Generator::SampleGround() {
    const Vec3 mins = m_map.WorldMins();
    const Vec3 maxs = m_map.WorldMaxs();
    const float size = m_params.cellSize;
    originX = mins.x;
    originY = mins.y;
    width = std::max(static_cast<int>(std::ceil((maxs.x - mins.x) / size)), 0);
    height = std::max(static_cast<int>(std::ceil((maxs.y - mins.y) / size)), 0);
    columnCells.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), {});
    FindHurts();
    std::vector<Candidate> floors;
    for (int column = 0; column < width * height; column++) {
        FindFloors(column, TraceMask::Navigation, floors);
        for (const Candidate &floor : floors) {
            AddSample(column, floor, TraceMask::Navigation);
        }
    }
}

// Adds a sample unless its floor is too steep to stand on.
bool Generator::AddSample(int column, const Candidate &floor, TraceMask mask, const NavModels &needs) {
    const Vec3 &rest = floor.rest;
    const TraceResult ground = m_map.Trace(rest + Vec3(0.0f, 0.0f, 1.0f), rest - Vec3(0.0f, 0.0f, LandTolerance),
        Hull::Ducking, mask);
    if (ground.startSolid || ground.normal.z < MinGroundNormal) {
        return false;
    }

    Cell cell;
    cell.column = column;
    cell.feet = Vec3(rest.x, rest.y, rest.z + RestHeight - DuckingHalfHeight);
    cell.clear = floor.high - rest.z - RestHeight;
    cell.walk.fill(-1);
    cell.needs = needs;
    if (cell.clear < DuckLift * 2.0f) {
        cell.flags |= NavCrouchOnly;
    }

    const int contents = m_map.PointContents(cell.feet + Vec3(0.0f, 0.0f, 1.0f));
    if (contents == ContentsWater) {
        cell.flags |= NavWater;
    } else if (contents <= ContentsWater - 1 && contents >= ContentsLava) {
        cell.flags |= NavHazard;
    }

    for (const auto &[hurtLow, hurtHigh] : m_hurts) {
        if (cell.feet.x >= hurtLow.x && cell.feet.x <= hurtHigh.x && cell.feet.y >= hurtLow.y
            && cell.feet.y <= hurtHigh.y && cell.feet.z + PlayerHeight >= hurtLow.z && cell.feet.z <= hurtHigh.z) {
            cell.flags |= NavHazard;
        }
    }

    columnCells[static_cast<std::size_t>(column)].push_back(static_cast<int>(cells.size()));
    cells.push_back(cell);
    return true;
}

// Whether a player walks from one sample to the next, stepping up as the
// engine does: lifted by a step where there is room, across, and down.
bool Generator::Walks(const Cell &from, const Cell &to, NavMove &move, const Solids &solids) const {
    const bool standing = Standable(from) && Standable(to);
    const Hull hull = standing ? Hull::Standing : Hull::Ducking;
    const float half = standing ? StandingHalfHeight : DuckingHalfHeight;
    const Vec3 start = from.feet + Vec3(0.0f, 0.0f, half);
    const TraceResult lift = m_map.Trace(start, start + Vec3(0.0f, 0.0f, m_params.movement.stepSize), hull,
        solids.mask, solids.extra);
    if (lift.startSolid) {
        return false;
    }

    // The engine moves both lifted and not, and keeps whichever goes
    // further; under a low ceiling only the move without the lift fits.
    Vec3 across;
    bool crossed = false;
    for (const Vec3 &raised : { lift.end, start }) {
        if (raised.z - half < to.feet.z - JumpClearance) {
            continue;
        }

        across = Vec3(to.feet.x, to.feet.y, raised.z);
        const TraceResult move1 = m_map.Trace(raised, across, hull, solids.mask, solids.extra);
        if (!move1.startSolid && move1.fraction >= 1.0f) {
            crossed = true;
            break;
        }
    }

    if (!crossed) {
        return false;
    }

    const Vec3 below(to.feet.x, to.feet.y, to.feet.z + half - m_params.movement.stepSize);
    const TraceResult settle = m_map.Trace(across, below, hull, solids.mask, solids.extra);
    if (settle.startSolid || settle.fraction >= 1.0f || settle.normal.z < MinGroundNormal) {
        return false;
    }

    move = standing ? NavMove::Walk : NavMove::Crouch;
    return std::fabs(settle.end.z - half - to.feet.z) <= LandTolerance;
}

// Where a player walking off from over a neighbouring column lands: the
// sample it lands on, or -1, and how far it falls. Off ground where standing
// does not fit, as at the end of a vent, it stays ducked until it lands.
int Generator::Drops(const Cell &from, int column, float &fall, const Solids &solids) const {
    if (column < 0) {
        return -1;
    }

    const bool standing = Standable(from);
    const Hull hull = standing ? Hull::Standing : Hull::Ducking;
    const float half = standing ? StandingHalfHeight : DuckingHalfHeight;
    const Vec3 start = from.feet + Vec3(0.0f, 0.0f, half);
    const Vec3 target = ColumnCenter(column);
    const Vec3 across(target.x, target.y, start.z);
    const TraceResult move = m_map.Trace(start, across, hull, solids.mask, solids.extra);
    if (move.startSolid || move.fraction < 1.0f) {
        return -1;
    }

    const Vec3 bottom = across - Vec3(0.0f, 0.0f, m_params.maxDrop);
    const TraceResult land = m_map.Trace(across, bottom, hull, solids.mask, solids.extra);
    if (land.startSolid || land.fraction >= 1.0f || land.normal.z < MinGroundNormal) {
        return -1;
    }

    const float feetZ = land.end.z - half;
    fall = from.feet.z - feetZ;
    return SampleNear(column, feetZ, LandTolerance, solids.mask == TraceMask::Broken);
}

// Whether a jump from one sample lands on a higher neighbour: up, across
// and down, ducking at the top for a crouch jump.
bool Generator::Hops(const Cell &from, const Cell &to, bool duckAtTop, const Solids &solids) const {
    if (!Standable(from)) {
        return false;
    }

    const float rise = to.feet.z - from.feet.z;
    const float lift = rise + JumpClearance - (duckAtTop ? DuckLift : 0.0f);
    const Vec3 start = from.feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const Vec3 top = start + Vec3(0.0f, 0.0f, std::max(lift, 0.0f));
    const TraceResult up = m_map.Trace(start, top, Hull::Standing, solids.mask, solids.extra);
    if (up.startSolid || up.fraction < 1.0f) {
        return false;
    }

    const Hull hull = duckAtTop ? Hull::Ducking : Hull::Standing;
    const float half = duckAtTop ? DuckingHalfHeight : StandingHalfHeight;
    const Vec3 across(to.feet.x, to.feet.y, top.z);
    const TraceResult move = m_map.Trace(top, across, hull, solids.mask, solids.extra);
    if (move.startSolid || move.fraction < 1.0f) {
        return false;
    }

    const Vec3 below(to.feet.x, to.feet.y, to.feet.z + half - LandTolerance);
    const TraceResult land = m_map.Trace(across, below, hull, solids.mask, solids.extra);
    if (land.startSolid || land.fraction >= 1.0f || land.normal.z < MinGroundNormal) {
        return false;
    }

    return std::fabs(land.end.z - half - to.feet.z) <= LandTolerance;
}

// Finds the moves from a sample to the neighbouring column in a direction.
void Generator::FindMoves(int index, int direction, TraceMask mask, std::vector<Move> &moves) const {
    moves.clear();
    const Solids solids { mask };
    const float step = m_params.movement.stepSize;
    const Cell &cell = cells[static_cast<std::size_t>(index)];
    const int column = ColumnIndex(cell.column % width + DirX[static_cast<std::size_t>(direction)],
        cell.column / width + DirY[static_cast<std::size_t>(direction)]);
    if (column < 0) {
        return;
    }

    bool walked = false;
    for (int target : columnCells[static_cast<std::size_t>(column)]) {
        const Cell &other = cells[static_cast<std::size_t>(target)];
        const float rise = other.feet.z - cell.feet.z;
        NavMove move = NavMove::Walk;
        if (std::fabs(rise) <= step + LandTolerance && Walks(cell, other, move, solids)) {
            moves.push_back({ target, move, std::max(rise, 0.0f), std::max(-rise, 0.0f) });
            walked = true;
            continue;
        }

        // Both where both fit: a player whose standing jump falls
        // short may still make it ducking.
        if (rise > step && rise <= m_params.maxRise) {
            if (Hops(cell, other, false, solids)) {
                moves.push_back({ target, NavMove::Jump, rise, 0.0f });
            }

            if (rise > DuckLift && Hops(cell, other, true, solids)) {
                moves.push_back({ target, NavMove::CrouchJump, rise, 0.0f });
            }
        }
    }

    if (walked) {
        return;
    }

    float fall = 0.0f;
    const int landing = Drops(cell, column, fall, solids);
    if (landing >= 0 && fall > step + LandTolerance) {
        moves.push_back({ landing, NavMove::Drop, 0.0f, fall });
    }
}

void Generator::LinkNeighbours() {
    std::vector<Move> moves;
    for (std::size_t index = 0; index < cells.size(); index++) {
        for (int direction = 0; direction < DirectionCount; direction++) {
            FindMoves(static_cast<int>(index), direction, TraceMask::Navigation, moves);
            for (const Move &move : moves) {
                if (move.move == NavMove::Walk || move.move == NavMove::Crouch) {
                    cells[index].walk[static_cast<std::size_t>(direction)] = move.target;
                }

                Add(static_cast<int>(index), move.target, move.move, move.rise, move.fall, 0.0f);
            }
        }
    }
}

// Whether a move FindMoves found is still one with these solids.
bool Generator::Takes(int index, const Move &move, const Solids &solids) const {
    const Cell &from = cells[static_cast<std::size_t>(index)];
    const Cell &to = cells[static_cast<std::size_t>(move.target)];
    NavMove walk = NavMove::Walk;
    float fall = 0.0f;
    switch (move.move) {
    case NavMove::Walk:
    case NavMove::Crouch:
        return Walks(from, to, walk, solids);
    case NavMove::Drop:
        return Drops(from, to.column, fall, solids) == move.target;
    case NavMove::Jump:
        return Hops(from, to, false, solids);
    case NavMove::CrouchJump:
        return Hops(from, to, true, solids);
    default:
        return false;
    }
}

// The columns within BreakMargin of each breakable, ascending by column, then
// by breakable.
std::vector<Generator::NearBreakable> Generator::ColumnsByBreakables() const {
    const std::vector<Breakable> &breakables = m_map.Breakables();
    std::vector<NearBreakable> nearby;
    // The columns whose centres lie between two places on an axis.
    const auto cellsBetween = [this](float low, float high, float start, int count) {
        const float first = std::ceil((low - start) / m_params.cellSize - 0.5f);
        const float last = std::floor((high - start) / m_params.cellSize - 0.5f);
        const float most = static_cast<float>(count);
        return std::make_pair(static_cast<int>(std::clamp(first, 0.0f, most)),
            static_cast<int>(std::clamp(last, -1.0f, most - 1.0f)));
    };
    for (std::size_t index = 0; index < breakables.size(); index++) {
        const Breakable &breakable = breakables[index];
        const auto [firstX, lastX] =
            cellsBetween(breakable.mins.x - BreakMargin, breakable.maxs.x + BreakMargin, originX, width);
        const auto [firstY, lastY] =
            cellsBetween(breakable.mins.y - BreakMargin, breakable.maxs.y + BreakMargin, originY, height);
        for (int y = firstY; y <= lastY; y++) {
            for (int x = firstX; x <= lastX; x++) {
                nearby.emplace_back(ColumnIndex(x, y), static_cast<int>(index));
            }
        }
    }

    std::sort(nearby.begin(), nearby.end());
    return nearby;
}

// Adds a column's samples that are there only with breakables gone, and tells
// which of the others stand on one. nearby are the breakables by the column.
void Generator::OpenColumn(int column, const NearBreakable *nearby, std::size_t count) {
    const std::vector<Breakable> &breakables = m_map.Breakables();
    for (int index : columnCells[static_cast<std::size_t>(column)]) {
        Cell &cell = cells[static_cast<std::size_t>(index)];
        const Vec3 rest = cell.feet + Vec3(0.0f, 0.0f, DuckingHalfHeight - RestHeight);
        const Vec3 above = rest + Vec3(0.0f, 0.0f, 1.0f);
        const Vec3 below = rest - Vec3(0.0f, 0.0f, LandTolerance);
        if (m_map.Trace(above, below, Hull::Ducking, TraceMask::Broken).fraction < 1.0f) {
            continue;
        }

        for (std::size_t entry = 0; entry < count && cell.support == 0; entry++) {
            const int model = breakables[static_cast<std::size_t>(nearby[entry].second)].model;
            const ExtraBrush whole { model, Vec3() };
            if (m_map.Trace(above, below, Hull::Ducking, TraceMask::Broken, &whole).fraction < 1.0f) {
                cell.support = model;
            }
        }
    }

    std::vector<Candidate> floors;
    FindFloors(column, TraceMask::Broken, floors);
    for (const Candidate &floor : floors) {
        const Vec3 origin = floor.rest + Vec3(0.0f, 0.0f, RestHeight);
        if (m_opened >= MaxOpenedCells || SampleNear(column, origin.z - DuckingHalfHeight, LandTolerance, true) >= 0) {
            continue;
        }

        NavModels needs {};
        bool fits = true;
        for (std::size_t entry = 0; entry < count && fits; entry++) {
            const int model = breakables[static_cast<std::size_t>(nearby[entry].second)].model;
            const ExtraBrush whole { model, Vec3() };
            if (m_map.Trace(origin, origin, Hull::Ducking, TraceMask::Broken, &whole).startSolid) {
                fits = AddModel(needs, model);
            }
        }

        if (fits && NamesAny(needs) && AddSample(column, floor, TraceMask::Broken, needs)) {
            m_opened++;
        }
    }
}

// Finds which breakables stand in the way of a move that is one with all of
// them gone. False when none does alone, or more than a link can name.
bool Generator::InTheWay(int index, const Move &move, const NearBreakable *nearby, std::size_t count,
    NavModels &breaks) const {
    // What the hull sweeps on its way, and a little more.
    constexpr float SweepMargin = 1.0f;
    const Cell &from = cells[static_cast<std::size_t>(index)];
    const Cell &to = cells[static_cast<std::size_t>(move.target)];
    const Vec3 center = ColumnCenter(to.column);
    const float side = HullHalfWidth + SweepMargin;
    const float step = m_params.movement.stepSize + SweepMargin;
    const Vec3 low(std::min({ from.feet.x, to.feet.x, center.x }) - side,
        std::min({ from.feet.y, to.feet.y, center.y }) - side, std::min(from.feet.z, to.feet.z) - step);
    const Vec3 high(std::max({ from.feet.x, to.feet.x, center.x }) + side,
        std::max({ from.feet.y, to.feet.y, center.y }) + side, std::max(from.feet.z, to.feet.z) + PlayerHeight + step);
    for (std::size_t entry = 0; entry < count; entry++) {
        const Breakable &breakable = m_map.Breakables()[static_cast<std::size_t>(nearby[entry].second)];
        if (breakable.mins.x > high.x || breakable.maxs.x < low.x || breakable.mins.y > high.y
            || breakable.maxs.y < low.y || breakable.mins.z > high.z || breakable.maxs.z < low.z) {
            continue;
        }

        const ExtraBrush whole { breakable.model, Vec3() };
        if (!Takes(index, move, { TraceMask::Broken, &whole }) && !AddModel(breaks, breakable.model)) {
            return false;
        }
    }

    return NamesAny(breaks);
}

// Adds the moves from a sample that breakables stand in the way of. firstLinks
// links were made with all breakables whole, ascending by the sample they
// start from.
void Generator::OpenMoves(int index, const NearBreakable *nearby, std::size_t count, std::size_t firstLinks) {
    const auto end = links.begin() + static_cast<std::ptrdiff_t>(firstLinks);
    const std::size_t known = static_cast<std::size_t>(
        std::lower_bound(links.begin(), end, index, [](const CellLink &link, int from) { return link.from < from; })
        - links.begin());
    std::vector<Move> moves;
    for (int direction = 0; direction < DirectionCount; direction++) {
        FindMoves(index, direction, TraceMask::Broken, moves);
        for (const Move &move : moves) {
            bool made = false;
            for (std::size_t link = known; link < firstLinks && links[link].from == index && !made; link++) {
                made = links[link].to == move.target && links[link].move == move.move;
            }

            NavModels breaks {};
            if (made || !InTheWay(index, move, nearby, count, breaks)) {
                continue;
            }

            // The hull has no room at an end that needs a brush gone; where a
            // rounding error says it has, the move is left out.
            const auto named = [&breaks](const NavModels &needs) {
                return std::all_of(needs.begin(), needs.end(),
                    [&breaks](int model) { return model == 0 || Names(breaks, model); });
            };
            if (named(cells[static_cast<std::size_t>(index)].needs)
                && named(cells[static_cast<std::size_t>(move.target)].needs)) {
                Add(index, move.target, move.move, move.rise, move.fall, 0.0f);
                links.back().breaks = breaks;
            }
        }
    }
}

void Generator::OpenBreakables() {
    const std::vector<NearBreakable> nearby = ColumnsByBreakables();
    // Calls action for each column with the breakables by it.
    const auto forEachColumn = [&nearby](const auto &action) {
        for (std::size_t begin = 0; begin < nearby.size();) {
            std::size_t end = begin + 1;
            while (end < nearby.size() && nearby[end].first == nearby[begin].first) {
                end++;
            }

            action(nearby[begin].first, nearby.data() + begin, end - begin);
            begin = end;
        }
    };
    // Gaps and ladders were linked after the neighbours, which are ascending.
    const auto firstOther = std::find_if(links.begin(), links.end(),
        [](const CellLink &link) { return link.move == NavMove::Gap || link.move == NavMove::Ladder; });
    const std::size_t firstLinks = static_cast<std::size_t>(firstOther - links.begin());
    forEachColumn([this](int column, const NearBreakable *breakables, std::size_t count) {
        OpenColumn(column, breakables, count);
    });
    forEachColumn([this, firstLinks](int column, const NearBreakable *breakables, std::size_t count) {
        for (int index : columnCells[static_cast<std::size_t>(column)]) {
            OpenMoves(index, breakables, count, firstLinks);
        }
    });
}

// Whether a running jump from one sample at speed lands on another,
// simulated frame by frame: at its height and no nearer than along.
bool Generator::GapLands(const Cell &from, const Vec3 &direction, float speed, const Cell &to, float along) const {
    MovementParams params = m_params.movement;
    params.maxSpeed = speed;
    const PlayerMover mover(m_map, params, TraceMask::Navigation);
    PlayerMoveState state = mover.Stand(from.feet);
    if (!state.onGround) {
        return false;
    }

    state.velocity = direction * speed;
    MoveInput input;
    input.yaw = std::atan2(direction.y, direction.x) * DegreesPerRadian;
    input.heading = direction;
    input.forward = speed;
    input.jump = true;
    bool airborne = false;
    for (int frame = 0; frame < GapFrames; frame++) {
        // Duck at the top of the arc to lift the feet, as players do.
        input.duck = airborne && state.velocity.z < 0.0f && to.feet.z > from.feet.z;
        mover.Step(state, input);
        airborne = airborne || !state.onGround;
        const float feetZ = PlayerMover::FeetZ(state);
        if (airborne && state.onGround) {
            // Landed on the target's height, far enough along the line and
            // not slid off it along a wall.
            const Vec3 travelled = state.origin - from.feet;
            const float sideways = std::fabs(direction.x * travelled.y - direction.y * travelled.x);
            return std::fabs(feetZ - to.feet.z) <= LandTolerance
                && Dot(Vec3(travelled.x, travelled.y, 0.0f), direction) >= along - GapLandingSlack
                && sideways <= m_params.cellSize * 0.5f;
        }

        if (feetZ < to.feet.z - PlayerHeight) {
            return false;
        }
    }

    return false;
}

void Generator::LinkGaps() {
    // Which samples already have a link toward each direction.
    std::vector<std::uint8_t> linked(cells.size(), 0);
    for (const CellLink &link : links) {
        const Cell &from = cells[static_cast<std::size_t>(link.from)];
        const Cell &to = cells[static_cast<std::size_t>(link.to)];
        for (int direction = 0; direction < DirectionCount; direction++) {
            const int x = from.column % width + DirX[static_cast<std::size_t>(direction)];
            const int y = from.column / width + DirY[static_cast<std::size_t>(direction)];
            if (ColumnIndex(x, y) == to.column && link.move != NavMove::Drop) {
                linked[static_cast<std::size_t>(link.from)] |= static_cast<std::uint8_t>(1u << direction);
            }
        }
    }

    const NavAbility reference = NavAbility::From(m_params.movement);
    const float size = m_params.cellSize;
    for (std::size_t index = 0; index < cells.size(); index++) {
        const Cell &cell = cells[index];
        if (!Standable(cell)) {
            continue;
        }

        const int x = cell.column % width;
        const int y = cell.column / width;
        for (int direction = 0; direction < DirectionCount; direction++) {
            if ((linked[index] & (1u << direction)) != 0) {
                continue;
            }

            const int dx = DirX[static_cast<std::size_t>(direction)];
            const int dy = DirY[static_cast<std::size_t>(direction)];
            const float stride = size * std::sqrt(static_cast<float>(dx * dx + dy * dy));
            const Vec3 unit(static_cast<float>(dx) * size / stride, static_cast<float>(dy) * size / stride, 0.0f);
            const int steps = static_cast<int>(m_params.maxGap / stride);
            // Past the takeoff, ground lower than it by more than a step is
            // the gap's floor, if any. A landing is ground past the first
            // column higher by more than a step than all ground before it:
            // the far side of a pit, or ground past nothing. Ground next to
            // the takeoff at its height is no edge, and ground at its height
            // ends the search.
            const float lowest = cell.feet.z - MaxGapFall;
            const float highest = cell.feet.z + m_params.maxRise;
            const float step = m_params.movement.stepSize;
            const float edge = cell.feet.z - step - LandTolerance;
            float pitTop = -Unreachable;
            for (int stepCount = 1; stepCount <= steps; stepCount++) {
                const int column = ColumnIndex(x + dx * stepCount, y + dy * stepCount);
                if (column < 0) {
                    break;
                }

                int target = -1;
                for (int candidate : columnCells[static_cast<std::size_t>(column)]) {
                    const float z = cells[static_cast<std::size_t>(candidate)].feet.z;
                    if (z <= highest && z >= lowest
                        && (target < 0 || z > cells[static_cast<std::size_t>(target)].feet.z)) {
                        target = candidate;
                    }
                }

                if (target < 0) {
                    continue;
                }

                const Cell &landing = cells[static_cast<std::size_t>(target)];
                if (stepCount == 1 && landing.feet.z >= edge) {
                    break;
                }

                const bool rises = landing.feet.z > pitTop + step;
                pitTop = std::max(pitTop, landing.feet.z);
                const float along = stride * static_cast<float>(stepCount);
                if (stepCount == 1 || !rises || !Standable(landing)
                    || !GapLands(cell, unit, m_params.maxGapSpeed, landing, along)) {
                    if (landing.feet.z >= edge) {
                        break;
                    }

                    continue;
                }

                // The slowest run-up that still makes it.
                float low = 0.0f;
                float high = m_params.maxGapSpeed;
                for (int search = 0; search < GapSpeedSearches; search++) {
                    const float middle = (low + high) * 0.5f;
                    if (GapLands(cell, unit, middle, landing, along)) {
                        high = middle;
                    } else {
                        low = middle;
                    }
                }

                const float fall = cell.feet.z - landing.feet.z;
                const float air = ArcSeconds(reference, fall);
                Add(static_cast<int>(index), target, NavMove::Gap, std::max(-fall, 0.0f), std::max(fall, 0.0f),
                    air > 0.0f ? high * air : along);
                break;
            }
        }
    }
}

// At how many heights a climber has room with its middle this far from a ladder's box, on a
// side of it along an axis.
int Generator::LadderRoom(const LadderShape &ladder, bool alongX, int side, float distance) const {
    const float low = ladder.mins.z + StandingHalfHeight;
    const float boxHeight = std::max(ladder.maxs.z - low, 0.0f);
    const int probes = LadderShape::Probes(boxHeight);
    const float spacing = std::max(LadderProbeSpacing, boxHeight / static_cast<float>(MaxLadderProbes - 1));
    const float half = (alongX ? ladder.maxs.x - ladder.mins.x : ladder.maxs.y - ladder.mins.y) * 0.5f;
    const float offset = static_cast<float>(side) * (half + distance);
    int free = 0;
    for (int probe = 0; probe < probes; probe++) {
        const Vec3 place((ladder.mins.x + ladder.maxs.x) * 0.5f, (ladder.mins.y + ladder.maxs.y) * 0.5f,
            low + static_cast<float>(probe) * spacing);
        const Vec3 beside = place + (alongX ? Vec3(offset, 0.0f, 0.0f) : Vec3(0.0f, offset, 0.0f));
        free += m_map.Trace(beside, beside, Hull::Standing, TraceMask::Navigation).startSolid ? 0 : 1;
    }

    return free;
}

// Finds the side of a ladder with room for a climber, who hangs beside its box; what
// carries the ladder is on the other side. The size of a square box does not tell its face:
// that is where a climber has room to touch it, as walls may hide its other sides.
void Generator::FaceLadder(LadderShape &ladder) const {
    // Between the climber's body and the box.
    constexpr float Clearance = 1.0f;
    float distance = HullHalfWidth + Clearance;
    if (ladder.IsSquare()) {
        const auto most = [this, &ladder](bool alongX) {
            return std::max(LadderRoom(ladder, alongX, -1, LadderMountInset),
                LadderRoom(ladder, alongX, 1, LadderMountInset));
        };
        const int alongX = most(true);
        const int alongY = most(false);
        ladder.roomierX = alongX > alongY;
        distance = std::max(alongX, alongY) > 0 ? LadderMountInset : distance;
    }

    const bool facesX = ladder.FacesX();
    const int roomier = LadderRoom(ladder, facesX, 1, distance) - LadderRoom(ladder, facesX, -1, distance);
    ladder.front = roomier > 0 ? 1 : (roomier < 0 ? -1 : 0);
}

// How much farther inside its box the front of a ladder is at the top than at the bottom: 0
// for one without a front, and where something else is before it.
float Generator::LadderLean(const LadderShape &ladder, int model) const {
    // This far from the ends of the box, and before it.
    static constexpr float Margin = 1.0f;
    // Less comes from the rounding of upright ladders.
    constexpr float LeastLean = 1.0f;
    static constexpr float Unknown = -Margin;
    const float boxHeight = ladder.maxs.z - ladder.mins.z - 2.0f * Margin;
    if (ladder.front == 0 || boxHeight <= 0.0f) {
        return 0.0f;
    }

    const bool facesX = ladder.FacesX();
    const Vec3 middle = (ladder.mins + ladder.maxs) * 0.5f;
    const Vec3 out = (facesX ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f)) * static_cast<float>(ladder.front);
    const float half = (facesX ? ladder.maxs.x - ladder.mins.x : ladder.maxs.y - ladder.mins.y) * 0.5f;
    const ExtraBrush brush { model, Vec3() };
    // How far inside the box the face is at a height, or Unknown.
    const auto depthAt = [&](float z) {
        const Vec3 start = Vec3(middle.x, middle.y, z) + out * (half + Margin);
        const Vec3 end = start - out * (2.0f * (half + Margin));
        const TraceResult face = m_map.Trace(start, end, Hull::Point, TraceMask::Navigation, &brush);
        const TraceResult other = m_map.Trace(start, end, Hull::Point, TraceMask::Navigation);
        const bool found = !face.startSolid && face.fraction < other.fraction;
        return found ? face.fraction * 2.0f * (half + Margin) - Margin : Unknown;
    };
    const float low = depthAt(ladder.mins.z + Margin);
    const float high = depthAt(ladder.maxs.z - Margin);
    const float lean = high - low;
    return low <= Unknown || high <= Unknown || lean < LeastLean ? 0.0f : lean;
}

// Whether a player at feet, not behind a ladder, gets to touch it.
bool Generator::GetsOn(const LadderShape &ladder, const Vec3 &feet) const {
    // A body has to overlap the box; one that only leans against what is before it does not.
    constexpr float Overlap = 0.5f;
    constexpr float LadderStep = 18.0f;
    const Vec3 middle = (ladder.mins + ladder.maxs) * 0.5f;
    const Vec3 half = (ladder.maxs - ladder.mins) * 0.5f;
    const bool facesX = ladder.FacesX();
    const float outward = facesX ? feet.x - middle.x : feet.y - middle.y;
    const float side = outward < 0.0f ? -1.0f : 1.0f;
    const Vec3 nearest(std::clamp(feet.x, ladder.mins.x, ladder.maxs.x),
        std::clamp(feet.y, ladder.mins.y, ladder.maxs.y), feet.z);
    const Vec3 before = facesX ? Vec3(middle.x + side * (half.x + LadderMountInset), middle.y, feet.z)
                               : Vec3(middle.x, middle.y + side * (half.y + LadderMountInset), feet.z);
    for (const Vec3 &place : { nearest, before }) {
        for (const float up : { DuckingHalfHeight, DuckingHalfHeight + LadderStep }) {
            const Vec3 lift(0.0f, 0.0f, up);
            const TraceResult move = m_map.Trace(feet + lift, place + lift, Hull::Ducking, TraceMask::Navigation);
            const Vec3 away = move.end - middle;
            if (!move.startSolid && std::fabs(away.x) <= half.x + HullHalfWidth - Overlap
                && std::fabs(away.y) <= half.y + HullHalfWidth - Overlap
                && std::fabs(away.z) <= half.z + DuckingHalfHeight - Overlap) {
                return true;
            }
        }
    }

    return false;
}

void Generator::FindLadders() {
    const auto isFinite = [](const Vec3 &value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    for (const BspEntity &entity : m_map.Entities()) {
        LadderShape ladder;
        if (ladders.size() >= MaxLadders || entity.ClassName() != "func_ladder"
            || !m_map.ModelBounds(entity.BrushModel(), ladder.mins, ladder.maxs)) {
            continue;
        }

        ladder.mins = ladder.mins + entity.Origin();
        ladder.maxs = ladder.maxs + entity.Origin();
        // Neither holds for a bound that is infinite or not a number.
        if (!isFinite(ladder.maxs - ladder.mins) || !isFinite(ladder.maxs + ladder.mins)
            || !(ladder.mins.x < ladder.maxs.x) || !(ladder.mins.y < ladder.maxs.y)
            || !(ladder.mins.z < ladder.maxs.z)) {
            continue;
        }

        FaceLadder(ladder);
        ladder.lean = LadderLean(ladder, entity.BrushModel());
        ladders.push_back(ladder);
    }
}

void Generator::LinkLadders() {
    for (std::size_t record = 0; record < ladders.size(); record++) {
        const Vec3 &mins = ladders[record].mins;
        const Vec3 &maxs = ladders[record].maxs;
        const Vec3 middle((mins.x + maxs.x) * 0.5f, (mins.y + maxs.y) * 0.5f, 0.0f);

        // Samples by the ladder, from below its bottom to above its top, that
        // see it or get onto it; below its top not those behind it.
        std::vector<int> nearby;
        // Kept within the grid and one cell around it; no sample is outside.
        const auto cellAt = [this](float position, float start, int count) {
            const float cell = (position - start) / m_params.cellSize;
            return cell > -1.0f ? static_cast<int>(std::min(cell, static_cast<float>(count))) : -1;
        };
        const int x0 = cellAt(mins.x - LadderReach, originX, width);
        const int x1 = cellAt(maxs.x + LadderReach, originX, width);
        const int y0 = cellAt(mins.y - LadderReach, originY, height);
        const int y1 = cellAt(maxs.y + LadderReach, originY, height);
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                const int column = ColumnIndex(x, y);
                if (column < 0) {
                    continue;
                }

                for (int index : columnCells[static_cast<std::size_t>(column)]) {
                    const Cell &cell = cells[static_cast<std::size_t>(index)];
                    if (cell.feet.z < mins.z - LadderBelow || cell.feet.z > maxs.z + LadderBelow) {
                        continue;
                    }

                    const bool below = cell.feet.z < maxs.z - LadderFloorGap;
                    if (below && IsBehind(ladders[record], cell.feet)) {
                        continue;
                    }

                    const Vec3 eye = cell.feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
                    // A climber's origin rises above the ladder's top by
                    // half a player before stepping off.
                    const float rungZ = std::clamp(eye.z, mins.z, maxs.z + StandingHalfHeight);
                    const Vec3 rung(middle.x, middle.y, rungZ);
                    const TraceResult sight = m_map.Trace(eye, rung, Hull::Point, TraceMask::Navigation);
                    if ((!sight.startSolid && Length(sight.end - rung) <= LadderSightSlack)
                        || (below && GetsOn(ladders[record], cell.feet))) {
                        nearby.push_back(index);
                    }
                }
            }
        }

        // Grouped into floors by height, each reached at its sample nearest
        // the ladder, of two as near the first; neighbouring floors are linked
        // both ways.
        std::stable_sort(nearby.begin(), nearby.end(), [this](int left, int right) {
            return cells[static_cast<std::size_t>(left)].feet.z < cells[static_cast<std::size_t>(right)].feet.z;
        });
        std::vector<int> floors;
        float floorTop = -Unreachable;
        float bestDistance = Unreachable;
        for (int index : nearby) {
            const Cell &cell = cells[static_cast<std::size_t>(index)];
            const float distance = Length2D(cell.feet - middle);
            if (floors.empty() || cell.feet.z > floorTop + LadderFloorGap) {
                floors.push_back(index);
                bestDistance = distance;
            } else if (distance < bestDistance) {
                floors.back() = index;
                bestDistance = distance;
            }

            floorTop = cell.feet.z;
        }

        for (std::size_t floor = 1; floor < floors.size(); floor++) {
            const int bottom = floors[floor - 1];
            const int top = floors[floor];
            const float rise =
                cells[static_cast<std::size_t>(top)].feet.z - cells[static_cast<std::size_t>(bottom)].feet.z;
            Add(bottom, top, NavMove::Ladder, rise, 0.0f, 0.0f);
            links.back().record = static_cast<int>(record);
            Add(top, bottom, NavMove::Ladder, 0.0f, rise, 0.0f);
            links.back().record = static_cast<int>(record);
        }
    }
}

template <typename Action>
void Generator::ForEachNear(const Vec3 &mins, const Vec3 &maxs, float margin, const Action &action) const {
    // Samples may lie off their columns' centres.
    const float nudge = m_params.cellSize / NudgeDivisor;
    const auto cellAt = [this](float position, float start, int count) {
        const float cell = std::floor((position - start) / m_params.cellSize);
        return static_cast<int>(std::clamp(cell, 0.0f, static_cast<float>(std::max(count - 1, 0))));
    };
    if (width <= 0 || height <= 0) {
        return;
    }

    const int lastX = cellAt(maxs.x + margin + nudge, originX, width);
    const int lastY = cellAt(maxs.y + margin + nudge, originY, height);
    for (int y = cellAt(mins.y - margin - nudge, originY, height); y <= lastY; y++) {
        for (int x = cellAt(mins.x - margin - nudge, originX, width); x <= lastX; x++) {
            for (const int index : columnCells[static_cast<std::size_t>(ColumnIndex(x, y))]) {
                const Vec3 &feet = cells[static_cast<std::size_t>(index)].feet;
                if (feet.x >= mins.x - margin && feet.x <= maxs.x + margin && feet.y >= mins.y - margin
                    && feet.y <= maxs.y + margin) {
                    action(index);
                }
            }
        }
    }
}

// Whether a player can wait for a lift there: safe ground that is always there.
bool Generator::IsWaitingPlace(const Cell &cell) const {
    return Standable(cell) && (cell.flags & NavHazard) == 0 && !NamesAny(cell.needs) && cell.support == 0
        && cell.teleport < 0;
}

bool Generator::HasGroundBetween(const Vec3 &from, const Vec3 &to) const {
    const float length = Length2D(to - from);
    Vec3 last = from;
    for (float along = m_params.cellSize; along < length - HullHalfWidth; along += m_params.cellSize) {
        const Vec3 place = from + (to - from) * (along / length);
        const int column = ColumnIndex(static_cast<int>(std::floor((place.x - originX) / m_params.cellSize)),
            static_cast<int>(std::floor((place.y - originY) / m_params.cellSize)));
        const int sample = SampleNear(column, last.z, m_params.movement.stepSize);
        if (sample < 0 || cells[static_cast<std::size_t>(sample)].teleport >= 0
            || cells[static_cast<std::size_t>(sample)].under >= 0) {
            return false;
        }

        last = cells[static_cast<std::size_t>(sample)].feet;
    }

    return true;
}

// The samples from which one gets onto a mover at a stop, nearest to where one
// stands on it first.
std::vector<int> Generator::BoardingCells(const NavMover &mover, std::size_t stop) const {
    std::vector<int> found;
    ForEachNear(mover.mins, mover.maxs, BoardingReach, [&](int index) {
        const Cell &cell = cells[static_cast<std::size_t>(index)];
        // The ground may end under the player's hull, but not before the lift's.
        if (IsWaitingPlace(cell) && Boards(m_map, mover, stop, cell.feet)) {
            const Vec3 inside = mover.Inside(cell.feet);
            const Vec3 toward = inside - cell.feet;
            const Vec3 edge = inside - toward * (RideInset / std::max(Length2D(toward), RideInset));
            if (HasGroundBetween(cell.feet, edge)) {
                found.push_back(index);
            }
        }
    });
    std::stable_sort(found.begin(), found.end(), [this, &mover](int left, int right) {
        const auto away = [this, &mover](int index) {
            return Length2D(cells[static_cast<std::size_t>(index)].feet - mover.ride);
        };
        return away(left) < away(right);
    });
    return found;
}

void Generator::FindLifts() {
    // What a player touches with its hull, and the engine's boxes are one larger.
    constexpr float Touch = HullHalfWidth + 1.0f;
    teleports = FindTeleports(m_map);
    for (std::size_t number = 0; number < teleports.size(); number++) {
        const NavTeleport &teleport = teleports[number];
        ForEachNear(teleport.mins, teleport.maxs, Touch, [this, &teleport, number](int index) {
            Cell &cell = cells[static_cast<std::size_t>(index)];
            if (cell.teleport < 0 && cell.feet.z <= teleport.maxs.z + 1.0f
                && cell.feet.z + PlayerHeight >= teleport.mins.z - 1.0f) {
                cell.teleport = static_cast<int>(number);
            }
        });
    }

    // Doors that open upward are walked under: only what players get onto at
    // both stops is a lift.
    for (NavMover &mover : FindMovers(m_map)) {
        std::array<std::vector<int>, 2> boardings = { BoardingCells(mover, 0), BoardingCells(mover, 1) };
        if (!boardings[0].empty() && !boardings[1].empty()) {
            movers.push_back(std::move(mover));
            m_boardings.push_back(std::move(boardings));
        }
    }

    for (std::size_t number = 0; number < movers.size(); number++) {
        const NavMover &mover = movers[number];
        const NavStop &lower = mover.stops[mover.LowerStop()];
        const float step = m_params.movement.stepSize;
        // A way may run half a sample beside where its samples are.
        const float beside = m_params.cellSize * 0.5f;
        ForEachNear(mover.mins, mover.maxs, HullHalfWidth + beside, [&, this](int index) {
            Cell &cell = cells[static_cast<std::size_t>(index)];
            const bool pit = cell.feet.z < lower.floorZ - step;
            if (pit && !mover.IsOver(cell.feet, -HullHalfWidth)) {
                return;
            }

            // A floor of the map between them keeps the mover off.
            const float headroom = cell.feet.z + cell.clear + 2.0f * DuckingHalfHeight;
            if (cell.under >= 0 || cell.feet.z >= lower.floorZ + step
                || headroom < mover.mins.z + lower.offset - LandTolerance) {
                return;
            }

            cell.under = static_cast<int>(number);
            if (pit) {
                cell.flags |= NavUnderMover;
            }
        });
    }
}

void Generator::LinkTeleports() {
    if (teleports.empty()) {
        return;
    }

    const auto inTeleport = [this](int index) { return cells[static_cast<std::size_t>(index)].teleport >= 0; };
    links.erase(std::remove_if(links.begin(), links.end(),
                    [&inTeleport](const CellLink &link) { return inTeleport(link.from); }),
        links.end());
    for (std::size_t index = 0; index < cells.size(); index++) {
        if (!inTeleport(static_cast<int>(index))) {
            continue;
        }

        // Without walks from it a sample stays an area by itself.
        cells[index].walk.fill(-1);
        const NavTeleport &teleport = teleports[static_cast<std::size_t>(cells[index].teleport)];
        const float x = std::floor((teleport.to.x - originX) / m_params.cellSize);
        const float y = std::floor((teleport.to.y - originY) / m_params.cellSize);
        const bool inMap = teleport.leads && x >= 0.0f && y >= 0.0f && x < static_cast<float>(width)
            && y < static_cast<float>(height);
        if (!inMap) {
            continue;
        }

        // The highest ground under it.
        int landing = -1;
        for (const int candidate :
            columnCells[static_cast<std::size_t>(ColumnIndex(static_cast<int>(x), static_cast<int>(y)))]) {
            const Cell &cell = cells[static_cast<std::size_t>(candidate)];
            if (cell.feet.z <= teleport.to.z + LandTolerance && cell.feet.z >= teleport.to.z - TeleportFall
                && !NamesAny(cell.needs)
                && (landing < 0 || cell.feet.z > cells[static_cast<std::size_t>(landing)].feet.z)) {
                landing = candidate;
            }
        }

        if (landing >= 0 && landing != static_cast<int>(index)) {
            Add(static_cast<int>(index), landing, NavMove::Teleport, 0.0f, 0.0f, 0.0f);
        }
    }
}

bool Generator::IsStraightWalk(const Vec3 &from, const Vec3 &to) const {
    if (std::fabs(from.z - to.z) > m_params.movement.stepSize || !HasGroundBetween(from, to)) {
        return false;
    }

    const float lift = std::max(from.z, to.z) + StandingHalfHeight + ButtonLineLift;
    const TraceResult way = m_map.Trace(
        Vec3(from.x, from.y, lift), Vec3(to.x, to.y, lift), Hull::Standing, TraceMask::Navigation);
    return !way.startSolid && way.fraction >= 1.0f;
}

float Generator::SecondsFrom(const NavButton &button, const Vec3 &feet, const NavMover &mover,
    const NavBoarding &boarding) const {
    const float away = Length2D(feet - boarding.feet);
    const float seconds = (away + Length2D(mover.Inside(boarding.feet) - boarding.feet)) / ButtonWalkSpeed;
    const bool inTime = away <= ButtonDistance && seconds <= button.delay;
    return inTime && IsStraightWalk(feet, boarding.feet) ? seconds : Unreachable;
}

// Finds the button beside a stop from which a player gets onto the mover soonest,
// and before it leaves, and where to stand to press it.
void Generator::FindButton(const NavMover &mover, NavStop &stop) const {
    std::vector<NavButton> buttons = FindButtons(m_map, mover);
    buttons.resize(std::min(buttons.size(), MaxMoverButtons));
    float soonest = Unreachable;
    for (const NavButton &button : buttons) {
        if (button.delay > MaxMoverSeconds || button.wait > MaxMoverSeconds) {
            continue;
        }

        for (const NavBoarding &boarding : stop.boardings) {
            ForEachNear(boarding.feet, boarding.feet, ButtonDistance, [&](int index) {
                const Cell &cell = cells[static_cast<std::size_t>(index)];
                if (!IsWaitingPlace(cell) || cell.under >= 0 || mover.IsOver(cell.feet, -HullHalfWidth - 1.0f)
                    || !Reaches(m_map, button, cell.feet)) {
                    return;
                }

                const float seconds = SecondsFrom(button, cell.feet, mover, boarding);
                if (seconds < soonest) {
                    stop.button = button;
                    stop.button.feet = cell.feet;
                    soonest = seconds;
                }
            });
        }
    }

    for (NavBoarding &boarding : stop.boardings) {
        boarding.calls = stop.button.model != 0
            && SecondsFrom(stop.button, stop.button.feet, mover, boarding) < Unreachable;
        stop.busyButton = stop.busyButton || (boarding.calls && Apart(boarding.feet, stop.button.feet) < PlayerSpacing);
    }
}

void Generator::FindWaits(const NavMover &mover, NavStop &stop) const {
    std::vector<int> near;
    for (const NavBoarding &boarding : stop.boardings) {
        ForEachNear(boarding.feet, boarding.feet, WaitDistance, [&](int index) {
            const Cell &cell = cells[static_cast<std::size_t>(index)];
            // Who gets off walks from the lift over the boarding and on.
            const bool inWay = std::any_of(stop.boardings.begin(), stop.boardings.end(),
                [&mover, &cell](const NavBoarding &other) {
                    const Vec3 inside = mover.Inside(other.feet);
                    const Vec3 way = other.feet - inside;
                    const Vec3 end = other.feet + way * (LeaveLength / std::max(Length2D(way), 1.0f));
                    return IsNearLine(cell.feet, inside, end, WaitAside);
                });
            // Nor does anybody stand where one presses the button.
            if (boarding.calls && !inWay && Apart(cell.feet, stop.button.feet) >= PlayerSpacing
                && IsWaitingPlace(cell) && cell.under < 0
                && !mover.IsOver(cell.feet, -HullHalfWidth - 1.0f)) {
                near.push_back(index);
            }
        });
    }

    const auto away = [this, &mover](int index) {
        return Length2D(cells[static_cast<std::size_t>(index)].feet - mover.ride);
    };
    std::sort(near.begin(), near.end(), [&away](int left, int right) {
        const float awayLeft = away(left);
        const float awayRight = away(right);
        return awayLeft < awayRight || (awayLeft == awayRight && left < right);
    });
    near.erase(std::unique(near.begin(), near.end()), near.end());
    for (const int index : near) {
        const Vec3 &feet = cells[static_cast<std::size_t>(index)].feet;
        const bool apart = std::all_of(stop.waits.begin(), stop.waits.end(),
            [&feet](const Vec3 &other) { return Apart(feet, other) >= PlayerSpacing; });
        if (stop.waits.size() >= MaxWaitingPlaces) {
            break;
        }

        const auto reaches = [this, &stop, &feet, &mover](const NavBoarding &boarding) {
            return !boarding.calls || SecondsFrom(stop.button, feet, mover, boarding) < Unreachable;
        };
        if (apart && std::all_of(stop.boardings.begin(), stop.boardings.end(), reaches)
            && IsStraightWalk(feet, stop.button.feet)) {
            stop.waits.push_back(feet);
        }
    }
}

void Generator::FindBoardings() {
    for (std::size_t number = 0; number < movers.size(); number++) {
        NavMover &mover = movers[number];
        for (std::size_t index = 0; index < mover.stops.size(); index++) {
            NavStop &stop = mover.stops[index];
            for (const int sample : m_boardings[number][index]) {
                const Cell &cell = cells[static_cast<std::size_t>(sample)];
                const bool known = std::any_of(stop.boardings.begin(), stop.boardings.end(),
                    [&cell](const NavBoarding &boarding) { return boarding.area == cell.area; });
                // Nobody waits under another lift.
                if (!known && cell.under < 0 && stop.boardings.size() < MaxBoardings) {
                    stop.boardings.push_back(
                        { cell.area, cell.feet, false, HasSideRoom(m_map, mover, index, cell.feet) });
                }
            }

            if (mover.stays && mover.travelSeconds <= MaxMoverSeconds) {
                FindButton(mover, stop);
                FindWaits(mover, stop);
            }
        }

        ThinSpots(m_map, mover);
    }
}

// Arc time for a jump that lands drop below its start, by the formula.
float AirTime(float gravity, float jumpSpeed, float drop) {
    const float discriminant = jumpSpeed * jumpSpeed + 2.0f * gravity * drop;
    if (gravity <= 0.0f || discriminant < 0.0f) {
        return -1.0f;
    }

    return (jumpSpeed + std::sqrt(discriminant)) / gravity;
}

// Twice the signed area of a, b, c on the ground plane: positive when c is
// left of the line from a to b.
float Turn(const Vec3 &a, const Vec3 &b, const Vec3 &c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool SamePlace(const Vec3 &a, const Vec3 &b) {
    return a.x == b.x && a.y == b.y;
}

struct Portal {
    Vec3 left;
    Vec3 right;
};

float HalfHeight(Hull body) {
    return body == Hull::Ducking ? DuckingHalfHeight : StandingHalfHeight;
}

// Whether a body on its way from start to end comes near a breakable.
bool ComesNear(const Vec3 &start, const Vec3 &end, Hull body, const Breakable &breakable) {
    // More than a trace asks for, so that this leaves out nothing which one would meet.
    constexpr float Slack = 1.0f;
    const Vec3 reach(HullHalfWidth + Slack, HullHalfWidth + Slack, HalfHeight(body) + Slack);
    for (int axis = 0; axis < 3; axis++) {
        if (std::max(start[axis], end[axis]) + reach[axis] < breakable.mins[axis]
            || std::min(start[axis], end[axis]) - reach[axis] > breakable.maxs[axis]) {
            return false;
        }
    }

    return true;
}

// Moves a body through a map in which some of what players can break may be gone.
TraceResult TraceBody(const Bsp &map, const Vec3 &start, const Vec3 &end, Hull body, const NavBrushes *brushes) {
    const TraceResult whole = map.Trace(start, end, body, TraceMask::Navigation);
    if (brushes == nullptr || !brushes->AnyGone() || (!whole.startSolid && whole.fraction >= 1.0f)) {
        return whole;
    }

    // Every trace goes through the whole map, which may have a hundred breakables: only those
    // by the way are tried.
    TraceResult nearest = map.Trace(start, end, body, TraceMask::Broken);
    for (const Breakable &breakable : map.Breakables()) {
        if (!ComesNear(start, end, body, breakable) || brushes->Gone(breakable.model)) {
            continue;
        }

        const ExtraBrush still { breakable.model, Vec3() };
        const TraceResult trace = map.Trace(start, end, body, TraceMask::Broken, &still);
        if (trace.startSolid || trace.fraction < nearest.fraction) {
            nearest = trace;
        }
    }

    return nearest;
}

// A point of a tight walk, and the portal it lies on.
struct Corner {
    Vec3 point;
    std::size_t portal = 0;
};

// Pulls a walk from one point to another through portals tight (the simple
// stupid funnel algorithm). Returns its corners, with both ends.
std::vector<Corner> Funnel(const Vec3 &from, const Vec3 &to, std::vector<Portal> portals) {
    portals.insert(portals.begin(), Portal { from, from });
    portals.push_back(Portal { to, to });
    std::vector<Corner> corners = { { from, 0 } };
    Vec3 apex = from;
    Vec3 left = from;
    Vec3 right = from;
    std::size_t apexIndex = 0;
    std::size_t leftIndex = 0;
    std::size_t rightIndex = 0;
    for (std::size_t index = 1; index < portals.size(); index++) {
        const Portal &portal = portals[index];
        // The right side narrows the funnel, or crosses the left one, whose
        // end is then a corner.
        if (Turn(apex, right, portal.right) >= 0.0f) {
            if (SamePlace(apex, right) || Turn(apex, left, portal.right) < 0.0f) {
                right = portal.right;
                rightIndex = index;
            } else {
                apex = left;
                apexIndex = leftIndex;
                corners.push_back({ apex, apexIndex });
                left = apex;
                right = apex;
                leftIndex = apexIndex;
                rightIndex = apexIndex;
                index = apexIndex;
                continue;
            }
        }

        if (Turn(apex, left, portal.left) <= 0.0f) {
            if (SamePlace(apex, left) || Turn(apex, right, portal.left) > 0.0f) {
                left = portal.left;
                leftIndex = index;
            } else {
                apex = right;
                apexIndex = rightIndex;
                corners.push_back({ apex, apexIndex });
                left = apex;
                right = apex;
                leftIndex = apexIndex;
                rightIndex = apexIndex;
                index = apexIndex;
                continue;
            }
        }
    }

    if (corners.size() == 1 || !SamePlace(corners.back().point, to) || corners.back().point.z != to.z) {
        corners.push_back({ to, portals.size() - 1 });
    }

    return corners;
}

// Finds the least step aside that takes a straight walk past what it runs into: a place from
// which it goes on for a while, or to its end. For the edge of a wall that the walk grazes.
bool Dodge(const Bsp &map, const NavBrushes *brushes, const Vec3 &from, const Vec3 &to, Vec3 &place) {
    constexpr float LeastAside = 8.0f;
    constexpr float MostAside = 40.0f;
    constexpr float GoesOn = 64.0f;
    const Vec3 way(to.x - from.x, to.y - from.y, 0.0f);
    const float length = Length2D(way);
    Vec3 stop;
    if (!(length > 0.0f) || WalksStraight(map, from, to, length, stop, brushes)) {
        return false;
    }

    const Vec3 ahead = way * (1.0f / length);
    const Vec3 aside(-ahead.y, ahead.x, 0.0f);
    for (float off = LeastAside; off <= MostAside; off += LeastAside) {
        for (const float on : { HullHalfWidth, 2.0f * HullHalfWidth, 0.0f }) {
            for (const float side : { off, -off }) {
                const Vec3 aim = stop + ahead * on + aside * side;
                Vec3 end;
                if (Dot(aim - from, ahead) < length && WalksStraight(map, from, aim, length, place, brushes)
                    && WalksStraight(map, place, to, GoesOn, end, brushes)) {
                    return true;
                }
            }
        }
    }

    return false;
}

// Goes round what a straight walk between two corners runs into: by the ends of the links
// between them, which players walked when the graph was made, leaving out those it can.
void Detour(const Bsp &map, const NavBrushes *brushes, const Corner &from, const Corner &to,
    const std::vector<const NavStep *> &walks, std::vector<Corner> &corners) {
    constexpr int MostDodges = 4;
    std::vector<Corner> dodges;
    Vec3 last = from.point;
    for (int count = 0; count < MostDodges; count++) {
        Vec3 place;
        if (!Dodge(map, brushes, last, to.point, place)) {
            break;
        }

        dodges.push_back({ place, to.portal });
        last = place;
        if (IsWalkClear(map, last, to.point, brushes)) {
            corners.insert(corners.end(), dodges.begin(), dodges.end());
            corners.push_back(to);
            return;
        }
    }

    // The portal of a walk is one on from its place among them.
    std::vector<Corner> places;
    for (std::size_t portal = std::max<std::size_t>(from.portal, 1); portal <= std::min(to.portal, walks.size());
         portal++) {
        const NavStep &walk = *walks[portal - 1];
        if (portal != from.portal) {
            places.push_back({ walk.from, portal });
        }

        if (portal != to.portal) {
            places.push_back({ walk.to, portal });
        }
    }

    places.push_back(to);
    Vec3 at = from.point;
    for (std::size_t next = 0; next < places.size();) {
        std::size_t farthest = next;
        while (farthest + 1 < places.size() && IsWalkClear(map, at, places[farthest + 1].point, brushes)) {
            farthest++;
        }

        corners.push_back(places[farthest]);
        at = places[farthest].point;
        next = farthest + 1;
    }
}

// Adds the corners and the end of a tight walk from one point to another to points.
void AddWalk(const Vec3 &from, const Vec3 &to, std::vector<const NavStep *> &walks, const Bsp *map,
    const NavBrushes *brushes, std::vector<NavWaypoint> &points) {
    std::vector<Portal> portals;
    for (const NavStep *walk : walks) {
        // Sides as seen crossing from the link's start to its end.
        const Vec3 across = walk->to - walk->from;
        const Vec3 middle = (walk->edgeA + walk->edgeB) * 0.5f;
        const bool aLeft = Turn(Vec3(), across, walk->edgeA - middle) > 0.0f;
        portals.push_back(aLeft ? Portal { walk->edgeA, walk->edgeB } : Portal { walk->edgeB, walk->edgeA });
    }

    std::vector<Corner> corners = Funnel(from, to, std::move(portals));
    if (map != nullptr && !walks.empty()) {
        std::vector<Corner> clear = { corners.front() };
        for (std::size_t index = 1; index < corners.size(); index++) {
            if (IsWalkClear(*map, corners[index - 1].point, corners[index].point, brushes)) {
                clear.push_back(corners[index]);
            } else {
                Detour(*map, brushes, corners[index - 1], corners[index], walks, clear);
            }
        }

        corners = std::move(clear);
    }

    const bool isThere = corners.size() == 2 && SamePlace(points.back().point, to)
        && points.back().point.z == to.z;
    if (!isThere) {
        for (std::size_t index = 1; index < corners.size(); index++) {
            points.push_back({ corners[index].point, NavMove::Walk, NavKey(), {} });
        }
    }

    walks.clear();
}

// Which of the sample links between two areas a hop takes, and what became of the
// players that tried it.
struct HopChoice {
    CellLink link;
    HopStart start = HopStart::RunUp;
    float seconds = 0.0f;
    float share = 0.0f;
};

// Tries hops with simulated players, as long as there are frames left.
class HopTester {
public:
    HopTester(const Bsp &map, const NavBuildParams &params)
        : m_map(map), m_ways(params.ways), m_params(params.movement),
          m_framesLeft(std::max(params.hopFrameBudget, 0)), m_gapFramesLeft(m_framesLeft * GapFrameShare),
          m_ability(NavAbility::From(MovementParams())),
          m_usual(IsUsual(m_params.gravity, MovementParams().gravity)
              && IsUsual(m_params.jumpSpeed, MovementParams().jumpSpeed)) {
    }

    // Chooses among the sample links from first to last, of one kind between two
    // areas, of which usual asks least. isDiagonal tells which lead across the
    // corner of a cell. False when they are not tried.
    template <typename IsDiagonal>
    bool Choose(const CellLink *first, const CellLink *last, const CellLink &usual, const IsDiagonal &isDiagonal,
        HopChoice &choice) {
        if (!m_usual || !IsHop(usual.move) || NamesAny(usual.breaks) || !IsInReach(usual)) {
            return false;
        }

        Vec3 middle;
        for (const CellLink *link = first; link != last; link++) {
            middle = middle + link->toFeet * (1.0f / static_cast<float>(last - first));
        }

        m_candidates.clear();
        for (const CellLink *link = first; link != last; link++) {
            if (IsInReach(*link)) {
                m_candidates.push_back({ std::floor((link->rise - usual.rise) / HopRiseStep), IsInAnyWay(*link),
                    isDiagonal(*link), Length2D(link->toFeet - middle), link });
            }
        }

        std::stable_sort(m_candidates.begin(), m_candidates.end(), [](const Candidate &left, const Candidate &right) {
            return std::tie(left.riseStep, left.inWay, left.diagonal, left.away)
                < std::tie(right.riseStep, right.inWay, right.diagonal, right.away);
        });
        const auto usualPlace = std::find_if(m_candidates.begin(), m_candidates.end(),
            [&usual](const Candidate &candidate) { return candidate.link == &usual; });
        const std::size_t count = std::min(m_candidates.size(), HopCandidates);
        const bool usualIsLeft = static_cast<std::size_t>(usualPlace - m_candidates.begin()) >= count;
        choice = HopChoice();
        choice.link = usual;
        for (std::size_t index = 0; index < count && choice.share < 1.0f; index++) {
            Try(*m_candidates[index].link, choice);
        }

        if (usualIsLeft && choice.share < 1.0f) {
            Try(usual, choice);
        }

        return m_framesLeft > 0;
    }

    // The same for gaps, of which candidates that land from every start are not known
    // before: those that ask for the shortest leaps first, then those by the middle.
    bool ChooseGap(const CellLink *first, const CellLink *last, const CellLink &usual, HopChoice &choice) {
        if (!m_usual || NamesAny(usual.breaks) || !IsGapInReach(usual)) {
            return false;
        }

        Vec3 middle;
        for (const CellLink *link = first; link != last; link++) {
            middle = middle + link->toFeet * (1.0f / static_cast<float>(last - first));
        }

        m_candidates.clear();
        for (const CellLink *link = first; link != last; link++) {
            if (IsGapInReach(*link)) {
                m_candidates.push_back({ std::floor((link->span - usual.span) / GapSpanStep), IsInAnyWay(*link), false,
                    Length2D(link->toFeet - middle), link });
            }
        }

        std::stable_sort(m_candidates.begin(), m_candidates.end(), [](const Candidate &left, const Candidate &right) {
            return std::tie(left.riseStep, left.inWay, left.away)
                < std::tie(right.riseStep, right.inWay, right.away);
        });
        choice = HopChoice();
        choice.link = usual;
        const std::size_t count = std::min(m_candidates.size(), HopCandidates);
        for (std::size_t index = 0; index < count && choice.share < 1.0f; index++) {
            const CellLink &link = *m_candidates[index].link;
            float seconds = 0.0f;
            const float share = TestGap(m_map, link.fromFeet, link.toFeet, m_params, seconds, m_gapFramesLeft);
            if (share > choice.share) {
                choice.link = link;
                choice.seconds = seconds;
                choice.share = share;
            }
        }

        return m_gapFramesLeft > 0;
    }

    int FramesLeft() const {
        return m_framesLeft;
    }

private:
    struct Candidate {
        float riseStep = 0.0f;
        bool inWay = false;
        bool diagonal = false;
        float away = 0.0f;
        const CellLink *link = nullptr;
    };

    bool IsInAnyWay(const CellLink &link) const {
        return std::any_of(m_ways.begin(), m_ways.end(), [&link](const NavWay &way) {
            return IsInWay(way, link.fromFeet) || IsInWay(way, link.toFeet);
        });
    }

    bool IsInReach(const CellLink &link) const {
        const float duck = link.move == NavMove::CrouchJump ? DuckLift : 0.0f;
        return link.rise <= m_ability.JumpRise() + duck;
    }

    bool IsGapInReach(const CellLink &link) const {
        const float air = ArcSeconds(m_ability, link.fall - link.rise);
        return air > 0.0f && link.fall <= m_ability.maxFall && link.span <= m_ability.runSpeed * air
            && link.rise <= m_ability.JumpRise() + DuckLift;
    }

    // Keeps the start of a sample link that more players land from than choice.
    void Try(const CellLink &link, HopChoice &choice) {
        for (const HopStart start : { HopStart::RunUp, HopStart::AtWall, HopStart::ShortRunUp }) {
            HopPlan plan;
            if (choice.share >= 1.0f
                || !PlanHop(&m_map, link.fromFeet, link.toFeet, start, link.move == NavMove::CrouchJump, plan)) {
                continue;
            }

            float seconds = 0.0f;
            const float share = TestHop(m_map, plan, m_params, seconds, m_framesLeft);
            if (share > choice.share) {
                choice = { link, start, seconds, share };
            }
        }
    }

    const Bsp &m_map;
    const std::vector<NavWay> &m_ways;
    MovementParams m_params;
    int m_framesLeft = 0;
    int m_gapFramesLeft = 0;
    NavAbility m_ability;
    bool m_usual = false;
    std::vector<Candidate> m_candidates;
};

// Marks in reached what follow leads to from areas, those included. follow
// calls its second argument for each area next to its first.
template <typename Follow>
void Reach(const std::vector<int> &areas, std::vector<std::uint8_t> &reached, const Follow &follow) {
    std::vector<int> frontier;
    const auto visit = [&reached, &frontier](int area) {
        if (reached[static_cast<std::size_t>(area)] == 0) {
            reached[static_cast<std::size_t>(area)] = 1;
            frontier.push_back(area);
        }
    };
    for (const int area : areas) {
        visit(area);
    }

    while (!frontier.empty()) {
        const int area = frontier.back();
        frontier.pop_back();
        follow(area, visit);
    }
}

} // namespace

WalkStop WalkStraight(const Bsp &map, const Vec3 &feet, const Vec3 &place, float most, Hull body, Vec3 &end,
    const NavBrushes *brushes) {
    // As far apart as the samples of the ground, so that a step is no higher than one there.
    constexpr float Piece = 16.0f;
    // On steep stairs two steps may be nearer to each other.
    constexpr int PieceParts = 4;
    // One that jumps or falls comes down first.
    constexpr float LandingReach = 72.0f;
    // Ways run along walls where a body just fits, and bodies touch those. Static, or MSVC wants it captured below.
    static constexpr float Graze = 1.0f;
    // Farther apart than two places of a map, whose bounds are 16-bit numbers.
    constexpr float LongestWalk = 65536.0f;
    const float step = MovementParams().stepSize;
    const Vec3 half(0.0f, 0.0f, HalfHeight(body));
    const Vec3 lift(0.0f, 0.0f, step);
    end = feet;
    // The middle between two steps is a little inside the higher one.
    Vec3 at = feet + half + Vec3(0.0f, 0.0f, RestHeight);
    const Vec3 bottom = at - Vec3(0.0f, 0.0f, LandingReach);
    TraceResult ground = TraceBody(map, at + lift, bottom, body, brushes);
    if (ground.startSolid) {
        ground = TraceBody(map, at, bottom, body, brushes);
    }

    if (ground.startSolid || ground.fraction >= 1.0f) {
        return ground.startSolid ? WalkStop::Wall : WalkStop::Ledge;
    }

    at = ground.end;
    const Vec3 way(place.x - feet.x, place.y - feet.y, 0.0f);
    const float length = Length2D(way);
    if (!std::isfinite(length)) {
        return WalkStop::Ledge;
    }

    const float wanted = std::min(length, most);
    const float reach = std::min(wanted, LongestWalk);
    // Moves it on to a place this far along its way, if nothing is in the way there.
    const auto move = [&](float gone) {
        const Vec3 next = feet + way * (gone / length);
        // One that stands against a wall slides along it.
        const auto crosses = [&map, &next, body, brushes](const Vec3 &from, Vec3 &across) {
            across = Vec3(next.x, next.y, from.z);
            const TraceResult straight = TraceBody(map, from, across, body, brushes);
            if (!straight.startSolid && straight.fraction >= 1.0f) {
                return true;
            }

            const Vec3 off = Vec3(straight.normal.x, straight.normal.y, 0.0f) * Graze;
            across = across + off;
            const TraceResult slide = TraceBody(map, straight.end + off, across, body, brushes);
            return !straight.startSolid && !slide.startSolid && slide.fraction >= 1.0f;
        };
        Vec3 across;
        if (!crosses(at, across)) {
            const TraceResult raised = TraceBody(map, at, at + lift, body, brushes);
            if (raised.startSolid || !crosses(raised.end, across)) {
                return WalkStop::Wall;
            }
        }

        const Vec3 below(across.x, across.y, at.z - step - LandTolerance);
        const TraceResult settle = TraceBody(map, across, below, body, brushes);
        if (settle.startSolid || settle.fraction >= 1.0f || settle.normal.z < MinGroundNormal) {
            return settle.startSolid ? WalkStop::Wall : WalkStop::Ledge;
        }

        at = settle.end;
        end = at - half;
        return WalkStop::Nothing;
    };
    for (float gone = 0.0f; gone < reach;) {
        const float from = gone;
        gone = std::min(gone + Piece, reach);
        if (move(gone) == WalkStop::Nothing) {
            continue;
        }

        for (int part = 1; part <= PieceParts; part++) {
            const float share = static_cast<float>(part) / static_cast<float>(PieceParts);
            const WalkStop stop = move(from + (gone - from) * share);
            if (stop != WalkStop::Nothing) {
                return stop;
            }
        }
    }

    return reach >= wanted ? WalkStop::Nothing : WalkStop::Ledge;
}

bool WalksStraight(const Bsp &map, const Vec3 &feet, const Vec3 &place, float most, Vec3 &end,
    const NavBrushes *brushes) {
    return WalkStraight(map, feet, place, most, Hull::Ducking, end, brushes) == WalkStop::Nothing;
}

bool IsWalkClear(const Bsp &map, const Vec3 &feet, const Vec3 &place, const NavBrushes *brushes) {
    Vec3 end;
    return WalksStraight(map, feet, place, std::numeric_limits<float>::infinity(), end, brushes)
        && std::fabs(end.z - place.z) <= MovementParams().stepSize;
}

const char *MoveName(NavMove move) {
    static constexpr const char *Names[] = { "walk", "crouch", "drop", "jump", "crouchjump", "gap", "ladder", "way",
        "ride", "teleport" };
    const std::size_t index = static_cast<std::size_t>(move);
    return index < std::size(Names) ? Names[index] : "unknown";
}

void AddDelay(std::vector<NavDelay> &delays, const NavKey &key, float seconds) {
    if (!(seconds > 0.0f)) {
        return;
    }

    const auto place = std::lower_bound(delays.begin(), delays.end(), key,
        [](const NavDelay &delay, const NavKey &value) { return delay.key < value; });
    if (place == delays.end() || !(place->key == key)) {
        delays.insert(place, { key, seconds });
        return;
    }

    place->seconds = std::max(place->seconds, seconds);
}

float BreakCost(float health) {
    return BreakTurnSeconds + health / SlashHealthPerSecond + BreakNoiseSeconds;
}

NavAbility NavAbility::From(const MovementParams &params) {
    NavAbility ability;
    ability.gravity = params.gravity;
    ability.jumpSpeed = params.jumpSpeed;
    ability.runSpeed = params.maxSpeed;
    ability.walkSpeed = params.maxSpeed;
    ability.maxFall = params.SafeFallHeight();
    return ability;
}

float NavAbility::JumpRise() const {
    // The engine's half steps of gravity around each 10 ms move.
    constexpr float FrameSeconds = 0.01f;
    constexpr int MaxFrames = 1000;
    if (gravity <= 0.0f) {
        return Unreachable;
    }

    float velocity = jumpSpeed - gravity * FrameSeconds * 0.5f;
    float rise = 0.0f;
    for (int frame = 0; frame < MaxFrames && velocity > 0.0f; frame++) {
        velocity -= gravity * FrameSeconds * 0.5f;
        rise += velocity * FrameSeconds;
        velocity -= gravity * FrameSeconds * 0.5f;
    }

    return rise;
}

float NavAbility::AirSeconds(float drop) const {
    return AirTime(gravity, jumpSpeed, drop);
}

bool NavGraph::Allows(const NavLink &link, const NavAbility &ability) {
    switch (link.move) {
    case NavMove::Walk:
    case NavMove::Crouch:
        return true;
    case NavMove::Drop:
        return link.fall <= ability.maxFall;
    case NavMove::Jump:
        return link.rise <= ability.JumpRise();
    case NavMove::CrouchJump:
        return ability.crouchJump && link.rise <= ability.JumpRise() + DuckLift;
    case NavMove::Gap: {
        const float air = ArcSeconds(ability, link.fall - link.rise);
        return air > 0.0f && link.fall <= ability.maxFall && link.span <= ability.runSpeed * air
            && (link.rise <= ability.JumpRise() + DuckLift);
    }
    case NavMove::Ladder:
        return ability.ladders;
    case NavMove::Way:
        return ability.ways && link.fall <= ability.maxFall && ability.runSpeed >= link.minSpeed
            && IsUsual(ability.gravity, MovementParams().gravity)
            && (!link.jumps || IsUsual(ability.jumpSpeed, MovementParams().jumpSpeed));
    case NavMove::Ride:
        return ability.rides;
    case NavMove::Teleport:
        return true;
    default:
        return false;
    }
}

float NavGraph::LinkSeconds(const NavLink &link, const NavAbility &ability) {
    const float walkSpeed = std::max(ability.walkSpeed, 1.0f);
    const float across = Length2D(link.to - link.from);
    switch (link.move) {
    case NavMove::Walk:
        return Length(link.to - link.from) / walkSpeed;
    case NavMove::Crouch:
        return Length(link.to - link.from) / (walkSpeed * MovementParams().duckSpeedFactor);
    case NavMove::Drop:
        return across / walkSpeed + (ability.gravity > 0.0f ? std::sqrt(2.0f * link.fall / ability.gravity) : 0.0f);
    case NavMove::Jump:
    case NavMove::CrouchJump:
    case NavMove::Gap: {
        // What simulated players took counts where it is more. A crouch jump asks more
        // of a player than a jump where both do.
        const float drop = link.fall - link.rise;
        const float air = link.move == NavMove::Gap ? ArcSeconds(ability, drop) : ability.AirSeconds(drop);
        const float least = JumpPrepareSeconds + (link.move == NavMove::CrouchJump ? CrouchJumpExtraSeconds : 0.0f)
            + (air > 0.0f ? air : across / walkSpeed);
        return std::max(least, link.seconds);
    }
    case NavMove::Ladder:
        return LadderMountSeconds + (link.rise + link.fall) / LadderSpeed;
    case NavMove::Way:
        // Timed at the top speed ways are learned at.
        return std::max(link.seconds * WaySpeed / walkSpeed, link.seconds);
    case NavMove::Ride:
        return link.seconds;
    case NavMove::Teleport:
        return TeleportSeconds;
    default:
        return Unreachable;
    }
}

float NavGraph::LinkSecondsFrom(const NavNode &node, const NavLink &link, const NavAbility &ability) {
    // A drop off crouch-only ground begins with a hop off the ledge, or a creep over it.
    const float seconds = LinkSeconds(link, ability);
    if (link.move != NavMove::Drop || (node.flags & NavCrouchOnly) == 0 || !(link.fall > LedgeDepth)) {
        return seconds;
    }

    MovementParams params;
    params.gravity = ability.gravity;
    params.jumpSpeed = ability.jumpSpeed;
    const bool hops = link.fall + params.JumpHeight() <= ability.maxFall;
    const float creep = LedgeCreepSeconds * params.maxSpeed / std::max(ability.walkSpeed, 1.0f);
    return seconds + (hops ? LedgeHopSeconds : creep);
}

float NavGraph::RestSeconds(const NavLink &link, const NavAbility &ability) {
    if (!IsHop(link.move)) {
        return 0.0f;
    }

    MovementParams params;
    params.gravity = ability.gravity;
    params.jumpSpeed = ability.jumpSpeed;
    return HopRestSeconds(params, link.rise);
}

float NavGraph::FlightSeconds(const NavLink &link, const NavAbility &ability) {
    return IsJump(link.move) ? std::max(ArcSeconds(ability, link.fall - link.rise), 0.0f) : 0.0f;
}

float NavGraph::RestSeconds(const NavLink &into, const NavLink &next, const NavAbility &ability) {
    if (!IsHop(next.move) || !IsJump(into.move)) {
        return 0.0f;
    }

    const float walk = Length(next.from - into.to) / std::max(ability.walkSpeed, 1.0f);
    return std::max(RestSeconds(next, ability) - FlightSeconds(into, ability) - walk, 0.0f);
}

float NavGraph::EscortSeconds(const NavLink &link, const NavAbility &ability) {
    // From this rise on hostages do not get up.
    constexpr float HostageJumpRise = 40.0f;
    // Twice what kept every quickest way from a hostage to a rescue zone on nine
    // maps off such links.
    constexpr float EscortDetourSeconds = 20.0f;
    if (!ability.escorts) {
        return 0.0f;
    }

    switch (link.move) {
    case NavMove::Crouch:
    case NavMove::Gap:
    case NavMove::Ladder:
    case NavMove::Way:
    case NavMove::Ride:
        return EscortDetourSeconds;
    case NavMove::Jump:
    case NavMove::CrouchJump:
        return link.rise >= HostageJumpRise ? EscortDetourSeconds : 0.0f;
    default:
        return 0.0f;
    }
}

void NavGraph::Build(const Bsp &map, const NavBuildParams &params) {
    m_areas.clear();
    m_columns.clear();
    m_samples.clear();
    m_ways.clear();
    m_movers.clear();
    m_hasTeleports = false;
    m_hopCounts = NavHopCounts();
    m_breakables = map.Breakables();
    m_cellSize = params.cellSize;
    Generator generator(map, params);
    generator.SampleGround();
    generator.LinkNeighbours();
    generator.LinkGaps();
    generator.FindLadders();
    generator.LinkLadders();
    m_ladders = generator.ladders;
    generator.OpenBreakables();
    generator.FindLifts();
    generator.LinkTeleports();
    std::vector<Cell> &cells = generator.cells;
    m_cellCount = cells.size();
    m_originX = generator.originX;
    m_originY = generator.originY;
    m_width = generator.width;
    m_height = generator.height;

    // Merge samples into rectangles on one plane: grown east and north from
    // the first sample not yet taken, by rows and columns of samples that
    // walk to each other both ways.
    const float size = params.cellSize;
    const auto walksBoth = [&cells](int from, int direction) {
        const int to = cells[static_cast<std::size_t>(from)].walk[static_cast<std::size_t>(direction)];
        if (to < 0) {
            return -1;
        }

        const Cell &target = cells[static_cast<std::size_t>(to)];
        return target.walk[static_cast<std::size_t>(Opposite(direction))] == from ? to : -1;
    };

    for (std::size_t seed = 0; seed < cells.size(); seed++) {
        if (cells[seed].area >= 0) {
            continue;
        }

        const Cell &first = cells[seed];
        std::vector<std::vector<int>> rows = { { static_cast<int>(seed) } };
        bool hasSlopeX = false;
        bool hasSlopeY = false;
        float slopeX = 0.0f;
        float slopeY = 0.0f;
        const auto fits = [&](int index, int column, int row) {
            const Cell &cell = cells[static_cast<std::size_t>(index)];
            const float predicted = first.feet.z + slopeX * static_cast<float>(column) * size
                + slopeY * static_cast<float>(row) * size;
            return cell.area < 0 && cell.flags == first.flags && cell.support == first.support
                && cell.needs == first.needs && cell.under == first.under
                && std::fabs(cell.feet.z - predicted) <= PlaneTolerance;
        };

        for (bool grew = true; grew;) {
            grew = false;
            const int columns = static_cast<int>(rows[0].size());
            const int rowCount = static_cast<int>(rows.size());
            if (columns < params.maxAreaCells) {
                std::vector<int> added;
                const float savedSlope = slopeX;
                for (int row = 0; row < rowCount; row++) {
                    const int next = walksBoth(rows[static_cast<std::size_t>(row)].back(), DirectionEast);
                    if (next < 0) {
                        break;
                    }

                    if (!hasSlopeX && row == 0) {
                        slopeX = (cells[static_cast<std::size_t>(next)].feet.z - first.feet.z) / size;
                    }

                    if (!fits(next, columns, row) || (row > 0 && walksBoth(added.back(), DirectionNorth) != next)) {
                        break;
                    }

                    added.push_back(next);
                }

                if (static_cast<int>(added.size()) == rowCount) {
                    for (int row = 0; row < rowCount; row++) {
                        rows[static_cast<std::size_t>(row)].push_back(added[static_cast<std::size_t>(row)]);
                    }

                    hasSlopeX = true;
                    grew = true;
                } else if (!hasSlopeX) {
                    slopeX = savedSlope;
                }
            }

            const int width = static_cast<int>(rows[0].size());
            if (static_cast<int>(rows.size()) < params.maxAreaCells) {
                std::vector<int> added;
                const float savedSlope = slopeY;
                const int row = static_cast<int>(rows.size());
                for (int column = 0; column < width; column++) {
                    const int next = walksBoth(rows.back()[static_cast<std::size_t>(column)], DirectionNorth);
                    if (next < 0) {
                        break;
                    }

                    if (!hasSlopeY && column == 0) {
                        slopeY = (cells[static_cast<std::size_t>(next)].feet.z - first.feet.z) / size;
                    }

                    if (!fits(next, column, row) || (column > 0 && walksBoth(added.back(), DirectionEast) != next)) {
                        break;
                    }

                    added.push_back(next);
                }

                if (static_cast<int>(added.size()) == width) {
                    rows.push_back(added);
                    hasSlopeY = true;
                    grew = true;
                } else if (!hasSlopeY) {
                    slopeY = savedSlope;
                }
            }
        }

        NavNode area;
        const float half = size * 0.5f;
        const Cell &last = cells[static_cast<std::size_t>(rows.back().back())];
        // Bounds by columns, as samples may lie off their column's centre.
        const Vec3 firstCenter = generator.ColumnCenter(first.column);
        const Vec3 lastCenter = generator.ColumnCenter(last.column);
        area.lo = Vec3(firstCenter.x - half, firstCenter.y - half, 0.0f);
        area.hi = Vec3(lastCenter.x + half, lastCenter.y + half, 0.0f);
        area.slopeX = slopeX;
        area.slopeY = slopeY;
        area.baseZ = first.feet.z - (slopeX + slopeY) * half;
        const std::array<float, 4> corners = { area.GroundZ(area.lo.x, area.lo.y), area.GroundZ(area.hi.x, area.lo.y),
            area.GroundZ(area.lo.x, area.hi.y), area.GroundZ(area.hi.x, area.hi.y) };
        area.lo.z = *std::min_element(corners.begin(), corners.end());
        area.hi.z = *std::max_element(corners.begin(), corners.end());
        const float centerX = (area.lo.x + area.hi.x) * 0.5f;
        const float centerY = (area.lo.y + area.hi.y) * 0.5f;
        area.center = Vec3(centerX, centerY, area.GroundZ(centerX, centerY));
        area.flags = first.flags;
        area.support = first.support;
        area.needs = first.needs;
        area.under = first.under;
        const int areaIndex = static_cast<int>(m_areas.size());
        for (const std::vector<int> &row : rows) {
            for (int index : row) {
                cells[static_cast<std::size_t>(index)].area = areaIndex;
            }
        }

        m_areas.push_back(area);
    }

    // Area links: of the sample links between two areas by one move, or up one
    // ladder, with the same in their way, the middle one for walks, for hops the one most
    // simulated players land, else the one asking least.
    std::vector<CellLink> crossing;
    for (const CellLink &link : generator.links) {
        if (cells[static_cast<std::size_t>(link.from)].area != cells[static_cast<std::size_t>(link.to)].area) {
            crossing.push_back(link);
        }
    }

    const auto key = [&cells](const CellLink &link) {
        return std::make_tuple(cells[static_cast<std::size_t>(link.from)].area,
            cells[static_cast<std::size_t>(link.to)].area, static_cast<int>(link.move), link.breaks, link.record);
    };
    std::stable_sort(crossing.begin(), crossing.end(),
        [&key](const CellLink &left, const CellLink &right) { return key(left) < key(right); });
    HopTester hops(map, params);
    // The last hop without a duck that every player landed, by the areas it joins.
    HopChoice sureHop;
    std::pair<int, int> sureAreas(-1, -1);
    for (std::size_t begin = 0; begin < crossing.size();) {
        std::size_t end = begin + 1;
        while (end < crossing.size() && key(crossing[end]) == key(crossing[begin])) {
            end++;
        }

        const NavMove move = crossing[begin].move;
        std::size_t chosen = begin + (end - begin) / 2;
        if (move != NavMove::Walk && move != NavMove::Crouch) {
            chosen = begin;
            for (std::size_t index = begin; index < end; index++) {
                const CellLink &link = crossing[index];
                const CellLink &best = crossing[chosen];
                const auto asks = [](const CellLink &value) {
                    return std::make_tuple(value.span, value.rise, value.fall);
                };
                if (asks(link) < asks(best)) {
                    chosen = index;
                }
            }
        }

        // The boundary crossed by walks: the farthest apart of the
        // crossings' middles, along the axis they spread on. Diagonal
        // crossings meet at cell corners, off the samples' rows, so they count
        // only where there are no straight ones.
        const auto middle = [](const CellLink &link) { return (link.fromFeet + link.toFeet) * 0.5f; };
        const auto diagonal = [&cells, &generator](const CellLink &link) {
            return cells[static_cast<std::size_t>(link.from)].column % generator.width
                != cells[static_cast<std::size_t>(link.to)].column % generator.width
                && cells[static_cast<std::size_t>(link.from)].column / generator.width
                != cells[static_cast<std::size_t>(link.to)].column / generator.width;
        };
        Vec3 edgeA = crossing[chosen].fromFeet;
        Vec3 edgeB = edgeA;
        if (move == NavMove::Walk || move == NavMove::Crouch) {
            const bool straight = std::any_of(crossing.begin() + static_cast<std::ptrdiff_t>(begin),
                crossing.begin() + static_cast<std::ptrdiff_t>(end), [&diagonal](const CellLink &link) {
                    return !diagonal(link);
                });
            bool first = true;
            Vec3 low;
            Vec3 high;
            for (std::size_t index = begin; index < end; index++) {
                if (straight && diagonal(crossing[index])) {
                    continue;
                }

                const Vec3 point = middle(crossing[index]);
                low = first ? point : Vec3(std::min(low.x, point.x), std::min(low.y, point.y), 0.0f);
                high = first ? point : Vec3(std::max(high.x, point.x), std::max(high.y, point.y), 0.0f);
                first = false;
            }

            const bool alongX = high.x - low.x >= high.y - low.y;
            for (std::size_t index = begin; index < end; index++) {
                if (straight && diagonal(crossing[index])) {
                    continue;
                }

                const Vec3 point = middle(crossing[index]);
                if (alongX ? point.x == low.x : point.y == low.y) {
                    edgeA = point;
                }

                if (alongX ? point.x == high.x : point.y == high.y) {
                    edgeB = point;
                }
            }
        }

        // Who lands without a duck lands with one.
        const std::pair<int, int> areas(cells[static_cast<std::size_t>(crossing[begin].from)].area,
            cells[static_cast<std::size_t>(crossing[begin].to)].area);
        HopChoice hop;
        bool tried = false;
        if (move == NavMove::CrouchJump && areas == sureAreas && !NamesAny(crossing[begin].breaks)) {
            hop = sureHop;
            hop.link.move = move;
            hop.seconds += CrouchJumpExtraSeconds;
            tried = true;
        } else if (move == NavMove::Gap
                ? hops.ChooseGap(crossing.data() + begin, crossing.data() + end, crossing[chosen], hop)
                : hops.Choose(crossing.data() + begin, crossing.data() + end, crossing[chosen], diagonal, hop)) {
            tried = true;
            int &count = hop.share >= 1.0f ? m_hopCounts.always
                                           : (hop.share > 0.0f ? m_hopCounts.sometimes : m_hopCounts.never);
            count++;
            if (move == NavMove::Jump && hop.share >= 1.0f) {
                sureHop = hop;
                sureAreas = areas;
            }

            hop.seconds = hop.share > 0.0f ? hop.seconds + (1.0f - hop.share) * HopMissSeconds : HopUnfitSeconds;
        }

        const CellLink &link = tried ? hop.link : crossing[chosen];
        if (tried) {
            edgeA = link.fromFeet;
            edgeB = edgeA;
        }

        if (move == NavMove::Teleport) {
            const NavTeleport &teleport = generator.teleports[static_cast<std::size_t>(
                cells[static_cast<std::size_t>(link.from)].teleport)];
            edgeA = (teleport.mins + teleport.maxs) * 0.5f;
            edgeB = edgeA;
        }

        NavLink area;
        area.edgeA = edgeA;
        area.edgeB = edgeB;
        area.target = cells[static_cast<std::size_t>(link.to)].area;
        area.move = link.move;
        area.from = link.fromFeet;
        area.to = link.toFeet;
        area.rise = link.rise;
        area.fall = link.fall;
        area.span = link.span;
        area.headroom = link.headroom;
        area.breaks = link.breaks;
        area.record = link.record;
        if (tried) {
            area.seconds = hop.seconds;
            area.hopStart = hop.start;
        }

        m_areas[static_cast<std::size_t>(cells[static_cast<std::size_t>(link.from)].area)].links.push_back(area);
        begin = end;
    }

    m_hopCounts.frames = std::max(params.hopFrameBudget, 0) - hops.FramesLeft();

    // The lookup grid: every column's samples, highest first.
    m_columns.assign(generator.columnCells.size(), Column());
    for (std::size_t column = 0; column < generator.columnCells.size(); column++) {
        std::vector<int> indices = generator.columnCells[column];
        std::stable_sort(indices.begin(), indices.end(), [&cells](int left, int right) {
            return cells[static_cast<std::size_t>(left)].feet.z > cells[static_cast<std::size_t>(right)].feet.z;
        });
        m_columns[column].first = static_cast<std::uint32_t>(m_samples.size());
        m_columns[column].count = static_cast<std::uint32_t>(indices.size());
        for (int index : indices) {
            const Cell &cell = cells[static_cast<std::size_t>(index)];
            m_samples.push_back({ cell.feet.z, cell.area });
        }
    }

    generator.FindBoardings();
    m_movers = generator.movers;
    AddRides();
    AddLearned(map, params);

    // Ground no player reaches from a spawn (roofs, tops of walls, sealed
    // spaces) is dropped. What only a broken breakable, a learned way or a ride
    // leads to is kept if a player can come back from it.
    std::vector<int> spawns;
    for (const BspEntity &entity : map.Entities()) {
        const std::string className = entity.ClassName();
        if (className != "info_player_start" && className != "info_player_deathmatch"
            && className != "info_vip_start") {
            continue;
        }

        const Vec3 feet = entity.Origin() - Vec3(0.0f, 0.0f, StandingHalfHeight);
        const int column = generator.ColumnIndex(static_cast<int>(std::floor((feet.x - m_originX) / size)),
            static_cast<int>(std::floor((feet.y - m_originY) / size)));
        const int sample = generator.SampleNear(column, feet.z, SpawnReach);
        if (sample >= 0) {
            spawns.push_back(cells[static_cast<std::size_t>(sample)].area);
        }
    }

    NavAbility ability = NavAbility::From(params.movement);
    DropHops(spawns, ability);
    std::vector<std::uint8_t> reached(m_areas.size(), 0);
    Reach(spawns, reached, [this](int area, const auto &visit) {
        for (const NavLink &link : m_areas[static_cast<std::size_t>(area)].links) {
            if (!NamesAny(link.breaks) && link.move != NavMove::Way && link.move != NavMove::Ride) {
                visit(link.target);
            }
        }
    });
    ability.ways = true;
    ability.rides = true;
    KeepConditional(reached, ability);
    if (!params.keepUnreached) {
        DropGround(reached);
    }

    m_hasTeleports = std::any_of(m_areas.begin(), m_areas.end(), [](const NavNode &area) {
        return std::any_of(area.links.begin(), area.links.end(),
            [](const NavLink &link) { return link.move == NavMove::Teleport; });
    });
}

void NavGraph::DropHops(const std::vector<int> &spawns, const NavAbility &ability) {
    const auto works = [&ability](const NavLink &link) {
        return !NamesAny(link.breaks) && link.move != NavMove::Way && link.move != NavMove::Ride && !IsUnfit(link)
            && Allows(link, ability);
    };
    std::vector<std::vector<int>> incoming(m_areas.size());
    for (std::size_t area = 0; area < m_areas.size(); area++) {
        for (const NavLink &link : m_areas[area].links) {
            if (works(link)) {
                incoming[static_cast<std::size_t>(link.target)].push_back(static_cast<int>(area));
            }
        }
    }

    std::vector<std::uint8_t> reached(m_areas.size(), 0);
    Reach(spawns, reached, [this, &works](int area, const auto &visit) {
        for (const NavLink &link : m_areas[static_cast<std::size_t>(area)].links) {
            if (works(link)) {
                visit(link.target);
            }
        }
    });
    std::vector<std::uint8_t> returns(m_areas.size(), 0);
    Reach(spawns, returns, [&incoming](int area, const auto &visit) {
        for (const int source : incoming[static_cast<std::size_t>(area)]) {
            visit(source);
        }
    });
    for (std::size_t area = 0; area < m_areas.size(); area++) {
        if (returns[area] == 0) {
            continue;
        }

        std::vector<NavLink> &links = m_areas[area].links;
        const auto kept = std::remove_if(links.begin(), links.end(), [&reached](const NavLink &link) {
            return IsUnfit(link) && reached[static_cast<std::size_t>(link.target)] != 0;
        });
        m_hopCounts.erased += static_cast<int>(links.end() - kept);
        links.erase(kept, links.end());
    }
}

void NavGraph::AddRides() {
    constexpr int MaxRides = 32;
    for (std::size_t number = 0; number < m_movers.size(); number++) {
        const NavMover &mover = m_movers[number];
        int rides = 0;
        for (std::size_t stop = 0; stop < mover.stops.size(); stop++) {
            // The button both calls the lift and sends it away.
            for (const NavBoarding &from : mover.stops[stop].boardings) {
                if (!from.calls) {
                    continue;
                }

                for (const NavBoarding &to : mover.stops[1 - stop].boardings) {
                    if (from.area == to.area || rides >= MaxRides) {
                        continue;
                    }

                    NavLink link;
                    link.target = to.area;
                    link.move = NavMove::Ride;
                    link.from = from.feet;
                    link.to = to.feet;
                    link.edgeA = link.from;
                    link.edgeB = link.from;
                    link.record = static_cast<int>(number);
                    // No faster than the search takes any move to be.
                    link.seconds = std::max(RideSeconds(mover, stop), Length(link.to - link.from) / FastestSpeed);
                    link.stop = static_cast<std::uint8_t>(stop);
                    m_areas[static_cast<std::size_t>(from.area)].links.push_back(link);
                    rides++;
                }
            }
        }
    }
}

void NavGraph::DropGround(const std::vector<std::uint8_t> &reached) {
    std::vector<int> renumbered(m_areas.size(), -1);
    std::vector<NavNode> kept;
    for (std::size_t area = 0; area < m_areas.size(); area++) {
        if (reached[area] != 0) {
            renumbered[area] = static_cast<int>(kept.size());
            kept.push_back(std::move(m_areas[area]));
        }
    }

    std::vector<int> records(m_ways.size(), -1);
    for (NavNode &area : kept) {
        for (NavLink &link : area.links) {
            link.target = renumbered[static_cast<std::size_t>(link.target)];
        }

        area.links.erase(std::remove_if(area.links.begin(), area.links.end(),
                             [](const NavLink &link) { return link.target < 0; }),
            area.links.end());
        for (const NavLink &link : area.links) {
            if (link.move == NavMove::Way) {
                records[static_cast<std::size_t>(link.record)] = 0;
            }
        }
    }

    // Ways that began or ended on dropped ground go with it.
    std::vector<WayPlan> ways;
    for (std::size_t way = 0; way < m_ways.size(); way++) {
        if (records[way] >= 0) {
            records[way] = static_cast<int>(ways.size());
            ways.push_back(m_ways[way]);
        }
    }

    for (NavNode &area : kept) {
        for (NavLink &link : area.links) {
            if (link.move == NavMove::Way) {
                link.record = records[static_cast<std::size_t>(link.record)];
            }
        }
    }

    for (NavMover &mover : m_movers) {
        for (NavStop &stop : mover.stops) {
            for (NavBoarding &boarding : stop.boardings) {
                boarding.area = renumbered[static_cast<std::size_t>(boarding.area)];
            }

            stop.boardings.erase(std::remove_if(stop.boardings.begin(), stop.boardings.end(),
                                     [](const NavBoarding &boarding) { return boarding.area < 0; }),
                stop.boardings.end());
        }
    }

    m_ways.swap(ways);
    m_areas.swap(kept);
    std::vector<Sample> samples;
    for (Column &column : m_columns) {
        const std::uint32_t first = static_cast<std::uint32_t>(samples.size());
        for (std::uint32_t index = 0; index < column.count; index++) {
            const Sample &sample = m_samples[column.first + index];
            const int area = renumbered[static_cast<std::size_t>(sample.area)];
            if (area >= 0) {
                samples.push_back({ sample.feetZ, area });
            }
        }

        column.first = first;
        column.count = static_cast<std::uint32_t>(samples.size()) - first;
    }

    m_samples.swap(samples);
}

void NavGraph::AddLearned(const Bsp &map, const NavBuildParams &params) {
    int frameBudget = WayFrameBudget;
    for (const NavWay &way : params.ways) {
        WayPlan plan;
        float seconds = 0.0f;
        if (m_ways.size() < MaxNavWays && CheckWay(map, way, plan, seconds, frameBudget)) {
            AddWay(plan, std::max(seconds, LeastWaySeconds(params, plan)));
        }
    }
}

float NavGraph::LeastWaySeconds(const NavBuildParams &params, const WayPlan &plan) const {
    const auto runsUpIn = [&plan](const NavWay &way) {
        const bool other =
            Length(way.takeoff - plan.way.takeoff) > 0.0f || Length(way.landing - plan.way.landing) > 0.0f;
        return other && IsInWay(way, plan.start) && IsInWay(way, plan.way.takeoff);
    };
    const int from = AreaNear(plan.start);
    const int to = AreaNear(plan.way.landing);
    if (from < 0 || to < 0 || !std::any_of(params.ways.begin(), params.ways.end(), runsUpIn)) {
        return 0.0f;
    }

    float seconds = 0.0f;
    const NavAbility ability = NavAbility::From(params.movement);
    for (const NavLink &link : m_areas[static_cast<std::size_t>(from)].links) {
        if (link.target == to && IsHop(link.move) && !IsUnfit(link)) {
            seconds = std::max(seconds, LinkSeconds(link, ability) + WayInWaySeconds);
        }
    }

    return seconds;
}

std::uint32_t NavGraph::Id() const {
    IdSum sum;
    for (const NavNode &area : m_areas) {
        sum.Place(area.lo);
        sum.Place(area.hi);
        sum.Number(area.baseZ);
        sum.Number(area.slopeX);
        sum.Number(area.slopeY);
        sum.Whole(area.flags);
        for (const NavLink &link : area.links) {
            if (link.move == NavMove::Way) {
                continue;
            }

            sum.Whole(link.target);
            sum.Whole(static_cast<std::int32_t>(link.move));
            sum.Place(link.from);
            sum.Place(link.to);
            sum.Number(link.seconds);
            sum.Whole(static_cast<std::int32_t>(link.hopStart));
        }
    }

    return sum.Value();
}

bool NavGraph::AddWay(const WayPlan &plan, float seconds) {
    const int from = AreaNear(plan.start);
    const int to = AreaNear(plan.way.landing);
    if (from < 0 || to < 0 || from == to) {
        return false;
    }

    NavLink link;
    link.target = to;
    link.move = NavMove::Way;
    link.from = plan.start;
    link.to = plan.way.landing;
    link.fall = std::max(plan.way.takeoff.z - plan.way.landing.z, 0.0f);
    link.edgeA = link.from;
    link.edgeB = link.from;
    link.record = static_cast<int>(m_ways.size());
    link.seconds = seconds;
    link.minSpeed = plan.way.minSpeed;
    link.jumps = plan.way.style != WayStyle::WalkOff;
    m_areas[static_cast<std::size_t>(from)].links.push_back(link);
    m_ways.push_back(plan);
    return true;
}

void NavGraph::RemoveLastWay() {
    // Links of ways are added after all others, so it is its area's last.
    m_areas[static_cast<std::size_t>(AreaNear(m_ways.back().start))].links.pop_back();
    m_ways.pop_back();
}

int NavGraph::AreaNear(const Vec3 &feet) const {
    const int column = CellOf(feet.x, m_originX, m_cellSize);
    const int row = CellOf(feet.y, m_originY, m_cellSize);
    // The nearest sample of the column so many columns off the feet's own.
    const auto nearest = [&](int offsetX, int offsetY) {
        const int x = column + offsetX;
        const int y = row + offsetY;
        int best = -1;
        float bestGap = MovementParams().stepSize;
        if (x < 0 || y < 0 || x >= m_width || y >= m_height) {
            return best;
        }

        const Column &entry = m_columns[static_cast<std::size_t>(y * m_width + x)];
        for (std::uint32_t index = 0; index < entry.count; index++) {
            const Sample &sample = m_samples[entry.first + index];
            const float gap = std::fabs(sample.feetZ - feet.z);
            if (gap <= bestGap && !NamesAny(m_areas[static_cast<std::size_t>(sample.area)].needs)) {
                best = sample.area;
                bestGap = gap;
            }
        }

        return best;
    };
    int area = nearest(0, 0);
    for (std::size_t direction = 0; area < 0 && direction < DirX.size(); direction++) {
        area = nearest(DirX[direction], DirY[direction]);
    }

    return area;
}

int NavGraph::ColumnAt(float x, float y) const {
    if (m_cellSize <= 0.0f) {
        return -1;
    }

    const int column = CellOf(x, m_originX, m_cellSize);
    const int row = CellOf(y, m_originY, m_cellSize);
    return column < 0 || row < 0 || column >= m_width || row >= m_height ? -1 : row * m_width + column;
}

// Adds what is reached beyond the areas in reached to it, and flags it, where
// ability can come back from it to those areas.
void NavGraph::KeepConditional(std::vector<std::uint8_t> &reached, const NavAbility &ability) {
    std::vector<int> always;
    for (std::size_t area = 0; area < m_areas.size(); area++) {
        if (reached[area] != 0) {
            always.push_back(static_cast<int>(area));
        }
    }

    std::vector<std::uint8_t> anyhow(m_areas.size(), 0);
    Reach(always, anyhow, [this](int area, const auto &visit) {
        for (const NavLink &link : m_areas[static_cast<std::size_t>(area)].links) {
            visit(link.target);
        }
    });
    std::vector<std::vector<int>> incoming(m_areas.size());
    for (std::size_t area = 0; area < m_areas.size(); area++) {
        for (const NavLink &link : m_areas[area].links) {
            if (anyhow[area] != 0 && reached[area] == 0 && Allows(link, ability)) {
                incoming[static_cast<std::size_t>(link.target)].push_back(static_cast<int>(area));
            }
        }
    }

    std::vector<std::uint8_t> returns(m_areas.size(), 0);
    Reach(always, returns, [&incoming](int area, const auto &visit) {
        for (const int source : incoming[static_cast<std::size_t>(area)]) {
            visit(source);
        }
    });
    for (std::size_t area = 0; area < m_areas.size(); area++) {
        if (reached[area] == 0 && returns[area] != 0) {
            reached[area] = 1;
            m_areas[area].flags |= NavConditional;
        }
    }
}

bool NavGraph::Exists(int area, const NavBrushes *brushes) const {
    const NavNode &node = m_areas[static_cast<std::size_t>(area)];
    if (brushes == nullptr || !brushes->AnyGone()) {
        return !NamesAny(node.needs);
    }

    return (node.support == 0 || !brushes->Gone(node.support))
        && std::all_of(node.needs.begin(), node.needs.end(),
            [brushes](int model) { return model == 0 || brushes->Gone(model); });
}

const NavGraph::Sample *NavGraph::SampleAt(const Vec3 &feet, const NavBrushes *brushes) const {
    const int column = ColumnAt(feet.x, feet.y);
    if (column < 0) {
        return nullptr;
    }

    const Column &entry = m_columns[static_cast<std::size_t>(column)];
    for (std::uint32_t index = 0; index < entry.count; index++) {
        const Sample &sample = m_samples[entry.first + index];
        if (sample.feetZ <= feet.z + MovementParams().stepSize && sample.feetZ > feet.z - PlayerHeight
            && Exists(sample.area, brushes)) {
            return &sample;
        }
    }

    return nullptr;
}

int NavGraph::AreaAt(const Vec3 &feet, const NavBrushes *brushes) const {
    const Sample *sample = SampleAt(feet, brushes);
    return sample != nullptr ? sample->area : -1;
}

int NavGraph::NearestArea(const Vec3 &feet, float maxDistance, const NavBrushes *brushes) const {
    const float step = MovementParams().stepSize;
    // Whether ground this far away may be taken. Where something broke the way
    // is open, so what stood on a crate goes to the floor below.
    const auto counts = [this, step](const Sample &sample, float distance) {
        const NavNode &node = m_areas[static_cast<std::size_t>(sample.area)];
        return distance <= step || (node.flags & NavConditional) == 0 || NamesAny(node.needs);
    };
    const Sample *under = SampleAt(feet, brushes);
    if (under != nullptr && counts(*under, std::fabs(under->feetZ - feet.z))) {
        return under->area;
    }

    const int reach = static_cast<int>(std::ceil(maxDistance / std::max(m_cellSize, 1.0f)));
    const int centerX = CellOf(feet.x, m_originX, m_cellSize);
    const int centerY = CellOf(feet.y, m_originY, m_cellSize);
    int best = -1;
    float bestDistance = maxDistance;
    for (int y = centerY - reach; y <= centerY + reach; y++) {
        for (int x = centerX - reach; x <= centerX + reach; x++) {
            if (x < 0 || y < 0 || x >= m_width || y >= m_height) {
                continue;
            }

            const Column &entry = m_columns[static_cast<std::size_t>(y * m_width + x)];
            const Vec3 point(m_originX + (static_cast<float>(x) + 0.5f) * m_cellSize,
                m_originY + (static_cast<float>(y) + 0.5f) * m_cellSize, 0.0f);
            for (std::uint32_t index = 0; index < entry.count; index++) {
                const Sample &sample = m_samples[entry.first + index];
                const float distance = Length(Vec3(point.x, point.y, sample.feetZ) - feet);
                if (distance < bestDistance && counts(sample, distance) && Exists(sample.area, brushes)) {
                    best = sample.area;
                    bestDistance = distance;
                }
            }
        }
    }

    return best;
}

const Breakable *NavGraph::FindBreakable(int model) const {
    const auto place = std::lower_bound(m_breakables.begin(), m_breakables.end(), model,
        [](const Breakable &breakable, int value) { return breakable.model < value; });
    return place != m_breakables.end() && place->model == model ? &*place : nullptr;
}

NavBrushes NavGraph::WholeBrushes() const {
    std::vector<int> models;
    for (const Breakable &breakable : m_breakables) {
        models.push_back(breakable.model);
    }

    for (const NavMover &mover : m_movers) {
        models.push_back(mover.model);
    }

    NavBrushes brushes;
    brushes.Track(models);
    for (const Breakable &breakable : m_breakables) {
        NavBrushState state;
        state.breakable = true;
        state.health = breakable.health;
        brushes.Set(breakable.model, state);
    }

    for (const NavMover &mover : m_movers) {
        NavBrushState state;
        state.origin = mover.mapOrigin + Vec3(0.0f, 0.0f, mover.stops[0].offset);
        brushes.Set(mover.model, state);
    }

    return brushes;
}

float NavGraph::BreakSeconds(int model, const NavBrushes *brushes) const {
    const NavBrushState *state = brushes != nullptr ? brushes->Find(model) : nullptr;
    if (state == nullptr || !state->breakable || !(state->health <= MaxBreakHealth)) {
        return Unreachable;
    }

    const Breakable *breakable = FindBreakable(model);
    return breakable != nullptr && !breakable->explodes ? BreakCost(std::max(state->health, 0.0f)) : Unreachable;
}

bool NavGraph::KeepsFrom(const NavNode &node, const NavNode &target, const NavBrushes *brushes) const {
    if (target.under < 0) {
        return false;
    }

    if ((target.flags & NavUnderMover) != 0) {
        return (node.flags & NavUnderMover) == 0;
    }

    // Who is under it already may go on, to get out.
    const NavMover &mover = m_movers[static_cast<std::size_t>(target.under)];
    const NavBrushState *state = brushes != nullptr ? brushes->Find(mover.model) : nullptr;
    return node.under != target.under && state != nullptr && !state->gone
        && !mover.IsAt(mover.LowerStop(), *state);
}

// What a link costs for what stands in its way: 0 for nothing, infinite when
// ability does not break it, or not in this plan. A delay for it raises opens,
// the seconds until the link opens. What stood in the way of into, the link by
// which the player entered the link's area, is broken already.
float NavGraph::SecondsToBreak(const NavLink &link, const NavLink *into, const NavAbility &ability,
    const NavQuery &query, float &opens) const {
    float seconds = 0.0f;
    for (const int model : link.breaks) {
        if (model == 0 || (query.brushes != nullptr && query.brushes->Gone(model))) {
            continue;
        }

        opens = std::max(opens, BrushDelay(query.delays, model));
        const float cost = ability.breaks ? BreakSeconds(model, query.brushes) : Unreachable;
        if (cost == Unreachable || opens == Unreachable) {
            return Unreachable;
        }

        seconds += into != nullptr && Names(into->breaks, model) ? 0.0f : cost;
    }

    return seconds;
}

bool NavGraph::FindPath(const Vec3 &start, const Vec3 &goal, const NavAbility &ability, std::vector<NavStep> &path,
    const NavQuery &query) const {
    path.clear();
    const NavBrushes *brushes = query.brushes;
    const int startArea = NearestArea(start, EndReach, brushes);
    const int goalArea = NearestArea(goal, EndReach, brushes);
    if (startArea < 0 || goalArea < 0) {
        return false;
    }

    const std::size_t count = m_areas.size();
    // Each area's first delay, or -1; empty without any.
    const std::vector<NavDelay> &delays = query.delays;
    std::vector<int> firstDelay(delays.empty() ? 0 : count, -1);
    for (std::size_t index = delays.size(); index-- > 0;) {
        const int area = delays[index].key.area;
        if (area >= 0 && static_cast<std::size_t>(area) < count) {
            firstDelay[static_cast<std::size_t>(area)] = static_cast<int>(index);
        }
    }

    // Seconds until an area's link opens: 0 for one without a delay.
    const auto opensIn = [&](int area, std::size_t link) {
        const int first = firstDelay.empty() ? -1 : firstDelay[static_cast<std::size_t>(area)];
        for (std::size_t index = first < 0 ? delays.size() : static_cast<std::size_t>(first);
             index < delays.size() && delays[index].key.area == area; index++) {
            if (delays[index].key.link == static_cast<int>(link)) {
                return delays[index].seconds > 0.0f ? delays[index].seconds : 0.0f;
            }
        }

        return 0.0f;
    };
    // Without anything gone all ground is there but what lies behind the links
    // that name what is in the way.
    const bool anyGone = brushes != nullptr && brushes->AnyGone();
    std::vector<float> cost(count, Unreachable);
    std::vector<Vec3> entry(count);
    std::vector<int> parent(count, -1);
    std::vector<int> parentLink(count, -1);
    std::vector<std::uint8_t> closed(count, 0);
    using Open = std::pair<float, int>;
    std::priority_queue<Open, std::vector<Open>, std::greater<Open>> open;
    const float walkSpeed = std::max(ability.walkSpeed, 1.0f);
    const auto leastSeconds = [this, &goal](const Vec3 &place) {
        return m_hasTeleports ? 0.0f : Length(goal - place) / FastestSpeed;
    };
    cost[static_cast<std::size_t>(startArea)] = 0.0f;
    entry[static_cast<std::size_t>(startArea)] = start;
    open.emplace(leastSeconds(start), startArea);
    while (!open.empty()) {
        const int area = open.top().second;
        open.pop();
        if (closed[static_cast<std::size_t>(area)] != 0) {
            continue;
        }

        closed[static_cast<std::size_t>(area)] = 1;
        if (area == goalArea) {
            break;
        }

        const NavNode &node = m_areas[static_cast<std::size_t>(area)];
        const bool crouching = (node.flags & NavCrouchOnly) != 0;
        const float speed = crouching ? walkSpeed * MovementParams().duckSpeedFactor : walkSpeed;
        if (anyGone && node.support != 0 && brushes->Gone(node.support)) {
            continue;
        }

        // The link that led here.
        const int before = parent[static_cast<std::size_t>(area)];
        const NavLink *into = before >= 0
            ? &m_areas[static_cast<std::size_t>(before)]
                   .links[static_cast<std::size_t>(parentLink[static_cast<std::size_t>(area)])]
            : nullptr;
        for (std::size_t index = 0; index < node.links.size(); index++) {
            const NavLink &link = node.links[index];
            const std::size_t target = static_cast<std::size_t>(link.target);
            const bool blocked = NamesAny(link.breaks);
            if (closed[target] != 0 || (blocked && brushes == nullptr) || !Allows(link, ability)) {
                continue;
            }

            float opens = opensIn(area, index);
            if (opens == Unreachable) {
                continue;
            }

            if (anyGone && m_areas[target].support != 0 && brushes->Gone(m_areas[target].support)) {
                continue;
            }

            if (!m_movers.empty() && KeepsFrom(node, m_areas[target], brushes)) {
                continue;
            }

            float extraSeconds = 0.0f;
            if (link.move == NavMove::Ride) {
                const NavMover &mover = m_movers[static_cast<std::size_t>(link.record)];
                extraSeconds = RideWait(mover, link.stop, brushes != nullptr ? brushes->Find(mover.model) : nullptr);
                opens = std::max(opens, BrushDelay(delays, mover.model));
                if (extraSeconds == Unreachable || opens == Unreachable) {
                    continue;
                }
            }

            if (blocked) {
                extraSeconds = SecondsToBreak(link, into, ability, query, opens);
                if (extraSeconds == Unreachable) {
                    continue;
                }
            }

            const float arrives = cost[static_cast<std::size_t>(area)]
                + Length(link.from - entry[static_cast<std::size_t>(area)]) / speed;
            const float restSeconds = into != nullptr ? RestSeconds(*into, link, ability) : 0.0f;
            const float reached = std::max(arrives, opens) + extraSeconds + restSeconds
                + LinkSecondsFrom(node, link, ability) + EscortSeconds(link, ability);
            if (reached < cost[target]) {
                cost[target] = reached;
                entry[target] = link.to;
                parent[target] = area;
                parentLink[target] = static_cast<int>(index);
                open.emplace(reached + leastSeconds(link.to), link.target);
            }
        }
    }

    if (closed[static_cast<std::size_t>(goalArea)] == 0) {
        return false;
    }

    for (int area = goalArea; area != startArea; area = parent[static_cast<std::size_t>(area)]) {
        const int from = parent[static_cast<std::size_t>(area)];
        const std::size_t linkIndex = static_cast<std::size_t>(parentLink[static_cast<std::size_t>(area)]);
        const NavLink &link = m_areas[static_cast<std::size_t>(from)].links[linkIndex];
        const NavKey key { from, static_cast<int>(linkIndex) };
        NavModels breaks {};
        for (const int model : link.breaks) {
            if (model != 0 && !brushes->Gone(model)) {
                AddModel(breaks, model);
            }
        }

        path.push_back({ area, link.move, link.from, link.to, link.edgeA, link.edgeB, key, breaks });
    }

    std::reverse(path.begin(), path.end());
    return true;
}

void NavGraph::Smooth(const Vec3 &start, const Vec3 &goal, const std::vector<NavStep> &path,
    std::vector<NavWaypoint> &points, const Bsp *map, const NavBrushes *brushes) {
    points.clear();
    points.push_back({ start, NavMove::Walk, NavKey(), {} });
    std::vector<const NavStep *> walks;
    Vec3 from = start;
    // What earlier steps broke; the way through a thick brush is several
    // steps long.
    std::vector<int> broken;
    for (const NavStep &step : path) {
        bool breaks = false;
        for (const int model : step.breaks) {
            if (model != 0 && std::find(broken.begin(), broken.end(), model) == broken.end()) {
                broken.push_back(model);
                breaks = true;
            }
        }

        if (breaks || (step.move != NavMove::Walk && step.move != NavMove::Crouch)) {
            AddWalk(from, step.from, walks, map, brushes, points);
            points.push_back({ step.to, step.move, step.key, step.breaks });
            from = step.to;
            continue;
        }

        walks.push_back(&step);
    }

    AddWalk(from, goal, walks, map, brushes, points);
}

void NavGraph::TimesTo(int goalArea, const NavAbility &ability, std::vector<float> &seconds) const {
    const std::size_t count = m_areas.size();
    seconds.assign(count, Unreachable);
    if (goalArea < 0 || static_cast<std::size_t>(goalArea) >= count) {
        return;
    }

    // Reverse links, with each link's time from its area's centre to the
    // target's.
    std::vector<std::vector<std::pair<int, float>>> incoming(count);
    const float walkSpeed = std::max(ability.walkSpeed, 1.0f);
    for (std::size_t area = 0; area < count; area++) {
        const NavNode &node = m_areas[area];
        for (const NavLink &link : node.links) {
            if (!Allows(link, ability) || NamesAny(link.breaks) || link.move == NavMove::Ride) {
                continue;
            }

            const NavNode &target = m_areas[static_cast<std::size_t>(link.target)];
            const float time = Length(link.from - node.center) / walkSpeed + LinkSecondsFrom(node, link, ability)
                + Length(target.center - link.to) / walkSpeed;
            incoming[static_cast<std::size_t>(link.target)].emplace_back(static_cast<int>(area), time);
        }
    }

    using Open = std::pair<float, int>;
    std::priority_queue<Open, std::vector<Open>, std::greater<Open>> open;
    seconds[static_cast<std::size_t>(goalArea)] = 0.0f;
    open.emplace(0.0f, goalArea);
    while (!open.empty()) {
        const auto [time, area] = open.top();
        open.pop();
        if (time > seconds[static_cast<std::size_t>(area)]) {
            continue;
        }

        for (const auto &[source, linkTime] : incoming[static_cast<std::size_t>(area)]) {
            const float reached = time + linkTime;
            if (reached < seconds[static_cast<std::size_t>(source)]) {
                seconds[static_cast<std::size_t>(source)] = reached;
                open.emplace(reached, source);
            }
        }
    }
}

} // namespace cse::botbrain
