// Where bots stop and where they look as they stand: the files that tell it, the odds they shift, and the bots that go
// by them.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "bot.h"
#include "intent_fixture.h"
#include "map_fixture.h"
#include "model.h"
#include "stops.h"
#include "world.h"

namespace {

using namespace botbrain_fixture;
using namespace cse::botbrain;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "stops_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

using Factors = std::array<float, 2 * StopAges * StopClasses>;

constexpr int Forward = MoveNone + 1;
// Of beginning under cover, between and in the open, first from 10 s and then from 30 s on, and of leaving.
constexpr Factors DifferentFactors = { 1.75f, 1.0f, 0.5f, 1.25f, 0.75f, 0.625f, 0.5f, 1.125f, 2.0f, 0.25f, 1.5f, 4.0f };

void SetU32(std::vector<std::uint8_t> &file, std::size_t offset, std::uint32_t value) {
    std::memcpy(file.data() + offset, &value, sizeof(value));
}

std::vector<std::uint8_t> StopsFile(const Factors &factors) {
    std::vector<std::uint8_t> file(StopHeaderBytes, 0);
    std::memcpy(file.data(), "BBSTOPS", 8);
    SetU32(file, 8, StopFileVersion);
    SetU32(file, 12, StopAges);
    SetU32(file, 16, StopClasses);
    for (const float factor : factors) {
        PutF32(file, factor);
    }

    return file;
}

Factors AllOf(float factor) {
    Factors factors {};
    factors.fill(factor);
    return factors;
}

// A grid of 4 by 2 by 1 cells whose first is at -200, 0 and 0. Up to 10 enemy places a cell is covered, over 20 open.
constexpr std::uint32_t Columns = 4;
constexpr std::uint32_t Rows = 2;
constexpr std::uint8_t Unseen = 255;
constexpr std::array<std::uint8_t, 16> Seen = {
    0, 10, 11, 20, 21, 254, Unseen, 5,             // terrorists
    30, 30, 30, 30, 30, 30, 30, Unseen,            // the others
};

std::vector<std::uint8_t> OpenFile(std::uint32_t crc) {
    std::vector<std::uint8_t> file(OpenHeaderBytes, 0);
    std::memcpy(file.data(), "BBOPENPL", 8);
    const std::array<std::uint32_t, 14> fields = { OpenFileVersion, crc, OpenEnemyPlaces, OpenCellUnits,
        OpenCellHeight, static_cast<std::uint32_t>(-2), 0, 0, Columns, Rows, 1, 10, 20, 60 };
    for (std::size_t index = 0; index < fields.size(); index++) {
        SetU32(file, 8 + 4 * index, fields[index]);
    }

    file.insert(file.end(), Seen.begin(), Seen.end());
    return file;
}

void TestOpenPlaces() {
    constexpr std::uint32_t Crc = 0x1234;
    const std::vector<std::uint8_t> file = OpenFile(Crc);
    OpenPlaces places;
    std::string error;
    CHECK(places.ClassAt(BB_TEAM_TERRORIST, Vec3(-150.0f, 50.0f, 10.0f)) == StopUnknown);
    CHECK(places.Load(file.data(), file.size(), Crc, error));
    // Along x, then along y.
    const std::array<StopClass, 8> expected = { StopCovered, StopCovered, StopBetween, StopBetween, StopOpen, StopOpen,
        StopUnknown, StopCovered };
    for (std::size_t cell = 0; cell < expected.size(); cell++) {
        const Vec3 feet(-150.0f + 100.0f * static_cast<float>(cell % Columns),
            50.0f + 100.0f * static_cast<float>(cell / Columns), 0.0f);
        CHECK(places.ClassAt(BB_TEAM_TERRORIST, feet) == expected[cell]);
        CHECK(places.ClassAt(BB_TEAM_CT, feet) == (cell == 7 ? StopUnknown : StopOpen));
        CHECK(places.ClassAt(0, feet) == StopUnknown);
    }

    // The borders of the grid, and beyond them.
    CHECK(places.ClassAt(BB_TEAM_TERRORIST, Vec3(-200.0f, 0.0f, 89.9f)) == StopCovered);
    for (const Vec3 &outside : { Vec3(-200.1f, 0.0f, 0.0f), Vec3(200.0f, 0.0f, 0.0f), Vec3(0.0f, -0.1f, 0.0f),
             Vec3(0.0f, 200.0f, 0.0f), Vec3(0.0f, 0.0f, -0.1f), Vec3(0.0f, 0.0f, 90.0f), Vec3(1.0e30f, 0.0f, 0.0f),
             Vec3(0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f) }) {
        CHECK(places.ClassAt(BB_TEAM_TERRORIST, outside) == StopUnknown);
    }

    // Each of these fields wrong, and then another map, sizes and none at all.
    struct Wrong {
        std::size_t offset;
        std::uint32_t value;
    };
    constexpr Wrong WrongFields[] = { { 0, 0 }, { 8, 2 }, { 12, Crc + 1 }, { 16, 299 }, { 20, 99 }, { 24, 91 },
        { 28, 0x7FFFFFFF }, { 40, 0 }, { 40, 1025 }, { 44, 0xFFFFFFFF }, { 48, 2 }, { 52, 20 }, { 56, 255 } };
    for (const Wrong &wrong : WrongFields) {
        CHECK(places.Load(file.data(), file.size(), Crc, error));
        std::vector<std::uint8_t> broken = file;
        SetU32(broken, wrong.offset, wrong.value);
        error.clear();
        CHECK(!places.Load(broken.data(), broken.size(), Crc, error) && !error.empty() && !places.Loaded());
    }

    for (const std::size_t size : { std::size_t { 0 }, std::size_t { 8 }, OpenHeaderBytes, file.size() - 1 }) {
        CHECK(!places.Load(file.data(), size, Crc, error) && !places.Loaded());
    }

    std::vector<std::uint8_t> longer = file;
    longer.push_back(0);
    CHECK(!places.Load(longer.data(), longer.size(), Crc, error) && !places.Load(nullptr, 0, Crc, error));
}

void TestStopTable() {
    const std::vector<std::uint8_t> file = StopsFile(DifferentFactors);
    StopTable stops;
    std::string error;
    const auto same = [&stops](StopClass place, float seconds, float begin, float leave) {
        const StopFactors factors = stops.At(place, seconds);
        return factors.begin == begin && factors.leave == leave;
    };
    CHECK(same(StopCovered, 15.0f, 1.0f, 1.0f));
    CHECK(stops.Load(file.data(), file.size(), error));
    CHECK(same(StopCovered, 10.0f, 1.75f, 0.5f) && same(StopBetween, 20.0f, 1.0f, 1.125f));
    CHECK(same(StopOpen, 29.9f, 0.5f, 2.0f) && same(StopCovered, 30.0f, 1.25f, 0.25f));
    CHECK(same(StopBetween, 99.0f, 0.75f, 1.5f) && same(StopOpen, 1.0e6f, 0.625f, 4.0f));
    // As learned in the first 10 s, in a round nobody knows the age of, and where nobody was.
    CHECK(same(StopCovered, 9.9f, 1.0f, 1.0f) && same(StopCovered, -1.0f, 1.0f, 1.0f));
    CHECK(same(StopCovered, std::numeric_limits<float>::quiet_NaN(), 1.0f, 1.0f));
    CHECK(same(StopUnknown, 50.0f, 1.0f, 1.0f));
    for (const float factor : { 0.2f, 4.1f, 0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(),
             std::numeric_limits<float>::infinity() }) {
        Factors factors = DifferentFactors;
        factors.back() = factor;
        const std::vector<std::uint8_t> broken = StopsFile(factors);
        CHECK(!stops.Load(broken.data(), broken.size(), error) && same(StopCovered, 15.0f, 1.0f, 1.0f));
    }

    for (const std::size_t offset : { 0, 8, 12, 16 }) {
        std::vector<std::uint8_t> broken = file;
        broken[offset]++;
        CHECK(!stops.Load(broken.data(), broken.size(), error) && !stops.Loaded());
    }

    for (const std::size_t size : { std::size_t { 0 }, StopHeaderBytes, file.size() - 1 }) {
        CHECK(!stops.Load(file.data(), size, error));
    }
}

bool SameAction(const Action &left, const Action &right) {
    return left.yawRate == right.yawRate && left.pitchRate == right.pitchRate && left.forward == right.forward
        && left.side == right.side && left.walk == right.walk && left.buttons == right.buttons;
}

// Of many draws from even odds after an action, the shares that hold no movement key.
float StandingShare(const Action &previous, const Bias &bias) {
    constexpr int Draws = 40000;
    Random random(7);
    const Outputs even {};
    int standing = 0;
    for (int draw = 0; draw < Draws; draw++) {
        const Action action = SampleAction(even, random, ModelTemperature, &previous, bias);
        standing += action.forward == MoveNone && action.side == MoveNone ? 1 : 0;
    }

    return static_cast<float>(standing) / static_cast<float>(Draws);
}

void TestOddsOfStops() {
    // Five standard errors of the share of so many draws.
    static constexpr float Tolerance = 0.012f;
    const auto near = [](float left, float right) { return std::fabs(left - right) < Tolerance; };
    Action still;
    Action forward;
    forward.forward = Forward;
    Action side;
    side.side = Forward;
    Action both = forward;
    both.side = Forward;
    // With even odds each key is let go of once in three.
    constexpr float AsLearned = 1.0f / 9.0f;
    Bias bias;
    bias.stopBegin = 2.0f;
    // The odds of the key that ends the way double, 2 in 4.
    CHECK(near(StandingShare(forward, bias), 1.0f / 6.0f));
    CHECK(near(StandingShare(side, bias), 1.0f / 6.0f));
    CHECK(near(StandingShare(both, bias), 1.0f / 6.0f));
    CHECK(near(StandingShare(still, bias), AsLearned));
    bias.stopBegin = 0.5f;
    CHECK(near(StandingShare(forward, bias), 1.0f / 15.0f));
    // One that stands and presses with doubled odds stays so 1 in 5 for each key.
    bias = Bias();
    bias.stopLeave = 2.0f;
    CHECK(near(StandingShare(still, bias), 1.0f / 25.0f));
    CHECK(near(StandingShare(forward, bias), AsLearned) && near(StandingShare(side, bias), AsLearned));
    bias.stopLeave = 0.5f;
    CHECK(near(StandingShare(still, bias), 1.0f / 4.0f));

    // What a learner is told is what was drawn from, and factors of 1 change nothing, nor the numbers drawn.
    for (const Action &previous : { still, forward, side, both }) {
        for (std::uint64_t seed = 0; seed < 200; seed++) {
            Outputs outputs {};
            Random values(seed);
            for (float &output : outputs) {
                output = 2.0f * values.Uniform() - 1.0f;
            }

            Random plain(seed);
            Random shifted(seed);
            Draw plainDraw;
            Draw draw;
            bias = Bias();
            const Action expected = SampleAction(outputs, plain, ModelTemperature, &previous, Bias(), &plainDraw);
            CHECK(SameAction(expected, SampleAction(outputs, shifted, ModelTemperature, &previous, bias, &draw)));
            CHECK(draw.logits == plainDraw.logits && plain.Next() == shifted.Next());

            Random again(seed);
            Random biased(seed);
            bias.stopBegin = 3.0f;
            bias.stopLeave = 0.25f;
            const Action action = SampleAction(outputs, biased, ModelTemperature, &previous, bias, &draw);
            CHECK(SameAction(action, SampleAction(draw.logits, again, ModelTemperature, &previous)));
        }
    }
}

// A model whose every output is 0 but for these.
std::vector<std::uint8_t> EvenModel() {
    std::vector<std::uint8_t> file(ModelHeaderBytes, 0);
    std::memcpy(file.data(), "BBMODEL", 8);
    const std::array<std::uint32_t, 6> fields = { ModelFileVersion, static_cast<std::uint32_t>(ModelHeaderBytes),
        FeatureVersion, FeatureCount, RateBinCount, ActionButtonCount };
    for (std::size_t index = 0; index < fields.size(); index++) {
        SetU32(file, 8 + 4 * index, fields[index]);
    }

    std::memcpy(file.data() + 32, &DecisionSeconds, sizeof(DecisionSeconds));
    SetU32(file, 36, 1);
    SetU32(file, 40, OutputCount);
    SetU32(file, 44, RateBinEdgeCount);
    for (int edge = 0; edge < RateBinEdgeCount; edge++) {
        std::memcpy(file.data() + 48 + 4 * static_cast<std::size_t>(edge), &RateBinEdges[edge], sizeof(float));
    }

    const auto fill = [&file](int count, float value) {
        for (int index = 0; index < count; index++) {
            PutF32(file, value);
        }
    };
    fill(FeatureCount, 0.0f);
    fill(FeatureCount, 1.0f);
    file.resize(file.size() + 8);
    SetU32(file, file.size() - 8, FeatureCount);
    SetU32(file, file.size() - 4, OutputCount);
    fill(FeatureCount * OutputCount, 0.0f);
    fill(OutputCount, 0.0f);
    return file;
}

constexpr float RoundStart = 1.0f;
constexpr float LateInRound = 40.0f;
constexpr int Decisions = 600;

// One bot on the ground by itself, or with an enemy behind the pillar or in sight, over some seconds.
struct Game {
    const World *world = nullptr;
    const Model *model = nullptr;
    const IntentModel *looks = nullptr;
    bool stops = true;
    bool wallLooks = false;
    float speed = 0.0f;
    float seconds = LateInRound;
    float roundStart = RoundStart;
    float x = -150.0f;
    std::uint32_t flags = 0;
    int weapon = 0;
    bool ruled = false;
    bool enemy = false;
    // The bots look along x.
    float enemyAhead = -100.0f;
    // For how many decisions the host moves the bot, and after how many the enemy dies or is gone unseen.
    int ruledDecisions = Decisions;
    int enemyDecisions = Decisions;
    bool enemyDies = false;
};

struct Played {
    std::vector<std::array<float, 5>> commands;
    // At which decisions the odds of stops were shifted, and how often.
    std::vector<bool> shifts;
    int shifted = 0;
    int standing = 0;
};

Played Play(const Game &game) {
    LookOptions looks;
    looks.model = game.looks;
    looks.mode = game.looks != nullptr ? BB_LOOKS_STEER : BB_LOOKS_OFF;
    Bot bot(*game.world, BB_POLICY_LEARNED, game.model, 5, ModelTemperature, ModelOnset, nullptr, 0, looks);
    bot.SetStops(game.stops);
    bot.SetWallLooks(game.wallLooks);
    bb_vec3 view {};
    Played played;
    for (int decision = 0; decision < Decisions; decision++) {
        std::array<bb_player_state, 2> players {};
        for (bb_player_state &player : players) {
            player.health = 100;
            player.origin = bb_vec3 { game.x, 50.0f, 36.0f };
            player.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        }

        players[0].entity_index = 1;
        players[0].team = BB_TEAM_TERRORIST;
        players[0].weapon_id = game.weapon;
        players[0].flags |= game.flags;
        players[0].velocity.x = game.speed;
        // Without looks the view stays where it is.
        players[0].view_angles = view;
        players[1].entity_index = 2;
        players[1].team = BB_TEAM_CT;
        players[1].origin.x += game.enemyAhead;
        const bool enemyThere = decision < game.enemyDecisions;
        if (!enemyThere) {
            players[1].flags = 0;
            players[1].health = 0;
        }

        bb_snapshot snapshot {};
        // Far enough past each decision that the next is due, and never so far that its clock starts again.
        snapshot.time = RoundStart + game.seconds + DecisionSeconds * static_cast<float>(decision);
        snapshot.players = players.data();
        snapshot.player_count = game.enemy && (enemyThere || game.enemyDies) ? 2 : 1;
        bb_command command {};
        CHECK(bot.Think(snapshot, command, nullptr, game.roundStart) == BB_OK);
        view = game.looks != nullptr ? command.view_angles : view;
        played.commands.push_back({ command.view_angles.x, command.view_angles.y, command.forward_move,
            command.side_move, static_cast<float>(command.buttons) });
        played.shifts.push_back((bot.DecisionBasis() & BB_BASIS_STOPS) != 0);
        played.shifted += played.shifts.back() ? 1 : 0;
        played.standing += command.forward_move == 0.0f && command.side_move == 0.0f ? 1 : 0;
        if (game.ruled && decision < game.ruledDecisions) {
            bot.Overrule(BB_PART_MOVE);
        }
    }

    return played;
}

void TestBots() {
    const std::vector<std::uint8_t> bsp = RoomMap();
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    World world("room");
    std::string error;
    std::vector<std::uint8_t> open = OpenFile(0);
    CHECK(!world.LoadOpenPlaces(open.data(), open.size(), error));
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    Model model;
    const std::vector<std::uint8_t> file = EvenModel();
    CHECK(model.Load(file.data(), file.size(), error));
    Game game;
    game.world = &world;
    game.model = &model;
    const Played learned = Play(game);
    CHECK(learned.shifted == 0);

    // One of the files is not enough, and with both each class of place has its own odds.
    Factors factors = AllOf(1.0f);
    const std::vector<std::uint8_t> none = StopsFile(factors);
    factors[3] = 4.0f;
    factors[9] = 0.25f;
    const std::vector<std::uint8_t> covered = StopsFile(factors);
    CHECK(world.LoadStops(covered.data(), covered.size(), error));
    CHECK(Play(game).commands == learned.commands);
    open = OpenFile(world.MapCrc());
    CHECK(world.LoadOpenPlaces(open.data(), open.size(), error));
    const Played stops = Play(game);
    CHECK(stops.shifted == static_cast<int>(stops.commands.size()));
    CHECK(stops.standing > 2 * learned.standing);

    // Factors of 1, and the setting off, leave every command as it was.
    CHECK(world.LoadStops(none.data(), none.size(), error));
    CHECK(Play(game).commands == learned.commands);
    const std::vector<std::uint8_t> strong = StopsFile(DifferentFactors);
    CHECK(world.LoadStops(strong.data(), strong.size(), error));
    CHECK(Play(game).commands != learned.commands);
    game.stops = false;
    CHECK(Play(game).commands == learned.commands);
    game.stops = true;

    // So does a round of unknown age, and one in its first 10 s: 600 decisions are 18.75 s.
    game.roundStart = -1.0f;
    CHECK(Play(game).commands == learned.commands);
    game.roundStart = RoundStart;
    game.seconds = 0.0f;
    const Played early = Play(game);
    constexpr int FirstDecisions = 320;
    CHECK(std::abs(early.shifted - static_cast<int>(early.commands.size()) + FirstDecisions) <= 1);
    game.seconds = LateInRound;

    // Nor does it apply on ladders, with a grenade in hand, where the host moves the bot, with an enemy about or
    // where nobody was.
    const auto unshifted = [](const Game &played) { return Play(played).shifted == 0; };
    Game other = game;
    other.flags = BB_PLAYER_ON_LADDER;
    CHECK(unshifted(other));
    other = game;
    constexpr int HighExplosive = 4;
    other.weapon = HighExplosive;
    CHECK(unshifted(other));
    other = game;
    other.enemy = true;
    CHECK(unshifted(other));
    other = game;
    other.x = 350.0f;
    CHECK(unshifted(other));
    // The first decision comes before the host moved it.
    other = game;
    other.ruled = true;
    CHECK(Play(other).shifted == 1);
    // It applies again once the bot moves by its own keys.
    constexpr int RuledDecisions = 100;
    other.ruledDecisions = RuledDecisions;
    CHECK(Play(other).shifted == Decisions - RuledDecisions);
    // Nor for 5 s, 160 decisions, after the bot saw an enemy, but at once when that one is dead.
    other = game;
    other.enemy = true;
    other.enemyAhead = 100.0f;
    constexpr int EnemyDecisions = 100;
    constexpr int MemoryDecisions = 160;
    other.enemyDecisions = EnemyDecisions;
    CHECK(std::abs(Play(other).shifted - (Decisions - EnemyDecisions - MemoryDecisions)) <= 1);
    other.enemyDies = true;
    CHECK(Play(other).shifted == Decisions - EnemyDecisions);

    // Another map has places of its own.
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    CHECK(Play(game).commands == learned.commands);
}

// A bot next to a wall looks elsewhere than it did only while it stands with no enemy about, and else sends every
// command as before.
void TestWallLooks() {
    const std::vector<std::uint8_t> bsp = RoomMap();
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    World world("room");
    std::string error;
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    Model model;
    const std::vector<std::uint8_t> file = EvenModel();
    CHECK(model.Load(file.data(), file.size(), error));
    // Looks that go anywhere, with an enemy as likely everywhere.
    LookUse use;
    use.draws = 32;
    use.expect = 5.0f;
    constexpr float QuickTurn = -2.0f;
    IntentTurnLaw law(3 + LookTurnBinCount - 1, 0.0f);
    law[2] = QuickTurn;
    const std::vector<float> anywhere(IntentOutputCount, 0.0f);
    const std::vector<std::uint8_t> looksFile =
        IntentFile(law, ConstantIntent(anywhere), ConstantIntent(anywhere), use);
    IntentModel looks;
    CHECK(looks.Load(looksFile.data(), looksFile.size(), error));

    Game game;
    game.world = &world;
    game.model = &model;
    game.looks = &looks;
    // In front of the pillar's west side.
    constexpr float BesidePillar = -60.0f;
    game.x = BesidePillar;
    const auto changes = [](Game other) {
        other.wallLooks = false;
        const Played before = Play(other);
        other.wallLooks = true;
        return Play(other).commands != before.commands;
    };
    CHECK(changes(game));
    Game other = game;
    constexpr float WalkingSpeed = 100.0f;
    other.speed = WalkingSpeed;
    CHECK(!changes(other));
    other = game;
    other.flags = BB_PLAYER_ON_LADDER;
    CHECK(!changes(other));
    other = game;
    constexpr int HighExplosive = 4;
    other.weapon = HighExplosive;
    CHECK(!changes(other));
    other = game;
    other.enemy = true;
    CHECK(!changes(other));
    other = game;
    other.roundStart = -1.0f;
    CHECK(!changes(other));
    // Nor does it apply in the first 10 s of a round.
    constexpr int FirstDecisions = 319;
    const auto changesFrom = [](Game late) {
        late.wallLooks = false;
        const Played before = Play(late);
        late.wallLooks = true;
        const Played after = Play(late);
        int decision = 0;
        while (decision < Decisions && after.commands[static_cast<std::size_t>(decision)]
                == before.commands[static_cast<std::size_t>(decision)]) {
            decision++;
        }

        return decision;
    };
    other = game;
    other.seconds = 0.0f;
    const int early = changesFrom(other);
    CHECK(early >= FirstDecisions && early < Decisions);
    other = game;
    other.enemy = true;
    other.enemyAhead = 100.0f;
    constexpr int EnemyDecisions = 100;
    other.enemyDecisions = EnemyDecisions;
    // With an enemy that it saw it waits until the bot has forgotten him, as the odds of stops do.
    const std::vector<std::uint8_t> open = OpenFile(world.MapCrc());
    const std::vector<std::uint8_t> stops = StopsFile(DifferentFactors);
    CHECK(world.LoadOpenPlaces(open.data(), open.size(), error));
    CHECK(world.LoadStops(stops.data(), stops.size(), error));
    const int forgotten = changesFrom(other);
    CHECK(forgotten > EnemyDecisions && forgotten < Decisions);
    other.wallLooks = true;
    const std::vector<bool> quiet = Play(other).shifts;
    CHECK(forgotten < Decisions && quiet[static_cast<std::size_t>(forgotten)]);
    CHECK(!quiet[static_cast<std::size_t>(EnemyDecisions)]);
    // Without looks there is nothing to change.
    other = game;
    other.looks = nullptr;
    CHECK(!changes(other));
}

void TestInterface() {
    const std::vector<std::uint8_t> bsp = RoomMap();
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    bb_world_desc desc {};
    desc.map_name = "room";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    const std::vector<std::uint8_t> open = OpenFile(bb_world_map_crc(world));
    const std::vector<std::uint8_t> other = OpenFile(bb_world_map_crc(world) + 1);
    const std::vector<std::uint8_t> stops = StopsFile(DifferentFactors);
    const auto size = [](const std::vector<std::uint8_t> &file) { return static_cast<std::uint32_t>(file.size()); };
    CHECK(bb_world_load_open_places(nullptr, open.data(), size(open)) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_open_places(world, nullptr, size(open)) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_open_places(world, other.data(), size(other)) == BB_INVALID_MAP_DATA);
    CHECK(bb_world_load_open_places(world, open.data(), size(open)) == BB_OK);
    CHECK(bb_world_has_stops(world) == 0 && bb_world_has_stops(nullptr) == 0);
    CHECK(bb_world_load_stops(nullptr, stops.data(), size(stops)) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_stops(world, nullptr, size(stops)) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_stops(world, stops.data(), size(stops) - 1) == BB_INVALID_MAP_DATA);
    CHECK(bb_world_load_stops(world, stops.data(), size(stops)) == BB_OK);
    CHECK(bb_world_has_stops(world) == 1);

    const std::vector<std::uint8_t> file = EvenModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(file.data(), size(file), &model) == BB_OK);
    bb_bot_desc botDesc {};
    botDesc.policy = BB_POLICY_LEARNED;
    botDesc.model = model;
    bb_bot *bot = nullptr;
    botDesc.stops = 2;
    CHECK(bb_bot_create(world, &botDesc, &bot) == BB_INVALID_ARGUMENT);
    botDesc.stops = 1;
    botDesc.wall_looks = 2;
    CHECK(bb_bot_create(world, &botDesc, &bot) == BB_INVALID_ARGUMENT);
    botDesc.wall_looks = 1;
    CHECK(bb_bot_create(world, &botDesc, &bot) == BB_OK);
    bb_bot_destroy(bot);
    bb_model_destroy(model);
    bb_world_destroy(world);
}

} // namespace

int main() {
    TestOpenPlaces();
    TestStopTable();
    TestOddsOfStops();
    TestBots();
    TestWallLooks();
    TestInterface();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    return 0;
}
