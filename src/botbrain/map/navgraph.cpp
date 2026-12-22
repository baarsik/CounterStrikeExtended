#include "map/navgraph.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <string>
#include <tuple>
#include <utility>

#include "map/bsp.h"

namespace cse::botbrain {

namespace {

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
// Players climb ladders at most this fast (MAX_CLIMB_SPEED).
constexpr float LadderSpeed = 200.0f;
// Getting onto and off a ladder, and gathering for a jump, take a moment.
constexpr float LadderMountSeconds = 0.5f;
constexpr float JumpPrepareSeconds = 0.1f;
constexpr float CrouchJumpExtraSeconds = 0.05f;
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
};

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
    void LinkLadders();

    std::vector<Cell> cells;
    std::vector<CellLink> links;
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

    // The sample of a column whose feet are nearest z within tolerance, or -1.
    int SampleNear(int column, float z, float tolerance) const;

private:
    void AddSample(int column, const Vec3 &rest, float span, const std::vector<std::pair<Vec3, Vec3>> &hurts);
    bool Walks(const Cell &from, const Cell &to, NavMove &move) const;
    int Drops(const Cell &from, int column, float &fall) const;
    bool Hops(const Cell &from, const Cell &to, bool duckAtTop) const;
    bool GapLands(const Cell &from, const Vec3 &direction, float speed, const Cell &to, float along) const;
    void Add(int from, int to, NavMove move, float rise, float fall, float span);

    const Bsp &m_map;
    const NavBuildParams &m_params;
    PlayerMover m_mover;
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

int Generator::SampleNear(int column, float z, float tolerance) const {
    if (column < 0) {
        return -1;
    }

    int best = -1;
    float bestGap = tolerance;
    for (int index : columnCells[static_cast<std::size_t>(column)]) {
        const float gap = std::fabs(cells[static_cast<std::size_t>(index)].feet.z - z);
        if (gap <= bestGap) {
            best = index;
            bestGap = gap;
        }
    }

    return best;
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

    // Hurt triggers, as boxes.
    std::vector<std::pair<Vec3, Vec3>> hurts;
    for (const BspEntity &entity : m_map.Entities()) {
        Vec3 low;
        Vec3 high;
        if (entity.ClassName() == "trigger_hurt" && m_map.ModelBounds(entity.BrushModel(), low, high)) {
            hurts.emplace_back(low + entity.Origin(), high + entity.Origin());
        }
    }

    // Where the hull fits only off a column's centre, as in corridors little
    // wider than a player, or stands only off it, as beside an overhang, it is
    // sampled there instead.
    const float nudge = size / NudgeDivisor;
    const std::array<std::pair<float, float>, NudgeCount> offsets = { { { 0.0f, 0.0f }, { nudge, 0.0f },
        { -nudge, 0.0f }, { 0.0f, nudge }, { 0.0f, -nudge } } };
    struct Candidate {
        Vec3 rest;
        float high = 0.0f;
    };
    std::vector<Candidate> kept;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            const int column = ColumnIndex(x, y);
            kept.clear();
            for (const auto &[offsetX, offsetY] : offsets) {
                const float sampleX = originX + (static_cast<float>(x) + 0.5f) * size + offsetX;
                const float sampleY = originY + (static_cast<float>(y) + 0.5f) * size + offsetY;
                const auto spans =
                    m_map.ClearSpans(sampleX, sampleY, mins.z, maxs.z, Hull::Ducking, TraceMask::Navigation);
                for (const auto &[low, high] : spans) {
                    // The bottom of the world is not ground.
                    if (low <= mins.z + LandTolerance) {
                        continue;
                    }

                    // Of samples of one floor, the one nearest the centre is
                    // kept unless only a later one has room to stand.
                    const Candidate candidate { Vec3(sampleX, sampleY, low), high };
                    const auto same = std::find_if(kept.begin(), kept.end(), [&candidate](const Candidate &other) {
                        return candidate.rest.z <= other.high && other.rest.z <= candidate.high;
                    });
                    if (same == kept.end()) {
                        kept.push_back(candidate);
                    } else if (same->high - same->rest.z < DuckLift * 2.0f && high - low >= DuckLift * 2.0f) {
                        *same = candidate;
                    }
                }
            }

            for (const Candidate &candidate : kept) {
                AddSample(column, candidate.rest, candidate.high - candidate.rest.z, hurts);
            }
        }
    }
}

void Generator::AddSample(int column, const Vec3 &rest, float span,
    const std::vector<std::pair<Vec3, Vec3>> &hurts) {
    const TraceResult ground = m_map.Trace(rest + Vec3(0.0f, 0.0f, 1.0f), rest - Vec3(0.0f, 0.0f, LandTolerance),
        Hull::Ducking, TraceMask::Navigation);
    if (ground.startSolid || ground.normal.z < MinGroundNormal) {
        return;
    }

    Cell cell;
    cell.column = column;
    cell.feet = Vec3(rest.x, rest.y, rest.z + RestHeight - DuckingHalfHeight);
    cell.clear = span - RestHeight;
    cell.walk.fill(-1);
    if (cell.clear < DuckLift * 2.0f) {
        cell.flags |= NavCrouchOnly;
    }

    const int contents = m_map.PointContents(cell.feet + Vec3(0.0f, 0.0f, 1.0f));
    if (contents == ContentsWater) {
        cell.flags |= NavWater;
    } else if (contents <= ContentsWater - 1 && contents >= ContentsLava) {
        cell.flags |= NavHazard;
    }

    for (const auto &[hurtLow, hurtHigh] : hurts) {
        if (cell.feet.x >= hurtLow.x && cell.feet.x <= hurtHigh.x && cell.feet.y >= hurtLow.y
            && cell.feet.y <= hurtHigh.y && cell.feet.z + PlayerHeight >= hurtLow.z && cell.feet.z <= hurtHigh.z) {
            cell.flags |= NavHazard;
        }
    }

    columnCells[static_cast<std::size_t>(column)].push_back(static_cast<int>(cells.size()));
    cells.push_back(cell);
}

// Whether a player walks from one sample to the next, stepping up as the
// engine does: lifted by a step where there is room, across, and down.
bool Generator::Walks(const Cell &from, const Cell &to, NavMove &move) const {
    const bool standing = Standable(from) && Standable(to);
    const Hull hull = standing ? Hull::Standing : Hull::Ducking;
    const float half = standing ? StandingHalfHeight : DuckingHalfHeight;
    const Vec3 start = from.feet + Vec3(0.0f, 0.0f, half);
    const TraceResult lift =
        m_map.Trace(start, start + Vec3(0.0f, 0.0f, m_params.movement.stepSize), hull, TraceMask::Navigation);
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
        const TraceResult move1 = m_map.Trace(raised, across, hull, TraceMask::Navigation);
        if (!move1.startSolid && move1.fraction >= 1.0f) {
            crossed = true;
            break;
        }
    }

    if (!crossed) {
        return false;
    }

    const Vec3 below(to.feet.x, to.feet.y, to.feet.z + half - m_params.movement.stepSize);
    const TraceResult settle = m_map.Trace(across, below, hull, TraceMask::Navigation);
    if (settle.startSolid || settle.fraction >= 1.0f || settle.normal.z < MinGroundNormal) {
        return false;
    }

    move = standing ? NavMove::Walk : NavMove::Crouch;
    return std::fabs(settle.end.z - half - to.feet.z) <= LandTolerance;
}

// Where a player walking off from over a neighbouring column lands: the
// sample it lands on, or -1, and how far it falls.
int Generator::Drops(const Cell &from, int column, float &fall) const {
    if (column < 0 || !Standable(from)) {
        return -1;
    }

    const Vec3 start = from.feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const Vec3 target = ColumnCenter(column);
    const Vec3 across(target.x, target.y, start.z);
    const TraceResult move = m_map.Trace(start, across, Hull::Standing, TraceMask::Navigation);
    if (move.startSolid || move.fraction < 1.0f) {
        return -1;
    }

    const Vec3 bottom = across - Vec3(0.0f, 0.0f, m_params.maxDrop);
    const TraceResult land = m_map.Trace(across, bottom, Hull::Standing, TraceMask::Navigation);
    if (land.startSolid || land.fraction >= 1.0f || land.normal.z < MinGroundNormal) {
        return -1;
    }

    const float feetZ = land.end.z - StandingHalfHeight;
    fall = from.feet.z - feetZ;
    return SampleNear(column, feetZ, LandTolerance);
}

// Whether a jump from one sample lands on a higher neighbour: up, across
// and down, ducking at the top for a crouch jump.
bool Generator::Hops(const Cell &from, const Cell &to, bool duckAtTop) const {
    if (!Standable(from)) {
        return false;
    }

    const float rise = to.feet.z - from.feet.z;
    const float lift = rise + JumpClearance - (duckAtTop ? DuckLift : 0.0f);
    const Vec3 start = from.feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const Vec3 top = start + Vec3(0.0f, 0.0f, std::max(lift, 0.0f));
    const TraceResult up = m_map.Trace(start, top, Hull::Standing, TraceMask::Navigation);
    if (up.startSolid || up.fraction < 1.0f) {
        return false;
    }

    const Hull hull = duckAtTop ? Hull::Ducking : Hull::Standing;
    const float half = duckAtTop ? DuckingHalfHeight : StandingHalfHeight;
    const Vec3 across(to.feet.x, to.feet.y, top.z);
    const TraceResult move = m_map.Trace(top, across, hull, TraceMask::Navigation);
    if (move.startSolid || move.fraction < 1.0f) {
        return false;
    }

    const Vec3 below(to.feet.x, to.feet.y, to.feet.z + half - LandTolerance);
    const TraceResult land = m_map.Trace(across, below, hull, TraceMask::Navigation);
    if (land.startSolid || land.fraction >= 1.0f || land.normal.z < MinGroundNormal) {
        return false;
    }

    return std::fabs(land.end.z - half - to.feet.z) <= LandTolerance;
}

void Generator::LinkNeighbours() {
    const float step = m_params.movement.stepSize;
    for (std::size_t index = 0; index < cells.size(); index++) {
        Cell &cell = cells[index];
        const int x = cell.column % width;
        const int y = cell.column / width;
        for (int direction = 0; direction < DirectionCount; direction++) {
            const int column = ColumnIndex(x + DirX[static_cast<std::size_t>(direction)],
                y + DirY[static_cast<std::size_t>(direction)]);
            if (column < 0) {
                continue;
            }

            bool walked = false;
            for (int target : columnCells[static_cast<std::size_t>(column)]) {
                const Cell &other = cells[static_cast<std::size_t>(target)];
                const float rise = other.feet.z - cell.feet.z;
                NavMove move = NavMove::Walk;
                if (std::fabs(rise) <= step + LandTolerance && Walks(cell, other, move)) {
                    cell.walk[static_cast<std::size_t>(direction)] = target;
                    Add(static_cast<int>(index), target, move, std::max(rise, 0.0f), std::max(-rise, 0.0f), 0.0f);
                    walked = true;
                    continue;
                }

                // Both where both fit: a player whose standing jump falls
                // short may still make it ducking.
                if (rise > step && rise <= m_params.maxRise) {
                    if (Hops(cell, other, false)) {
                        Add(static_cast<int>(index), target, NavMove::Jump, rise, 0.0f, 0.0f);
                    }

                    if (rise > DuckLift && Hops(cell, other, true)) {
                        Add(static_cast<int>(index), target, NavMove::CrouchJump, rise, 0.0f, 0.0f);
                    }
                }
            }

            if (walked) {
                continue;
            }

            float fall = 0.0f;
            const int landing = Drops(cell, column, fall);
            if (landing >= 0 && fall > step + LandTolerance) {
                Add(static_cast<int>(index), landing, NavMove::Drop, 0.0f, fall, 0.0f);
            }
        }
    }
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
                const float air = reference.AirSeconds(fall);
                Add(static_cast<int>(index), target, NavMove::Gap, std::max(-fall, 0.0f), std::max(fall, 0.0f),
                    air > 0.0f ? high * air : along);
                break;
            }
        }
    }
}

void Generator::LinkLadders() {
    for (const BspEntity &entity : m_map.Entities()) {
        Vec3 mins;
        Vec3 maxs;
        if (entity.ClassName() != "func_ladder" || !m_map.ModelBounds(entity.BrushModel(), mins, maxs)) {
            continue;
        }

        mins = mins + entity.Origin();
        maxs = maxs + entity.Origin();
        const Vec3 middle((mins.x + maxs.x) * 0.5f, (mins.y + maxs.y) * 0.5f, 0.0f);

        // Samples by the ladder, from below its bottom to above its top, that
        // see it.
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

                    const Vec3 eye = cell.feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
                    // A climber's origin rises above the ladder's top by
                    // half a player before stepping off.
                    const float rungZ = std::clamp(eye.z, mins.z, maxs.z + StandingHalfHeight);
                    const Vec3 rung(middle.x, middle.y, rungZ);
                    const TraceResult sight = m_map.Trace(eye, rung, Hull::Point, TraceMask::Navigation);
                    if (!sight.startSolid && Length(sight.end - rung) <= LadderSightSlack) {
                        nearby.push_back(index);
                    }
                }
            }
        }

        // Grouped into floors by height, each reached at its sample nearest
        // the ladder; neighbouring floors are linked both ways.
        std::sort(nearby.begin(), nearby.end(), [this](int left, int right) {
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
            Add(top, bottom, NavMove::Ladder, 0.0f, rise, 0.0f);
        }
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

// Pulls a walk from one point to another through portals tight (the simple
// stupid funnel algorithm), adding the corners and the end to points.
void Funnel(const Vec3 &from, const Vec3 &to, std::vector<Portal> &portals, std::vector<NavWaypoint> &points) {
    portals.insert(portals.begin(), Portal { from, from });
    portals.push_back(Portal { to, to });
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
                points.push_back({ apex, NavMove::Walk });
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
                points.push_back({ apex, NavMove::Walk });
                left = apex;
                right = apex;
                leftIndex = apexIndex;
                rightIndex = apexIndex;
                index = apexIndex;
                continue;
            }
        }
    }

    if (points.empty() || !SamePlace(points.back().point, to) || points.back().point.z != to.z) {
        points.push_back({ to, NavMove::Walk });
    }

    portals.clear();
}

} // namespace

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
        const float air = ability.AirSeconds(link.fall - link.rise);
        return air > 0.0f && link.fall <= ability.maxFall && link.span <= ability.runSpeed * air
            && (link.rise <= ability.JumpRise() + DuckLift);
    }
    case NavMove::Ladder:
        return ability.ladders;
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
        // A crouch jump asks more of a player than a jump where both do.
        const float air = ability.AirSeconds(link.fall - link.rise);
        return JumpPrepareSeconds + (link.move == NavMove::CrouchJump ? CrouchJumpExtraSeconds : 0.0f)
            + (air > 0.0f ? air : across / walkSpeed);
    }
    case NavMove::Ladder:
        return LadderMountSeconds + (link.rise + link.fall) / LadderSpeed;
    default:
        return Unreachable;
    }
}

void NavGraph::Build(const Bsp &map, const NavBuildParams &params) {
    m_areas.clear();
    m_columns.clear();
    m_samples.clear();
    m_cellSize = params.cellSize;
    Generator generator(map, params);
    generator.SampleGround();
    generator.LinkNeighbours();
    generator.LinkGaps();
    generator.LinkLadders();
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
            return cell.area < 0 && cell.flags == first.flags && std::fabs(cell.feet.z - predicted) <= PlaneTolerance;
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
        const int areaIndex = static_cast<int>(m_areas.size());
        for (const std::vector<int> &row : rows) {
            for (int index : row) {
                cells[static_cast<std::size_t>(index)].area = areaIndex;
            }
        }

        m_areas.push_back(area);
    }

    // Area links: of the sample links between two areas by one move, the
    // middle one for walks, else the one asking least.
    std::vector<CellLink> crossing;
    for (const CellLink &link : generator.links) {
        if (cells[static_cast<std::size_t>(link.from)].area != cells[static_cast<std::size_t>(link.to)].area) {
            crossing.push_back(link);
        }
    }

    const auto key = [&cells](const CellLink &link) {
        return std::make_tuple(cells[static_cast<std::size_t>(link.from)].area,
            cells[static_cast<std::size_t>(link.to)].area, static_cast<int>(link.move));
    };
    std::stable_sort(crossing.begin(), crossing.end(),
        [&key](const CellLink &left, const CellLink &right) { return key(left) < key(right); });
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

        const CellLink &link = crossing[chosen];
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
        m_areas[static_cast<std::size_t>(cells[static_cast<std::size_t>(link.from)].area)].links.push_back(area);
        begin = end;
    }

    // Ground no player reaches from a spawn (roofs, tops of walls, sealed
    // spaces) is dropped.
    std::vector<std::uint8_t> reached(m_areas.size(), 0);
    std::vector<int> frontier;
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
        const int area = sample >= 0 ? cells[static_cast<std::size_t>(sample)].area : -1;
        if (area >= 0 && reached[static_cast<std::size_t>(area)] == 0) {
            reached[static_cast<std::size_t>(area)] = 1;
            frontier.push_back(area);
        }
    }

    while (!frontier.empty()) {
        const int area = frontier.back();
        frontier.pop_back();
        for (const NavLink &link : m_areas[static_cast<std::size_t>(area)].links) {
            if (reached[static_cast<std::size_t>(link.target)] == 0) {
                reached[static_cast<std::size_t>(link.target)] = 1;
                frontier.push_back(link.target);
            }
        }
    }

    std::vector<int> renumbered(m_areas.size(), -1);
    std::vector<NavNode> kept;
    for (std::size_t area = 0; area < m_areas.size(); area++) {
        if (reached[area] != 0) {
            renumbered[area] = static_cast<int>(kept.size());
            kept.push_back(std::move(m_areas[area]));
        }
    }

    for (NavNode &area : kept) {
        for (NavLink &link : area.links) {
            link.target = renumbered[static_cast<std::size_t>(link.target)];
        }
    }

    m_areas.swap(kept);
    for (Cell &cell : cells) {
        cell.area = cell.area >= 0 ? renumbered[static_cast<std::size_t>(cell.area)] : -1;
    }

    // The lookup grid: every column's samples on kept ground, highest first.
    m_columns.assign(generator.columnCells.size(), Column());
    for (std::size_t column = 0; column < generator.columnCells.size(); column++) {
        std::vector<int> indices = generator.columnCells[column];
        std::sort(indices.begin(), indices.end(), [&cells](int left, int right) {
            return cells[static_cast<std::size_t>(left)].feet.z > cells[static_cast<std::size_t>(right)].feet.z;
        });
        m_columns[column].first = static_cast<std::uint32_t>(m_samples.size());
        for (int index : indices) {
            const Cell &cell = cells[static_cast<std::size_t>(index)];
            if (cell.area >= 0) {
                m_samples.push_back({ cell.feet.z, cell.area });
                m_columns[column].count++;
            }
        }
    }
}

int NavGraph::ColumnAt(float x, float y) const {
    if (m_cellSize <= 0.0f) {
        return -1;
    }

    const int column = static_cast<int>(std::floor((x - m_originX) / m_cellSize));
    const int row = static_cast<int>(std::floor((y - m_originY) / m_cellSize));
    return column < 0 || row < 0 || column >= m_width || row >= m_height ? -1 : row * m_width + column;
}

int NavGraph::AreaAt(const Vec3 &feet) const {
    const int column = ColumnAt(feet.x, feet.y);
    if (column < 0) {
        return -1;
    }

    const Column &entry = m_columns[static_cast<std::size_t>(column)];
    for (std::uint32_t index = 0; index < entry.count; index++) {
        const Sample &sample = m_samples[entry.first + index];
        if (sample.feetZ <= feet.z + MovementParams().stepSize && sample.feetZ > feet.z - PlayerHeight) {
            return sample.area;
        }
    }

    return -1;
}

int NavGraph::NearestArea(const Vec3 &feet, float maxDistance) const {
    const int under = AreaAt(feet);
    if (under >= 0) {
        return under;
    }

    const int reach = static_cast<int>(std::ceil(maxDistance / std::max(m_cellSize, 1.0f)));
    const int centerX = static_cast<int>(std::floor((feet.x - m_originX) / m_cellSize));
    const int centerY = static_cast<int>(std::floor((feet.y - m_originY) / m_cellSize));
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
                if (distance < bestDistance) {
                    best = sample.area;
                    bestDistance = distance;
                }
            }
        }
    }

    return best;
}

bool NavGraph::FindPath(const Vec3 &start, const Vec3 &goal, const NavAbility &ability, std::vector<NavStep> &path,
    const std::vector<std::pair<Vec3, Vec3>> &avoid) const {
    // Areas a path starts or ends in are looked for this far around.
    constexpr float EndReach = 64.0f;
    // A link's ends match a pair to avoid this near.
    constexpr float AvoidReach = 8.0f;
    const auto avoided = [&](const NavLink &link) {
        if (link.move == NavMove::Walk || link.move == NavMove::Crouch) {
            return false;
        }

        for (const auto &[from, to] : avoid) {
            if (Length(link.from - from) < AvoidReach && Length(link.to - to) < AvoidReach) {
                return true;
            }
        }

        return false;
    };
    // Heuristic speed: no move covers ground faster than a run at this.
    constexpr float FastestSpeed = 1000.0f;
    path.clear();
    const int startArea = NearestArea(start, EndReach);
    const int goalArea = NearestArea(goal, EndReach);
    if (startArea < 0 || goalArea < 0) {
        return false;
    }

    const std::size_t count = m_areas.size();
    std::vector<float> cost(count, Unreachable);
    std::vector<Vec3> entry(count);
    std::vector<int> parent(count, -1);
    std::vector<int> parentLink(count, -1);
    std::vector<std::uint8_t> closed(count, 0);
    using Open = std::pair<float, int>;
    std::priority_queue<Open, std::vector<Open>, std::greater<Open>> open;
    const float walkSpeed = std::max(ability.walkSpeed, 1.0f);
    cost[static_cast<std::size_t>(startArea)] = 0.0f;
    entry[static_cast<std::size_t>(startArea)] = start;
    open.emplace(Length(goal - start) / FastestSpeed, startArea);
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
        for (std::size_t index = 0; index < node.links.size(); index++) {
            const NavLink &link = node.links[index];
            if (!Allows(link, ability) || avoided(link)) {
                continue;
            }

            const float reached = cost[static_cast<std::size_t>(area)]
                + Length(link.from - entry[static_cast<std::size_t>(area)]) / speed + LinkSeconds(link, ability);
            const std::size_t target = static_cast<std::size_t>(link.target);
            if (closed[target] == 0 && reached < cost[target]) {
                cost[target] = reached;
                entry[target] = link.to;
                parent[target] = area;
                parentLink[target] = static_cast<int>(index);
                open.emplace(reached + Length(goal - link.to) / FastestSpeed, link.target);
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
        path.push_back({ area, link.move, link.from, link.to, link.edgeA, link.edgeB });
    }

    std::reverse(path.begin(), path.end());
    return true;
}

void NavGraph::Smooth(const Vec3 &start, const Vec3 &goal, const std::vector<NavStep> &path,
    std::vector<NavWaypoint> &points) {
    points.clear();
    points.push_back({ start, NavMove::Walk });
    std::vector<Portal> portals;
    Vec3 from = start;
    for (const NavStep &step : path) {
        if (step.move != NavMove::Walk && step.move != NavMove::Crouch) {
            Funnel(from, step.from, portals, points);
            points.push_back({ step.to, step.move });
            from = step.to;
            continue;
        }

        // Sides as seen crossing from the link's start to its end.
        const Vec3 across = step.to - step.from;
        const Vec3 middle = (step.edgeA + step.edgeB) * 0.5f;
        const bool aLeft = Turn(Vec3(), across, step.edgeA - middle) > 0.0f;
        portals.push_back(aLeft ? Portal { step.edgeA, step.edgeB } : Portal { step.edgeB, step.edgeA });
    }

    Funnel(from, goal, portals, points);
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
            if (!Allows(link, ability)) {
                continue;
            }

            const NavNode &target = m_areas[static_cast<std::size_t>(link.target)];
            const float time = Length(link.from - node.center) / walkSpeed + LinkSeconds(link, ability)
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
