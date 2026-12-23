#include "map/movers.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <tuple>
#include <utility>

namespace cse::botbrain {

namespace {

// Spawn flags of a func_door: it begins at its far end, nothing collides with
// it, and it stays there until it is used again.
constexpr int DoorStartsOpen = 1;
constexpr int DoorPassable = 8;
constexpr int DoorNoReturn = 32;
// A func_button with this spawn flag is worked by touching it alone.
constexpr int ButtonTouchOnly = 256;
// A trigger with this spawn flag does nothing to players.
constexpr int TriggerNoClients = 2;
// What the game takes for a speed or a button's wait of 0.
constexpr float UsualDoorSpeed = 100.0f;
constexpr float UsualButtonWait = 1.0f;

constexpr float StandingHalfHeight = 36.0f;
constexpr float PlayerHeight = 2.0f * StandingHalfHeight;
constexpr float StepHeight = 18.0f;
constexpr float MinGroundNormal = 0.7f;
// Players rest this far above the ground.
constexpr float RestHeight = 0.03125f;
// A lift goes at least a player's height, as less is climbed or jumped.
constexpr float MinTravel = PlayerHeight;
constexpr float MaxTravel = 4096.0f;
// Places on a lift are this near its floor's height, and it may carry a player
// this far sideways.
constexpr float FloorTolerance = 2.0f;
// Places to stand on it are looked for this far apart, further on a side with
// more than this many.
constexpr float StandSpacing = 16.0f;
constexpr int MaxStandPlaces = 32;
// Heights this near each other are the same floor.
constexpr float SameHeight = 0.25f;
// A lift is as far as this from a stop it is at, and slower than this at rest.
constexpr float StopTolerance = 1.0f;
constexpr float RestSpeed = 1.0f;
// Getting on begins at least this far beyond the box, so a player that waits
// there is not under it.
constexpr float BoardingGap = 17.0f;
// A player uses what is within 64 units of its middle; it may stop this far from
// where it was sent.
constexpr float UseReach = 64.0f;
constexpr float UseSlack = 8.0f;
// The eye above the feet, and how near a button's middle its view has to get.
constexpr float EyeHeight = 53.0f;
constexpr float SightSlack = 8.0f;
// The game puts a teleported player's feet this high above the target's origin.
constexpr float TeleportLift = 1.0f;
// What a press and what getting on and off take, in seconds.
constexpr float PressTime = 0.5f;
constexpr float BoardTime = 1.0f;
constexpr std::size_t MaxPlayers = 32;
constexpr float PlayerWidth = 32.0f;
// What was told of players longer ago than this says nothing, nor does what a bot
// said that does so in every update.
constexpr float ToldSeconds = 0.5f;
constexpr float RiderSeconds = 0.3f;
// All of a player is over a lift this far from the sides of its box, and some of
// it up to that far beyond them.
constexpr float InsideMargin = 17.0f;
constexpr float TouchMargin = 16.0f;
// One slower than this stands.
constexpr float StandSpeed = 20.0f;
// Players on their way onto or off a lift keep this far apart.
constexpr float FollowDistance = 40.0f;
// One that has not moved for this long is held up.
constexpr float HeldSeconds = 0.3f;
// Of the doors that go up or down so many are looked at more closely.
constexpr std::size_t MaxDoors = 4 * MaxMovers;
constexpr float DegreesPerRadian = 57.2957795f;

// Whether some of a player at feet is over a mover's box, about at the height of its
// floor.
bool Touches(const NavMover &mover, float floorZ, const Vec3 &feet) {
    return mover.IsOver(feet, -TouchMargin) && feet.z >= floorZ - StepHeight && feet.z < floorZ + PlayerHeight;
}

bool IsFinite(const Vec3 &value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

// A key's number as the game reads it; 0 without the key, and where the value is
// no number or not finite.
float Number(const BspEntity &entity, const char *key) {
    const std::string *text = entity.Find(key);
    const float value = text != nullptr ? std::strtof(text->c_str(), nullptr) : 0.0f;
    return std::isfinite(value) ? value : 0.0f;
}

bool HasFlag(const BspEntity &entity, int flag) {
    const std::string *text = entity.Find("spawnflags");
    return text != nullptr && (std::strtol(text->c_str(), nullptr, 10) & flag) != 0;
}

bool HasText(const BspEntity &entity, const char *key) {
    const std::string *text = entity.Find(key);
    return text != nullptr && !text->empty();
}

// Which way a door goes, a unit vector.
Vec3 DoorDirection(const BspEntity &entity) {
    // Pitch, yaw and roll. The key angle holds the yaw alone, or up and down as
    // negative numbers.
    float angles[3] = {};
    for (const auto &[key, value] : entity.keys) {
        if (key == "angles") {
            const char *text = value.c_str();
            for (float &angle : angles) {
                char *end = nullptr;
                angle = std::strtof(text, &end);
                text = end;
            }
        } else if (key == "angle") {
            constexpr float Up = -1.0f;
            constexpr float QuarterTurn = 90.0f;
            const float angle = std::strtof(value.c_str(), nullptr);
            if (angle >= 0.0f) {
                angles[1] = angle;
            } else {
                angles[0] = angle <= Up && angle > 2.0f * Up ? -QuarterTurn : QuarterTurn;
                angles[1] = 0.0f;
                angles[2] = 0.0f;
            }
        }
    }

    if (angles[0] == 0.0f && angles[2] == 0.0f && (angles[1] == -1.0f || angles[1] == -2.0f)) {
        return Vec3(0.0f, 0.0f, angles[1] == -1.0f ? 1.0f : -1.0f);
    }

    const float pitch = angles[0] / DegreesPerRadian;
    const float yaw = angles[1] / DegreesPerRadian;
    return Vec3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch));
}

// The box of an entity's brush model in the world; false without a sound one.
bool BoxOf(const Bsp &map, const BspEntity &entity, Vec3 &mins, Vec3 &maxs) {
    if (entity.BrushModel() <= 0 || !map.ModelBounds(entity.BrushModel(), mins, maxs)) {
        return false;
    }

    mins = mins + entity.Origin();
    maxs = maxs + entity.Origin();
    return IsFinite(mins) && IsFinite(maxs) && mins.x < maxs.x && mins.y < maxs.y && mins.z < maxs.z;
}

// Reads where a door goes; false when it is no lift.
bool ReadMover(const Bsp &map, const BspEntity &entity, NavMover &mover) {
    if (entity.ClassName() != "func_door" || HasText(entity, "master") || HasFlag(entity, DoorPassable)
        || !BoxOf(map, entity, mover.mins, mover.maxs)) {
        return false;
    }

    // The engine makes boxes one larger on each side, and the game takes that
    // off again.
    const Vec3 size = mover.maxs - mover.mins;
    const Vec3 direction = DoorDirection(entity);
    const float travel = std::fabs(direction.x * size.x) + std::fabs(direction.y * size.y)
        + std::fabs(direction.z * size.z) - Number(entity, "lip");
    const float rise = direction.z * travel;
    const float sideways = Length2D(direction * travel);
    // Written so that a value that is not a number fails too.
    if (!(std::fabs(rise) >= MinTravel && std::fabs(rise) <= MaxTravel && sideways < FloorTolerance)) {
        return false;
    }

    const float speed = Number(entity, "speed");
    mover.model = entity.BrushModel();
    mover.mapOrigin = entity.Origin();
    mover.travelSeconds = std::fabs(rise) / (speed > 0.0f ? speed : UsualDoorSpeed);
    mover.stays = HasFlag(entity, DoorNoReturn);
    mover.stops[HasFlag(entity, DoorStartsOpen) ? 0 : 1].offset = rise;
    return std::isfinite(mover.travelSeconds);
}

// The feet height of the lowest place to stand on a mover at an offset at x, y;
// false for none.
bool StandsAt(const Bsp &map, const NavMover &mover, float offset, float x, float y, float &feetZ) {
    // The hull's middle above what it stands on, and room to hold it.
    constexpr float Above = 1.5f * PlayerHeight + 1.0f;
    const ExtraBrush there { mover.model, Vec3(0.0f, 0.0f, offset) };
    const float bottom = mover.mins.z + offset;
    const auto spans =
        map.ClearSpans(x, y, bottom, mover.maxs.z + offset + Above, Hull::Standing, TraceMask::Navigation, &there);
    for (const auto &span : spans) {
        const float low = span.first;
        if (low <= bottom) {
            continue;
        }

        const Vec3 start(x, y, low + RestHeight);
        const Vec3 end(x, y, low - FloorTolerance);
        const TraceResult without = map.Trace(start, end, Hull::Standing, TraceMask::Navigation);
        const TraceResult with = map.Trace(start, end, Hull::Standing, TraceMask::Navigation, &there);
        if (!without.startSolid && without.fraction >= 1.0f && !with.startSolid && with.normal.z >= MinGroundNormal) {
            feetZ = low + RestHeight - StandingHalfHeight;
            return true;
        }
    }

    return false;
}

// The most common of some heights, the lower of two as common.
float CommonHeight(std::vector<float> heights) {
    std::sort(heights.begin(), heights.end());
    float common = 0.0f;
    std::size_t most = 0;
    for (std::size_t first = 0; first < heights.size(); first++) {
        const auto last = std::upper_bound(heights.begin(), heights.end(), heights[first] + SameHeight);
        const std::size_t count = static_cast<std::size_t>(last - heights.begin()) - first;
        if (count > most) {
            most = count;
            common = heights[first];
        }
    }

    return common;
}

// Orders places by how far they are from one.
auto NearerTo(const Vec3 &place) {
    return [place](const Vec3 &left, const Vec3 &right) {
        return Length2D(left - place) < Length2D(right - place);
    };
}

// Whether a standing player gets straight from one place to another with the mover
// at a stop, a little above the ground there and the mover's floor.
bool IsWayOnto(const Bsp &map, const NavMover &mover, std::size_t stop, float height, const Vec3 &from,
    const Vec3 &to) {
    const ExtraBrush there { mover.model, Vec3(0.0f, 0.0f, mover.stops[stop].offset) };
    const TraceResult way = map.Trace(Vec3(from.x, from.y, height), Vec3(to.x, to.y, height), Hull::Standing,
        TraceMask::Navigation, &there);
    return !way.startSolid && way.fraction >= 1.0f;
}

// Whether a player that goes straight from one place to another at a stop has
// something to stand on all the way: whoever goes slowly over a gap falls into it.
bool IsCarried(const Bsp &map, const NavMover &mover, std::size_t stop, float height, const Vec3 &from,
    const Vec3 &to) {
    constexpr float Spacing = 8.0f;
    // One hull stands on the lift and on the ground before it at once.
    constexpr float Depth = 2.0f * StepHeight;
    const ExtraBrush there { mover.model, Vec3(0.0f, 0.0f, mover.stops[stop].offset) };
    const int steps = std::max(1, static_cast<int>(std::ceil(Length2D(to - from) / Spacing)));
    for (int step = 0; step <= steps; step++) {
        const Vec3 at = from + (to - from) * (static_cast<float>(step) / static_cast<float>(steps));
        const Vec3 above(at.x, at.y, height);
        const TraceResult down = map.Trace(above, above - Vec3(0.0f, 0.0f, Depth), Hull::Standing,
            TraceMask::Navigation, &there);
        if (down.fraction >= 1.0f) {
            return false;
        }
    }

    return true;
}

// Finds the floor of a mover at each stop and where a player stands on it all
// the way; false when there is no such place.
bool FindFloor(const Bsp &map, NavMover &mover) {
    struct Place {
        float x = 0.0f;
        float y = 0.0f;
        // Whether there is one at a stop, and the feet height.
        std::array<bool, 2> stands {};
        std::array<float, 2> feetZ {};
    };
    const auto count = [](float side) {
        return std::clamp(static_cast<int>(std::min(side / StandSpacing, static_cast<float>(MaxStandPlaces))), 1,
            MaxStandPlaces);
    };
    const float sizeX = mover.maxs.x - mover.mins.x;
    const float sizeY = mover.maxs.y - mover.mins.y;
    const int columns = count(sizeX);
    const int rows = count(sizeY);
    std::vector<Place> places;
    std::array<std::vector<float>, 2> heights;
    for (int row = 0; row < rows; row++) {
        for (int column = 0; column < columns; column++) {
            constexpr float Half = 0.5f;
            Place place;
            place.x = mover.mins.x + sizeX * (static_cast<float>(column) + Half) / static_cast<float>(columns);
            place.y = mover.mins.y + sizeY * (static_cast<float>(row) + Half) / static_cast<float>(rows);
            // Nobody rides nearer its sides, and over a cage's walls is its roof.
            if (!mover.IsOver(Vec3(place.x, place.y, 0.0f), RideInset)) {
                continue;
            }

            for (std::size_t stop = 0; stop < mover.stops.size(); stop++) {
                place.stands[stop] =
                    StandsAt(map, mover, mover.stops[stop].offset, place.x, place.y, place.feetZ[stop]);
                if (place.stands[stop]) {
                    heights[stop].push_back(place.feetZ[stop]);
                }
            }

            places.push_back(place);
        }
    }

    if (heights[0].empty() || heights[1].empty()) {
        return false;
    }

    for (std::size_t stop = 0; stop < mover.stops.size(); stop++) {
        mover.stops[stop].floorZ = CommonHeight(heights[stop]);
    }

    const auto rides = [&map, &mover](const Place &place) {
        for (std::size_t stop = 0; stop < mover.stops.size(); stop++) {
            if (!place.stands[stop] || std::fabs(place.feetZ[stop] - mover.stops[stop].floorZ) > FloorTolerance) {
                return false;
            }
        }

        const Vec3 start(place.x, place.y, place.feetZ[0] + StandingHalfHeight);
        const Vec3 end(place.x, place.y, place.feetZ[1] + StandingHalfHeight);
        const TraceResult way = map.Trace(start, end, Hull::Standing, TraceMask::Navigation);
        return !way.startSolid && way.fraction >= 1.0f;
    };
    for (const Place &place : places) {
        if (rides(place)) {
            mover.spots.emplace_back(place.x, place.y, 0.0f);
        }
    }

    if (mover.spots.empty()) {
        return false;
    }

    // The first of the places as near the middle.
    mover.ride = *std::min_element(mover.spots.begin(), mover.spots.end(), NearerTo((mover.mins + mover.maxs) * 0.5f));
    return true;
}

const BspEntity *EntityOf(const Bsp &map, int model) {
    for (const BspEntity &entity : map.Entities()) {
        if (entity.BrushModel() == model) {
            return &entity;
        }
    }

    return nullptr;
}

} // namespace

bool NavMover::Rests(const NavBrushState &state) {
    return std::fabs(state.velocity.z) < RestSpeed;
}

bool NavMover::IsAt(std::size_t stop, const NavBrushState &state) const {
    return Rests(state) && std::fabs(Offset(state) - stops[stop].offset) <= StopTolerance;
}

bool NavMover::IsOver(const Vec3 &feet, float inset) const {
    return feet.x >= mins.x + inset && feet.x <= maxs.x - inset && feet.y >= mins.y + inset
        && feet.y <= maxs.y - inset;
}

Vec3 NavMover::Inside(const Vec3 &feet) const {
    // Not std::clamp: a box may be too narrow for both insets.
    return Vec3(std::max(mins.x + RideInset, std::min(feet.x, maxs.x - RideInset)),
        std::max(mins.y + RideInset, std::min(feet.y, maxs.y - RideInset)), feet.z);
}

float RideSeconds(const NavMover &mover, std::size_t stop) {
    return PressTime + mover.stops[stop].button.delay + mover.travelSeconds + BoardTime;
}

float RideWait(const NavMover &mover, std::size_t stop, const NavBrushState *state) {
    if (state == nullptr || state->gone) {
        return std::numeric_limits<float>::infinity();
    }

    if (mover.IsAt(stop, *state)) {
        return 0.0f;
    }

    const float start = mover.stops[stop].offset;
    const float end = mover.stops[1 - stop].offset;
    const float offset = mover.Offset(*state);
    const float secondsPerUnit = mover.travelSeconds / std::fabs(end - start);
    const float back = std::fabs(offset - start) * secondsPerUnit;
    if (!NavMover::Rests(*state)) {
        const bool comes = (state->velocity.z > 0.0f) == (start > offset);
        if (comes) {
            return back;
        }

        const float leaves = std::fabs(end - offset) * secondsPerUnit;
        return leaves + PressTime + mover.stops[stop].button.delay + mover.travelSeconds;
    }

    return PressTime + mover.stops[stop].button.delay + back;
}

void MoverUse::Press(int model, float time, float delay) {
    if (StartsIn(model, time) != std::numeric_limits<float>::infinity()) {
        return;
    }

    auto call =
        std::find_if(m_calls.begin(), m_calls.end(), [model](const Call &value) { return value.model == model; });
    if (call == m_calls.end()) {
        call = m_calls.insert(m_calls.end(), Call());
        call->model = model;
    }

    call->pressedAt = time;
    call->startsAt = time + delay;
    for (Rider &rider : m_riders) {
        if (rider.model == model) {
            rider.calls = false;
            rider.passed = false;
        }
    }
}

float MoverUse::StartsIn(int model, float time) const {
    for (const Call &call : m_calls) {
        // One from the future is from before the clock went back.
        if (call.model == model && time >= call.pressedAt && time < call.startsAt + StartSlack) {
            return call.startsAt - time;
        }
    }

    return std::numeric_limits<float>::infinity();
}

void MoverUse::SetPlayers(const std::vector<NavMover> &movers, const bb_player_state *players, std::size_t count,
    float time) {
    m_players.clear();
    m_toldAt = time;
    for (std::size_t index = 0; index < count && m_players.size() < MaxPlayers; index++) {
        const bb_player_state &state = players[index];
        const bool plays = state.team == BB_TEAM_TERRORIST || state.team == BB_TEAM_CT;
        Vec3 feet = ToVec3(state.origin);
        if (!plays || (state.flags & BB_PLAYER_ALIVE) == 0 || !IsFinite(feet)) {
            continue;
        }

        feet.z -= (state.flags & BB_PLAYER_DUCKING) != 0 ? StandingHalfHeight * 0.5f : StandingHalfHeight;
        const bool near = std::any_of(movers.begin(), movers.end(),
            [&feet](const NavMover &mover) { return mover.IsOver(feet, -BoardingReach); });
        if (near) {
            m_players.push_back({ state.entity_index, state.team, feet, Length2D(ToVec3(state.velocity)) });
        }
    }
}

MoverUse::Rider *MoverUse::Find(int entity) {
    return const_cast<Rider *>(std::as_const(*this).Find(entity));
}

const MoverUse::Rider *MoverUse::Find(int entity) const {
    const auto rider = std::find_if(
        m_riders.begin(), m_riders.end(), [entity](const Rider &value) { return value.entity == entity; });
    return rider != m_riders.end() ? &*rider : nullptr;
}

void MoverUse::Come(int entity, int team, int model, std::size_t stop, const Vec3 &feet, float speed,
    float time) {
    // One from the future is from before the clock went back.
    m_riders.erase(std::remove_if(m_riders.begin(), m_riders.end(),
                       [time](const Rider &rider) { return !(std::fabs(time - rider.at) <= RiderSeconds); }),
        m_riders.end());
    Rider *rider = Find(entity);
    if (rider == nullptr) {
        // More than there can be players come from no game.
        if (m_riders.size() >= MaxPlayers) {
            return;
        }

        m_riders.emplace_back();
        rider = &m_riders.back();
    }

    if (rider->model != model || rider->stop != stop || rider->team != team) {
        *rider = Rider();
        rider->entity = entity;
        rider->team = team;
        rider->model = model;
        rider->stop = stop;
        rider->movedAt = time;
    }

    if (speed >= StandSpeed) {
        rider->movedAt = time;
    }

    rider->feet = feet;
    rider->at = time;
}

bool MoverUse::Calls(int entity, bool on, const Vec3 &button, float time) {
    Rider *self = Find(entity);
    if (self == nullptr) {
        return true;
    }

    self->on = on;
    const auto isWith = [self](const Rider &rider) {
        return rider.model == self->model && rider.stop == self->stop && rider.team == self->team;
    };
    // Who is off the mover comes before who is on it, then the nearest one, then the
    // lower number.
    const auto isBetter = [&button](const Rider &left, const Rider &right) {
        const float awayLeft = Length2D(left.feet - button);
        const float awayRight = Length2D(right.feet - button);
        return std::tie(left.on, awayLeft, left.entity) < std::tie(right.on, awayRight, right.entity);
    };
    for (int attempt = 0; attempt < 2; attempt++) {
        Rider *caller = nullptr;
        for (Rider &rider : m_riders) {
            if (!isWith(rider)) {
                continue;
            }

            if (rider.calls) {
                return rider.entity == entity;
            }

            if (!rider.passed && (caller == nullptr || isBetter(rider, *caller))) {
                caller = &rider;
            }
        }

        if (caller != nullptr) {
            caller->calls = true;
            caller->callsSince = time;
            return caller->entity == entity;
        }

        // All had their turn.
        for (Rider &rider : m_riders) {
            rider.passed = rider.passed && !isWith(rider);
        }
    }

    return false;
}

float MoverUse::CallsSince(int entity) const {
    const Rider *rider = Find(entity);
    return rider != nullptr ? rider->callsSince : std::numeric_limits<float>::infinity();
}

void MoverUse::HoldCall(int entity, float time) {
    Rider *rider = Find(entity);
    if (rider != nullptr) {
        rider->callsSince = time;
    }
}

bool MoverUse::PassCall(int entity) {
    Rider *self = Find(entity);
    const bool others = self != nullptr && std::any_of(m_riders.begin(), m_riders.end(), [self](const Rider &rider) {
        return rider.entity != self->entity && rider.model == self->model && rider.stop == self->stop
            && rider.team == self->team && !rider.on;
    });
    if (others) {
        self->calls = false;
        self->passed = true;
    }

    return others;
}

bool MoverUse::OthersBoard(int entity) const {
    const Rider *self = Find(entity);
    return self != nullptr && std::any_of(m_riders.begin(), m_riders.end(), [self](const Rider &rider) {
        return rider.entity != self->entity && rider.model == self->model && rider.stop == self->stop
            && rider.team == self->team && std::isfinite(rider.left);
    });
}

bool MoverUse::OthersCome(int entity) const {
    const Rider *self = Find(entity);
    return self != nullptr && std::any_of(m_riders.begin(), m_riders.end(), [self](const Rider &rider) {
        return rider.model == self->model && rider.stop != self->stop && rider.team == self->team;
    });
}

bool MoverUse::AnyOver(int entity, const NavMover &mover, float floorZ, bool sameStop) const {
    const Rider *self = Find(entity);
    return self != nullptr && std::any_of(m_riders.begin(), m_riders.end(), [&](const Rider &rider) {
        return rider.entity != entity && rider.model == self->model && (rider.stop == self->stop) == sameStop
            && rider.team == self->team && Touches(mover, floorZ, rider.feet);
    });
}

bool MoverUse::OthersLeave(int entity, const NavMover &mover, float floorZ) const {
    return AnyOver(entity, mover, floorZ, false);
}

bool MoverUse::OthersRide(int entity, const NavMover &mover, float floorZ) const {
    return AnyOver(entity, mover, floorZ, true);
}

bool MoverUse::IsTaken(const Rider &rider, std::size_t Rider::*place, bool anyStop, std::size_t number) const {
    return std::any_of(m_riders.begin(), m_riders.end(), [&](const Rider &other) {
        return other.entity != rider.entity && other.model == rider.model && other.team == rider.team
            && (anyStop || other.stop == rider.stop) && other.*place == number;
    });
}

std::size_t MoverUse::WaitAt(int entity, const NavMover &mover) {
    Rider *rider = Find(entity);
    if (rider == nullptr) {
        return None;
    }

    const std::vector<Vec3> &waits = mover.stops[rider->stop].waits;
    if (rider->wait < waits.size()) {
        return rider->wait;
    }

    // The way onto the mover counts more, so nobody waits further off than it has to.
    constexpr float BoardWeight = 2.0f;
    float least = std::numeric_limits<float>::infinity();
    for (std::size_t index = 0; index < waits.size(); index++) {
        const float way = Length2D(waits[index] - rider->feet) + BoardWeight * Length2D(waits[index] - mover.ride);
        if (way < least && index != rider->shunned && !IsTaken(*rider, &Rider::wait, false, index)) {
            rider->wait = index;
            least = way;
        }
    }

    return rider->wait;
}

void MoverUse::WaitElsewhere(int entity) {
    Rider *rider = Find(entity);
    if (rider != nullptr) {
        rider->shunned = rider->wait;
        rider->wait = None;
    }
}

bool MoverUse::HasCompany(int entity) const {
    const Rider *self = Find(entity);
    return self != nullptr && std::any_of(m_riders.begin(), m_riders.end(), [self](const Rider &rider) {
        return rider.entity != self->entity && rider.model == self->model && rider.stop == self->stop
            && rider.team == self->team;
    });
}

std::size_t MoverUse::StandOn(int entity, const NavMover &mover, float floorZ, bool hasTime, float time) {
    Rider *rider = Find(entity);
    if (rider == nullptr) {
        return None;
    }

    const std::vector<Vec3> &spots = mover.spots;
    const auto middle = static_cast<std::size_t>(std::find_if(spots.begin(), spots.end(), [&mover](const Vec3 &spot) {
        return Apart(spot, mover.ride) == 0.0f;
    }) - spots.begin());
    const bool alone = !HasCompany(entity);
    const bool makesRoom = rider->spot == middle && !alone && hasTime;
    if (rider->spot < spots.size() && !makesRoom) {
        return rider->spot;
    }

    const auto isFree = [&](std::size_t index) {
        if (index >= spots.size() || IsTaken(*rider, &Rider::spot, true, index)) {
            return false;
        }

        return !(std::fabs(time - m_toldAt) <= ToldSeconds)
            || std::none_of(m_players.begin(), m_players.end(), [&](const Player &player) {
                   const Rider *other = Find(player.entity);
                   const bool said = other != nullptr && other->model == mover.model;
                   return !said && player.entity != entity && player.team == rider->team
                       && Apart(player.feet, spots[index]) < PlayerWidth
                       && std::fabs(player.feet.z - floorZ) < PlayerHeight;
               });
    };
    rider->spot = alone && isFree(middle) ? middle : None;
    for (std::size_t index = 0; index < spots.size() && rider->spot == None; index++) {
        if (isFree(index)) {
            rider->spot = index;
        }
    }

    return rider->spot;
}

void MoverUse::GiveUpSpot(int entity) {
    Rider *rider = Find(entity);
    if (rider != nullptr) {
        rider->spot = None;
    }
}

bool MoverUse::Goes(int entity, float left, float time) {
    Rider *self = Find(entity);
    if (self == nullptr) {
        return true;
    }

    self->left = left;
    return std::none_of(m_riders.begin(), m_riders.end(), [self, left, time](const Rider &rider) {
        // Who is held up may be so by this one.
        const bool ahead = (rider.left < left || (rider.left == left && rider.entity < self->entity))
            && time - rider.movedAt < HeldSeconds;
        return rider.entity != self->entity && rider.model == self->model && rider.team == self->team && ahead
            && Apart(rider.feet, self->feet) < FollowDistance
            && std::fabs(rider.feet.z - self->feet.z) < PlayerHeight;
    });
}

bool MoverUse::IsClear(const NavMover &mover, float floorZ, std::size_t at, int entity, int team,
    float time) const {
    if (!(std::fabs(time - m_toldAt) <= ToldSeconds)) {
        return true;
    }

    return std::none_of(m_players.begin(), m_players.end(), [&](const Player &player) {
        if (player.entity == entity || player.team != team || !Touches(mover, floorZ, player.feet)) {
            return false;
        }

        const Rider *rider = Find(player.entity);
        const bool rides = rider != nullptr && rider->model == mover.model;
        const bool stays = rides ? rider->stop == at : player.speed < StandSpeed;
        return !stays || !mover.IsOver(player.feet, InsideMargin);
    });
}

bool MoverUse::HasRoom(int entity, int team, const Vec3 &feet, float time) const {
    if (!(std::fabs(time - m_toldAt) <= ToldSeconds)) {
        return true;
    }

    return std::none_of(m_players.begin(), m_players.end(), [this, entity, team, &feet](const Player &player) {
        const Rider *rider = Find(player.entity);
        const bool goes = rider != nullptr && std::isfinite(rider->left);
        return player.entity != entity && player.team == team && !goes && Apart(player.feet, feet) < PlayerWidth
            && std::fabs(player.feet.z - feet.z) < PlayerHeight;
    });
}

std::vector<NavMover> FindMovers(const Bsp &map) {
    std::vector<NavMover> movers;
    std::size_t doors = 0;
    for (const BspEntity &entity : map.Entities()) {
        if (movers.size() >= MaxMovers || doors >= MaxDoors) {
            break;
        }

        NavMover mover;
        if (!ReadMover(map, entity, mover)) {
            continue;
        }

        // Brushes are told apart by their model: of entities that share one the
        // first counts. The others are looked at too, so they count as doors.
        doors++;
        if (EntityOf(map, mover.model) == &entity && FindFloor(map, mover)) {
            movers.push_back(std::move(mover));
        }
    }

    return movers;
}

bool Boards(const Bsp &map, const NavMover &mover, std::size_t stop, const Vec3 &feet) {
    const Vec3 beyond(std::max({ mover.mins.x - feet.x, feet.x - mover.maxs.x, 0.0f }),
        std::max({ mover.mins.y - feet.y, feet.y - mover.maxs.y, 0.0f }), 0.0f);
    const float floorZ = mover.stops[stop].floorZ;
    if (std::max(beyond.x, beyond.y) < BoardingGap || Length2D(beyond) > BoardingReach
        || std::fabs(feet.z - floorZ) > StepHeight) {
        return false;
    }

    // Raised a little more than both floors, so neither is in the way.
    const float height = std::max(feet.z, floorZ) + StandingHalfHeight + RestHeight;
    const Vec3 inside = mover.Inside(feet);
    return IsWayOnto(map, mover, stop, height, feet, inside)
        && IsWayOnto(map, mover, stop, height, inside, mover.ride)
        && IsCarried(map, mover, stop, height, feet, inside);
}

bool HasSideRoom(const Bsp &map, const NavMover &mover, std::size_t stop, const Vec3 &feet) {
    const float height = std::max(feet.z, mover.stops[stop].floorZ) + StandingHalfHeight + RestHeight;
    const Vec3 inside = mover.Inside(feet);
    const float length = Length2D(inside - feet);
    if (length <= 0.0f) {
        return false;
    }

    const Vec3 side = Vec3(feet.y - inside.y, inside.x - feet.x, 0.0f) * (SideRoom / length);
    return IsWayOnto(map, mover, stop, height, feet + side, inside + side)
        && IsWayOnto(map, mover, stop, height, feet - side, inside - side);
}

void ThinSpots(const Bsp &map, NavMover &mover) {
    // The most places that are looked at.
    constexpr int MostTries = 64;
    enum class Fit { Free, InWay, None };
    // Whether one is caught on the way to a place from where one comes onto the lift,
    // or stands in the way of others there where rides begin.
    const auto fits = [&map, &mover](const Vec3 &spot) {
        Fit fit = Fit::Free;
        for (std::size_t stop = 0; stop < mover.stops.size(); stop++) {
            const float height = mover.stops[stop].floorZ + StandingHalfHeight + RestHeight;
            for (const NavBoarding &boarding : mover.stops[stop].boardings) {
                const Vec3 inside = mover.Inside(boarding.feet);
                if (!IsWayOnto(map, mover, stop, height, inside, spot)) {
                    return Fit::None;
                }

                fit = boarding.calls && Apart(spot, inside) < PlayerSpacing ? Fit::InWay : fit;
            }
        }

        return fit;
    };

    // First those as far from the middle as they can be, so nobody has to pass between
    // two others, then the middle, and those in the way for who comes last.
    std::vector<Vec3> left;
    left.swap(mover.spots);
    mover.spots.push_back(mover.ride);
    const auto leave = [&left](const Vec3 &spot) {
        left.erase(std::remove_if(left.begin(), left.end(),
                       [&spot](const Vec3 &place) { return Apart(place, spot) < PlayerSpacing; }),
            left.end());
    };
    leave(mover.ride);
    int tries = 0;
    for (const Fit wanted : { Fit::Free, Fit::InWay }) {
        std::vector<Vec3> others;
        for (; tries < MostTries && !left.empty() && mover.spots.size() < MaxRideSpots; tries++) {
            const auto next = std::max_element(left.begin(), left.end(), NearerTo(mover.ride));
            const Vec3 spot = *next;
            const Fit fit = fits(spot);
            if (fit == wanted) {
                mover.spots.insert(wanted == Fit::Free ? mover.spots.end() - 1 : mover.spots.end(), spot);
                leave(spot);
                continue;
            }

            left.erase(next);
            if (fit == Fit::InWay) {
                others.push_back(spot);
            }
        }

        left.swap(others);
        for (const Vec3 &spot : mover.spots) {
            leave(spot);
        }
    }
}

std::vector<NavButton> FindButtons(const Bsp &map, const NavMover &mover) {
    std::vector<NavButton> buttons;
    const BspEntity *door = EntityOf(map, mover.model);
    const std::string *name = door != nullptr ? door->Find("targetname") : nullptr;
    if (name == nullptr || name->empty()) {
        return buttons;
    }

    for (const BspEntity &entity : map.Entities()) {
        const std::string *target = entity.Find("target");
        const float delay = Number(entity, "delay");
        const float wait = Number(entity, "wait");
        NavButton button;
        // One that is shot, or that works once a round, is none to rely on.
        if (entity.ClassName() != "func_button" || target == nullptr || *target != *name
            || HasFlag(entity, ButtonTouchOnly) || HasText(entity, "master") || Number(entity, "health") > 0.0f
            || delay < 0.0f || wait < 0.0f || !BoxOf(map, entity, button.mins, button.maxs)) {
            continue;
        }

        button.model = entity.BrushModel();
        button.point = (button.mins + button.maxs) * 0.5f;
        button.delay = delay;
        button.wait = wait > 0.0f ? wait : UsualButtonWait;
        buttons.push_back(button);
    }

    return buttons;
}

bool Reaches(const Bsp &map, const NavButton &button, const Vec3 &feet) {
    const Vec3 origin = feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const Vec3 nearest(std::clamp(origin.x, button.mins.x, button.maxs.x),
        std::clamp(origin.y, button.mins.y, button.maxs.y), std::clamp(origin.z, button.mins.z, button.maxs.z));
    if (Length(nearest - origin) > UseReach - UseSlack) {
        return false;
    }

    const TraceResult sight =
        map.Trace(feet + Vec3(0.0f, 0.0f, EyeHeight), button.point, Hull::Point, TraceMask::Navigation);
    return !sight.startSolid && Length(sight.end - button.point) <= SightSlack;
}

std::vector<NavTeleport> FindTeleports(const Bsp &map) {
    std::vector<NavTeleport> teleports;
    for (const BspEntity &entity : map.Entities()) {
        NavTeleport teleport;
        if (teleports.size() >= MaxTeleports || entity.ClassName() != "trigger_teleport"
            || HasFlag(entity, TriggerNoClients) || !BoxOf(map, entity, teleport.mins, teleport.maxs)) {
            continue;
        }

        const std::string *target = entity.Find("target");
        const bool simple = !HasText(entity, "master") && !HasText(entity, "landmark");
        if (simple && target != nullptr && !target->empty()) {
            // The first of that name, as the engine finds it.
            for (const BspEntity &other : map.Entities()) {
                const std::string *name = other.Find("targetname");
                if (name != nullptr && *name == *target) {
                    teleport.leads = IsFinite(other.Origin());
                    teleport.to = other.Origin() + Vec3(0.0f, 0.0f, TeleportLift);
                    break;
                }
            }
        }

        teleports.push_back(teleport);
    }

    return teleports;
}

} // namespace cse::botbrain
