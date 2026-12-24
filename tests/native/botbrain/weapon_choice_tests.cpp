// Which weapons learned bots buy, keep and swap for, with the game's prices.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "cstrike/regamedll/bot_brain_weapons.h"

namespace {

using namespace cse::botbrain_weapons;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "weapon_choice_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr int Mp5 = 19;
constexpr int M249 = 20;
constexpr int M3 = 21;
constexpr int Shield = 99;
constexpr int LastWeapon = 31;
constexpr int MaxMoney = 16000;
constexpr int NoPrimary = -1;
constexpr uint32_t NothingTried = 0;

struct Price {
    int weaponId;
    int price;
};

constexpr std::array<Price, LearnedPrimaries.size()> Prices = { {
    { Ak47, 2500 },
    { M4a1, 3100 },
    { Awp, 4750 },
    { Galil, 2000 },
    { Famas, 2250 },
} };

int IndexOf(int weaponId) {
    for (std::size_t index = 0; index < LearnedPrimaries.size(); index++) {
        if (LearnedPrimaries[index].weaponId == weaponId) {
            return static_cast<int>(index);
        }
    }

    return NoPrimary;
}

uint32_t BitOf(int weaponId) {
    return uint32_t { 1 } << IndexOf(weaponId);
}

int CountOf(const LearnedPrimary &primary, bool terrorist) {
    return terrorist ? primary.terroristLives : primary.counterTerroristLives;
}

// A bot that may buy all its team's menu holds.
PrimaryNeed Need(bool terrorist, int money, int held = NoWeapon) {
    PrimaryNeed need;
    need.terrorist = terrorist;
    need.money = money;
    need.held = held;
    for (const Price &price : Prices) {
        const std::size_t index = static_cast<std::size_t>(IndexOf(price.weaponId));
        need.offers[index].price = price.price;
        need.offers[index].offered = CountOf(LearnedPrimaries[index], terrorist) > 0;
    }

    return need;
}

uint32_t RollCount(bool terrorist) {
    uint32_t sum = 0;
    for (const LearnedPrimary &primary : LearnedPrimaries) {
        sum += static_cast<uint32_t>(CountOf(primary, terrorist));
    }

    return sum;
}

// How often each primary is drawn over every roll that players' lives allow; the
// last count is of rolls that chose nothing.
std::array<int, LearnedPrimaries.size() + 1> Draw(const PrimaryNeed &need, uint32_t tried) {
    std::array<int, LearnedPrimaries.size() + 1> drawn {};
    const uint32_t rolls = RollCount(need.terrorist);
    for (uint32_t roll = 0; roll < rolls; roll++) {
        const int index = ChoosePrimary(need, tried, roll);
        drawn[index == NoPrimary ? LearnedPrimaries.size() : static_cast<std::size_t>(index)]++;
    }

    return drawn;
}

// Whether every one of these weapons is drawn in some roll, and nothing else ever.
bool DrawsOnly(const PrimaryNeed &need, uint32_t tried, const std::vector<int> &weapons) {
    const auto drawn = Draw(need, tried);
    uint32_t expected = 0;
    for (const int weapon : weapons) {
        expected |= BitOf(weapon);
    }

    for (std::size_t index = 0; index < LearnedPrimaries.size(); index++) {
        const bool isExpected = (expected & (uint32_t { 1 } << index)) != 0;
        if ((drawn[index] > 0) != isExpected) {
            return false;
        }
    }

    return (drawn[LearnedPrimaries.size()] > 0) == weapons.empty();
}

bool WantsNothing(const PrimaryNeed &need) {
    return !WantsPrimary(need, NothingTried) && DrawsOnly(need, NothingTried, {});
}

bool WantsOnly(const PrimaryNeed &need, const std::vector<int> &weapons) {
    return WantsPrimary(need, NothingTried) && DrawsOnly(need, NothingTried, weapons);
}

void TestLearnedWeapons() {
    int learned = 0;
    for (int weapon = NoWeapon; weapon <= LastWeapon; weapon++) {
        learned += IsLearned(weapon) ? 1 : 0;
    }

    CHECK(learned == 8);
    CHECK(!IsLearned(Shield));
    for (const int weapon : { Ak47, M4a1, Awp, Galil, Famas, Usp, Glock18, Deagle }) {
        CHECK(IsLearned(weapon));
    }

    CHECK(IsLearned(PistolToBuy));
}

void TestDrawsAsPlayersDid() {
    for (const bool terrorist : { true, false }) {
        const auto drawn = Draw(Need(terrorist, MaxMoney), NothingTried);
        for (std::size_t index = 0; index < LearnedPrimaries.size(); index++) {
            CHECK(drawn[index] == CountOf(LearnedPrimaries[index], terrorist));
        }

        CHECK(drawn[LearnedPrimaries.size()] == 0);
        // Any number is a roll.
        CHECK(ChoosePrimary(Need(terrorist, MaxMoney), NothingTried, UINT32_MAX)
            == ChoosePrimary(Need(terrorist, MaxMoney), NothingTried, UINT32_MAX % RollCount(terrorist)));
    }
}

void TestMoney() {
    CHECK(WantsNothing(Need(true, 0)));
    CHECK(WantsNothing(Need(true, 1999)));
    CHECK(WantsOnly(Need(true, 2000), { Galil }));
    CHECK(WantsOnly(Need(true, 2499), { Galil }));
    CHECK(WantsOnly(Need(true, 2500), { Ak47, Galil }));
    CHECK(WantsOnly(Need(true, 4749), { Ak47, Galil }));
    CHECK(WantsOnly(Need(true, 4750), { Ak47, Galil, Awp }));
    CHECK(WantsNothing(Need(false, 2249)));
    CHECK(WantsOnly(Need(false, 2250), { Famas }));
    CHECK(WantsOnly(Need(false, 3099), { Famas }));
    CHECK(WantsOnly(Need(false, 3100), { M4a1, Famas }));
}

void TestNotOffered() {
    PrimaryNeed noAwp = Need(false, MaxMoney);
    noAwp.offers[static_cast<std::size_t>(IndexOf(Awp))].offered = false;
    CHECK(WantsOnly(noAwp, { M4a1, Famas }));
    // Not even when the profile names it.
    noAwp.preferred = Awp;
    CHECK(WantsOnly(noAwp, { M4a1, Famas }));

    PrimaryNeed nothing = Need(true, MaxMoney);
    for (PrimaryOffer &offer : nothing.offers) {
        offer.offered = false;
    }

    CHECK(WantsNothing(nothing));

    // The other team's weapons stay out, whatever the menu says.
    PrimaryNeed all = Need(true, MaxMoney);
    for (PrimaryOffer &offer : all.offers) {
        offer.offered = true;
    }

    CHECK(WantsOnly(all, { Ak47, Awp, Galil }));
    // Also when the profile names one, or the menu holds nothing better.
    all.preferred = M4a1;
    CHECK(WantsOnly(all, { Ak47, Awp, Galil }));
    all.held = Galil;
    all.offers[static_cast<std::size_t>(IndexOf(Ak47))].offered = false;
    all.offers[static_cast<std::size_t>(IndexOf(Awp))].offered = false;
    CHECK(WantsNothing(all));
}

void TestPreferred() {
    PrimaryNeed sniper = Need(false, 4750);
    sniper.preferred = Awp;
    CHECK(WantsOnly(sniper, { Awp }));
    CHECK(DrawsOnly(sniper, BitOf(Awp), { M4a1, Famas }));
    CHECK(DrawsOnly(sniper, BitOf(Awp) | BitOf(M4a1), { Famas }));

    sniper.money = 4749;
    CHECK(WantsOnly(sniper, { M4a1, Famas }));
}

void TestRefused() {
    const PrimaryNeed need = Need(true, MaxMoney);
    CHECK(DrawsOnly(need, BitOf(Ak47), { Awp, Galil }));
    CHECK(DrawsOnly(need, BitOf(Ak47) | BitOf(Awp), { Galil }));
    CHECK(DrawsOnly(need, BitOf(Ak47) | BitOf(Awp) | BitOf(Galil), { Ak47, Awp, Galil }));
    // What the bot cannot pay does not count as left to try.
    CHECK(DrawsOnly(Need(true, 2500), BitOf(Ak47) | BitOf(Galil), { Ak47, Galil }));
}

void TestUpgrades() {
    for (const int held : { Mp5, Galil, Shield }) {
        CHECK(WantsNothing(Need(true, 2499, held)));
        CHECK(WantsOnly(Need(true, 2500, held), { Ak47 }));
        CHECK(WantsOnly(Need(true, MaxMoney, held), { Ak47, Awp }));
    }

    CHECK(WantsNothing(Need(false, 3099, Famas)));
    CHECK(WantsOnly(Need(false, MaxMoney, Famas), { M4a1, Awp }));
    for (const int held : { Ak47, M4a1, Awp }) {
        for (const bool terrorist : { true, false }) {
            CHECK(WantsNothing(Need(terrorist, MaxMoney, held)));
        }
    }

    // One bought a moment ago stays, however rich the bot; one from the round
    // before does not, also when something better was refused since.
    CHECK(!WantsPrimary(Need(true, MaxMoney, Galil), BitOf(Galil)));
    CHECK(DrawsOnly(Need(true, MaxMoney, Galil), BitOf(Galil), {}));
    CHECK(!WantsPrimary(Need(false, MaxMoney, Famas), BitOf(M4a1) | BitOf(Famas)));
    CHECK(WantsPrimary(Need(true, MaxMoney, Galil), BitOf(Ak47)));
    CHECK(DrawsOnly(Need(true, MaxMoney, Galil), BitOf(Ak47), { Awp }));

    // A profile's favourite does not replace a weapon that is as good.
    PrimaryNeed sniper = Need(true, MaxMoney, Ak47);
    sniper.preferred = Awp;
    CHECK(WantsNothing(sniper));
}

void TestDropped() {
    CHECK(TakesDropped(Galil, Ak47));
    CHECK(TakesDropped(M3, M4a1));
    CHECK(TakesDropped(M249, Awp));
    CHECK(!TakesDropped(Ak47, M4a1));
    CHECK(!TakesDropped(Ak47, M249));
    CHECK(!TakesDropped(Galil, Famas));
    CHECK(!TakesDropped(Mp5, M249));
    // Without a primary there is nothing to swap: the game picks it up.
    CHECK(!TakesDropped(NoWeapon, Ak47));
}

} // namespace

int main() {
    TestLearnedWeapons();
    TestDrawsAsPlayersDid();
    TestMoney();
    TestNotOffered();
    TestPreferred();
    TestRefused();
    TestUpgrades();
    TestDropped();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d weapon choice check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("Weapon choice checks passed");
    return 0;
}
