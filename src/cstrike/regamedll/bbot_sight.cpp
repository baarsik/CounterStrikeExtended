#include "bbot_sight.h"

#include <limits>

namespace cse::bbot {

bool IsNoticed(const bb_known_enemy &enemy, float now) {
    // Decisions further apart than this have the library start afresh, too.
    constexpr float LatestSeconds = 0.25f;
    // An enemy noticed in the latest decision was so at the time of it.
    const float age = now - enemy.noticed_time;
    return enemy.noticed != 0 && age >= 0.0f && age <= LatestSeconds;
}

bool Overlooks(const EnemySight &enemy, std::uint32_t noticed) {
    if (enemy.sameTeam) {
        return false;
    }

    if (!enemy.alive) {
        return !enemy.wasInSight;
    }

    const bool listed = enemy.entityIndex >= 1 && enemy.entityIndex <= std::numeric_limits<std::uint32_t>::digits
        && (noticed & (1u << (enemy.entityIndex - 1))) != 0;
    return !listed;
}

} // namespace cse::bbot
