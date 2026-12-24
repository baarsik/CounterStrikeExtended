#pragma once

// Which weapons learned bots buy and swap for: those the players of the
// training recordings used, so that bots hold what the policy learned to
// fight with. No engine headers and no state; the caller draws the numbers.

#include <array>
#include <cstdint>

namespace cse::botbrain_weapons {

// Counter-Strike weapon ids (WEAPON_*).
constexpr int NoWeapon = 0;
constexpr int Scout = 3;
constexpr int Aug = 8;
constexpr int Sg550 = 13;
constexpr int Galil = 14;
constexpr int Famas = 15;
constexpr int Usp = 16;
constexpr int Glock18 = 17;
constexpr int Awp = 18;
constexpr int M249 = 20;
constexpr int M4a1 = 22;
constexpr int G3sg1 = 24;
constexpr int Deagle = 26;
constexpr int Sg552 = 27;
constexpr int Ak47 = 28;

// Lives of 10 s or more in the training recordings, and the share of them in
// which a team's players must have had a weapon as their first primary for it
// to count as learned.
constexpr int TerroristLives = 27942;
constexpr int CounterTerroristLives = 30478;
constexpr float LearnedShare = 0.015f;

struct LearnedPrimary {
    int weaponId;
    // The lives it was the first primary of; 0 when it is not on the team's menu.
    int terroristLives;
    int counterTerroristLives;
    // A bot that holds it buys no other.
    bool keeps;
};

constexpr std::array<LearnedPrimary, 5> LearnedPrimaries = { {
    { Ak47, 17305, 0, true },
    { M4a1, 0, 16370, true },
    { Awp, 2703, 4565, true },
    { Galil, 605, 0, false },
    { Famas, 0, 1337, false },
} };
constexpr std::array<int, 3> LearnedPistols = { Usp, Glock18, Deagle };
// The one learned pistol that no team spawns with.
constexpr int PistolToBuy = Deagle;

struct PrimaryOffer {
    int price = 0;
    // On the team's menu for this map, and allowed by the server's owner.
    bool offered = false;
};

struct PrimaryNeed {
    bool terrorist = false;
    int money = 0;
    int held = NoWeapon;
    // The first primary of the bot's profile that its team can buy.
    int preferred = NoWeapon;
    // In the order of LearnedPrimaries.
    std::array<PrimaryOffer, LearnedPrimaries.size()> offers {};
};

bool IsLearned(int weaponId);

// Whether there is a primary to buy: affordable, and better than the one held.
// tried has a bit for each index into LearnedPrimaries that the bot tried to buy
// since it spawned; one of those in its hands is what it bought, and it stays.
bool WantsPrimary(const PrimaryNeed &need, uint32_t tried);

// The primary to buy, as an index into LearnedPrimaries, or -1. Those tried in
// vain come again once all were. roll is any number: the weapons are drawn as
// often as players had them.
int ChoosePrimary(const PrimaryNeed &need, uint32_t tried, uint32_t roll);

// Whether a bot that holds one primary swaps it for one on the ground.
bool TakesDropped(int held, int dropped);

} // namespace cse::botbrain_weapons
