#include "lookcost.h"

#include <algorithm>

namespace cse::botbrain {

namespace {

// With no enemy about, players flick to a new angle and stop: the longest tenth
// of their turns swept 52 degrees, bots' 80 to 106, panning slowly across. Rules
// that cut such turns short made bots look for enemies worse, so in self-play a
// bot pays for every degree a turn sweeps one way past this.
constexpr float QuietFreeDegrees = 60.0f;
constexpr float QuietCostPerDegree = 0.0015f;
// Knowing of an enemy they do not see, players swept 210 to 250 degrees a minute
// past this, bots 540, and seven in ten turns all the way round that the policy
// made came then.
constexpr float KnownFreeDegrees = 90.0f;
// At the quiet rate bots first paid 1.7 kills for each minute they knew of such an
// enemy, and half of that at this one.
constexpr float KnownCostPerDegree = 0.00075f;

// Knowing of an enemy they do not see, players look between level and its height:
// more than this outside of that for 1.0 to 1.3 per cent of the time, bots 3.1, at
// the sky or the floor. With no enemy about, bots did so no more than players.
constexpr float PitchFreeDegrees = 20.0f;
constexpr float PitchCostPerSecond = 0.5f;

} // namespace

float LookCost(const Features &features, bool holdsGrenade, const Sweep &sweep) {
    if (SeesEnemy(features)) {
        return 0.0f;
    }

    const bool known = KnowsEnemy(features);
    const float free = known ? KnownFreeDegrees : QuietFreeDegrees;
    const float perDegree = known ? KnownCostPerDegree : QuietCostPerDegree;
    float cost = perDegree * std::max(sweep.now - std::max(sweep.before, free), 0.0f);
    // Climbing and throwing need the view up or down.
    if (known && !holdsGrenade && !OnLadder(features) && PitchOffEnemy(features) > PitchFreeDegrees) {
        cost += PitchCostPerSecond * DecisionSeconds;
    }

    return cost;
}

} // namespace cse::botbrain
