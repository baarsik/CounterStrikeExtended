#include "bot_brain_weapons.h"

#include <algorithm>
#include <cstddef>

namespace cse::botbrain_weapons {

namespace {

constexpr int NoPrimary = -1;

constexpr bool CommonEnough(int lives, int teamLives) {
    return lives == 0 || static_cast<float>(lives) >= LearnedShare * static_cast<float>(teamLives);
}

constexpr bool AllCommonEnough() {
    for (const LearnedPrimary &primary : LearnedPrimaries) {
        if (!CommonEnough(primary.terroristLives, TerroristLives)
            || !CommonEnough(primary.counterTerroristLives, CounterTerroristLives)) {
            return false;
        }
    }

    return true;
}

static_assert(AllCommonEnough(), "a weapon that players rarely had is not learned");

constexpr uint32_t Bit(std::size_t index) {
    return uint32_t { 1 } << index;
}

int LivesWith(const LearnedPrimary &primary, bool terrorist) {
    return terrorist ? primary.terroristLives : primary.counterTerroristLives;
}

// Whether a bot that holds this primary buys and takes no other.
bool Keeps(int weaponId) {
    return std::any_of(LearnedPrimaries.begin(), LearnedPrimaries.end(), [weaponId](const LearnedPrimary &primary) {
        return primary.weaponId == weaponId && primary.keeps;
    });
}

// The primaries the bot would buy now, tried or not, a bit for each index into
// LearnedPrimaries.
uint32_t Candidates(const PrimaryNeed &need, uint32_t tried) {
    if (Keeps(need.held)) {
        return 0;
    }

    uint32_t candidates = 0;
    for (std::size_t index = 0; index < LearnedPrimaries.size(); index++) {
        const LearnedPrimary &primary = LearnedPrimaries[index];
        const PrimaryOffer &offer = need.offers[index];
        // A rich bot that drew the cheap rifle would buy another right after it.
        const bool justBought = primary.weaponId == need.held && (tried & Bit(index)) != 0;
        if (justBought) {
            return 0;
        }

        const bool better = need.held == NoWeapon || primary.keeps;
        if (better && offer.offered && offer.price <= need.money && LivesWith(primary, need.terrorist) > 0) {
            candidates |= Bit(index);
        }
    }

    return candidates;
}

} // namespace

bool IsLearned(int weaponId) {
    const bool primary = std::any_of(LearnedPrimaries.begin(), LearnedPrimaries.end(),
        [weaponId](const LearnedPrimary &learned) { return learned.weaponId == weaponId; });
    return primary || std::find(LearnedPistols.begin(), LearnedPistols.end(), weaponId) != LearnedPistols.end();
}

bool WantsPrimary(const PrimaryNeed &need, uint32_t tried) {
    return Candidates(need, tried) != 0;
}

int ChoosePrimary(const PrimaryNeed &need, uint32_t tried, uint32_t roll) {
    uint32_t candidates = Candidates(need, tried);
    if ((candidates & ~tried) != 0) {
        candidates &= ~tried;
    }

    uint32_t sum = 0;
    for (std::size_t index = 0; index < LearnedPrimaries.size(); index++) {
        if ((candidates & Bit(index)) == 0) {
            continue;
        }

        if (LearnedPrimaries[index].weaponId == need.preferred) {
            return static_cast<int>(index);
        }

        sum += static_cast<uint32_t>(LivesWith(LearnedPrimaries[index], need.terrorist));
    }

    if (sum == 0) {
        return NoPrimary;
    }

    uint32_t left = roll % sum;
    for (std::size_t index = 0; index < LearnedPrimaries.size(); index++) {
        if ((candidates & Bit(index)) == 0) {
            continue;
        }

        const uint32_t lives = static_cast<uint32_t>(LivesWith(LearnedPrimaries[index], need.terrorist));
        if (left < lives) {
            return static_cast<int>(index);
        }

        left -= lives;
    }

    return NoPrimary;
}

bool TakesDropped(int held, int dropped) {
    return held != NoWeapon && !Keeps(held) && Keeps(dropped);
}

} // namespace cse::botbrain_weapons
