#include "bot_brain_fire.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cse::botbrain_fire {

namespace {

constexpr float Half = 0.5f;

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

} // namespace

bool MayHit(Attack attack, const bb_vec3 &gun, const bb_vec3 &direction, float reach, const bb_vec3 &low,
    const bb_vec3 &high) {
    // Somebody who walks beside the shot is soon in it.
    constexpr float NearMargin = 8.0f;
    // The spread of the rifles in the first shots of a player who runs, as units aside
    // for each unit of way; one who stands has a third of it and less.
    constexpr float Spread = 0.05f;
    // Far away it is mostly not that bad, and a bot has to fight there too.
    constexpr float MostMargin = 40.0f;
    // Half a ducked player's width and height.
    constexpr float KnifeHalfWidth = 16.0f;
    constexpr float KnifeHalfHeight = 18.0f;
    const float along = ((low.x + high.x) * Half - gun.x) * direction.x
        + ((low.y + high.y) * Half - gun.y) * direction.y + ((low.z + high.z) * Half - gun.z) * direction.z;
    const float deep = ((high.x - low.x) * std::fabs(direction.x) + (high.y - low.y) * std::fabs(direction.y)
        + (high.z - low.z) * std::fabs(direction.z)) * Half;
    if (along - deep >= reach) {
        return false;
    }

    const bool shoots = attack == Attack::Shot;
    // Nobody behind a player with a knife walks into that.
    const float walks = shoots || along > 0.0f ? NearMargin : 0.0f;
    const float spread = shoots ? Spread * std::max(along, 0.0f) : 0.0f;
    const float margin = std::min(walks + spread, MostMargin);
    const float aside = margin + (shoots ? 0.0f : KnifeHalfWidth);
    const float above = margin + (shoots ? 0.0f : KnifeHalfHeight);
    float enters = 0.0f;
    float leaves = std::numeric_limits<float>::infinity();
    return Narrow(gun.x, direction.x, low.x - aside, high.x + aside, enters, leaves)
        && Narrow(gun.y, direction.y, low.y - aside, high.y + aside, enters, leaves)
        && Narrow(gun.z, direction.z, low.z - above, high.z + above, enters, leaves);
}

} // namespace cse::botbrain_fire
