#include "bot_brain_blocked.h"

#include <algorithm>
#include <cmath>

namespace cse::botbrain_blocked {

namespace {

constexpr float Pi = 3.14159265f;
constexpr float DegreesInTurn = 360.0f;
// Half a player's width: whoever makes any way at all leaves this in a tenth of a second.
constexpr float SpotSize = 16.0f;
// Past what blocked it, a whole player's width on.
constexpr float FreeDistance = 32.0f;
// Long enough to run that far from a stand.
constexpr float TrySeconds = 0.5f;
// Keys let go of for no longer than this, a few decisions, are still held.
constexpr float ReleaseSeconds = 0.2f;
// The bot was not watched for longer than this: it is another moment of its life.
constexpr float MaxGapSeconds = 0.5f;
// Movement keys go every 45 degrees.
constexpr float KeyStep = 45.0f;
constexpr float QuarterTurn = 90.0f;
constexpr float HalfTurn = 180.0f;
constexpr float RadiansPerDegree = Pi / HalfTurn;
// A bot carried by the door of de_nuke goes to and fro over 31 to 43 units, about 80 units a second.
constexpr float CarrySpot = 48.0f;
constexpr float CarrySeconds = 2.0f;
constexpr float CarryDistance = 100.0f;

float YawBetween(float from, float to) {
    return std::remainder(to - from, DegreesInTurn);
}

// Where these keys take a bot that looks along viewYaw.
float YawOf(const MoveKeys &keys, float viewYaw) {
    return viewYaw + std::atan2(static_cast<float>(-keys.side), static_cast<float>(keys.forward)) / RadiansPerDegree;
}

// The keys that lead nearest to yaw.
MoveKeys KeysToward(float yaw, float viewYaw) {
    const float turn = std::round(YawBetween(viewYaw, yaw) / KeyStep) * KeyStep * RadiansPerDegree;
    MoveKeys keys;
    keys.forward = static_cast<int>(std::lround(std::cos(turn)));
    keys.side = -static_cast<int>(std::lround(std::sin(turn)));
    return keys;
}

// How far the bot is from place: over the ground, as one that jumps at a wall gets nowhere either,
// and on a ladder in height too.
float Away(const Moment &moment, const bb_vec3 &place) {
    const float level = std::max(std::fabs(moment.origin.x - place.x), std::fabs(moment.origin.y - place.y));
    return moment.climbs ? std::max(level, std::fabs(moment.origin.z - place.z)) : level;
}

} // namespace

MoveKeys NearestKeys(float forward, float side) {
    if (forward == 0.0f && side == 0.0f) {
        return MoveKeys();
    }

    return KeysToward(std::atan2(-side, forward) / RadiansPerDegree, 0.0f);
}

void CarryTest::Reset() {
    *this = CarryTest();
}

bool CarryTest::Follow(const Moment &moment) {
    if (m_known && (moment.time < m_time || moment.time - m_time > MaxGapSeconds)) {
        Reset();
    }

    const float elapsed = moment.time - m_time;
    m_time = moment.time;
    if (moment.keys.forward == 0 && moment.keys.side == 0) {
        return false;
    }

    const float yaw = YawOf(moment.keys, moment.viewYaw);
    if (!m_known || moment.time - m_keysTime > ReleaseSeconds || Away(moment, m_place) > CarrySpot
        || std::fabs(YawBetween(m_yaw, yaw)) > KeyStep) {
        m_known = true;
        m_place = moment.origin;
        m_yaw = yaw;
        m_held = 0.0f;
        m_walked = 0.0f;
    } else {
        m_held += elapsed;
        m_walked += std::hypot(moment.origin.x - m_last.x, moment.origin.y - m_last.y);
    }

    m_last = moment.origin;
    m_keysTime = moment.time;
    if (m_held < CarrySeconds || m_walked < CarryDistance) {
        return false;
    }

    Reset();
    return true;
}

void BlockTest::Reset() {
    *this = BlockTest(m_frees);
}

void BlockTest::Watch(const Moment &moment) {
    const bool pressing = moment.keys.forward != 0 || moment.keys.side != 0;
    const bool letGo = !pressing && moment.time - m_keysTime > ReleaseSeconds;
    if (!m_known || letGo || Away(moment, m_place) > SpotSize) {
        m_known = true;
        m_place = moment.origin;
        m_held = 0.0f;
    } else if (pressing) {
        m_held += moment.time - m_time;
    }

    if (pressing) {
        m_keysTime = moment.time;
    }
}

void BlockTest::PlanTries(const Moment &moment, bool carried) {
    const float pressed = YawOf(moment.keys, moment.viewYaw);
    const float toWay = moment.hasWay ? YawBetween(pressed, moment.wayYaw) : 0.0f;
    m_tryCount = 0;
    const auto add = [this](float yaw) {
        m_tries[m_tryCount] = yaw;
        m_tryCount++;
    };
    if (std::fabs(toWay) > KeyStep || (carried && moment.hasWay)) {
        add(moment.wayYaw);
    }

    const float nearer = toWay >= 0.0f ? QuarterTurn : -QuarterTurn;
    add(pressed + nearer);
    add(pressed - nearer);
    add(pressed + 2.0f * QuarterTurn);
    m_try = 0;
    m_trySince = moment.time;
}

std::optional<MoveKeys> BlockTest::Follow(const Moment &moment) {
    if (m_known && (moment.time < m_time || moment.time - m_time > MaxGapSeconds)) {
        Reset();
    }

    if (m_tryCount == 0) {
        Watch(moment);
        m_time = moment.time;
        const bool carried = m_carry.Follow(moment);
        const bool blocked = m_frees == Frees::Stuck && m_held >= BlockedSeconds
            && (moment.keys.forward != 0 || moment.keys.side != 0);
        if (!carried && !blocked) {
            return std::nullopt;
        }

        // One that is carried is to come away from where it is now, farther than it is carried anyway.
        m_place = carried ? moment.origin : m_place;
        m_freeDistance = carried ? CarrySpot : FreeDistance;
        PlanTries(moment, carried);
    } else if (moment.time - m_trySince >= TrySeconds) {
        m_try++;
        m_trySince = moment.time;
    }

    m_time = moment.time;
    if (m_try == m_tryCount || Away(moment, m_place) > m_freeDistance) {
        Reset();
        return std::nullopt;
    }

    return KeysToward(m_tries[m_try], moment.viewYaw);
}

} // namespace cse::botbrain_blocked
