// Held looks: that they go as in tools/botbrain_intent.py, whose results for
// the same networks, features and random numbers intent_table.h holds, and that a broken
// file of them is refused.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "features.h"
#include "half.h"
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

// As made_up_file in make_intent_table.py.
std::vector<std::uint8_t> MadeUpFile(Random &random) {
    constexpr std::uint32_t Hidden = 8;
    constexpr float StaysShort = 3.0f;
    const auto values = [&random](std::size_t count, float scale, float middle = 0.0f) {
        std::vector<float> list(count);
        for (float &value : list) {
            value = (random.Uniform() - 0.5f) * scale + middle;
        }

        return list;
    };
    std::array<IntentNetwork, 2> networks;
    for (IntentNetwork &network : networks) {
        network.mean = values(IntentInputCount, 0.2f);
        network.scale = values(IntentInputCount, 1.0f, 1.0f);
        IntentLayer hidden { IntentInputCount, Hidden, {}, {} };
        hidden.weights = values(static_cast<std::size_t>(IntentInputCount) * Hidden, 0.2f);
        hidden.bias = values(Hidden, 1.0f);
        IntentLayer last { Hidden, IntentOutputCount, {}, {} };
        last.weights = values(static_cast<std::size_t>(IntentOutputCount) * Hidden, 2.0f);
        last.bias = values(IntentOutputCount, 2.0f);
        last.bias.back() += StaysShort;
        network.layers = { hidden, last };
    }

    return IntentFile({ 0.02f, 0.25f, -3.0f, -0.4f, -0.3f, -0.2f, -0.1f, 0.0f, 0.1f, 0.2f, 0.3f, 0.4f }, networks[0],
        networks[1]);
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

void TestAsTheTool() {
    Random random(1);
    const std::vector<std::uint8_t> file = MadeUpFile(random);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    if (!model.Loaded()) {
        return;
    }

    Features base {};
    for (float &value : base) {
        value = random.Uniform();
    }

    LookSettings settings;
    settings.publicStyle = true;
    Random draws(2);
    LookDirection view { 170.0f, 5.0f };
    LookState state = LookState::At(view);
    IntentOutputs looks {};
    IntentOutputs enemies {};
    int left = 0;
    int step = 0;
    for (const auto &wanted : WantedLooks) {
        const Features features = MadeUpFeatures(base, step);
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

    constexpr int Several = 5;
    CHECK(left >= Several);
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
    constexpr std::size_t Mean = Law + (3 + LookTurnBinCount - 1) * sizeof(float);
    constexpr std::size_t LayerCount = Mean + 2 * IntentInputCount * sizeof(float);
    constexpr std::size_t Inputs = LayerCount + sizeof(std::uint32_t);
    constexpr std::size_t Outputs = Inputs + sizeof(std::uint32_t);
    constexpr std::size_t Weights = Outputs + sizeof(std::uint32_t);
    for (const std::size_t offset : { Law, Mean, Weights }) {
        for (const float value : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
            std::vector<std::uint8_t> other = whole;
            PutF32(other, offset, value);
            CHECK(refuses(other));
        }
    }

    for (const std::size_t offset : { LayerCount, Inputs, Outputs }) {
        for (const std::uint32_t value : { 0u, 1u, 5000u, 0xFFFFFFFFu }) {
            std::vector<std::uint8_t> other = whole;
            PutU32(other, offset, value);
            CHECK(refuses(other));
        }
    }

    // A model that read a good file is empty after a bad one.
    IntentModel model;
    std::string error;
    CHECK(model.Load(whole.data(), whole.size(), error));
    CHECK(!model.Load(whole.data(), whole.size() - 1, error) && !model.Loaded());
}

} // namespace

int main() {
    TestAsTheTool();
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
