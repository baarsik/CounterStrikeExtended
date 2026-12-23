#include "map/ways.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include "little_endian.h"
#include "map/bsp.h"

namespace cse::botbrain {

namespace {

constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;
constexpr float StepHeight = 18.0f;
constexpr float MinGroundNormal = 0.7f;
// Players rest this far above the ground.
constexpr float RestHeight = 0.03125f;
constexpr float DegreesPerRadian = 57.2957795f;
constexpr float RightAngle = 90.0f;

// The run-up begins once a player that is no faster than RunInSpeed has its feet
// within the plan's reach of the start, behind it or beside it, or for one that
// comes running, within WayStartReach of the line through takeoff and landing. A
// way that works from everywhere in the wide reach lets several players begin at
// once, who would keep each other from the start itself.
constexpr float WideReach = 24.0f;
// A player goes to the start at this many units a second for each unit still to
// go, the share of its speed that friction takes in a second, so it can stop
// there. It pushes with all its strength while it is slower than the least
// speed: near a ledge, friction holds one that asks for little.
constexpr float StartSlowdown = 4.0f;
constexpr float LeastStartSpeed = 60.0f;
// One that comes at least this fast and this near the way's direction runs
// through.
constexpr float RunInSpeed = 100.0f;
constexpr float RunInDegrees = 20.0f;
// Before the takeoff it heads for the line this far ahead of itself, unless it
// is this near that point, and it jumps this far before the takeoff at most.
constexpr float LineLead = 32.0f;
constexpr float TakeoffLead = 2.0f;
// A way ends on the ground this near its landing, or this far below it.
constexpr float LandingDistance = 48.0f;
constexpr float LandingHeight = 20.0f;
constexpr float FallDistance = 72.0f;
// Ends nearer each other than this give no direction to run in.
constexpr float LeastLength = 1.0f;

// The check begins this far around the start, which is about where a route takes
// over from a walking bot, and comes running from this far before it, or nearer
// where there is less ground.
constexpr float CheckDistance = 40.0f;
constexpr float LeastRunIn = 16.0f;
constexpr float RunInStep = 8.0f;
constexpr int CheckDirections = 8;
// Servers seldom run at the simulated player's 10 ms a frame. With longer ones a
// bot jumps up to a frame's way later, which a way has to bear as well.
constexpr std::array<float, 3> LongFrames = { 0.012f, 0.016f, 0.02f };

// Players on run-ups that start this near each other meet. A turn that is not
// asked for again ends after some of a bot's updates.
constexpr float TurnDistance = 64.0f;
constexpr float TurnSeconds = 0.25f;

// Run-ups tried for a way: the shorter for takeoffs on something small.
constexpr std::array<float, 2> RunUps = { WayRunUp, WayRunUp * 0.5f };
// The slowest top speed tried, that of a scoped sniper, and the steps to it.
constexpr float LeastWaySpeed = 150.0f;
constexpr float WaySpeedStep = 10.0f;

constexpr char WayMagic[8] = { 'B', 'B', 'W', 'A', 'Y', 'S', '\0', '\0' };
constexpr std::uint32_t WayFileVersion = 1;
constexpr std::size_t WayHeaderBytes = 64;
// Header field offsets.
constexpr std::size_t VersionOffset = 8;
constexpr std::size_t MapCrcOffset = 12;
constexpr std::size_t CountOffset = 16;
constexpr std::size_t RecordingsOffset = 20;
// Offsets within a way.
constexpr std::size_t LandingOffset = 12;
constexpr std::size_t RunUpOffset = 24;
constexpr std::size_t MinSpeedOffset = 28;
constexpr std::size_t StyleOffset = 32;
constexpr std::size_t PeopleOffset = 36;
constexpr std::size_t WayBytes = 40;
// Maps reach no further from the middle of the world.
constexpr float MapReach = 32768.0f;

float YawOf(const Vec3 &direction) {
    return std::atan2(direction.y, direction.x) * DegreesPerRadian;
}

// The horizontal unit vector from one place to another, zero without one.
Vec3 DirectionOf(const Vec3 &from, const Vec3 &to) {
    const Vec3 across(to.x - from.x, to.y - from.y, 0.0f);
    const float length = Length2D(across);
    return length > 0.0f ? across * (1.0f / length) : Vec3();
}

Vec3 Turned(const Vec3 &direction, float degrees) {
    const float angle = degrees / DegreesPerRadian;
    const float cosine = std::cos(angle);
    const float sine = std::sin(angle);
    return Vec3(direction.x * cosine - direction.y * sine, direction.x * sine + direction.y * cosine, 0.0f);
}

float HalfHeight(Hull hull) {
    return hull == Hull::Ducking ? DuckingHalfHeight : StandingHalfHeight;
}

// The ground nearest place, within a step above or below it, on which a hull
// fits.
bool FindGround(const Bsp &map, const Vec3 &place, Hull hull, Vec3 &feet) {
    const float middle = place.z + HalfHeight(hull);
    const float lowest = middle - StepHeight;
    bool found = false;
    for (const auto &[low, high] :
        map.ClearSpans(place.x, place.y, lowest, middle + StepHeight, hull, TraceMask::Navigation)) {
        // Clear down to the lowest: no ground.
        if (low <= lowest) {
            continue;
        }

        const Vec3 ground(place.x, place.y, low + RestHeight - HalfHeight(hull));
        if (!found || std::fabs(ground.z - place.z) < std::fabs(feet.z - place.z)) {
            feet = ground;
            found = true;
        }
    }

    if (!found) {
        return false;
    }

    const Vec3 origin = feet + Vec3(0.0f, 0.0f, HalfHeight(hull));
    const TraceResult below = map.Trace(origin, origin - Vec3(0.0f, 0.0f, 1.0f), hull, TraceMask::Navigation);
    return !below.startSolid && below.normal.z >= MinGroundNormal;
}

// The ground near place for a standing player, or else for a ducking one.
bool FindFooting(const Bsp &map, const Vec3 &place, Vec3 &feet, bool &ducked) {
    ducked = false;
    if (FindGround(map, place, Hull::Standing, feet)) {
        return true;
    }

    ducked = true;
    return FindGround(map, place, Hull::Ducking, feet);
}

// Whether a player gets straight from one place to another over steps.
bool Passes(const Bsp &map, const Vec3 &from, const Vec3 &to) {
    const Vec3 raised(0.0f, 0.0f, DuckingHalfHeight + StepHeight);
    const TraceResult way = map.Trace(from + raised, to + raised, Hull::Ducking, TraceMask::Navigation);
    return !way.startSolid && way.fraction >= 1.0f;
}

// Whether a player that begins in this state lands unhurt, and after how long;
// runs says that it is on its run-up already. Every frame it takes is one less of
// frameBudget, and with none left it does not land.
bool Lands(const PlayerMover &mover, const WayPlan &plan, PlayerMoveState state, bool runs, float &seconds,
    int &frameBudget) {
    const MovementParams &params = mover.Params();
    const int frames = static_cast<int>(std::lround(WaySeconds / params.frameSeconds));
    WayProgress progress;
    progress.begun = true;
    progress.running = runs;
    for (int frame = 0; frame <= frames && frameBudget > 0; frame++) {
        frameBudget--;
        const Vec3 feet(state.origin.x, state.origin.y, PlayerMover::FeetZ(state));
        WaySteps steps;
        const WayOutcome outcome =
            SteerWay(plan, feet, state.velocity, state.onGround, params.maxSpeed, progress, steps);
        if (outcome != WayOutcome::UnderWay) {
            seconds = static_cast<float>(frame) * params.frameSeconds;
            return outcome == WayOutcome::Landed;
        }

        MoveInput input;
        input.yaw = steps.yaw;
        input.forward = steps.speed;
        input.jump = steps.jump;
        input.duck = steps.duck;
        mover.Step(state, input);
        if (state.landingSpeed > WaySafeFallSpeed) {
            return false;
        }
    }

    return false;
}

// Whether a player lands from this far around the start, standing and coming
// toward it at speed. Where there is no ground, or none leads to the start, it
// does not come from.
bool LandsFrom(const Bsp &map, const PlayerMover &mover, const WayPlan &plan, float distance, float speed,
    int &frameBudget) {
    for (int index = 0; index < CheckDirections; index++) {
        constexpr float FullTurn = 360.0f;
        const Vec3 aside =
            Turned(Vec3(1.0f, 0.0f, 0.0f), FullTurn * static_cast<float>(index) / static_cast<float>(CheckDirections));
        Vec3 feet;
        bool ducked = false;
        if (!FindFooting(map, plan.start + aside * distance, feet, ducked) || !Passes(map, feet, plan.start)) {
            continue;
        }

        for (const float toward : { 0.0f, speed }) {
            PlayerMoveState state = mover.Stand(feet, ducked);
            state.velocity = aside * -toward;
            float seconds = 0.0f;
            if (!Lands(mover, plan, state, false, seconds, frameBudget)) {
                return false;
            }
        }
    }

    return true;
}

// Whether a player that comes running toward the start, along the way or a
// little across it or beside it, lands without a stop.
bool RunsIn(const Bsp &map, const PlayerMover &mover, const WayPlan &plan, int &frameBudget) {
    const Vec3 direction = DirectionOf(plan.way.takeoff, plan.way.landing);
    Vec3 feet;
    bool ducked = false;
    float distance = CheckDistance;
    while (!FindFooting(map, plan.start - direction * distance, feet, ducked) || !Passes(map, feet, plan.start)) {
        distance -= RunInStep;
        if (distance < LeastRunIn) {
            return false;
        }
    }

    const Vec3 across = Turned(direction, RightAngle);
    for (const float aside : { 0.0f, WayStartReach, -WayStartReach }) {
        Vec3 beside;
        bool besideDucked = false;
        if (!FindFooting(map, feet + across * aside, beside, besideDucked) || !Passes(map, beside, feet)) {
            continue;
        }

        for (const float turn : { 0.0f, RunInDegrees, -RunInDegrees }) {
            PlayerMoveState state = mover.Stand(beside, besideDucked);
            state.velocity = Turned(direction, turn) * mover.Params().maxSpeed;
            float seconds = 0.0f;
            if (!Lands(mover, plan, state, true, seconds, frameBudget)) {
                return false;
            }
        }
    }

    return true;
}

// CrossesWay within a number of frames.
bool Crosses(const Bsp &map, const WayPlan &plan, const MovementParams &params, float &seconds, bool &runsIn,
    int &frameBudget) {
    const PlayerMover mover(map, params, TraceMask::Navigation);
    runsIn = false;
    if (!Lands(mover, plan, mover.Stand(plan.start, plan.crouched), false, seconds, frameBudget)
        || !LandsFrom(map, mover, plan, CheckDistance, params.maxSpeed, frameBudget)
        || !LandsFrom(map, mover, plan, plan.reach, RunInSpeed, frameBudget)) {
        return false;
    }

    runsIn = RunsIn(map, mover, plan, frameBudget);
    for (const float frameSeconds : LongFrames) {
        MovementParams longer = params;
        longer.frameSeconds = frameSeconds;
        const PlayerMover slower(map, longer, TraceMask::Navigation);
        float slowerSeconds = 0.0f;
        if (!Lands(slower, plan, slower.Stand(plan.start, plan.crouched), false, slowerSeconds, frameBudget)
            || !LandsFrom(map, slower, plan, plan.reach, RunInSpeed, frameBudget)) {
            return false;
        }

        runsIn = runsIn && RunsIn(map, slower, plan, frameBudget);
    }

    return frameBudget > 0;
}

// Crosses with the top speed ways are learned at and the way's slowest. runsIn of
// the plan stays only where both say so.
bool CrossesAtAnySpeed(const Bsp &map, WayPlan &plan, float &seconds, int &frameBudget) {
    MovementParams params;
    params.maxSpeed = WaySpeed;
    if (!Crosses(map, plan, params, seconds, plan.runsIn, frameBudget)) {
        return false;
    }

    if (plan.way.minSpeed >= WaySpeed) {
        return true;
    }

    params.maxSpeed = plan.way.minSpeed;
    float slowSeconds = 0.0f;
    bool slowRunsIn = false;
    const bool lands = Crosses(map, plan, params, slowSeconds, slowRunsIn, frameBudget);
    plan.runsIn = plan.runsIn && slowRunsIn;
    return lands;
}

bool IsPlace(const Vec3 &place) {
    // Not finite, a value fails these too.
    return std::fabs(place.x) <= MapReach && std::fabs(place.y) <= MapReach && std::fabs(place.z) <= MapReach;
}

Vec3 ReadPlace(const std::uint8_t *data) {
    return Vec3(ReadF32(data), ReadF32(data + sizeof(float)), ReadF32(data + 2 * sizeof(float)));
}

void PutPlace(std::vector<std::uint8_t> &bytes, std::size_t offset, const Vec3 &place) {
    PutF32(bytes, offset, place.x);
    PutF32(bytes, offset + sizeof(float), place.y);
    PutF32(bytes, offset + 2 * sizeof(float), place.z);
}

} // namespace

WayOutcome SteerWay(const WayPlan &plan, const Vec3 &feet, const Vec3 &velocity, bool onGround, float maxSpeed,
    WayProgress &progress, WaySteps &steps) {
    const Vec3 &takeoff = plan.way.takeoff;
    const Vec3 &landing = plan.way.landing;
    const Vec3 direction = DirectionOf(takeoff, landing);
    const Vec3 beyond(feet.x - takeoff.x, feet.y - takeoff.y, 0.0f);
    const float past = Dot(beyond, direction);
    const bool jumps = plan.way.style != WayStyle::WalkOff;
    steps = WaySteps();
    progress.leftGround = progress.leftGround || (progress.jumped && !onGround);
    if (feet.z < landing.z - FallDistance) {
        return WayOutcome::Failed;
    }

    const bool crossed = jumps ? progress.leftGround : progress.running && past >= 0.0f;
    if (crossed && onGround && Length2D(feet - landing) <= LandingDistance
        && std::fabs(feet.z - landing.z) <= LandingHeight) {
        return WayOutcome::Landed;
    }

    if (!progress.begun) {
        // People run through and jump. Only one that has the whole run-up
        // before it: from nearer it might be too slow.
        const float speed = Length2D(velocity);
        const float aside = Length2D(beyond - direction * past);
        progress.begun = true;
        progress.running = plan.runsIn && onGround && past <= WayStartReach - plan.way.runUp && aside <= WayStartReach
            && speed >= RunInSpeed && Dot(velocity, direction) >= speed * std::cos(RunInDegrees / DegreesPerRadian);
    }

    steps.duck = plan.crouched
        || (plan.way.style == WayStyle::JumpDuck && !onGround && velocity.z < 0.0f);
    // Nearer the takeoff than the start it has too little of the run-up.
    const float toStart = Length2D(plan.start - feet);
    const float reach = past <= WayStartReach - plan.way.runUp ? plan.reach : WayStartReach;
    if (!progress.running && (toStart > reach || Length2D(velocity) > RunInSpeed)) {
        steps.yaw = YawOf(plan.start - feet);
        steps.speed = Length2D(velocity) < LeastStartSpeed
            ? maxSpeed
            : std::min(std::max(StartSlowdown * toStart, LeastStartSpeed), maxSpeed);
        return WayOutcome::UnderWay;
    }

    progress.running = true;
    const Vec3 onLine = takeoff + direction * std::min(past + LineLead, 0.0f);
    const bool approaches = onGround && past < 0.0f && Length2D(onLine - feet) > TakeoffLead;
    steps.yaw = YawOf((approaches ? onLine : landing) - feet);
    steps.speed = maxSpeed;
    if (jumps && !progress.jumped && onGround && past >= -TakeoffLead) {
        steps.jump = true;
        progress.jumped = true;
    }

    return WayOutcome::UnderWay;
}

bool PlanWay(const Bsp &map, const NavWay &way, WayPlan &plan) {
    plan = WayPlan();
    plan.way = way;
    if (!(Length2D(way.landing - way.takeoff) > LeastLength)) {
        return false;
    }

    const Vec3 place = way.takeoff - DirectionOf(way.takeoff, way.landing) * way.runUp;
    return FindFooting(map, place, plan.start, plan.crouched) && Passes(map, plan.start, way.takeoff);
}

bool CrossesWay(const Bsp &map, const WayPlan &plan, const MovementParams &params, float &seconds, bool &runsIn) {
    int frameBudget = std::numeric_limits<int>::max();
    return Crosses(map, plan, params, seconds, runsIn, frameBudget);
}

bool CheckWay(const Bsp &map, const NavWay &way, WayPlan &plan, float &seconds, int &frameBudget) {
    if (!PlanWay(map, way, plan)) {
        return false;
    }

    // Most ways may be begun from the wide reach, and who lands from there lands
    // from the start as well.
    for (const float reach : { WideReach, WayStartReach }) {
        plan.reach = reach;
        if (CrossesAtAnySpeed(map, plan, seconds, frameBudget)) {
            return true;
        }
    }

    return false;
}

bool FindRunUp(const Bsp &map, NavWay &way) {
    for (const float runUp : RunUps) {
        way.runUp = runUp;
        way.minSpeed = WaySpeed;
        WayPlan plan;
        MovementParams params;
        params.maxSpeed = WaySpeed;
        float seconds = 0.0f;
        bool runsIn = false;
        if (!PlanWay(map, way, plan) || !CrossesWay(map, plan, params, seconds, runsIn)) {
            continue;
        }

        for (params.maxSpeed -= WaySpeedStep;
             params.maxSpeed >= LeastWaySpeed && CrossesWay(map, plan, params, seconds, runsIn);
             params.maxSpeed -= WaySpeedStep) {
            way.minSpeed = params.maxSpeed;
        }

        return true;
    }

    return false;
}

bool WayTurns::Take(int entity, int team, const Vec3 &start, float time) {
    m_turns.erase(std::remove_if(m_turns.begin(), m_turns.end(),
                      [entity, time](const Turn &turn) {
                          return turn.entity == entity || std::fabs(time - turn.askedAt) > TurnSeconds;
                      }),
        m_turns.end());
    if (std::any_of(m_turns.begin(), m_turns.end(), [team, &start](const Turn &turn) {
            return turn.team == team && Length(turn.start - start) < TurnDistance;
        })) {
        return false;
    }

    m_turns.push_back({ entity, team, start, time });
    return true;
}

void WayTurns::Release(int entity) {
    m_turns.erase(std::remove_if(m_turns.begin(), m_turns.end(),
                      [entity](const Turn &turn) { return turn.entity == entity; }),
        m_turns.end());
}

bool LoadWays(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::vector<NavWay> &ways,
    std::string &error) {
    ways.clear();
    if (data == nullptr || size < WayHeaderBytes || std::memcmp(data, WayMagic, sizeof(WayMagic)) != 0) {
        error = "not a file of ways";
        return false;
    }

    if (ReadU32(data + VersionOffset) != WayFileVersion) {
        error = "unsupported version of a file of ways";
        return false;
    }

    if (ReadU32(data + MapCrcOffset) != mapCrc) {
        error = "the ways were learned on a different build of the map";
        return false;
    }

    const std::size_t count = ReadU32(data + CountOffset);
    if (count == 0 || count > MaxNavWays || size != WayHeaderBytes + count * WayBytes) {
        error = "file of ways has the wrong size";
        return false;
    }

    std::vector<NavWay> read(count);
    const std::uint8_t *cursor = data + WayHeaderBytes;
    for (NavWay &way : read) {
        way.takeoff = ReadPlace(cursor);
        way.landing = ReadPlace(cursor + LandingOffset);
        way.runUp = ReadF32(cursor + RunUpOffset);
        way.minSpeed = ReadF32(cursor + MinSpeedOffset);
        const std::uint32_t style = ReadU32(cursor + StyleOffset);
        way.people = ReadU32(cursor + PeopleOffset);
        cursor += WayBytes;
        if (!IsPlace(way.takeoff) || !IsPlace(way.landing) || !(way.runUp > 0.0f && way.runUp <= WayRunUp)
            || !(way.minSpeed >= 1.0f && way.minSpeed <= WaySpeed)
            || style > static_cast<std::uint32_t>(WayStyle::JumpDuck)) {
            error = "file of ways holds invalid values";
            return false;
        }

        way.style = static_cast<WayStyle>(style);
    }

    ways = std::move(read);
    return true;
}

std::vector<std::uint8_t> SerializeWays(std::uint32_t mapCrc, std::uint32_t recordings,
    const std::vector<NavWay> &ways) {
    std::vector<std::uint8_t> bytes(WayHeaderBytes + ways.size() * WayBytes, 0);
    std::memcpy(bytes.data(), WayMagic, sizeof(WayMagic));
    PutU32(bytes, VersionOffset, WayFileVersion);
    PutU32(bytes, MapCrcOffset, mapCrc);
    PutU32(bytes, CountOffset, static_cast<std::uint32_t>(ways.size()));
    PutU32(bytes, RecordingsOffset, recordings);
    std::size_t offset = WayHeaderBytes;
    for (const NavWay &way : ways) {
        PutPlace(bytes, offset, way.takeoff);
        PutPlace(bytes, offset + LandingOffset, way.landing);
        PutF32(bytes, offset + RunUpOffset, way.runUp);
        PutF32(bytes, offset + MinSpeedOffset, way.minSpeed);
        PutU32(bytes, offset + StyleOffset, static_cast<std::uint32_t>(way.style));
        PutU32(bytes, offset + PeopleOffset, way.people);
        offset += WayBytes;
    }

    return bytes;
}

} // namespace cse::botbrain
