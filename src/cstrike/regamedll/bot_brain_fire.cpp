#include "bot_brain_fire.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "bot_brain_weapons.h"

namespace cse::botbrain_fire {

namespace {

constexpr float Half = 0.5f;

// Somebody who walks beside the shot is soon in it. People with an enemy in view press half to two thirds as
// often as otherwise when their line passes a teammate's body this closely, and four fifths at 12 to 20 units.
constexpr float NearMargin = 8.0f;

// How far along a shot is between two planes across one axis: narrows the stretch from
// enters to leaves to that, and tells whether anything of it is left.
bool Narrow(float start, float direction, float low, float high, float &enters, float &leaves) {
    if (direction == 0.0f) {
        return start >= low && start <= high;
    }

    const float toLow = (low - start) / direction;
    const float toHigh = (high - start) / direction;
    enters = std::max(enters, std::min(toLow, toHigh));
    leaves = std::min(leaves, std::max(toLow, toHigh));
    return enters <= leaves;
}

// How far along a line somebody's box begins, made wider by the margin; infinity when the line does not meet it.
// It is not made higher: a ducked player's gun is only 6 units under a teammate who stands on his head.
float MetAt(const bb_vec3 &gun, const bb_vec3 &direction, const Body &body) {
    constexpr float Never = std::numeric_limits<float>::infinity();
    float enters = 0.0f;
    float leaves = Never;
    const bool meets = Narrow(gun.x, direction.x, body.low.x - NearMargin, body.high.x + NearMargin, enters, leaves)
        && Narrow(gun.y, direction.y, body.low.y - NearMargin, body.high.y + NearMargin, enters, leaves)
        && Narrow(gun.z, direction.z, body.low.z, body.high.z, enters, leaves);
    return meets ? enters : Never;
}

// How far from the gun a player may be for a weapon's round to go through: the
// penetration distance that FireBullets3 gives the round, for the weapons that have it
// go through more than one thing. The other guns' stop in the first player.
float PiercingRange(int weaponId) {
    constexpr float Range50Ae = 1000.0f;
    constexpr float Range556 = 4000.0f;
    constexpr float Range762 = 5000.0f;
    constexpr float Range338 = 8000.0f;
    constexpr float None = -1.0f;
    switch (weaponId) {
    case botbrain_weapons::Deagle:
        return Range50Ae;
    case botbrain_weapons::Aug:
    case botbrain_weapons::Sg550:
    case botbrain_weapons::Galil:
    case botbrain_weapons::Famas:
    case botbrain_weapons::M249:
    case botbrain_weapons::M4a1:
    case botbrain_weapons::Sg552:
        return Range556;
    case botbrain_weapons::Scout:
    case botbrain_weapons::G3sg1:
    case botbrain_weapons::Ak47:
        return Range762;
    case botbrain_weapons::Awp:
        return Range338;
    default:
        return None;
    }
}

} // namespace

Reach ReachAtPlayer(int weaponId, float range, float playerAt, bool hitsShield) {
    // Whom else it hits on its way is not looked at: a rifle's round stops in the second.
    const bool pierces = !hitsShield && playerAt <= PiercingRange(weaponId);
    return { playerAt, pierces ? range : playerAt };
}

bool MayHit(Attack attack, const bb_vec3 &gun, const bb_vec3 &direction, const Reach &reach, const bb_vec3 &low,
    const bb_vec3 &high) {
    // The spread of the rifles in the first shots of a player who runs, as units aside
    // for each unit of way; one who stands has a third of it and less.
    constexpr float Spread = 0.05f;
    // Far away it is mostly not that bad, and a bot has to fight there too.
    constexpr float MostMargin = 40.0f;
    // What goes through a player passes within half that one's width of the line, and
    // farther aside the farther it goes on.
    constexpr float PlayerHalfWidth = 16.0f;
    constexpr float LeastWay = 1.0f;
    // Half a ducked player's width and height.
    constexpr float KnifeHalfWidth = 16.0f;
    constexpr float KnifeHalfHeight = 18.0f;
    const float along = ((low.x + high.x) * Half - gun.x) * direction.x
        + ((low.y + high.y) * Half - gun.y) * direction.y + ((low.z + high.z) * Half - gun.z) * direction.z;
    const float deep = ((high.x - low.x) * std::fabs(direction.x) + (high.y - low.y) * std::fabs(direction.y)
        + (high.z - low.z) * std::fabs(direction.z)) * Half;
    if (along - deep >= reach.end) {
        return false;
    }

    const bool shoots = attack == Attack::Shot;
    // Nobody behind a player with a knife walks into that.
    const float walks = shoots || along > 0.0f ? NearMargin : 0.0f;
    const float spread = shoots ? Spread * std::max(along, 0.0f) : 0.0f;
    const bool behind = along - deep >= reach.through;
    const float passes = behind ? PlayerHalfWidth * along / std::max(reach.through, LeastWay) : MostMargin;
    const float margin = std::min({ walks + spread, passes, MostMargin });
    const float aside = margin + (shoots ? 0.0f : KnifeHalfWidth);
    const float above = margin + (shoots ? 0.0f : KnifeHalfHeight);
    float enters = 0.0f;
    float leaves = std::numeric_limits<float>::infinity();
    return Narrow(gun.x, direction.x, low.x - aside, high.x + aside, enters, leaves)
        && Narrow(gun.y, direction.y, low.y - aside, high.y + aside, enters, leaves)
        && Narrow(gun.z, direction.z, low.z - above, high.z + above, enters, leaves);
}

bool MateBlocks(Attack attack, const bb_vec3 &gun, const bb_vec3 &direction, const Body *bodies, std::size_t count) {
    // People with an enemy in view press a third as often with a teammate in the line up to here. Farther away
    // too few did either to tell.
    constexpr float MateRange = 800.0f;
    float mate = std::numeric_limits<float>::infinity();
    float enemy = std::numeric_limits<float>::infinity();
    for (std::size_t index = 0; index < count; index++) {
        float &nearest = bodies[index].mate ? mate : enemy;
        nearest = std::min(nearest, MetAt(gun, direction, bodies[index]));
    }

    const float range = attack == Attack::Knife ? SlashRange : MateRange;
    return mate < range && mate <= enemy;
}

bool MateGuard::Lets(Attack attack, bool presses, bool mateInLine, float time) {
    // Half of the people who held the key as a teammate came into their line, nearer than 200 units, had let go
    // .19 s later, and half of those teammates were out of it again. Without one 70 % still held it then.
    constexpr float HoldOnSeconds = 0.2f;
    if (!presses || !mateInLine) {
        m_inLine = false;
        m_fires = presses;
        return presses;
    }

    if (!m_inLine) {
        m_inLine = true;
        m_inLineSince = time;
    }

    m_fires = m_fires && attack == Attack::Shot && time - m_inLineSince < HoldOnSeconds;
    return m_fires;
}

} // namespace cse::botbrain_fire
