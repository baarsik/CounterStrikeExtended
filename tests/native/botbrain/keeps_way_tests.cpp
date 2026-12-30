// Bots that keep to their way: the odds of their movement keys, when these shift, and the interface.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "bot.h"
#include "map_fixture.h"
#include "model.h"
#include "world.h"

namespace {

using namespace botbrain_fixture;
using namespace cse::botbrain;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "keeps_way_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr int Back = MoveNone - 1;
constexpr int Forward = MoveNone + 1;
constexpr int Left = MoveNone - 1;
constexpr int Right = MoveNone + 1;
using Pairs = std::array<std::array<float, MoveClassCount>, MoveClassCount>;

// Of many draws after an action, the share of each pair of movement keys.
Pairs PairShares(const Outputs &outputs, const Bias &bias, float temperature, const Action *previous) {
    constexpr int Draws = 60000;
    Random random(11);
    Pairs shares {};
    for (int draw = 0; draw < Draws; draw++) {
        const Action action = SampleAction(outputs, random, temperature, previous, bias);
        shares[static_cast<std::size_t>(action.forward)][static_cast<std::size_t>(action.side)] +=
            1.0f / static_cast<float>(Draws);
    }

    return shares;
}

// Each pair's odds times its weight, as shares of all.
Pairs Weighed(const Pairs &odds, const Pairs &weights) {
    Pairs shares {};
    float all = 0.0f;
    for (std::size_t forward = 0; forward < shares.size(); forward++) {
        for (std::size_t side = 0; side < shares.size(); side++) {
            shares[forward][side] = odds[forward][side] * weights[forward][side];
            all += shares[forward][side];
        }
    }

    for (std::array<float, MoveClassCount> &row : shares) {
        for (float &share : row) {
            share /= all;
        }
    }

    return shares;
}

bool Near(const Pairs &left, const Pairs &right) {
    // Five standard errors of a share of so many draws.
    constexpr float Tolerance = 0.0095f;
    for (std::size_t forward = 0; forward < left.size(); forward++) {
        for (std::size_t side = 0; side < left.size(); side++) {
            if (std::fabs(left[forward][side] - right[forward][side]) > Tolerance) {
                return false;
            }
        }
    }

    return true;
}

void TestOddsOfKeys() {
    constexpr float More = 2.5f;
    constexpr float Less = 1.0f / More;
    const Pairs even = { { { 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f } } };
    // Rows are back, none and forward; in each left, none and right.
    const Pairs ahead = { { { Less, Less, Less }, { 1.0f, 1.0f, 1.0f }, { More, More, More } } };
    const Pairs behind = { { { More, More, More }, { 1.0f, 1.0f, 1.0f }, { Less, Less, Less } } };
    const Pairs left = { { { More, 1.0f, Less }, { More, 1.0f, Less }, { More, 1.0f, Less } } };
    // 30 degrees to the right: along it go forward and forward right; right and forward left lead across.
    const Pairs aside = { { { Less, Less, Less }, { Less, 1.0f, 1.0f }, { 1.0f, More, More } } };
    const Outputs plain {};
    Bias bias;
    bias.way = More;
    const auto near = [&](float wayYaw, const Pairs &weights) {
        bias.wayYaw = wayYaw;
        return Near(PairShares(plain, bias, ModelTemperature, nullptr), Weighed(even, weights));
    };
    CHECK(near(0.0f, ahead) && near(180.0f, behind) && near(-180.0f, behind));
    CHECK(near(90.0f, left) && near(-30.0f, aside) && near(330.0f, aside));

    // At another temperature, from odds that differ and with the odds of standing shifted as well, each pair weighs
    // what it would have, times its own factor.
    constexpr float Temperature = 0.5f;
    Outputs uneven {};
    uneven[OutputForward + Forward] = 0.5f;
    uneven[OutputForward + Back] = -0.25f;
    uneven[OutputSide + Left] = 0.25f;
    uneven[OutputSide + Right] = -0.5f;
    Action held;
    held.side = Left;
    bias = Bias();
    bias.stopBegin = 3.0f;
    const Pairs learned = PairShares(uneven, bias, Temperature, &held);
    bias.way = More;
    bias.wayYaw = 90.0f;
    CHECK(Near(PairShares(uneven, bias, Temperature, &held), Weighed(learned, left)));
}

bool SameAction(const Action &left, const Action &right) {
    return left.yawRate == right.yawRate && left.pitchRate == right.pitchRate && left.forward == right.forward
        && left.side == right.side && left.walk == right.walk && left.buttons == right.buttons;
}

// A factor of 1 changes nothing, nor the numbers drawn. With another the view and the buttons are drawn as before, and
// a learner is told what was drawn from.
void TestDraws() {
    Action held;
    held.side = Right;
    for (std::uint64_t seed = 0; seed < 300; seed++) {
        Outputs outputs {};
        Random values(seed);
        for (float &output : outputs) {
            output = 2.0f * values.Uniform() - 1.0f;
        }

        Bias bias;
        bias.stopBegin = 2.0f;
        Random plain(seed);
        Random same(seed);
        Draw plainDraw;
        Draw draw;
        const Action expected = SampleAction(outputs, plain, ModelTemperature, &held, bias, &plainDraw);
        bias.wayYaw = 120.0f;
        CHECK(SameAction(expected, SampleAction(outputs, same, ModelTemperature, &held, bias, &draw)));
        CHECK(draw.logits == plainDraw.logits && plain.Next() == same.Next());

        Random weighed(seed);
        Random again(seed);
        bias.way = 4.0f;
        const Action action = SampleAction(outputs, weighed, ModelTemperature, &held, bias, &draw);
        CHECK(action.yawRate == expected.yawRate && action.pitchRate == expected.pitchRate);
        CHECK(action.walk == expected.walk && action.buttons == expected.buttons);
        CHECK(SameAction(action, SampleAction(draw.logits, again, ModelTemperature, &held)));
        CHECK(weighed.Next() == again.Next());
    }
}

// A model whose every output is 0.
std::vector<std::uint8_t> EvenModel() {
    std::vector<std::uint8_t> file(ModelHeaderBytes, 0);
    std::memcpy(file.data(), "BBMODEL", 8);
    const auto set = [&file](std::size_t offset, std::uint32_t value) {
        std::memcpy(file.data() + offset, &value, sizeof(value));
    };
    const std::array<std::uint32_t, 6> fields = { ModelFileVersion, static_cast<std::uint32_t>(ModelHeaderBytes),
        FeatureVersion, FeatureCount, RateBinCount, ActionButtonCount };
    for (std::size_t index = 0; index < fields.size(); index++) {
        set(8 + 4 * index, fields[index]);
    }

    std::memcpy(file.data() + 32, &DecisionSeconds, sizeof(DecisionSeconds));
    set(36, 1);
    set(40, OutputCount);
    set(44, RateBinEdgeCount);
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
    set(file.size() - 8, FeatureCount);
    set(file.size() - 4, OutputCount);
    fill(FeatureCount * OutputCount, 0.0f);
    fill(OutputCount, 0.0f);
    return file;
}

constexpr int Decisions = 600;
constexpr float DecisionsPerSecond = 1.0f / DecisionSeconds;

// One bot on the ground that runs along x, with another player beside it or by itself.
struct Game {
    const World *world = nullptr;
    const Model *model = nullptr;
    bool keepsWay = true;
    std::uint32_t intent = BB_INTENT_WAY;
    float wayYaw = 0.0f;
    float viewYaw = 0.0f;
    float speed = 200.0f;
    std::uint32_t flags = 0;
    int weapon = 0;
    // For how many decisions the host moves the bot, and for how many the bot hardly moves.
    int ruledDecisions = 0;
    int slowDecisions = 0;
    // Before which decision the bot forgets all, as at the start of a round; never at -1.
    int forgetsAt = -1;
    int otherTeam = BB_TEAM_UNASSIGNED;
    float otherX = 0.0f;
    float otherY = 0.0f;
    float otherZ = 0.0f;
    // After how many decisions the other player dies or is gone unseen.
    int otherDecisions = Decisions;
    bool otherDies = true;
};

struct Played {
    std::vector<std::array<float, 5>> commands;
    int kept = 0;
    // The first decision that kept to the way, and how many went back along x and forward.
    int firstKept = -1;
    int back = 0;
    int ahead = 0;
};

Played Play(const Game &game) {
    Bot bot(*game.world, BB_POLICY_LEARNED, game.model, 5);
    bot.SetKeepsWay(game.keepsWay);
    Played played;
    for (int decision = 0; decision < Decisions; decision++) {
        std::array<bb_player_state, 2> players {};
        for (bb_player_state &player : players) {
            player.health = 100;
            player.origin = bb_vec3 { -150.0f, 50.0f, 36.0f };
            player.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        }

        players[0].entity_index = 1;
        players[0].team = BB_TEAM_TERRORIST;
        players[0].weapon_id = game.weapon;
        players[0].flags |= game.flags;
        players[0].view_angles.y = game.viewYaw;
        players[0].velocity.x = decision < game.slowDecisions ? 10.0f : game.speed;
        players[1].entity_index = 2;
        players[1].team = game.otherTeam;
        players[1].origin.x += game.otherX;
        players[1].origin.y += game.otherY;
        players[1].origin.z += game.otherZ;
        if (decision >= game.otherDecisions) {
            players[1].flags = 0;
            players[1].health = 0;
        }

        bb_snapshot snapshot {};
        snapshot.time = 40.0f + DecisionSeconds * static_cast<float>(decision);
        snapshot.players = players.data();
        const bool otherThere = decision < game.otherDecisions || game.otherDies;
        snapshot.player_count = game.otherTeam != BB_TEAM_UNASSIGNED && otherThere ? 2 : 1;
        snapshot.intent.flags = game.intent;
        snapshot.intent.way_yaw = game.wayYaw;
        if (decision == game.forgetsAt) {
            bot.Forget();
        }

        bb_command command {};
        CHECK(bot.Think(snapshot, command) == BB_OK);
        played.commands.push_back({ command.view_angles.x, command.view_angles.y, command.forward_move,
            command.side_move, static_cast<float>(command.buttons) });
        if ((bot.DecisionBasis() & BB_BASIS_WAY) != 0) {
            played.kept++;
            played.firstKept = played.firstKept < 0 ? decision : played.firstKept;
        }

        played.back += command.forward_move < 0.0f ? 1 : 0;
        played.ahead += command.forward_move > 0.0f ? 1 : 0;
        if (decision < game.ruledDecisions) {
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
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
    Model model;
    const std::vector<std::uint8_t> file = EvenModel();
    CHECK(model.Load(file.data(), file.size(), error));
    Game game;
    game.world = &world;
    game.model = &model;

    // The snapshot's view stays along x, so the way ahead is the forward key. Every decision keeps to it.
    const Played kept = Play(game);
    CHECK(kept.kept == Decisions);
    CHECK(kept.ahead > 3 * kept.back);
    Game other = game;
    other.wayYaw = 180.0f;
    const Played behind = Play(other);
    CHECK(behind.kept == Decisions && behind.back > 3 * behind.ahead);
    // The keys go by the view: turned about, forward leads there.
    other.viewYaw = 180.0f;
    const Played turned = Play(other);
    CHECK(turned.kept == Decisions && turned.ahead > 3 * turned.back);

    // Off, and with no way told, every command is as it was, to the last bit.
    const auto played = [&world, &model](Game changed) {
        changed.world = &world;
        changed.model = &model;
        changed.keepsWay = false;
        changed.intent = 0;
        return Play(changed);
    };
    const Played learned = played(game);
    CHECK(learned.kept == 0 && learned.commands != kept.commands);
    other = game;
    other.keepsWay = false;
    CHECK(Play(other).commands == learned.commands);
    other = game;
    other.intent = 0;
    CHECK(Play(other).commands == learned.commands);

    // Nor does it keep to the way while it is slow, on a ladder, with a grenade in hand or where the host moves it.
    const auto asLearned = [&played](const Game &changed) {
        const Played now = Play(changed);
        return now.kept == 0 && now.commands == played(changed).commands;
    };
    other = game;
    other.speed = 90.0f;
    CHECK(asLearned(other));
    other = game;
    other.flags = BB_PLAYER_ON_LADDER;
    CHECK(asLearned(other));
    other = game;
    constexpr int HighExplosive = 4;
    other.weapon = HighExplosive;
    CHECK(asLearned(other));
    other = game;
    constexpr int RuledDecisions = 100;
    other.ruledDecisions = RuledDecisions;
    CHECK(Play(other).kept == Decisions - RuledDecisions);

    // Nor behind a teammate, but well with one beside it, behind it, on another floor, farther off or dead.
    other = game;
    other.otherTeam = BB_TEAM_TERRORIST;
    other.otherX = 150.0f;
    other.otherY = 40.0f;
    CHECK(asLearned(other));
    const auto keeps = [&other](float x, float y, float z) {
        other.otherX = x;
        other.otherY = y;
        other.otherZ = z;
        return Play(other).kept == Decisions;
    };
    CHECK(keeps(20.0f, 60.0f, 0.0f) && keeps(-60.0f, 0.0f, 0.0f) && keeps(60.0f, 0.0f, 80.0f));
    CHECK(keeps(210.0f, 0.0f, 0.0f));
    other.otherX = 60.0f;
    other.otherZ = 0.0f;
    other.otherDecisions = 0;
    CHECK(Play(other).kept == Decisions);

    // Nor for 5 s after the bot saw an enemy, but at once when that one is dead.
    other = game;
    other.otherTeam = BB_TEAM_CT;
    other.otherX = 100.0f;
    CHECK(asLearned(other));
    constexpr int EnemyDecisions = 100;
    constexpr int MemoryDecisions = static_cast<int>(5.0f * DecisionsPerSecond);
    other.otherDecisions = EnemyDecisions;
    CHECK(Play(other).firstKept == EnemyDecisions);
    other.otherDies = false;
    CHECK(std::abs(Play(other).firstKept - EnemyDecisions - MemoryDecisions) <= 1);

    // Something that held it up for a quarter of a second is left to the policy for 3 s, a slower start is not.
    other = game;
    constexpr int HeldUpDecisions = 100;
    constexpr int PauseDecisions = static_cast<int>(3.0f * DecisionsPerSecond);
    other.slowDecisions = HeldUpDecisions;
    CHECK(Play(other).firstKept > HeldUpDecisions + PauseDecisions / 2);
    CHECK(Play(other).firstKept <= HeldUpDecisions + PauseDecisions);
    constexpr int StartDecisions = 5;
    other.slowDecisions = StartDecisions;
    CHECK(Play(other).firstKept == StartDecisions);
    // A new life knows nothing of what held up the last one.
    other.slowDecisions = HeldUpDecisions;
    other.forgetsAt = HeldUpDecisions;
    CHECK(Play(other).firstKept == HeldUpDecisions);
    other.forgetsAt = -1;
    other.ruledDecisions = HeldUpDecisions;
    // Its keys were the host's until the last of these had run.
    CHECK(Play(other).firstKept == HeldUpDecisions + 1);

    // A way that is no number is refused, but only where the host tells of one.
    std::array<bb_player_state, 1> players {};
    players[0].entity_index = 1;
    bb_snapshot snapshot {};
    snapshot.players = players.data();
    snapshot.player_count = 1;
    snapshot.intent.way_yaw = std::numeric_limits<float>::quiet_NaN();
    CHECK(IsValidSnapshot(snapshot));
    snapshot.intent.flags = BB_INTENT_WAY;
    CHECK(!IsValidSnapshot(snapshot));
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
    const std::vector<std::uint8_t> file = EvenModel();
    bb_model *model = nullptr;
    CHECK(bb_model_create(file.data(), static_cast<std::uint32_t>(file.size()), &model) == BB_OK);
    bb_bot_desc botDesc {};
    botDesc.policy = BB_POLICY_LEARNED;
    botDesc.model = model;
    bb_bot *bot = nullptr;
    botDesc.keeps_way = 2;
    CHECK(bb_bot_create(world, &botDesc, &bot) == BB_INVALID_ARGUMENT);
    botDesc.keeps_way = 1;
    CHECK(bb_bot_create(world, &botDesc, &bot) == BB_OK);
    bb_player_state player {};
    player.entity_index = 1;
    player.team = BB_TEAM_CT;
    player.health = 100;
    player.origin = bb_vec3 { -150.0f, 50.0f, 36.0f };
    player.velocity.x = 200.0f;
    player.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
    bb_snapshot snapshot {};
    snapshot.time = 40.0f;
    snapshot.players = &player;
    snapshot.player_count = 1;
    snapshot.intent.flags = BB_INTENT_WAY;
    bb_command command {};
    CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
    CHECK((bb_bot_decision_basis(bot) & BB_BASIS_WAY) != 0);
    bb_bot_destroy(bot);
    bb_model_destroy(model);
    bb_world_destroy(world);
}

} // namespace

int main() {
    TestOddsOfKeys();
    TestDraws();
    TestBots();
    TestInterface();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    return 0;
}
