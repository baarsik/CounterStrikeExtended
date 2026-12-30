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
#include "map/bsp.h"
#include "map_fixture.h"
#include "model.h"
#include "sights.h"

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

// The map of the made-up sights.
constexpr std::uint32_t RoomCrc = 0x12345678;

// What the made-up file knows of the room, as in made_up_file.
IntentMapSights MadeUpRoom(Random &random) {
    constexpr int Points = 40;
    constexpr int Cells = 8;
    constexpr int Levels = 2;
    const auto number = [&random](double scale, double middle) {
        return static_cast<double>(random.Uniform()) * scale + middle;
    };
    IntentMapSights room;
    room.crc = RoomCrc;
    for (IntentTeamSights &team : room.teams) {
        for (int point = 0; point < Points; point++) {
            for (const auto &[scale, middle] : { std::pair { 900.0, -450.0 }, { 900.0, -450.0 }, { 180.0, 20.0 },
                     { 3.0, 0.0 } }) {
                team.points.push_back(static_cast<float>(number(scale, middle)));
            }
        }

        for (int cell = 0; cell < Cells * Cells * Levels; cell++) {
            const int across = cell / Levels;
            team.cells.insert(team.cells.end(),
                { across / Cells - Cells / 2, across % Cells - Cells / 2, cell % Levels });
            for (int count = 0; count < SightSources * SightBinCount; count++) {
                team.counts.push_back(static_cast<std::uint8_t>(std::max(number(200.0, -180.0), 0.0)));
            }
        }
    }

    return room;
}

// Whether the second network of a made-up file tells how likely an enemy comes at all.
enum class Chance { Unknown, Told };

// As made_up_file in make_intent_table.py; mapless without the sights that one of version 4 has there.
std::vector<std::uint8_t> MadeUpFile(Random &random, std::uint32_t version = FirstHandFileVersion,
    Chance chance = Chance::Unknown, bool mapless = false) {
    static constexpr std::uint32_t Hidden = 8;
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

    LookUse use = MadeUpUse();
    if (chance == Chance::Told) {
        // An enemy comes only now and then, so that it shows.
        looks[1].layers.back().bias.back() -= StaysShort;
        use.sure = 1.0f;
    }

    IntentHand hand;
    if (version >= FirstHandFileVersion) {
        hand[0] = network(HandInputCount, RateBinCount);
        hand[1] = network(HandInputCount + RateBinCount, RateBinCount);
    }

    IntentSights sights;
    if (version >= FirstSightFileVersion && !mapless) {
        sights.use = { 0.5f, 0.5f, 200.0f, 2.0f, 12.0f, 8 };
        sights.watcher = network(IntentInputCount + SightInputCount, SightBinCount);
        sights.maps.push_back(MadeUpRoom(random));
    }

    return IntentFile(MadeUpLaw(), looks[0], looks[1], use, version, hand, sights);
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

// Checks the look after each decision against the table; featuresAt gives a decision's features, and known, if there
// are any, its sights. Returns how many looks were left, and in looks and enemies what the networks said last.
template <std::size_t Decisions, std::size_t Values, typename FeaturesAt>
int GoesAsTheTable(const IntentModel &model, const float (&table)[Decisions][Values], const FeaturesAt &featuresAt,
    IntentOutputs &looks, IntentOutputs &enemies, const std::vector<Sights> &known = {}) {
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
        const Sights *sights = known.empty() ? nullptr : &known[static_cast<std::size_t>(step)];
        const LookStep next = model.Advance(features, view, view, DecisionSeconds, settings, draws, state, sights);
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
void TestAsTheTool(std::uint32_t version, const float (&table)[Decisions][Values], Chance chance = Chance::Unknown) {
    Random random(1);
    const std::vector<std::uint8_t> file = MadeUpFile(random, version, chance, true);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    CHECK((model.Hand() != nullptr) == (version >= FirstHandFileVersion));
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

// The room of the map fixture and an eye a little west of its east wall.
struct EyeAtWall {
    EyeAtWall() {
        const std::vector<std::uint8_t> file = RoomMap();
        std::string error;
        CHECK(room.Load(file.data(), file.size(), error));
    }

    Bsp room;
    const Vec3 eye { RoomHalfWidth - 60.0f, 100.0f, 53.0f };
};

// A wall is before the eyes when something is nearer than 150 units in that direction, the floor too.
void TestSeesWall() {
    const EyeAtWall at;
    CHECK(SeesWall(at.room, at.eye, {}));
    CHECK(SeesWall(at.room, at.eye, { 45.0f, 0.0f }));
    CHECK(!SeesWall(at.room, at.eye, { 80.0f, 0.0f }));
    CHECK(!SeesWall(at.room, at.eye, { 180.0f, 0.0f }));
    CHECK(SeesWall(at.room, at.eye, { 180.0f, 45.0f }));
    CHECK(!SeesWall(at.room, at.eye, { 180.0f, -45.0f }));
    const Vec3 near(RoomHalfWidth - WallUnits + 1.0f, 100.0f, 53.0f);
    const Vec3 far(RoomHalfWidth - WallUnits - 1.0f, 100.0f, 53.0f);
    CHECK(SeesWall(at.room, near, {}) && !SeesWall(at.room, far, {}));
}

// Of looks that are drawn anywhere alike, with an enemy as likely anywhere, hardly one goes to a wall once walls count,
// also where the network of sights asks for them.
void TestLooksPastWalls() {
    constexpr float Often = 4.0f;
    constexpr float Second = 1.0f;
    constexpr int Looks = 1000;
    LookUse use;
    use.draws = 32;
    use.expect = 5.0f;
    std::vector<float> anywhere(IntentOutputCount, 0.0f);
    std::vector<float> leaves = anywhere;
    leaves[IntentOutputLeave] = Often;
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    const std::vector<std::uint8_t> file = IntentFile(law, ConstantIntent(leaves), ConstantIntent(anywhere), use);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    const EyeAtWall at;
    const WallsAround beside { &at.room, at.eye };
    const WallsAround middle { &at.room, Vec3(-250.0f, 250.0f, 128.0f) };
    const auto toWalls = [&](const WallsAround *walls) {
        Random random(3);
        int count = 0;
        for (int look = 0; look < Looks; look++) {
            LookState state = LookState::At({});
            CHECK(model.Advance({}, {}, {}, Second, {}, random, state, nullptr, walls).left);
            count += SeesWall(at.room, at.eye, state.target) ? 1 : 0;
        }

        return count;
    };
    const int before = toWalls(nullptr);
    CHECK(before > Looks / 4);
    CHECK(toWalls(&beside) < Looks / 100);
    // Where no wall is near, looks go where they went, to the last one.
    Random plain(5);
    Random open(5);
    LookState plainState = LookState::At({});
    LookState openState = LookState::At({});
    for (int look = 0; look < Looks; look++) {
        model.Advance({}, {}, {}, Second, {}, plain, plainState);
        const LookDirection level { plainState.target.yaw, plainState.target.pitch };
        model.Advance({}, {}, {}, Second, {}, open, openState, nullptr, &middle);
        if (SeesWall(at.room, middle.eye, level)) {
            break;
        }

        CHECK(plainState.target.yaw == openState.target.yaw && plainState.target.pitch == openState.target.pitch);
    }
}

// An enemy that is expected where the view is keeps it there, but not when a wall stands before it.
void TestLeavesWalls() {
    constexpr int Ahead = 18;
    constexpr float Middle = 5.0f;
    constexpr int Looks = 4000;
    LookUse use;
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    const std::vector<std::uint8_t> file = IntentFile(law, Goes(0, 0.0f), Goes(Ahead, 0.0f), use);
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    const EyeAtWall at;
    const auto left = [&](float yaw, const WallsAround *walls) {
        Random random(3);
        int count = 0;
        for (int look = 0; look < Looks; look++) {
            LookState state = LookState::At({ yaw, 0.0f });
            count += model.Advance({}, { yaw, 0.0f }, { yaw, 0.0f }, DecisionSeconds, {}, random, state, nullptr, walls)
                         .left ? 1 : 0;
        }

        return count;
    };
    const WallsAround walls { &at.room, at.eye };
    CHECK(left(Middle, &walls) > 2 * left(Middle, nullptr));
    CHECK(left(180.0f, &walls) == left(180.0f, nullptr));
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

// A hand for files of versions that have one.
IntentHand StillHand() {
    const std::vector<float> alike(RateBinCount, 0.0f);
    return { ConstantNetwork(HandInputCount, alike), ConstantNetwork(HandInputCount + RateBinCount, alike) };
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
    // Those of version 4 also say from which chance on enemies count in full; older ones have no place for it.
    const auto loadWithHand = [&law, &model](float sure) {
        LookUse other;
        other.sure = sure;
        const std::vector<std::uint8_t> file =
            IntentFile(law, Goes(0, 0.0f), Goes(0, 0.0f), other, FirstChanceFileVersion, StillHand());
        std::string error;
        return model.Load(file.data(), file.size(), error);
    };
    constexpr float Sure = 0.03f;
    CHECK(loadWithHand(Sure) && model.Use().sure == Sure);
    CHECK(!loadWithHand(-0.01f) && !model.Loaded());
    CHECK(!loadWithHand(1.01f) && !model.Loaded());
    use.sure = Sure;
    CHECK(load(use, FirstUseFileVersion, model) && model.Use().sure == 0.0f);
}

// How many of many looks that nobody would leave are left within a decision when an enemy is certain to come out at a
// place of the outputs. A candidate's lies so many degrees to the left and down. With sure one comes at all by an even
// chance.
int LeftForPlace(int place, float pull, float degrees, float duration, float sure = 0.0f,
    const WallsAround *walls = nullptr, float down = 0.0f) {
    constexpr float Never = -12.0f;
    constexpr int Looks = 2000;
    LookUse use;
    use.pull = pull;
    use.nearYaw = 5.0f;
    use.sure = sure;
    const IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    const std::vector<std::uint8_t> file = IntentFile(law, Goes(place, Never), Goes(place, 0.0f), use,
        sure > 0.0f ? FirstChanceFileVersion : FirstUseFileVersion, StillHand());
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    Features features {};
    if (place >= LookYawBinCount) {
        PutCandidate(features, place - LookYawBinCount, degrees, down);
    }

    Random random(3);
    int left = 0;
    for (int look = 0; look < Looks; look++) {
        LookState state = LookState::At({});
        state.elapsed = 1.0f;
        state.duration = duration;
        left += model.Advance(features, {}, {}, DecisionSeconds, {}, random, state, nullptr, walls).left ? 1 : 0;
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
        // As much when an enemy comes likely enough, and less when one hardly does: 2000 times 1 - exp(-6 / 32) are
        // 342.
        CHECK(pulled(LeftForPlace(place, Pull, 60.0f, Done, 0.4f)));
        const int half = LeftForPlace(place, Pull, 60.0f, Done, 1.0f);
        CHECK(half > 285 && half < 400);
    }

    // So does a bare direction, here 90 to 100 degrees to the left, but not the one the view is at the edge of.
    constexpr int Aside = 27;
    constexpr int Ahead = 17;
    CHECK(pulled(LeftForPlace(Aside, Pull, 0.0f, Done)));
    CHECK(LeftForPlace(Ahead, Pull, 0.0f, Done) == 0);
}

// Nor does a likelier place behind a wall next to the bot draw it, on a map whose sights the looks do not know.
void TestNoPullToWallsAnywhere() {
    constexpr float Pull = 12.0f;
    constexpr float Done = 0.5f;
    constexpr float Behind = 60.0f;
    constexpr float Free = 120.0f;
    constexpr float ToFloor = 45.0f;
    // Of 2000 looks, where a place without a wall draws 625.
    constexpr int Hardly = 40;
    constexpr int Often = 550;
    const EyeAtWall at;
    const WallsAround walls { &at.room, at.eye };
    for (int candidate = LookThreat; candidate < LookWay; candidate++) {
        const int place = LookYawBinCount + candidate;
        CHECK(LeftForPlace(place, Pull, Behind, Done) > Often);
        CHECK(LeftForPlace(place, Pull, Behind, Done, 0.0f, &walls) < Hardly);
        CHECK(LeftForPlace(place, Pull, Free, Done, 0.0f, &walls) == LeftForPlace(place, Pull, Free, Done));
        CHECK(LeftForPlace(place, Pull, Free, Done, 0.0f, &walls, ToFloor) < Hardly);
    }

    // Bare directions, 20 to 30 degrees to the left and 90 to 100.
    constexpr int BehindBin = 20;
    constexpr int FreeBin = 27;
    CHECK(LeftForPlace(BehindBin, Pull, 0.0f, Done) > Often);
    CHECK(LeftForPlace(BehindBin, Pull, 0.0f, Done, 0.0f, &walls) < Hardly);
    CHECK(LeftForPlace(FreeBin, Pull, 0.0f, Done, 0.0f, &walls) == LeftForPlace(FreeBin, Pull, 0.0f, Done));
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

// As sight_place in make_intent_table.py.
Sights SightsAt(const SightMap &map, const Bsp &bsp, int step) {
    constexpr float Turn = 0.31f;
    constexpr float EyeHeight = 17.0f;
    constexpr int StopEvery = 4;
    const float angle = Turn * static_cast<float>(step);
    const Vec3 origin(173.0f * std::cos(angle), 141.0f * std::sin(angle), 37.0f + 5.0f * static_cast<float>(step));
    const bool stops = step % StopEvery == StopEvery - 1;
    const Vec3 velocity = stops ? Vec3() : Vec3(-240.0f * std::sin(angle), 200.0f * std::cos(angle), 9.0f);
    return map.Look(bsp, step % 2, origin, origin + Vec3(0.0f, 0.0f, EyeHeight), velocity);
}

// What is known of a map and the looks that go by it, against tools/botbrain_sights.py and the class Looks. Whether
// the file tells the chance of an enemy or not, sights are the same.
template <std::size_t Decisions, std::size_t Values>
void TestSightsAsTheTool(const float (&table)[Decisions][Values], Chance chance) {
    Random random(1);
    const std::vector<std::uint8_t> file = MadeUpFile(random, IntentFileVersion, chance);
    IntentModel model;
    std::string error;
    Bsp bsp;
    const std::vector<std::uint8_t> room = RoomMap();
    CHECK(model.Load(file.data(), file.size(), error) && bsp.Load(room.data(), room.size(), error));
    CHECK(model.SightsOf(RoomCrc + 1) == nullptr);
    const SightMap *map = model.SightsOf(RoomCrc);
    CHECK(map != nullptr);
    if (map == nullptr) {
        return;
    }

    constexpr float Precision = 1e-3f;
    constexpr float PitchPart = 0.01f;
    constexpr float DegreesToRadians = 3.14159265358979f / 180.0f;
    // On another map the file is the one it would be without sights: with a chance still of version 4, else as of 3.
    Random same(1);
    const std::uint32_t version = chance == Chance::Told ? FirstChanceFileVersion : FirstHandFileVersion;
    const std::vector<std::uint8_t> without = MadeUpFile(same, version, chance, true);
    IntentModel sightless;
    CHECK(sightless.Load(without.data(), without.size(), error) && sightless.SightsOf(RoomCrc) == nullptr);
    CHECK(sightless.Use().sure == model.Use().sure && (model.Use().sure > 0.0f) == (chance == Chance::Told));
    std::array<Random, 2> draws = { Random(2), Random(2) };
    std::array<LookState, 2> states = { LookState::At(LookDirection()), LookState::At(LookDirection()) };
    for (int step = 0; step < static_cast<int>(Decisions); step++) {
        const LookDirection view = states[0].target;
        CHECK(model.Advance(Features {}, view, view, DecisionSeconds, {}, draws[0], states[0]).left
            == sightless.Advance(Features {}, view, view, DecisionSeconds, {}, draws[1], states[1]).left);
        CHECK(states[0].target.yaw == states[1].target.yaw && states[0].target.pitch == states[1].target.pitch);
    }

    // Asked twice, as the second time what is in sight is remembered.
    for (int time = 0; time < 2; time++) {
        int step = 0;
        for (const auto &wanted : WantedSights) {
            const Sights sights = SightsAt(*map, bsp, step++);
            std::vector<float> told;
            for (int ring = 0; ring < SightRingCount; ring++) {
                const float *values = sights.rings.data() + ring * SightRingInputs;
                float along = 0.0f;
                float across = 0.0f;
                for (int bin = 0; bin < SightBinCount; bin++) {
                    const float yaw = (static_cast<float>(bin) + 0.5f) * SightBinDegrees - 180.0f;
                    along += values[bin] * std::cos(yaw * DegreesToRadians);
                    across += values[bin] * std::sin(yaw * DegreesToRadians);
                }

                told.insert(told.end(), { along, across, values[SightBinCount] });
            }

            float weight = 0.0f;
            float pitch = 0.0f;
            for (std::size_t bin = 0; bin < SightBinCount; bin++) {
                weight += sights.weight[bin];
                pitch += sights.pitch[bin] * PitchPart;
            }

            told.insert(told.end(), { weight, pitch });
            CHECK(told.size() == std::size(wanted));
            for (std::size_t index = 0; index < std::min(told.size(), std::size(wanted)); index++) {
                CHECK(std::fabs(told[index] - wanted[index]) < Precision);
            }
        }
    }

    Features base {};
    for (float &value : base) {
        value = random.Uniform();
    }

    std::vector<Sights> known;
    for (int step = 0; step < static_cast<int>(Decisions); step++) {
        known.push_back(SightsAt(*map, bsp, step));
    }

    IntentOutputs looks {};
    IntentOutputs enemies {};
    const auto featuresAt = [&base](int step) { return MadeUpFeatures(base, step); };
    const int left = GoesAsTheTable(model, table, featuresAt, looks, enemies, known);
    constexpr int Several = 4;
    CHECK(left >= Several);
}

// A map with one place from which enemies came into sight, to the left of the view, and these points for both teams.
IntentMapSights KnownRoom(const std::vector<float> &points) {
    constexpr std::uint8_t Often = 200;
    constexpr int SightBin = 54;
    IntentMapSights room;
    room.crc = RoomCrc;
    for (IntentTeamSights &team : room.teams) {
        team.points = points;
        team.cells = { 0, 1, 0 };
        team.counts.assign(SightSources * SightBinCount, 0);
        team.counts[SightBin] = Often;
    }

    return room;
}

// How likely an enemy comes into sight at all, as the logit of the second network, and from which chance on it counts
// in full.
struct Coming {
    float logit = 0.0f;
    float sure = 0.0f;
};

// A file with this map and a network of sights that expects enemies where the ring of this number says; looks are left
// by this chance a second (its logarithm).
std::vector<std::uint8_t> SightFile(int ring, float leave, const SightUse &use, const IntentMapSights &room,
    const Coming &coming = {}) {
    constexpr float Steep = 200.0f;
    IntentSights sights;
    sights.use = use;
    sights.watcher = ConstantNetwork(IntentInputCount + SightInputCount, std::vector<float>(SightBinCount, 0.0f));
    for (int bin = 0; bin < SightBinCount; bin++) {
        const int input = IntentInputCount + ring * SightRingInputs + bin;
        sights.watcher.layers[0].weights[static_cast<std::size_t>(bin * (IntentInputCount + SightInputCount) + input)] =
            Steep;
    }

    sights.maps.push_back(room);
    std::vector<float> looks(IntentOutputCount, 0.0f);
    looks[IntentOutputLeave] = leave;
    std::vector<float> enemies(IntentOutputCount, 0.0f);
    enemies[IntentOutputChance] = coming.logit;
    LookUse looked;
    looked.sure = coming.sure;
    return IntentFile(MadeUpLaw(), ConstantIntent(looks), ConstantIntent(enemies), looked, IntentFileVersion,
        StillHand(), sights);
}

// The same with one point.
std::vector<std::uint8_t> OneSightFile(int ring, float leave, const SightUse &use, const Vec3 &point,
    const Coming &coming = {}) {
    return SightFile(ring, leave, use, KnownRoom({ point.x, point.y, point.z, 1.0f }), coming);
}

// Looks go where enemies came into sight before, and to where the next step lets a bot see, unless no enemy comes.
void TestLooksGoToSights() {
    constexpr float Often = 3.0f;
    constexpr int Tries = 200;
    Bsp bsp;
    std::string error;
    const std::vector<std::uint8_t> room = RoomMap();
    CHECK(bsp.Load(room.data(), room.size(), error));
    // West of the pillar, which hides the point to the east until a step to the north.
    const Vec3 origin(-60.0f, 40.0f, 37.0f);
    const Vec3 eye = origin + Vec3(0.0f, 0.0f, 17.0f);
    const Vec3 north(0.0f, 250.0f, 0.0f);
    const Vec3 point(300.0f, -60.0f, 100.0f);
    constexpr float Sure = 0.01f;
    constexpr Coming Never { -30.0f, Sure };
    constexpr Coming Likely { 0.0f, Sure };
    struct {
        int ring;
        Vec3 velocity;
        float yaw;
        Coming coming;
    } const cases[] = { { SightPeople, Vec3(), 92.5f, {} }, { SightOpensSoon, north, -23.0f, {} },
        { SightPeople, Vec3(), 92.5f, Likely }, { SightPeople, Vec3(), 92.5f, Never } };
    for (const auto &wanted : cases) {
        const SightUse use { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 8 };
        const std::vector<std::uint8_t> file = OneSightFile(wanted.ring, Often, use, point, wanted.coming);
        IntentModel model;
        CHECK(model.Load(file.data(), file.size(), error));
        const SightMap *map = model.SightsOf(RoomCrc);
        CHECK(map != nullptr);
        if (map == nullptr) {
            return;
        }

        const Sights sights = map->Look(bsp, 0, origin, eye, wanted.velocity);
        const float *soon = sights.rings.data() + SightOpensSoon * SightRingInputs;
        const bool opens = wanted.velocity.y > 0.0f;
        CHECK((soon[SightBinCount] > 0.0f) == opens);
        CHECK(sights.rings[SightOpen * SightRingInputs + SightBinCount] == 0.0f);
        int left = 0;
        int there = 0;
        Random random(3);
        for (int index = 0; index < Tries; index++) {
            const LookDirection view { 30.0f, 0.0f };
            LookState state = LookState::At(view);
            if (!model.Advance(Features {}, view, view, DecisionSeconds, {}, random, state, &sights).left) {
                continue;
            }

            left++;
            const bool near = std::fabs(state.target.yaw - wanted.yaw) < SightBinDegrees;
            // At the height of the chest of who stands there, if anyone does.
            constexpr float BelowHead = 10.0f;
            const float down = -std::atan2(point.z - BelowHead - eye.z, 370.0f) * 180.0f / 3.14159265f;
            there += near && (!opens || std::fabs(state.target.pitch - down) < 2.0f) ? 1 : 0;
        }

        CHECK(left > 20);
        // People, who are then all there is to go by, look anywhere alike here.
        CHECK(wanted.coming.logit == Never.logit ? there * 5 <= left : there * 10 >= left * 9);
    }
}

// A place where enemies often came into sight draws the view away, but not when a wall stands between.
void TestNoPullToWalls() {
    constexpr float Never = -12.0f;
    constexpr int Tries = 1000;
    const EyeAtWall at;
    const Vec3 origin(-60.0f, 40.0f, 37.0f);
    // The place lies at 92.5 degrees, to the north.
    const SightUse use { 1.0f, 0.0f, 0.0f, 1.0f, 48.0f, 8 };
    const std::vector<std::uint8_t> file = OneSightFile(SightPeople, Never, use, Vec3(300.0f, -60.0f, 100.0f));
    IntentModel model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
    const SightMap *map = model.SightsOf(RoomCrc);
    CHECK(map != nullptr);
    if (map == nullptr) {
        return;
    }

    const Sights sights = map->Look(at.room, 0, origin, origin + Vec3(0.0f, 0.0f, 17.0f), {});
    const auto left = [&](const WallsAround *walls) {
        Random random(3);
        int count = 0;
        for (int index = 0; index < Tries; index++) {
            const LookDirection view { 180.0f, 0.0f };
            LookState state = LookState::At(view);
            count += model.Advance({}, view, view, DecisionSeconds, {}, random, state, &sights, walls).left ? 1 : 0;
        }

        return count;
    };
    const WallsAround north { &at.room, Vec3(0.0f, RoomHalfWidth - 60.0f, 53.0f) };
    const WallsAround open { &at.room, Vec3(-250.0f, 0.0f, 53.0f) };
    const int drawn = left(nullptr);
    CHECK(drawn > Tries / 2);
    CHECK(left(&north) < drawn / 5);
    CHECK(left(&open) == drawn);
}

// Whether a map's one point is told of as in sight, or as coming into sight after either time.
struct Told {
    bool open = false;
    bool soon = false;
    bool later = false;

    bool operator==(const Told &other) const {
        return open == other.open && soon == other.soon && later == other.later;
    }
};

Told TellOf(const SightMap &map, const Bsp &bsp, const Vec3 &eye, const Vec3 &velocity) {
    const Sights sights = map.Look(bsp, 0, eye, eye, velocity);
    const auto told = [&sights](int ring) {
        return sights.rings[static_cast<std::size_t>(ring * SightRingInputs + SightBinCount)] > 0.0f;
    };
    return { told(SightOpen), told(SightOpensSoon), told(SightOpensLater) };
}

// A step into a wall lets nobody see what is behind it: half of it counts if the way there is free, else none.
void TestNoStepThroughWalls() {
    constexpr float EyeZ = 48.0f;
    constexpr float RunSpeed = 250.0f;
    const struct {
        Vec3 point;
        Vec3 eye;
        Vec3 velocity;
        Told told;
    } cases[] = {
        // Half a second to the east ends beyond the pillar, in sight of what it hides, and half of that within it.
        { Vec3(300.0f, -20.0f, EyeZ), Vec3(-64.0f, 0.0f, EyeZ), Vec3(RunSpeed, 0.0f, 0.0f), Told() },
        // The same step beside the pillar.
        { Vec3(300.0f, -20.0f, EyeZ), Vec3(-64.0f, 48.0f, EyeZ), Vec3(RunSpeed, 0.0f, 0.0f), { false, true, false } },
        // Half a second to the north ends beyond the room, half of that just where the pillar hides the point no more.
        { Vec3(123.0f, -400.0f, EyeZ), Vec3(-64.0f, 432.0f, EyeZ), Vec3(0.0f, RunSpeed, 0.0f),
            { false, false, true } },
    };
    Bsp bsp;
    std::string error;
    const std::vector<std::uint8_t> room = RoomMap();
    CHECK(bsp.Load(room.data(), room.size(), error));
    for (const auto &wanted : cases) {
        const std::vector<std::uint8_t> file = OneSightFile(SightOpen, 0.0f, SightUse(), wanted.point);
        IntentModel model;
        CHECK(model.Load(file.data(), file.size(), error));
        CHECK(TellOf(*model.SightsOf(RoomCrc), bsp, wanted.eye, wanted.velocity) == wanted.told);
    }
}

// What is in sight from a place is remembered by the height of the eye too: over a low wall a player that stands sees
// what one that ducks does not.
void TestSightsFromTwoHeights() {
    constexpr float WallTop = 42.0f;
    constexpr float StandingEyeZ = 53.0f;
    constexpr float DuckedEyeZ = 30.0f;
    const Vec3 point(200.0f, 100.0f, 60.0f);
    const TestBrush lowWall { { -76.0f, -RoomHalfWidth, 0.0f }, { -68.0f, RoomHalfWidth, WallTop }, "func_wall", "" };
    Bsp bsp;
    std::string error;
    const std::vector<std::uint8_t> room = BoxesMap({}, { lowWall });
    CHECK(bsp.Load(room.data(), room.size(), error));
    const std::vector<std::uint8_t> file = OneSightFile(SightOpen, 0.0f, SightUse(), point);
    for (const bool standsFirst : { true, false }) {
        IntentModel model;
        CHECK(model.Load(file.data(), file.size(), error));
        for (const bool stands : { standsFirst, !standsFirst, standsFirst }) {
            const Vec3 eye(-96.0f, 100.0f, stands ? StandingEyeZ : DuckedEyeZ);
            CHECK(TellOf(*model.SightsOf(RoomCrc), bsp, eye, Vec3()).open == stands);
        }
    }
}

// A look is drawn to where an enemy is likelier to come into sight once it has lasted a while, and less if that is far
// off or if hardly any enemy comes.
void TestDrawnElsewhere() {
    constexpr float Seldom = -12.0f;
    constexpr float Pull = 24.0f;
    constexpr float SightYaw = 92.5f;
    constexpr int Tries = 4000;
    const Vec3 origin(-60.0f, 120.0f, 37.0f);
    Bsp bsp;
    std::string error;
    const std::vector<std::uint8_t> room = RoomMap();
    CHECK(bsp.Load(room.data(), room.size(), error));
    const auto left = [&](float patience, float age, float yaw, float reach = 0.0f, const Coming &coming = {}) {
        const SightUse use { 0.5f, patience, reach, 1.0f, Pull, 8 };
        const std::vector<std::uint8_t> file = OneSightFile(SightPeople, Seldom, use, Vec3(300.0f, 0.0f, 40.0f),
            coming);
        IntentModel model;
        CHECK(model.Load(file.data(), file.size(), error));
        const Sights sights = model.SightsOf(RoomCrc)->Look(bsp, 0, origin, origin + Vec3(0.0f, 0.0f, 17.0f), Vec3());
        int count = 0;
        Random random(5);
        for (int index = 0; index < Tries; index++) {
            const LookDirection view { yaw, 0.0f };
            LookState state = LookState::At(view);
            state.age = age;
            count += model.Advance(Features {}, view, view, DecisionSeconds, {}, random, state, &sights).left ? 1 : 0;
        }

        return count;
    };
    // One minus e to the power of minus 24 in 32.
    constexpr float Usual = 0.5276f * Tries;
    constexpr float Slack = 0.04f * Tries;
    constexpr float Patience = 0.4f;
    CHECK(std::fabs(static_cast<float>(left(0.0f, 0.0f, 0.0f)) - Usual) < Slack);
    CHECK(left(0.0f, 0.0f, SightYaw) == 0);
    CHECK(left(Patience, 0.0f, 0.0f) == 0);
    CHECK(std::fabs(static_cast<float>(left(Patience, 4.0f, 0.0f)) - Usual) < Slack);
    // A place as far as its reach draws a look by a third as much: one minus e to the power of minus 24 / 32 / e.
    constexpr float FarOff = 0.2411f * Tries;
    CHECK(std::fabs(static_cast<float>(left(0.0f, 0.0f, 0.0f, SightYaw)) - FarOff) < Slack);
    // It draws in full from the chance on that the file names, here an even one, by half at half of that: one minus e
    // to the power of minus 12 / 32. It draws not at all when nobody comes.
    constexpr float Even = 0.5f;
    constexpr float Halved = 0.3127f * Tries;
    CHECK(std::fabs(static_cast<float>(left(0.0f, 0.0f, 0.0f, 0.0f, { 0.0f, Even })) - Usual) < Slack);
    CHECK(std::fabs(static_cast<float>(left(0.0f, 0.0f, 0.0f, 0.0f, { 0.0f, 1.0f })) - Halved) < Slack);
    CHECK(left(0.0f, 0.0f, 0.0f, 0.0f, { -30.0f, Even }) == 0);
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
    constexpr std::size_t Mean = Use + FirstLookUseCount * sizeof(float);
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

    // One of version 4 may tell the chance of an enemy without sights and the other way round, and says which: a file
    // of version 3 that only calls itself one of 4 is refused, as is one that leaves the number of its maps out.
    Random third(1);
    const std::vector<std::uint8_t> mapless = MadeUpFile(third, IntentFileVersion, Chance::Told, true);
    CHECK(!refuses(mapless));
    CHECK(mapless.size() == whole.size() + sizeof(float) + sizeof(std::uint32_t));
    CHECK(refuses(std::vector<std::uint8_t>(mapless.begin(), mapless.end() - sizeof(std::uint32_t))));
    std::vector<std::uint8_t> newer = whole;
    PutU32(newer, sizeof(std::uint64_t), IntentFileVersion);
    CHECK(refuses(newer));

    // Sights: cut short, impossible settings, too many maps or points, and a file that says it has none.
    Random another(1);
    const std::vector<std::uint8_t> sighted = MadeUpFile(another, IntentFileVersion);
    CHECK(!refuses(sighted));
    const std::size_t settings = mapless.size();
    for (const std::uint32_t maps : { 0u, 2u, 0xFFFFFFFFu }) {
        std::vector<std::uint8_t> other = sighted;
        PutU32(other, settings - sizeof(std::uint32_t), maps);
        CHECK(refuses(other));
    }

    // As many maps as a file may have, and one more, all of them whole: the others know nothing.
    constexpr std::uint32_t MostMaps = 256;
    constexpr std::size_t EmptyMapBytes = 5 * sizeof(std::uint32_t);
    for (const std::uint32_t maps : { MostMaps, MostMaps + 1 }) {
        std::vector<std::uint8_t> other = sighted;
        PutU32(other, settings - sizeof(std::uint32_t), maps);
        other.resize(other.size() + (maps - 1) * EmptyMapBytes, 0);
        CHECK(refuses(other) == (maps > MostMaps));
    }

    for (std::size_t size = settings; size < sighted.size(); size += Stride) {
        CHECK(refuses(std::vector<std::uint8_t>(sighted.begin(), sighted.begin() + static_cast<std::ptrdiff_t>(size))));
    }

    CHECK(refuses(std::vector<std::uint8_t>(sighted.begin(), sighted.end() - 1)));
    for (const float value : { -0.5f, 101.0f, std::numeric_limits<float>::quiet_NaN() }) {
        for (const std::size_t offset : { settings, settings + sizeof(float), settings + 5 * sizeof(float) }) {
            std::vector<std::uint8_t> other = sighted;
            PutF32(other, offset, value);
            CHECK(refuses(other));
        }
    }

    constexpr std::size_t CellBytes = 3 * sizeof(std::uint32_t) + SightSources * SightBinCount;
    constexpr std::size_t TeamBytes = 2 * sizeof(std::uint32_t) + 40 * 4 * sizeof(float) + 128 * CellBytes;
    const std::size_t lastTeam = sighted.size() - TeamBytes;
    for (const std::uint32_t points : { 41u, 257u, 0xFFFFFFFFu }) {
        std::vector<std::uint8_t> other = sighted;
        PutU32(other, lastTeam, points);
        CHECK(refuses(other));
    }

    // Files that are whole but for a weight below 0 or a point more than fits.
    static constexpr std::size_t PointValues = 4;
    const auto knowing = [](std::size_t points, float lastWeight) {
        std::vector<float> values(points * PointValues, 1.0f);
        values.back() = lastWeight;
        return SightFile(SightOpen, 0.0f, SightUse(), KnownRoom(values));
    };
    CHECK(!refuses(knowing(SightMap::MaxPoints, 0.0f)));
    CHECK(refuses(knowing(SightMap::MaxPoints + 1, 0.0f)));
    CHECK(refuses(knowing(1, -1.0f)));

    std::vector<std::uint8_t> sightless = sighted;
    PutU32(sightless, sizeof(std::uint64_t), FirstHandFileVersion);
    CHECK(refuses(sightless));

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
    TestAsTheTool(FirstChanceFileVersion, WantedChanceLooks, Chance::Told);
    TestHandAsTheTool();
    TestSpeedBetween();
    TestSightsAsTheTool(WantedSightLooks, Chance::Unknown);
    TestSightsAsTheTool(WantedChanceSightLooks, Chance::Told);
    TestLooksGoToSights();
    TestNoPullToWalls();
    TestNoStepThroughWalls();
    TestSightsFromTwoHeights();
    TestDrawnElsewhere();
    TestPlacesAsTheTool();
    TestUse();
    TestPull();
    TestNoPullToWallsAnywhere();
    TestHeights();
    TestOwnHeight();
    TestNarrowWindow();
    TestSeesWall();
    TestLooksPastWalls();
    TestLeavesWalls();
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
