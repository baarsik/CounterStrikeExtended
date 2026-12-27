// Held looks: that they go as in tools/botbrain_intent.py, whose results for
// the same networks, features and random numbers intent_table.h holds, and that a broken
// file of them is refused.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "features.h"
#include "half.h"
#include "hand.h"
#include "intent.h"
#include "intent_fixture.h"
#include "intent_table.h"
#include "little_endian.h"
#include "model.h"

namespace {

using namespace cse::botbrain;
using namespace botbrain_fixture;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "intent_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr float Tolerance = 1e-4f;

bool Near(float value, float expected) {
    return std::fabs(value - expected) <= Tolerance;
}

// The law of turns and the settings of the made-up files, as LAW and SETTINGS in make_intent_table.py.
IntentTurnLaw MadeUpLaw() {
    return { 0.02f, 0.25f, -3.0f, -0.4f, -0.3f, -0.2f, -0.1f, 0.0f, 0.1f, 0.2f, 0.3f, 0.4f };
}

LookUse MadeUpUse() {
    LookUse use;
    use.temperature = 0.6f;
    use.spread = 0.4f;
    use.expect = 2.5f;
    use.nearYaw = 4.0f;
    use.nearPitch = 6.0f;
    use.pull = 9.0f;
    use.draws = 5;
    return use;
}

// As made_up_file in make_intent_table.py.
std::vector<std::uint8_t> MadeUpFile(Random &random, std::uint32_t version = IntentFileVersion) {
    constexpr std::uint32_t Hidden = 8;
    constexpr float StaysShort = 3.0f;
    const auto values = [&random](std::size_t count, float scale, float middle = 0.0f) {
        std::vector<float> list(count);
        for (float &value : list) {
            value = (random.Uniform() - 0.5f) * scale + middle;
        }

        return list;
    };
    const auto network = [&values](std::uint32_t inputs, std::uint32_t outputs) {
        IntentNetwork made;
        made.mean = values(inputs, 0.2f);
        made.scale = values(inputs, 1.0f, 1.0f);
        IntentLayer hidden { inputs, Hidden, {}, {} };
        hidden.weights = values(static_cast<std::size_t>(inputs) * Hidden, 0.2f);
        hidden.bias = values(Hidden, 1.0f);
        IntentLayer last { Hidden, outputs, {}, {} };
        last.weights = values(static_cast<std::size_t>(outputs) * Hidden, 2.0f);
        last.bias = values(outputs, 2.0f);
        made.layers = { hidden, last };
        return made;
    };
    std::array<IntentNetwork, 2> looks;
    for (IntentNetwork &made : looks) {
        made = network(IntentInputCount, IntentOutputCount);
        made.layers.back().bias.back() += StaysShort;
    }

    IntentHand hand;
    if (version >= FirstHandFileVersion) {
        hand[0] = network(HandInputCount, RateBinCount);
        hand[1] = network(HandInputCount + RateBinCount, RateBinCount);
    }

    return IntentFile(MadeUpLaw(), looks[0], looks[1], MadeUpUse(), version, hand);
}

// As made_up_features in make_intent_table.py: a threat place, an enemy out of
// sight, one in sight, a teammate, a way and a goal, all but the enemies turning a little with each step.
Features MadeUpFeatures(const Features &base, int step) {
    Features features {};
    for (std::size_t index = 0; index < features.size(); index++) {
        features[index] = std::floor(base[index] * 512.0f) / 256.0f - 1.0f;
        const bool moves = static_cast<int>(index) > IntentOffset && (static_cast<int>(index) - IntentOffset) % 2 != 0;
        features[index] += moves ? static_cast<float>(step) / 512.0f : 0.0f;
    }

    const auto set = [&features](int index, float value) {
        features[static_cast<std::size_t>(index)] = value;
    };
    set(ThreatPlaceOffset, 0.5f);
    set(ThreatPlaceOffset + ThreatPlaceFeatures, 0.25f);
    set(ThreatPlaceOffset + 2 * ThreatPlaceFeatures, 0.0f);
    set(IntentOffset + IntentKnownFeature, 1.0f);
    set(PlayerOffset + PlayerPresentFeature, 1.0f);
    set(PlayerOffset + PlayerVisibleFeature, 0.0f);
    set(PlayerOffset + PlayerSlotFeatures + PlayerPresentFeature, 1.0f);
    set(PlayerOffset + PlayerSlotFeatures + PlayerVisibleFeature, 1.0f);
    set(PlayerOffset + EnemySlots * PlayerSlotFeatures + PlayerPresentFeature, 1.0f);
    for (float &value : features) {
        value = RoundToHalf(value);
    }

    return features;
}

// Checks the look after each decision against the table; featuresAt gives a decision's features. Returns how many looks
// were left, and in looks and enemies what the networks said last.
template <std::size_t Decisions, std::size_t Values, typename FeaturesAt>
int GoesAsTheTable(const IntentModel &model, const float (&table)[Decisions][Values], const FeaturesAt &featuresAt,
    IntentOutputs &looks, IntentOutputs &enemies) {
    LookSettings settings;
    settings.publicStyle = true;
    Random draws(2);
    LookDirection view { 170.0f, 5.0f };
    LookState state = LookState::At(view);
    int left = 0;
    int step = 0;
    for (const auto &wanted : table) {
        const Features features = featuresAt(step);
        model.Evaluate(features, view, state, settings.publicStyle, looks, enemies);
        const LookStep next = model.Advance(features, view, view, DecisionSeconds, settings, draws, state);
        const float now[] = { next.view.yaw, next.view.pitch, state.target.yaw, state.target.pitch, state.elapsed,
            state.duration, state.age, state.pastSeconds[0] };
        static_assert(sizeof(now) == sizeof(wanted));
        for (std::size_t index = 0; index < std::size(now); index++) {
            CHECK(Near(now[index], wanted[index]));
        }

        CHECK(next.left == (state.elapsed == DecisionSeconds));
        left += next.left ? 1 : 0;
        view = next.view;
        step++;
    }

    return left;
}

template <std::size_t Decisions, std::size_t Values>
void TestAsTheTool(std::uint32_t version, const float (&table)[Decisions][Values]) {
    Random random(1);
    const std::vector<std::uint8_t> file = MadeUpFile(random, version);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error) && model.Hand() == nullptr);
    if (!model.Loaded()) {
        return;
    }

    Features base {};
    for (float &value : base) {
        value = random.Uniform();
    }

    IntentOutputs looks {};
    IntentOutputs enemies {};
    const auto featuresAt = [&base](int step) { return MadeUpFeatures(base, step); };
    const int left = GoesAsTheTable(model, table, featuresAt, looks, enemies);
    constexpr int Several = 5;
    CHECK(left >= Several);
    if (version != FirstUseFileVersion) {
        return;
    }

    for (std::size_t output = 0; output < looks.size(); output++) {
        CHECK(Near(looks[output], LookOutputs[output]));
        CHECK(Near(enemies[output], EnemyOutputs[output]));
    }
}

// The outputs of a network that has looks go to one place, chosen as LookPlaceCount places are laid out.
IntentNetwork Goes(int place, float leave) {
    constexpr float Certain = 40.0f;
    std::vector<float> outputs(IntentOutputCount, 0.0f);
    outputs[static_cast<std::size_t>(place)] = Certain;
    outputs[IntentOutputLeave] = leave;
    return ConstantIntent(outputs);
}

// Puts a threat place or an enemy out of sight into features, so many degrees to the left and down from the view.
void PutCandidate(Features &features, int candidate, float left, float down) {
    constexpr float AimYawScale = 180.0f;
    constexpr float AimPitchScale = 90.0f;
    const bool threat = candidate < LookEnemy;
    const int base = threat ? ThreatPlaceOffset + (candidate - LookThreat) * ThreatPlaceFeatures
                            : PlayerOffset + (candidate - LookEnemy) * PlayerSlotFeatures;
    const int aim = base + (threat ? ThreatAimYawFeature : PlayerAimYawFeature);
    features[static_cast<std::size_t>(base + (threat ? ThreatShareFeature : PlayerPresentFeature))] = 1.0f;
    features[static_cast<std::size_t>(aim)] = left / AimYawScale;
    features[static_cast<std::size_t>(aim + 1)] = down / AimPitchScale;
}

// The tool's looks where an enemy is certain to come out at one kind of place, as decide_place in
// make_intent_table.py: at an enemy out of sight or in a bare direction, for which alone a look is left, and at a
// place whose own height, not that of the pitch bins, says how high to look.
void TestPlacesAsTheTool() {
    constexpr float Certain = 40.0f;
    constexpr float Never = -12.0f;
    constexpr float Often = 2.0f;
    constexpr int BesideThreat = 22;
    constexpr int BareBin = 27;
    constexpr int LevelBin = 7;
    std::vector<float> anywhere(IntentOutputCount, 0.0f);
    anywhere[IntentOutputLeave] = Never;
    std::vector<float> atThreat(IntentOutputCount, 0.0f);
    atThreat[BesideThreat] = Certain;
    atThreat[IntentOutputLeave] = Often;
    const struct {
        int expected;
        const std::vector<float> &looks;
        const float (&table)[std::size(WantedEnemyLooks)][std::size(WantedEnemyLooks[0])];
    } Cases[] = {
        { LookYawBinCount + LookEnemy + 1, anywhere, WantedEnemyLooks },
        { BareBin, anywhere, WantedBareLooks },
        { LookYawBinCount + LookThreat, atThreat, WantedHeightLooks },
    };
    // PLACE_SETTINGS of make_intent_table.py.
    LookUse use = MadeUpUse();
    use.pull = 30.0f;
    use.draws = 32;
    Features features {};
    PutCandidate(features, LookThreat, 45.0f, 11.25f);
    PutCandidate(features, LookEnemy + 1, -67.5f, -5.625f);
    for (const auto &test : Cases) {
        std::vector<float> expects(IntentOutputCount, 0.0f);
        expects[static_cast<std::size_t>(test.expected)] = Certain;
        expects[IntentOutputPitch + LevelBin] = Certain;
        const std::vector<std::uint8_t> file =
            IntentFile(MadeUpLaw(), ConstantIntent(test.looks), ConstantIntent(expects), use);
        IntentModel model;
        std::string error;
        CHECK(model.Load(file.data(), file.size(), error));
        IntentOutputs looks {};
        IntentOutputs enemies {};
        const auto featuresAt = [&features](int) { return features; };
        constexpr int Several = 3;
        CHECK(GoesAsTheTable(model, test.table, featuresAt, looks, enemies) >= Several);
    }
}

// Looks that go to one place and are left at once, or never.
struct LookPair {
    explicit LookPair(int place) {
        constexpr float AtOnce = 4.0f;
        constexpr float Never = -12.0f;
        const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
        const std::vector<std::uint8_t> leaving = IntentFile(law, Goes(place, AtOnce), Goes(0, 0.0f));
        const std::vector<std::uint8_t> staying = IntentFile(law, Goes(place, Never), Goes(0, 0.0f));
        std::string error;
        CHECK(leaves.Load(leaving.data(), leaving.size(), error) && stays.Load(staying.data(), staying.size(), error));
    }

    IntentModel leaves;
    IntentModel stays;
};

// Long enough for the chance of leaving to be certain.
constexpr float LongSeconds = 1.0f;

// A look where the bot moves would turn with a bot that runs where it looks: on a server it stays.
void TestVelocityStays() {
    constexpr int ToVelocity = LookYawBinCount + LookCandidateCount + LookVelocity;
    const LookPair looks(ToVelocity);
    for (const bool follows : { true, false }) {
        LookSettings settings;
        settings.followVelocity = follows;
        Features features {};
        features[0] = 1.0f;
        Random random(3);
        LookState state = LookState::At({});
        CHECK(looks.leaves.Advance(features, {}, {}, LongSeconds, settings, random, state).left);
        CHECK(std::fabs(state.target.yaw) < 10.0f);
        const float before = state.target.yaw;
        // The bot now moves 4 degrees further to the left.
        constexpr float Moved = 4.0f;
        features[0] = std::cos(Moved * 3.14159265f / 180.0f);
        features[1] = std::sin(Moved * 3.14159265f / 180.0f);
        CHECK(!looks.stays.Advance(features, {}, {}, DecisionSeconds, settings, random, state).left);
        CHECK(Near(state.target.yaw, before + (follows ? Moved : 0.0f)));
    }
}

// A look at a place goes along with it for moves of less than followDegrees. After a longer one it does so again
// only with followAgain and once the place is back. Where the view comes to rest makes no difference.
void TestFollowing() {
    constexpr float First = 30.0f;
    constexpr float AimYawScale = 180.0f;
    const LookPair looks(LookYawBinCount + LookThreat);
    for (const float limit : { 8.0f, 1.5f }) {
        for (const bool again : { true, false }) {
            LookSettings settings;
            settings.followDegrees = limit;
            settings.followAgain = again;
            Features features {};
            features[static_cast<std::size_t>(ThreatPlaceOffset + ThreatShareFeature)] = 1.0f;
            float &aimYaw = features[static_cast<std::size_t>(ThreatPlaceOffset + ThreatAimYawFeature)];
            aimYaw = First / AimYawScale;
            Random random(3);
            LookState state = LookState::At({});
            CHECK(looks.leaves.Advance(features, {}, {}, LongSeconds, settings, random, state).left);
            CHECK(state.candidate == LookThreat);
            const float before = state.target.yaw;
            const auto movedTo = [&](float degrees) {
                const LookDirection rest { 10.0f, 0.0f };
                aimYaw = (First + degrees) / AimYawScale;
                CHECK(!looks.stays.Advance(features, {}, rest, DecisionSeconds, settings, random, state).left);
                return state.target.yaw - before;
            };
            const float little = 0.9f * limit;
            CHECK(Near(movedTo(0.0f), 0.0f));
            CHECK(Near(movedTo(little), little));
            CHECK(Near(movedTo(2.0f * little), 2.0f * little));
            CHECK(Near(movedTo(little), little));
            CHECK(Near(movedTo(little + 1.1f * limit), little));
            CHECK(Near(movedTo(0.5f * limit), again ? 0.5f * limit : little));
        }
    }
}

// A look back at an earlier one stays there: the earlier ones are others from then on.
void TestPastStays() {
    constexpr int ToLast = LookYawBinCount + LookCandidateCount + LookLast;
    constexpr float Back = 5.0f;
    const LookPair looks(ToLast);
    Random random(3);
    LookState state = LookState::At({ 0.0f, 0.0f });
    state.past[0] = { Back, 0.0f };
    state.pastCount = 1;
    const Features features {};
    CHECK(looks.leaves.Advance(features, {}, {}, LongSeconds, {}, random, state).left);
    CHECK(state.candidate == -1);
    const LookDirection target = state.target;
    CHECK(!looks.stays.Advance(features, target, target, LongSeconds, {}, random, state).left);
    CHECK(state.target.yaw == target.yaw);
}

// A look is left only once its turn is over and the view, as it comes to rest, is within 4 degrees of it, or 0.6 s
// later wherever the view is. It counts as held for 6 s at most.
void TestLeaving() {
    constexpr float Turn = 0.4f;
    constexpr float Held = 10.0f;
    constexpr float LongestHeld = 6.0f;
    const LookPair looks(0);
    constexpr struct {
        float elapsed;
        float offYaw;
        float offPitch;
        bool left;
    } Cases[] = {
        { Turn - 0.01f, 0.0f, 0.0f, false },
        { Turn + 0.01f, 0.0f, 0.0f, true },
        { Turn + 0.01f, 3.9f, 0.0f, true },
        { Turn + 0.01f, 4.1f, 0.0f, false },
        { Turn + 0.01f, 0.0f, -4.1f, false },
        { Turn + 0.01f, 3.0f, 3.0f, false },
        { Turn + 0.59f, 90.0f, 0.0f, false },
        { Turn + 0.61f, 90.0f, 0.0f, true },
    };
    for (const auto &test : Cases) {
        Random random(3);
        LookState state = LookState::At({ 170.0f, 5.0f });
        state.duration = Turn;
        state.elapsed = test.elapsed;
        state.age = Held;
        const LookDirection rest { state.target.yaw + test.offYaw, state.target.pitch + test.offPitch };
        // The view itself is still on its way.
        const LookDirection view { rest.yaw - 20.0f, rest.pitch };
        const LookStep step = looks.leaves.Advance({}, view, rest, LongSeconds, {}, random, state);
        CHECK(step.left == test.left);
        if (step.left) {
            CHECK(state.pastSeconds[0] == LongestHeld);
            CHECK(state.start.yaw == rest.yaw && state.start.pitch == rest.pitch);
        }
    }
}

// Settings that are read as they were written, and those that are refused.
void TestUse() {
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    const auto load = [&law](const LookUse &use, std::uint32_t version, IntentModel &model) {
        const std::vector<std::uint8_t> file = IntentFile(law, Goes(0, 0.0f), Goes(0, 0.0f), use, version);
        std::string error;
        return model.Load(file.data(), file.size(), error);
    };
    LookUse use;
    use.spread = 0.5f;
    use.pull = 12.0f;
    use.draws = 32;
    IntentModel model;
    CHECK(load(use, FirstUseFileVersion, model));
    CHECK(model.Use().spread == use.spread && model.Use().pull == use.pull && model.Use().draws == use.draws);
    // A file of version 1 has no place for them.
    CHECK(load(use, FirstIntentFileVersion, model));
    CHECK(model.Use().spread == 1.0f && model.Use().pull == 0.0f && model.Use().draws == 8);
    const auto refused = [&](auto LookUse::*setting, auto value) {
        LookUse other;
        other.*setting = value;
        return !load(other, FirstUseFileVersion, model) && !model.Loaded();
    };
    CHECK(refused(&LookUse::temperature, 0.0f));
    CHECK(refused(&LookUse::spread, -0.1f));
    CHECK(refused(&LookUse::expect, 10.1f));
    CHECK(refused(&LookUse::nearYaw, 0.0f));
    CHECK(refused(&LookUse::nearPitch, 0.0f));
    CHECK(refused(&LookUse::pull, -1.0f));
    CHECK(refused(&LookUse::draws, 0));
    CHECK(refused(&LookUse::draws, 65));
}

// How many of many looks that nobody would leave are left within a decision when an enemy is certain to come out at a
// place of the outputs. A candidate's lies so many degrees to the left.
int LeftForPlace(int place, float pull, float degrees, float duration) {
    constexpr float Never = -12.0f;
    constexpr int Looks = 2000;
    LookUse use;
    use.pull = pull;
    use.nearYaw = 5.0f;
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    const std::vector<std::uint8_t> file = IntentFile(law, Goes(place, Never), Goes(place, 0.0f), use);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    Features features {};
    if (place >= LookYawBinCount) {
        PutCandidate(features, place - LookYawBinCount, degrees, 0.0f);
    }

    Random random(3);
    int left = 0;
    for (int look = 0; look < Looks; look++) {
        LookState state = LookState::At({});
        state.elapsed = 1.0f;
        state.duration = duration;
        left += model.Advance(features, {}, {}, DecisionSeconds, {}, random, state).left ? 1 : 0;
    }

    return left;
}

// A likelier place draws the look away, at the chance a second the file says; the turn under way still ends first.
void TestPull() {
    constexpr float Pull = 12.0f;
    constexpr float Done = 0.5f;
    // 2000 times 1 - exp(-12 / 32) are 625.
    const auto pulled = [](int left) { return left > 550 && left < 700; };
    // Every threat place and every enemy out of sight does.
    for (int candidate = LookThreat; candidate < LookWay; candidate++) {
        const int place = LookYawBinCount + candidate;
        CHECK(LeftForPlace(place, 0.0f, 60.0f, Done) == 0);
        CHECK(pulled(LeftForPlace(place, Pull, 60.0f, Done)));
        CHECK(LeftForPlace(place, Pull, 0.0f, Done) == 0);
        CHECK(LeftForPlace(place, Pull, 60.0f, 2.0f) == 0);
    }

    // So does a bare direction, here 90 to 100 degrees to the left, but not the one the view is at the edge of.
    constexpr int Aside = 27;
    constexpr int Ahead = 17;
    CHECK(pulled(LeftForPlace(Aside, Pull, 0.0f, Done)));
    CHECK(LeftForPlace(Ahead, Pull, 0.0f, Done) == 0);
}

// Of looks alike in all but their height, those at the height of the enemy expected are taken.
void TestHeights() {
    constexpr float Certain = 40.0f;
    constexpr int Level = 7;
    std::vector<float> anywhere(IntentOutputCount, 0.0f);
    anywhere[0] = Certain;
    anywhere[IntentOutputLeave] = 4.0f;
    std::vector<float> level(IntentOutputCount, 0.0f);
    level[0] = Certain;
    level[IntentOutputPitch + Level] = Certain;
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    std::array<int, 2> near {};
    for (std::size_t limited = 0; limited < near.size(); limited++) {
        LookUse use;
        use.draws = 32;
        use.expect = 3.0f;
        use.nearPitch = limited != 0 ? 2.0f : LookUse().nearPitch;
        const std::vector<std::uint8_t> file = IntentFile(law, ConstantIntent(anywhere), ConstantIntent(level), use);
        IntentModel model;
        std::string error;
        CHECK(model.Load(file.data(), file.size(), error));
        Random random(3);
        for (int look = 0; look < 200; look++) {
            LookState state = LookState::At({});
            CHECK(model.Advance({}, {}, {}, LongSeconds, {}, random, state).left);
            near[limited] += std::fabs(state.target.pitch) < 3.0f ? 1 : 0;
        }
    }

    CHECK(near[0] < 70);
    CHECK(near[1] > 170);
}

// Where the enemy expected has a height of his own, looks go to that and not to the one of the pitch bins.
void TestOwnHeight() {
    constexpr float Certain = 40.0f;
    constexpr float AtOnce = 4.0f;
    constexpr int Beside = 22;
    constexpr int Level = 7;
    constexpr float Left = 45.0f;
    constexpr float Down = 20.0f;
    constexpr int Looks = 200;
    LookUse use;
    use.draws = 32;
    use.expect = 3.0f;
    use.nearPitch = 5.0f;
    std::vector<float> expects(IntentOutputCount, 0.0f);
    expects[LookYawBinCount + LookThreat] = Certain;
    expects[IntentOutputPitch + Level] = Certain;
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    const std::vector<std::uint8_t> file = IntentFile(law, Goes(Beside, AtOnce), ConstantIntent(expects), use);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    Features features {};
    PutCandidate(features, LookThreat, Left, Down);
    Random random(3);
    int near = 0;
    for (int look = 0; look < Looks; look++) {
        LookState state = LookState::At({});
        CHECK(model.Advance(features, {}, {}, LongSeconds, {}, random, state).left);
        near += std::fabs(state.target.pitch - Down) < 10.0f ? 1 : 0;
    }

    CHECK(near > 170);
}

// A window narrower than a bin of yaw holds the same share of it wherever it lies inside: no part of the bin is
// better to look at than another.
void TestNarrowWindow() {
    constexpr float AtOnce = 4.0f;
    constexpr int Ahead = 18;
    constexpr float Middle = 5.0f;
    constexpr int Looks = 1000;
    LookUse use;
    use.draws = 32;
    use.expect = 10.0f;
    use.nearYaw = 0.5f;
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    const std::vector<std::uint8_t> file = IntentFile(law, Goes(Ahead, AtOnce), Goes(Ahead, 0.0f), use);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    Random random(3);
    int central = 0;
    for (int look = 0; look < Looks; look++) {
        LookState state = LookState::At({});
        CHECK(model.Advance({}, {}, {}, LongSeconds, {}, random, state).left);
        central += std::fabs(state.target.yaw - Middle) < 1.0f ? 1 : 0;
    }

    // 2 of the 9 degrees within which the whole window lies in the bin.
    CHECK(central > 150 && central < 300);
}

// A hand's rates against what tools/botbrain_hand.py draws for the same turns, as hand_rates in make_intent_table.py.
void TestHandAsTheTool() {
    Random random(1);
    const std::vector<std::uint8_t> file = MadeUpFile(random);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    const HandModel *hand = model.Hand();
    CHECK(hand != nullptr);
    if (hand == nullptr) {
        return;
    }

    constexpr float MostWay = 60.0f;
    // Hands are told of at most a second.
    constexpr float MostUntil = 2.0f;
    constexpr float RestingPart = 0.2f;
    // Rates go up to 3200 degrees a second.
    constexpr float Precision = 1e-3f;
    // HAND_DRAWS of make_intent_table.py.
    constexpr int DrawsARow = 30;
    Random draws(2);
    HandMemory memory;
    for (const auto &wanted : WantedHandRates) {
        TurnRates sum;
        TurnRates size;
        for (int index = 0; index < DrawsARow; index++) {
            HandTurn turn;
            turn.yaw = (random.Uniform() - 0.5f) * MostWay;
            turn.pitch = (random.Uniform() - 0.5f) * MostWay;
            turn.since = random.Uniform();
            turn.until = std::max(random.Uniform() - RestingPart, 0.0f) * MostUntil;
            turn.size = random.Uniform() * MostWay;
            turn.speed = random.Uniform();
            turn.forward = random.Uniform() - 0.5f;
            turn.left = random.Uniform() - 0.5f;
            // Now and then something else held the view still or crept.
            const bool own = random.Uniform() < 0.8f;
            const TurnRates rates = hand->Draw(memory, turn, draws);
            sum = { sum.yaw + rates.yaw, sum.pitch + rates.pitch };
            size = { size.yaw + std::fabs(rates.yaw), size.pitch + std::fabs(rates.pitch) };
            memory.Moved(own ? rates : TurnRates { 1.0f, -1.0f });
        }

        CHECK(std::fabs(sum.yaw - wanted[0]) <= Precision * (1.0f + size.yaw));
        CHECK(std::fabs(sum.pitch - wanted[1]) <= Precision * (1.0f + size.pitch));
    }
}

void TestSpeedBetween() {
    const TurnRates speed = SpeedBetween({ 100.0f, -20.0f }, { 300.0f, 20.0f });
    CHECK(Near(speed.yaw, 150.0f) && speed.pitch == 0.0f);
    CHECK(SpeedBetween({ 100.0f, 0.0f }, {}).yaw == 0.0f);
}

void TestBrokenFiles() {
    Random random(1);
    const std::vector<std::uint8_t> whole = MadeUpFile(random);
    const auto refuses = [](const std::vector<std::uint8_t> &file) {
        IntentModel model;
        std::string error;
        return !model.Load(file.data(), file.size(), error) && !model.Loaded() && !error.empty();
    };
    CHECK(!refuses(whole));
    CHECK(refuses({}));
    // Cut short at every part, and within the weights.
    constexpr std::size_t Header = 40;
    for (std::size_t size = 0; size < Header + 64; size++) {
        CHECK(refuses(std::vector<std::uint8_t>(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size))));
    }

    constexpr std::size_t Stride = 997;
    for (std::size_t size = Header; size < whole.size(); size += Stride) {
        CHECK(refuses(std::vector<std::uint8_t>(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size))));
    }

    std::vector<std::uint8_t> longer = whole;
    longer.push_back(0);
    CHECK(refuses(longer));
    // Another magic, version, feature version or size of any part.
    for (std::size_t offset = 0; offset < Header; offset += sizeof(std::uint32_t)) {
        std::vector<std::uint8_t> other = whole;
        other[offset]++;
        CHECK(refuses(other));
    }

    constexpr std::size_t Law = Header;
    constexpr std::size_t Use = Law + (3 + LookTurnBinCount - 1) * sizeof(float);
    constexpr std::size_t Mean = Use + LookUseCount * sizeof(float);
    constexpr std::size_t LayerCount = Mean + 2 * IntentInputCount * sizeof(float);
    constexpr std::size_t Inputs = LayerCount + sizeof(std::uint32_t);
    constexpr std::size_t Outputs = Inputs + sizeof(std::uint32_t);
    constexpr std::size_t Weights = Outputs + sizeof(std::uint32_t);
    for (const std::size_t offset : { Law, Use, Mean, Weights }) {
        for (const float value : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
            std::vector<std::uint8_t> other = whole;
            PutF32(other, offset, value);
            CHECK(refuses(other));
        }
    }

    // A part of a draw.
    std::vector<std::uint8_t> partly = whole;
    PutF32(partly, Mean - sizeof(float), 5.5f);
    CHECK(refuses(partly));

    for (const std::size_t offset : { LayerCount, Inputs, Outputs }) {
        for (const std::uint32_t value : { 0u, 1u, 5000u, 0xFFFFFFFFu }) {
            std::vector<std::uint8_t> other = whole;
            PutU32(other, offset, value);
            CHECK(refuses(other));
        }
    }

    // The hand's networks: the last bias, and a hand where the version says there is none.
    std::vector<std::uint8_t> endless = whole;
    PutF32(endless, whole.size() - sizeof(float), std::numeric_limits<float>::infinity());
    CHECK(refuses(endless));
    std::vector<std::uint8_t> older = whole;
    PutU32(older, sizeof(std::uint64_t), FirstUseFileVersion);
    CHECK(refuses(older));
    Random again(1);
    std::vector<std::uint8_t> handless = MadeUpFile(again, FirstUseFileVersion);
    PutU32(handless, sizeof(std::uint64_t), IntentFileVersion);
    CHECK(refuses(handless));

    // A model that read a good file is empty after a bad one.
    IntentModel model;
    std::string error;
    CHECK(model.Load(whole.data(), whole.size(), error));
    CHECK(!model.Load(whole.data(), whole.size() - 1, error) && !model.Loaded());
}

} // namespace

int main() {
    TestAsTheTool(FirstIntentFileVersion, WantedFirstLooks);
    TestAsTheTool(FirstUseFileVersion, WantedLooks);
    TestHandAsTheTool();
    TestSpeedBetween();
    TestPlacesAsTheTool();
    TestUse();
    TestPull();
    TestHeights();
    TestOwnHeight();
    TestNarrowWindow();
    TestVelocityStays();
    TestFollowing();
    TestPastStays();
    TestLeaving();
    TestBrokenFiles();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d intent check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("intent: all checks passed");
    return 0;
}
