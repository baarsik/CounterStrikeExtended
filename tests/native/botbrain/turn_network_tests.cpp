// Models of version 2: that their network gives the numbers of the trainers' arithmetic, that broken
// files are refused, and that their bots play what the network draws, at its own pace, however often
// the server asks.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "bot.h"
#include "botbrain/botbrain.h"
#include "demo/replay.h"
#include "demo/snapshot_file.h"
#include "features.h"
#include "map_fixture.h"
#include "model.h"
#include "places.h"
#include "rollout.h"
#include "turn_network.h"
#include "turn_table.h"
#include "world.h"

namespace {

using namespace cse::botbrain;
using namespace botbrain_fixture;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "turn_network_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

// What the trainers built the inputs from, as in tools/botbrain_turns.py.
constexpr float Seconds = 0.04f;
constexpr std::uint32_t Turns = 3;
constexpr float AimEdges[] = { 0.25f, 0.5f, 1.0f, 1.5f, 2.5f, 4.0f, 6.0f, 10.0f, 16.0f, 30.0f, 60.0f, 120.0f };
constexpr std::uint32_t AimEdgeCount = static_cast<std::uint32_t>(std::size(AimEdges));
constexpr std::uint32_t FeatureInputs = FeatureCount;
constexpr std::uint32_t TurnInputs = 2 * RateBinCount;
constexpr std::uint32_t InputCount = FeatureInputs + Turns * TurnInputs + 2 * (2 * AimEdgeCount + 1);

// Where the header has what, in bytes.
constexpr std::size_t VersionAt = 8;
constexpr std::size_t HeaderSizeAt = 12;
constexpr std::size_t FeatureVersionAt = 16;
constexpr std::size_t FeatureCountAt = 20;
constexpr std::size_t RateBinCountAt = 24;
constexpr std::size_t ButtonCountAt = 28;
constexpr std::size_t SecondsAt = 32;
constexpr std::size_t LayerCountAt = 36;
constexpr std::size_t OutputCountAt = 40;
constexpr std::size_t RateEdgeCountAt = 44;
constexpr std::size_t RateEdgesAt = 48;
constexpr std::size_t TurnsAt = 120;
constexpr std::size_t AimEdgeCountAt = 124;
constexpr std::size_t AimEdgesAt = 128;
constexpr std::size_t SpeedsAt = AimEdgesAt + sizeof(AimEdges);
constexpr std::size_t SumCountAt = SpeedsAt + sizeof(std::uint32_t);
constexpr std::size_t SumsAt = SumCountAt + sizeof(std::uint32_t);
constexpr std::uint32_t ShapeInputCount = 20;
constexpr std::size_t FirstLayerAt = TurnModelHeaderBytes + 2 * FeatureCount * sizeof(float);

using Bytes = std::vector<std::uint8_t>;

template <typename Value>
void Set(Bytes &file, std::size_t offset, Value value) {
    std::memcpy(file.data() + offset, &value, sizeof(value));
}

struct Layer {
    Layer(std::uint32_t inputCount, std::uint32_t outputCount)
        : inputs(inputCount), outputs(outputCount), weights(static_cast<std::size_t>(inputCount) * outputCount),
          bias(outputCount) {
    }

    float &Weight(int output, std::uint32_t input) {
        return weights[static_cast<std::size_t>(output) * inputs + input];
    }

    std::uint32_t inputs;
    std::uint32_t outputs;
    std::vector<float> weights;
    std::vector<float> bias;
};

struct Network {
    std::vector<float> mean = std::vector<float>(FeatureCount, 0.0f);
    std::vector<float> scale = std::vector<float>(FeatureCount, 1.0f);
    // The hidden layers, the outputs, the layer that is told the yaw and the pitch's.
    std::vector<Layer> layers;
    float seconds = Seconds;
    // Of how many turns it is told the speed, and over how many each sum.
    std::uint32_t speeds = 0;
    std::vector<std::uint32_t> sums;
    // The two networks of three layers for the shape of a place; without them it is told of none.
    std::vector<Layer> shape;
    // The features that a row of habits sets, and the rows one after another.
    std::vector<std::uint32_t> habitFeatures;
    std::vector<float> habits;
    std::vector<float> plan;
};

Bytes FileOf(const Network &network) {
    constexpr int LayersAfterOutputs = 2;
    Bytes file(TurnModelHeaderBytes, 0);
    std::memcpy(file.data(), "BBMODEL", 8);
    Set(file, VersionAt, TurnModelFileVersion);
    Set(file, HeaderSizeAt, static_cast<std::uint32_t>(TurnModelHeaderBytes));
    Set(file, FeatureVersionAt, FeatureVersion);
    Set(file, FeatureCountAt, FeatureInputs);
    Set(file, RateBinCountAt, static_cast<std::uint32_t>(RateBinCount));
    Set(file, ButtonCountAt, static_cast<std::uint32_t>(ActionButtonCount));
    Set(file, SecondsAt, network.seconds);
    Set(file, LayerCountAt, static_cast<std::uint32_t>(network.layers.size() - LayersAfterOutputs));
    Set(file, OutputCountAt, static_cast<std::uint32_t>(OutputCount));
    Set(file, RateEdgeCountAt, static_cast<std::uint32_t>(RateBinEdgeCount));
    std::memcpy(file.data() + RateEdgesAt, RateBinEdges, sizeof(RateBinEdges));
    Set(file, TurnsAt, Turns);
    Set(file, AimEdgeCountAt, AimEdgeCount);
    std::memcpy(file.data() + AimEdgesAt, AimEdges, sizeof(AimEdges));
    Set(file, SpeedsAt, network.speeds);
    Set(file, SumCountAt, static_cast<std::uint32_t>(network.sums.size()));
    for (std::size_t sum = 0; sum < network.sums.size(); sum++) {
        Set(file, SumsAt + sum * sizeof(std::uint32_t), network.sums[sum]);
    }

    std::size_t next = SumsAt + network.sums.size() * sizeof(std::uint32_t);
    const auto put = [&file, &next](std::size_t value) {
        Set(file, next, static_cast<std::uint32_t>(value));
        next += sizeof(std::uint32_t);
    };
    put(network.shape.empty() ? 0 : PlaceInputs);
    put(network.habitFeatures.size());
    for (const std::uint32_t feature : network.habitFeatures) {
        put(feature);
    }

    put(network.habitFeatures.empty() ? 0 : network.habits.size() / network.habitFeatures.size());
    put(network.plan.size());

    const auto append = [&file](const std::vector<float> &values) {
        for (const float value : values) {
            PutF32(file, value);
        }
    };
    append(network.mean);
    append(network.scale);
    for (const std::vector<Layer> *layers : { &network.layers, &network.shape }) {
        for (const Layer &layer : *layers) {
            PutS32(file, static_cast<std::int32_t>(layer.inputs));
            PutS32(file, static_cast<std::int32_t>(layer.outputs));
            append(layer.weights);
            append(layer.bias);
        }
    }

    append(network.habits);
    append(network.plan);
    return file;
}

std::vector<float> RandomValues(Random &random, std::size_t count, float scale) {
    std::vector<float> values(count);
    for (float &value : values) {
        value = (random.Uniform() - 0.5f) * scale;
    }

    return values;
}

// As made_up_network in make_turn_table.py.
Network MadeUpNetwork(Random &random, std::uint32_t speeds = 0, const std::vector<std::uint32_t> &sums = {},
    bool places = false) {
    constexpr std::uint32_t Width = 12;
    constexpr std::uint32_t PitchWidth = 6;
    constexpr std::size_t LargeEvery = 50;
    constexpr float LargeScale = 100.0f;
    Network network;
    network.speeds = speeds;
    network.sums = sums;
    const std::uint32_t inputCount = InputCount + 2 * (speeds + static_cast<std::uint32_t>(sums.size()))
        + (places ? static_cast<std::uint32_t>(PlaceInputs) : 0u);
    network.mean = RandomValues(random, FeatureCount, 0.2f);
    network.scale = RandomValues(random, FeatureCount, 1.0f);
    for (std::size_t index = 0; index < network.scale.size(); index++) {
        network.scale[index] = index % LargeEvery == 0 ? LargeScale : network.scale[index] + 1.0f;
    }

    const std::pair<std::uint32_t, std::uint32_t> sizes[] = { { inputCount, Width }, { Width, Width },
        { Width, Width }, { Width, OutputCount }, { Width + RateBinCount, PitchWidth }, { PitchWidth, RateBinCount } };
    const auto add = [&random](std::vector<Layer> &layers, std::uint32_t inputs, std::uint32_t outputs) {
        Layer layer(inputs, outputs);
        layer.weights = RandomValues(random, layer.weights.size(), 1.0f);
        layer.bias = RandomValues(random, layer.bias.size(), 1.0f);
        layers.push_back(layer);
    };
    for (const auto &[inputs, outputs] : sizes) {
        add(network.layers, inputs, outputs);
    }

    if (places) {
        constexpr std::uint32_t ShapeWidth = 5;
        constexpr std::size_t HabitRows = 3;
        for (int kind = 0; kind < 2; kind++) {
            add(network.shape, ShapeInputCount, ShapeWidth);
            add(network.shape, ShapeWidth, ShapeWidth);
            add(network.shape, ShapeWidth, 1);
        }

        network.habitFeatures = { 14, 300 };
        network.habits = RandomValues(random, HabitRows * network.habitFeatures.size(), 1.0f);
        network.plan = RandomValues(random, CoursePlanSize, 1.0f);
    }

    return network;
}

// The map of the table below, any checksum, and its cells.
const Vec3 TableMins(-400.0f, -300.0f, 0.0f);
const Vec3 TableMaxs(500.0f, 400.0f, 200.0f);
constexpr std::uint32_t TableCrc = 0x12345678u;
constexpr std::int32_t TableLow[] = { -4, -3, 0 };
constexpr std::uint32_t TableSize[] = { 9, 7, 3 };

// A file of places with these cells of the grid, and the bytes of their rows.
Bytes PlaceFile(const std::vector<std::uint32_t> &cells, const std::vector<std::uint8_t> &rows) {
    Bytes file(PlaceHeaderBytes, 0);
    std::memcpy(file.data(), "BBPLACES", 8);
    const std::uint32_t words[] = { PlaceFileVersion, TableCrc, static_cast<std::uint32_t>(cells.size()),
        PlaceTeams * PlaceRows, PlaceBins, PlaceCellUnits, PlaceCellHeight };
    std::memcpy(file.data() + 8, words, sizeof(words));
    std::memcpy(file.data() + 8 + sizeof(words), TableLow, sizeof(TableLow));
    std::memcpy(file.data() + 8 + sizeof(words) + sizeof(TableLow), TableSize, sizeof(TableSize));
    for (const std::uint32_t cell : cells) {
        PutS32(file, static_cast<std::int32_t>(cell));
    }

    file.insert(file.end(), rows.begin(), rows.end());
    return file;
}

// As made_up_table in make_turn_table.py: four of five cells, each row with a 255.
Bytes MadeUpPlaces(Random &random) {
    constexpr std::uint32_t Byte = 256;
    constexpr std::uint32_t SkippedCell = 5;
    std::vector<std::uint32_t> cells;
    for (std::uint32_t cell = 0; cell < TableSize[0] * TableSize[1] * TableSize[2]; cell++) {
        if (cell % SkippedCell != 0) {
            cells.push_back(cell);
        }
    }

    std::vector<std::uint8_t> rows(cells.size() * PlaceCellBytes);
    for (std::uint8_t &value : rows) {
        value = static_cast<std::uint8_t>(random.Next() % Byte);
    }

    for (std::size_t row = 0; row * PlaceBins < rows.size(); row++) {
        rows[row * PlaceBins + row % PlaceBins] = static_cast<std::uint8_t>(Byte - 1);
    }

    return PlaceFile(cells, rows);
}

bool LoadsPlaces(const Bytes &file, PlaceTable &table) {
    std::string error;
    const bool loaded = table.Load(file.data(), file.size(), TableCrc, TableMins, TableMaxs, error);
    CHECK(loaded == table.Loaded() && loaded == error.empty());
    return loaded;
}

// FNV-1a, as digest in make_turn_table.py.
std::uint64_t Digest(const Bytes &data) {
    std::uint64_t value = 0xCBF29CE484222325ull;
    for (const std::uint8_t byte : data) {
        value = (value ^ byte) * 0x100000001B3ull;
    }

    return value;
}

bool Loads(const Bytes &file) {
    Model model;
    std::string error;
    const bool loaded = model.Load(file.data(), file.size(), error);
    CHECK(loaded == model.Loaded());
    CHECK(loaded == error.empty());
    CHECK(loaded == (model.GetTurnNetwork() != nullptr));
    return loaded;
}

// The library's logits are those of the trainers' arithmetic to 4 decimals, from a file with every byte
// that the converter writes.
void TestNumbers(const Network &made, std::uint64_t digest, const float (&logits)[8][OutputCount],
    const int (&knownTurns)[8], const PlaceTable *places = nullptr) {
    constexpr float Tolerance = 0.00005f;
    constexpr int Rows = 8;
    constexpr float RateScale = 800.0f;
    constexpr float Yaws[Rows] = { 0.0f, -0.2f, 0.3f, -3.2f, 45.0f, -170.0f, 1.2f, 9.0f };
    constexpr float Pitches[Rows] = { 0.1f, -0.6f, 2.0f, 5.0f, -12.0f, 80.0f, -1.2f, 0.0f };
    constexpr int Nobody = 6;
    const Bytes file = FileOf(made);
    CHECK(Digest(file) == digest);
    TurnNetwork network;
    std::string error;
    CHECK(network.Load(file.data(), file.size(), error));
    CHECK(network.Seconds() == made.seconds);
    CHECK(network.Turns() == Turns);
    CHECK(network.InputCount() == made.layers.front().inputs);

    Random random(2);
    const std::vector<float> values = RandomValues(random, static_cast<std::size_t>(Rows) * FeatureCount, 2.0f);
    std::array<std::array<TurnBins, Turns + 1>, Rows> drawn;
    for (std::array<TurnBins, Turns + 1> &bins : drawn) {
        for (std::size_t turn = 0; turn < Turns; turn++) {
            bins[turn].yaw = static_cast<int>(random.Next() % RateBinCount);
            bins[turn].pitch = static_cast<int>(random.Next() % RateBinCount);
        }

        bins[Turns].yaw = static_cast<int>(random.Next() % RateBinCount);
    }

    const std::vector<float> rates =
        RandomValues(random, static_cast<std::size_t>(Rows) * MaxPastTurns * 2, RateScale);
    for (int row = 0; row < Rows; row++) {
        Features features;
        std::copy_n(values.begin() + static_cast<std::ptrdiff_t>(row) * FeatureCount, FeatureCount, features.begin());
        features[PlayerOffset + PlayerPresentFeature] = row == Nobody ? 0.0f : 1.0f;
        features[PlayerOffset + PlayerAimYawFeature] = Yaws[row] / 180.0f;
        features[PlayerOffset + PlayerAimPitchFeature] = Pitches[row] / 90.0f;
        const std::array<TurnBins, Turns + 1> &bins = drawn[static_cast<std::size_t>(row)];
        PastTurns past;
        for (int turn = knownTurns[row]; turn-- > 0;) {
            const auto at = static_cast<std::size_t>(turn);
            const std::size_t rate = 2 * (static_cast<std::size_t>(row) * MaxPastTurns + at);
            past.Add({ at < Turns ? bins[at] : TurnBins(), { rates[rate], rates[rate + 1] }, made.seconds });
        }

        TurnNetwork::Thought thought;
        network.Evaluate(features, past, places, thought);
        network.TellYaw(bins[Turns].yaw, thought);
        float farthest = 0.0f;
        for (std::size_t output = 0; output < thought.outputs.size(); output++) {
            farthest = std::max(farthest, std::fabs(thought.outputs[output] - logits[row][output]));
        }

        CHECK(farthest < Tolerance);
    }
}

// The latest turns are kept, however many there were.
void TestPastTurns() {
    PastTurns past;
    CHECK(past.Count() == 0);
    constexpr int Many = 2 * static_cast<int>(MaxPastTurns);
    for (int turn = 0; turn < Many; turn++) {
        past.Add({ { turn, turn + 1 }, {}, 0.0f });
        CHECK(past[0].bins.yaw == turn && past[0].bins.pitch == turn + 1);
    }

    CHECK(past.Count() == MaxPastTurns);
    CHECK(past[MaxPastTurns - 1].bins.yaw == Many - static_cast<int>(MaxPastTurns));
    past.Clear();
    CHECK(past.Count() == 0);
}

// It has no outputs for one decision by itself: whoever wants those is told.
void TestNotForEvaluate() {
    Random random(1);
    const Bytes file = FileOf(MadeUpNetwork(random));
    Model model;
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error) && model.Loaded());
    CHECK(!model.LoadForEvaluate(file.data(), file.size(), error) && !model.Loaded());
    CHECK(error.find("version 2") != std::string::npos);
}

void TestRefused() {
    Random random(1);
    const Bytes whole = FileOf(MadeUpNetwork(random));
    CHECK(Loads(whole));

    // Cut anywhere, or with something after its end.
    constexpr std::size_t CutStep = 211;
    for (std::size_t size = 0; size < whole.size(); size += size < TurnModelHeaderBytes ? 1 : CutStep) {
        CHECK(!Loads(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size))));
    }

    CHECK(!Loads(Bytes(whole.begin(), whole.end() - 1)));
    Bytes longer = whole;
    longer.push_back(0);
    CHECK(!Loads(longer));

    const auto changed = [&whole](std::size_t offset, auto value) {
        Bytes file = whole;
        Set(file, offset, value);
        return file;
    };
    constexpr std::uint32_t Huge = std::numeric_limits<std::uint32_t>::max();
    for (std::size_t offset = 0; offset < SecondsAt; offset += sizeof(std::uint32_t)) {
        CHECK(!Loads(changed(offset, Huge)));
        CHECK(!Loads(changed(offset, 0u)));
    }

    // Another version than those there are, or one file taken for the other.
    CHECK(!Loads(changed(VersionAt, ModelFileVersion)));
    CHECK(!Loads(changed(VersionAt, TurnModelFileVersion + 1)));
    constexpr float NotNumber = std::numeric_limits<float>::quiet_NaN();
    constexpr float Endless = std::numeric_limits<float>::infinity();
    for (const float seconds : { 0.0f, -Seconds, 0.009f, 0.0626f, 0.125f, NotNumber, Endless }) {
        CHECK(!Loads(changed(SecondsAt, seconds)));
    }

    for (const std::uint32_t layers : { 0u, 1u, 3u, 5u, MaxModelLayers + 1, Huge }) {
        CHECK(!Loads(changed(LayerCountAt, layers)));
    }

    for (const std::size_t offset : { OutputCountAt, RateEdgeCountAt }) {
        CHECK(!Loads(changed(offset, 0u)));
        CHECK(!Loads(changed(offset, Huge)));
    }

    CHECK(!Loads(changed(RateEdgesAt, 1.0f)));
    // Numbers of turns and bins that the first layer was not made for, and those beyond the limits.
    for (const std::uint32_t turns : { 0u, 2u, 4u, MaxPastTurns + 1, Huge }) {
        CHECK(!Loads(changed(TurnsAt, turns)));
    }

    for (const std::uint32_t edges : { 0u, 11u, MaxAimEdges + 1, Huge }) {
        CHECK(!Loads(changed(AimEdgeCountAt, edges)));
    }

    // Edges that do not rise from above 0, and settings that this version does not know.
    for (const float edge : { 0.0f, -1.0f, AimEdges[1], NotNumber, Endless }) {
        CHECK(!Loads(changed(AimEdgesAt, edge)));
    }

    CHECK(!Loads(changed(SumsAt, 1u)));
    CHECK(!Loads(changed(TurnModelHeaderBytes - sizeof(std::uint32_t), 1u)));
    // Speeds and sums that the first layer was not made for.
    for (const std::uint32_t count : { 1u, MaxPastTurns + 1, Huge }) {
        CHECK(!Loads(changed(SpeedsAt, count)));
        CHECK(!Loads(changed(SumCountAt, count)));
    }

    // Every layer's sizes, and a value of each that is no number.
    CHECK(!Loads(changed(TurnModelHeaderBytes, NotNumber)));
    CHECK(!Loads(changed(FirstLayerAt - sizeof(float), Endless)));
    std::size_t layerAt = FirstLayerAt;
    int layers = 0;
    while (layerAt < whole.size()) {
        std::uint32_t inputs = 0;
        std::uint32_t outputs = 0;
        std::memcpy(&inputs, whole.data() + layerAt, sizeof(inputs));
        std::memcpy(&outputs, whole.data() + layerAt + sizeof(inputs), sizeof(outputs));
        for (const std::uint32_t size : { 0u, inputs + 1, MaxModelWidth + 1, Huge }) {
            CHECK(!Loads(changed(layerAt, size)));
        }

        for (const std::uint32_t size : { 0u, outputs + 1, MaxModelWidth, MaxModelWidth + 1, Huge }) {
            CHECK(!Loads(changed(layerAt + sizeof(inputs), size)));
        }

        const std::size_t weightsAt = layerAt + sizeof(inputs) + sizeof(outputs);
        const std::size_t biasAt = weightsAt + static_cast<std::size_t>(inputs) * outputs * sizeof(float);
        CHECK(!Loads(changed(weightsAt, NotNumber)));
        CHECK(!Loads(changed(biasAt, Endless)));
        layerAt = biasAt + outputs * sizeof(float);
        layers++;
    }

    CHECK(layers == 6);
    // A model that was loaded is gone after one that is refused.
    Model model;
    std::string error;
    CHECK(model.Load(whole.data(), whole.size(), error));
    CHECK(!model.Load(longer.data(), longer.size(), error));
    CHECK(!model.Loaded());
}

// A file with speeds and sums, their numbers, and the sums' lengths, which rise from 1 to 16.
void TestToldRefused() {
    Random random(1);
    const Bytes whole = FileOf(MadeUpNetwork(random, 8, { 4, 8, 16 }));
    CHECK(Loads(whole));
    const auto changed = [&whole](std::size_t offset, std::uint32_t value) {
        Bytes file = whole;
        Set(file, offset, value);
        return file;
    };
    constexpr std::uint32_t Huge = std::numeric_limits<std::uint32_t>::max();
    for (const std::uint32_t speeds : { 0u, 7u, 9u, MaxPastTurns + 1, Huge }) {
        CHECK(!Loads(changed(SpeedsAt, speeds)));
    }

    for (const std::uint32_t sums : { 0u, 2u, 4u, MaxTurnSums + 1, Huge }) {
        CHECK(!Loads(changed(SumCountAt, sums)));
    }

    constexpr std::size_t LastSumAt = SumsAt + 2 * sizeof(std::uint32_t);
    for (const std::uint32_t length : { 0u, 8u, MaxPastTurns + 1, Huge }) {
        CHECK(!Loads(changed(LastSumAt, length)));
    }

    CHECK(!Loads(changed(SumsAt, 0u)));
    CHECK(Loads(changed(LastSumAt, 15u)));
    // As many of either as there may be.
    Network most = MadeUpNetwork(random, MaxPastTurns, { 1, 2, 3, 4, 5, 6, 7, 16 });
    CHECK(Loads(FileOf(most)));
}

// Files that say how a place is, whose habits bots have and what a coordinator goes by.
void TestPlacedRefused() {
    Random random(1);
    const Network network = MadeUpNetwork(random, 8, { 4, 8, 16 }, true);
    const Bytes whole = FileOf(network);
    CHECK(Loads(whole));
    const auto changed = [&whole](std::size_t offset, auto value) {
        Bytes file = whole;
        Set(file, offset, value);
        return file;
    };
    constexpr std::uint32_t Huge = std::numeric_limits<std::uint32_t>::max();
    constexpr std::size_t PlacesAt = SumsAt + 3 * sizeof(std::uint32_t);
    constexpr std::size_t HabitCountAt = PlacesAt + sizeof(std::uint32_t);
    constexpr std::size_t HabitFeaturesAt = HabitCountAt + sizeof(std::uint32_t);
    constexpr std::size_t HabitRowsAt = HabitFeaturesAt + 2 * sizeof(std::uint32_t);
    constexpr std::size_t PlanAt = HabitRowsAt + sizeof(std::uint32_t);
    for (const std::uint32_t count : { 0u, 1u, 29u, 31u, Huge }) {
        CHECK(!Loads(changed(PlacesAt, count)));
    }

    for (const std::uint32_t count : { 0u, 1u, 3u, MaxHabits + 1, Huge }) {
        CHECK(!Loads(changed(HabitCountAt, count)));
    }

    // Features that there are, one after the other.
    constexpr std::size_t LastHabitAt = HabitFeaturesAt + sizeof(std::uint32_t);
    for (const std::uint32_t feature : { 0u, 14u, FeatureInputs, Huge }) {
        CHECK(!Loads(changed(LastHabitAt, feature)));
    }

    CHECK(Loads(changed(LastHabitAt, FeatureInputs - 1)));
    for (const std::uint32_t rows : { 0u, 2u, 4u, MaxHabitRows + 1, Huge }) {
        CHECK(!Loads(changed(HabitRowsAt, rows)));
    }

    for (const std::uint32_t size : { 0u, 14u, 16u, Huge }) {
        CHECK(!Loads(changed(PlanAt, size)));
    }

    CHECK(!Loads(changed(PlanAt + sizeof(std::uint32_t), 1u)));
    // No numbers, and an end too early, in what comes after the layers.
    constexpr float NotNumber = std::numeric_limits<float>::quiet_NaN();
    const std::size_t planFrom = whole.size() - network.plan.size() * sizeof(float);
    const std::size_t habitsFrom = planFrom - network.habits.size() * sizeof(float);
    std::size_t shapeFrom = habitsFrom;
    for (const Layer &layer : network.shape) {
        shapeFrom -= 2 * sizeof(std::uint32_t) + (layer.weights.size() + layer.bias.size()) * sizeof(float);
    }

    for (const std::size_t offset : { shapeFrom + 2 * sizeof(std::uint32_t), habitsFrom, planFrom }) {
        CHECK(!Loads(changed(offset, NotNumber)));
        CHECK(!Loads(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(offset))));
    }

    // The shape's layers have sizes that fit, within their limit.
    constexpr std::uint32_t TooWide = 65;
    for (const std::uint32_t size : { 0u, ShapeInputCount + 1, Huge }) {
        CHECK(!Loads(changed(shapeFrom, size)));
        CHECK(!Loads(changed(shapeFrom + sizeof(std::uint32_t), size)));
    }

    Network wide = network;
    wide.shape[0] = Layer(ShapeInputCount, TooWide);
    wide.shape[1] = Layer(TooWide, 1);
    wide.shape[2] = Layer(1, 1);
    CHECK(!Loads(FileOf(wide)));
    wide.shape[0] = Layer(ShapeInputCount, TooWide - 1);
    wide.shape[1] = Layer(TooWide - 1, 1);
    CHECK(Loads(FileOf(wide)));

    // Each of the three alone, and what the network makes of them.
    Network alone = MadeUpNetwork(random);
    Model model;
    std::string error;
    Bytes file = FileOf(alone);
    CHECK(model.Load(file.data(), file.size(), error));
    CHECK(!model.GetTurnNetwork()->KnowsPlaces() && model.GetTurnNetwork()->HabitRows() == 0);
    CHECK(model.GetTurnNetwork()->Plan() == nullptr);
    alone.habitFeatures = network.habitFeatures;
    alone.habits = network.habits;
    file = FileOf(alone);
    CHECK(model.Load(file.data(), file.size(), error));
    CHECK(model.GetTurnNetwork()->HabitRows() == 3);
    Features features {};
    model.GetTurnNetwork()->PutHabits(2, features);
    CHECK(features[14] == network.habits[4] && features[300] == network.habits[5]);
    alone.habitFeatures.clear();
    alone.habits.clear();
    alone.plan = network.plan;
    file = FileOf(alone);
    CHECK(model.Load(file.data(), file.size(), error));
    const CoursePlan *plan = model.GetTurnNetwork()->Plan();
    CHECK(plan != nullptr && std::equal(plan->begin(), plan->end(), network.plan.begin()));
}

void TestPlacesRefused() {
    Random random(3);
    const Bytes whole = MadeUpPlaces(random);
    PlaceTable table;
    CHECK(LoadsPlaces(whole, table));
    for (std::size_t size = 0; size < PlaceHeaderBytes + PlaceCellBytes; size++) {
        CHECK(!LoadsPlaces(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size)), table));
    }

    CHECK(!LoadsPlaces(Bytes(whole.begin(), whole.end() - 1), table));
    Bytes longer = whole;
    longer.push_back(1);
    CHECK(!LoadsPlaces(longer, table));
    // Every word of the header but the grid's first cell.
    constexpr std::uint32_t Huge = std::numeric_limits<std::uint32_t>::max();
    constexpr std::size_t LowAt = 36;
    constexpr std::size_t SizeAt = 48;
    for (std::size_t offset = 0; offset < PlaceHeaderBytes; offset += sizeof(std::uint32_t)) {
        if (offset >= LowAt && offset < SizeAt) {
            continue;
        }

        for (const std::uint32_t value : { 0u, MaxPlaceGrid + 1, Huge }) {
            Bytes file = whole;
            Set(file, offset, value);
            const bool unused = offset + sizeof(std::uint32_t) == PlaceHeaderBytes;
            CHECK(LoadsPlaces(file, table) == (unused && value == 0));
        }
    }

    // The grid may reach past the map's box by two cells on each side, and a player's head by 36 units more in
    // height: the first cell may be from Least to Most.
    constexpr std::int32_t Least[] = { -6, -5, -1 };
    constexpr std::int32_t Most[] = { -2, -1, 1 };
    for (std::size_t axis = 0; axis < std::size(Least); axis++) {
        const std::int32_t farthest = static_cast<std::int32_t>(MaxPlaceGrid) + 1;
        const std::int32_t least = Least[axis];
        const std::int32_t most = Most[axis];
        for (const std::int32_t low : { -farthest, least - 1, least, most, most + 1, farthest }) {
            Bytes file = whole;
            Set(file, LowAt + axis * sizeof(std::uint32_t), static_cast<std::uint32_t>(low));
            CHECK(LoadsPlaces(file, table) == (low >= least && low <= most));
        }
    }

    // The box counts as its middle and half size have it, to the last bit, as for the tool that makes the files:
    // by those this one begins a little past -1000, and test_botbrain_places.py has the same.
    {
        constexpr std::int32_t Past = -12;
        const Vec3 mins(-1000.0f, TableMins.y, TableMins.z);
        const Vec3 maxs(3991.929931640625f, TableMaxs.y, TableMaxs.z);
        for (const std::int32_t low : { Past, Past + 1 }) {
            Bytes file = whole;
            Set(file, LowAt, static_cast<std::uint32_t>(low));
            std::string error;
            CHECK(table.Load(file.data(), file.size(), TableCrc, mins, maxs, error) == (low > Past));
        }
    }

    // No more cells than that either, though all that are used lie within the map.
    for (const std::uint32_t steps : { 11u, 12u }) {
        Bytes file = whole;
        Set(file, SizeAt, steps);
        CHECK(LoadsPlaces(file, table) == (steps == 11));
    }

    // Cells out of order or out of the grid, and a row without any share.
    const std::vector<std::uint8_t> rows(2 * PlaceCellBytes, 1);
    CHECK(LoadsPlaces(PlaceFile({ 3, 188 }, rows), table));
    for (const std::vector<std::uint32_t> &cells :
        std::vector<std::vector<std::uint32_t>> { { 3, 3 }, { 4, 3 }, { 3, 189 }, { 3, Huge } }) {
        CHECK(!LoadsPlaces(PlaceFile(cells, rows), table));
    }

    std::vector<std::uint8_t> empty = rows;
    std::fill(empty.end() - PlaceBins, empty.end(), static_cast<std::uint8_t>(0));
    CHECK(!LoadsPlaces(PlaceFile({ 3, 188 }, empty), table));
    // Another version of the map, and no file at all.
    std::string error;
    CHECK(!table.Load(whole.data(), whole.size(), TableCrc + 1, TableMins, TableMaxs, error));
    CHECK(!table.Load(nullptr, 0, TableCrc, TableMins, TableMaxs, error));
}

// In one cell, whose middle is at 50, 50, terrorists that stand look east and those that run north look north;
// enemies come from the west. Counter-terrorists look everywhere alike.
void TestPlaceNumbers() {
    constexpr std::uint32_t Cell = 3 * 9 + 4;
    constexpr int East = 0;
    constexpr int West = PlaceBins / 2;
    constexpr int North = PlaceBins / 4;
    constexpr int NorthGait = 1 + 2;
    constexpr int AheadLooks = 1 + 2 * PlaceSectors;
    constexpr int AheadSights = AheadLooks + 1;
    constexpr int Level = AheadSights + 1;
    constexpr float Tolerance = 0.001f;
    std::vector<std::uint8_t> rows(PlaceCellBytes, 1);
    // Half of a row's share to either side of a direction, which is where two bins meet.
    const auto look = [&rows](int row, int bin) {
        const auto first = rows.begin() + static_cast<std::ptrdiff_t>(row) * PlaceBins;
        std::fill(first, first + PlaceBins, static_cast<std::uint8_t>(0));
        *(first + bin) = 255;
        *(first + (bin + PlaceBins - 1) % PlaceBins) = 255;
    };
    for (int gait = 0; gait < PlaceGaits; gait++) {
        look(gait, gait == NorthGait ? North : East);
    }

    look(PlaceGaits, West);
    PlaceTable table;
    CHECK(LoadsPlaces(PlaceFile({ Cell }, rows), table));
    const auto told = [&table](float x, float y, float yaw, float speed, bool terrorist) {
        constexpr float ToRadians = 3.14159265f / 180.0f;
        Features features {};
        // It runs north, whatever way it looks.
        features[0] = speed / 250.0f * std::cos((90.0f - yaw) * ToRadians);
        features[1] = speed / 250.0f * std::sin((90.0f - yaw) * ToRadians);
        features[10] = terrorist ? 1.0f : 0.0f;
        features[46] = std::sin(yaw * ToRadians);
        features[47] = std::cos(yaw * ToRadians);
        features[50] = (x - 50.0f) / 450.0f;
        features[51] = (y - 50.0f) / 350.0f;
        features[52] = (36.0f - 100.0f) / 100.0f;
        std::array<float, PlaceInputs> inputs {};
        table.Put(features, inputs.data());
        return inputs;
    };
    const auto is = [&](float value, float expected) {
        return std::fabs(value - expected) < Tolerance;
    };
    auto inputs = told(50.0f, 50.0f, 0.0f, 0.0f, true);
    CHECK(inputs[0] == PlaceByTable);
    CHECK(is(inputs[AheadLooks], 2.0f) && is(inputs[AheadSights], 0.0f) && is(inputs[Level], 1.0f));
    // Half of it within 5 degrees of the crosshair, a quarter on either side.
    constexpr int Middle = 1 + PlaceSectors / 2;
    CHECK(is(inputs[Middle], std::log(0.5f * 36.0f + 0.1f) / 2.0f));
    CHECK(is(inputs[Middle + 1], std::log(0.25f * 36.0f + 0.1f) / 2.0f) && is(inputs[Middle - 1], inputs[Middle + 1]));
    CHECK(is(inputs[1], std::log(0.1f) / 2.0f));
    // Looking west it sees where enemies come from and nobody looks; at speed the looks of its way count.
    inputs = told(50.0f, 50.0f, 180.0f, 0.0f, true);
    CHECK(is(inputs[AheadLooks], 0.0f) && is(inputs[AheadSights], 2.0f) && is(inputs[Level], 0.0f));
    CHECK(is(told(50.0f, 50.0f, 90.0f, 0.0f, true)[AheadLooks], 0.0f));
    CHECK(is(told(50.0f, 50.0f, 90.0f, 250.0f, true)[AheadLooks], 2.0f));
    CHECK(is(told(50.0f, 50.0f, 90.0f, 70.0f, true)[AheadLooks], 1.0f));
    CHECK(is(told(50.0f, 50.0f, 33.0f, 0.0f, false)[AheadLooks], 2.0f / 6.0f));
    // The one cell counts for all as long as some of it is near, and elsewhere there is nothing.
    CHECK(told(120.0f, 50.0f, 0.0f, 0.0f, true) == told(50.0f, 50.0f, 0.0f, 0.0f, true));
    CHECK((told(148.0f, 50.0f, 0.0f, 0.0f, true) == std::array<float, PlaceInputs> {}));
    CHECK((told(-300.0f, 50.0f, 0.0f, 0.0f, true) == std::array<float, PlaceInputs> {}));
}

constexpr float Certain = 40.0f;

// A network with one hidden layer of so many units, no choice of which is likelier than the others but
// that every key is up and every button released.
Network StillNetwork(std::uint32_t hidden = 1) {
    constexpr std::uint32_t PitchWidth = RateBinCount;
    Network network;
    network.layers = { Layer(InputCount, hidden), Layer(hidden, OutputCount),
        Layer(hidden + RateBinCount, PitchWidth), Layer(PitchWidth, RateBinCount) };
    std::vector<float> &bias = network.layers[1].bias;
    bias[OutputForward + MoveNone] = Certain;
    bias[OutputSide + MoveNone] = Certain;
    std::fill(bias.begin() + OutputWalk, bias.end(), -Certain);
    return network;
}

bb_model *CreateModel(const Network &network) {
    const Bytes file = FileOf(network);
    bb_model *model = nullptr;
    CHECK(bb_model_create(file.data(), static_cast<std::uint32_t>(file.size()), &model) == BB_OK);
    CHECK(bb_model_version(model) == TurnModelFileVersion);
    CHECK(bb_model_decision_seconds(model) == network.seconds);
    return model;
}

// The pitch goes with the yaw drawn: here both take the same bin, though each bin of the yaw is as likely.
void TestPitchFollowsYaw() {
    Network network = StillNetwork();
    Layer &told = network.layers[2];
    Layer &pitch = network.layers[3];
    for (int bin = 0; bin < RateBinCount; bin++) {
        told.Weight(bin, 1 + static_cast<std::uint32_t>(bin)) = 1.0f;
        pitch.Weight(bin, static_cast<std::uint32_t>(bin)) = Certain;
    }

    const Bytes file = FileOf(network);
    TurnNetwork read;
    std::string error;
    CHECK(read.Load(file.data(), file.size(), error));
    Random random(1);
    std::array<bool, RateBinCount> seen {};
    constexpr int Draws = 1000;
    for (int draw = 0; draw < Draws; draw++) {
        TurnNetwork::Thought thought;
        read.Evaluate(Features {}, PastTurns(), nullptr, thought);
        TurnBins drawn;
        const Action action = DrawAction(read, thought, random, nullptr, drawn);
        CHECK(drawn.pitch == drawn.yaw);
        CHECK(RateBin(action.yawRate) == drawn.yaw);
        CHECK(RateBin(action.pitchRate) == drawn.pitch);
        CHECK(action.forward == MoveNone && action.side == MoveNone && !action.walk && action.buttons == 0);
        seen[static_cast<std::size_t>(drawn.yaw)] = true;
    }

    CHECK(std::count(seen.begin(), seen.end(), true) == RateBinCount);
}

// Decisions come at the model's pace at any frame rate, early and late in a map: each on the first frame that
// is not before its time, which no frame's delay moves for those after it.
void TestClock() {
    constexpr double Step = Seconds;
    constexpr double PlayedSeconds = 60.0;
    constexpr double Slack = 0.001;
    for (const double start : { 1.0, 3000.0 }) {
        for (const int frames : { 60, 100, 500, 1000 }) {
            DecisionClock clock;
            const double frame = 1.0 / frames;
            int decisions = 0;
            double last = 0.0;
            double shortest = PlayedSeconds;
            double longest = 0.0;
            for (int index = 0; index < static_cast<int>(PlayedSeconds) * frames; index++) {
                // As the server has it, in single precision.
                const float time = static_cast<float>(start + index * frame);
                if (!clock.Due(time, Step)) {
                    continue;
                }

                if (decisions > 0) {
                    shortest = std::min(shortest, time - last);
                    longest = std::max(longest, time - last);
                }

                last = time;
                decisions++;
            }

            CHECK(std::abs(decisions - static_cast<int>(PlayedSeconds / Step + 0.5)) <= 1);
            // At 60 frames a second a step is two frames or three; at the others it is whole frames.
            const double shortestExpected = frames == 60 ? 2.0 * frame : Step;
            const double longestExpected = frames == 60 ? 3.0 * frame : Step;
            CHECK(std::fabs(shortest - shortestExpected) < Slack);
            CHECK(std::fabs(longest - longestExpected) < Slack);
        }
    }

    // A decision late by a step or more, and a time that went back, start it again.
    DecisionClock clock;
    CHECK(clock.Due(10.0, Step));
    CHECK(!clock.Due(10.02, Step));
    CHECK(clock.Due(10.09, Step));
    CHECK(!clock.Due(10.12, Step));
    CHECK(clock.Due(10.13, Step));
    CHECK(clock.Due(5.0, Step));
    CHECK(!clock.Due(5.03, Step));
    clock.Reset();
    CHECK(clock.Due(5.03, Step));
}

constexpr int SelfEntity = 1;
constexpr std::uint32_t Alive = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
constexpr std::uint16_t InAttack = 1u << 0;
constexpr std::uint16_t InAttack2 = 1u << 11;

// A bot alone in a room, asked for a command at so many frames a second.
class LoneBot {
public:
    LoneBot(bb_world *world, bb_bot_desc desc) {
        desc.policy = BB_POLICY_LEARNED;
        CHECK(bb_bot_create(world, &desc, &m_bot) == BB_OK);
        m_player.entity_index = SelfEntity;
        m_player.team = BB_TEAM_TERRORIST;
        m_player.flags = Alive;
        m_player.origin = { -400.0f, 0.0f, 36.0f };
        m_player.health = 100.0f;
        constexpr int Ak47 = 28;
        m_player.weapon_id = Ak47;
        m_player.weapon_clip = 15;
    }

    LoneBot(const LoneBot &) = delete;
    LoneBot &operator=(const LoneBot &) = delete;

    ~LoneBot() {
        bb_bot_destroy(m_bot);
    }

    // Its command at this time, which turns its view.
    bb_command Think(float time) {
        bb_snapshot snapshot {};
        snapshot.time = time;
        snapshot.players = &m_player;
        snapshot.player_count = 1;
        constexpr std::uint8_t CommandMilliseconds = 10;
        snapshot.fallback.msec = CommandMilliseconds;
        bb_command command {};
        CHECK(bb_bot_think(m_bot, &snapshot, &command) == BB_OK);
        m_player.view_angles = command.view_angles;
        return command;
    }

    // The game runs another command than the bot's.
    void Overrule(const bb_command &command) {
        bb_bot_ran(m_bot, &command);
        m_player.view_angles = command.view_angles;
    }

    std::uint32_t Decisions() const {
        return bb_bot_decisions(m_bot);
    }

    float Yaw() const {
        return m_player.view_angles.y;
    }

    void SetAlive(bool alive) {
        m_player.flags = alive ? Alive : 0u;
    }

private:
    bb_bot *m_bot = nullptr;
    bb_player_state m_player {};
};

bb_world *CreateRoom() {
    const Bytes bsp = RoomMap();
    const Bytes nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    bb_world_desc desc {};
    desc.map_name = "room";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    return world;
}

float YawBetween(float from, float to) {
    return std::remainder(to - from, 360.0f);
}

// A bot decides as often and turns as far at every frame rate, and evenly between two decisions.
void TestBotPace(bb_world *world) {
    constexpr int TurnBin = RateZeroBin + 7;
    constexpr float Start = 100.0f;
    constexpr int PlayedSeconds = 10;
    constexpr int DecisionsASecond = 25;
    Network network = StillNetwork();
    network.layers[1].bias[OutputYaw + TurnBin] = Certain;
    network.layers[1].bias[OutputPitch + RateZeroBin] = Certain;
    bb_model *model = CreateModel(network);
    float low = 0.0f;
    float high = 0.0f;
    RateBinRange(TurnBin, low, high);
    // Times are whole to 1/131072 of a second here, 1% of a frame at 1000 a second.
    const float rateTolerance = 0.02f * high;
    for (const int frames : { 60, 100, 500, 1000 }) {
        bb_bot_desc desc {};
        desc.model = model;
        LoneBot bot(world, desc);
        float lastYaw = 0.0f;
        float lastRate = 0.0f;
        float lastTime = 0.0f;
        std::uint32_t lastDecisions = 0;
        float turned = 0.0f;
        for (int frame = 0; frame < PlayedSeconds * frames; frame++) {
            const float time = Start + static_cast<float>(frame) / static_cast<float>(frames);
            const bb_command command = bot.Think(time);
            if (frame > 0) {
                const float rate = YawBetween(lastYaw, command.view_angles.y) / (time - lastTime);
                CHECK(rate > low - rateTolerance && rate < high + rateTolerance);
                CHECK(frame == 1 || bot.Decisions() != lastDecisions || std::fabs(rate - lastRate) < rateTolerance);
                lastRate = rate;
                turned += YawBetween(lastYaw, command.view_angles.y);
            }

            lastYaw = command.view_angles.y;
            lastTime = time;
            lastDecisions = bot.Decisions();
        }

        CHECK(std::abs(static_cast<int>(bot.Decisions()) - PlayedSeconds * DecisionsASecond) <= 1);
        CHECK(turned > low * (PlayedSeconds - 1) && turned < high * PlayedSeconds);
    }

    bb_model_destroy(model);
}

// What the network draws is what the bot does: it fires with nobody in sight, walks at the first draw, and
// neither what a server sets for models of version 1 nor a recorder changes anything.
void TestAsDrawn(bb_world *world, const std::string &directory) {
    constexpr float Start = 100.0f;
    constexpr int Commands = 400;
    constexpr float CommandSeconds = 0.01f;
    // Every choice as likely as the others.
    Network even = StillNetwork();
    std::fill(even.layers[1].bias.begin(), even.layers[1].bias.end(), 0.0f);
    bb_model *model = CreateModel(even);
    bb_bot_desc plain {};
    plain.model = model;
    bb_bot_desc set = plain;
    set.temperature = 0.1f;
    set.onset = 0.1f;
    set.skill.settle = 1.0f;
    set.skill.preaim_cut = 1.0f;
    const std::string path = directory + "/turn_network.bbroll";
    bb_recorder *recorder = nullptr;
    CHECK(bb_recorder_create(path.c_str(), &recorder) == BB_OK);
    set.recorder = recorder;
    int fired = 0;
    int zoomed = 0;
    int walked = 0;
    {
        LoneBot first(world, plain);
        LoneBot second(world, set);
        for (int command = 0; command < Commands; command++) {
            const float time = Start + static_cast<float>(command) * CommandSeconds;
            const bb_command one = first.Think(time);
            const bb_command two = second.Think(time);
            CHECK(one.view_angles.x == two.view_angles.x && one.view_angles.y == two.view_angles.y);
            CHECK(one.forward_move == two.forward_move && one.side_move == two.side_move);
            CHECK(one.buttons == two.buttons);
            fired += (one.buttons & InAttack) != 0 ? 1 : 0;
            zoomed += (one.buttons & InAttack2) != 0 ? 1 : 0;
            const float speed = std::hypot(one.forward_move, one.side_move);
            constexpr float WalkBelow = 200.0f;
            walked += speed > 0.0f && speed < WalkBelow ? 1 : 0;
        }
    }

    constexpr int Few = Commands / 5;
    CHECK(fired > Few);
    CHECK(zoomed > Few);
    CHECK(walked > Few);
    bb_recorder_destroy(recorder);
    CHECK(std::filesystem::file_size(path) == RolloutHeaderBytes);
    std::remove(path.c_str());
    bb_model_destroy(model);
}

// A bot's network is told of its last turns, the latest first, and of none after a death or a gap.
void TestToldTurns(bb_world *world) {
    constexpr int Left = RateZeroBin + 9;
    constexpr int Right = RateZeroBin - 9;
    constexpr float Start = 100.0f;
    constexpr std::uint32_t LastTurn = FeatureInputs;
    constexpr std::uint32_t TurnBefore = FeatureInputs + TurnInputs;
    // Left, left, right, right and so on: it turns the other way than two decisions ago, left if it knows of
    // none. It jumps after a turn to the right.
    Network network = StillNetwork(2);
    network.layers[0].Weight(0, TurnBefore + Left) = 1.0f;
    network.layers[0].Weight(1, LastTurn + Right) = 1.0f;
    Layer &outputs = network.layers[1];
    outputs.bias[OutputYaw + Left] = Certain;
    outputs.bias[OutputPitch + RateZeroBin] = Certain;
    outputs.Weight(OutputYaw + Right, 0) = 2.0f * Certain;
    outputs.Weight(OutputButtons + ActionJump, 1) = 2.0f * Certain;
    bb_model *model = CreateModel(network);
    bb_bot_desc desc {};
    desc.model = model;
    auto bot = std::make_unique<LoneBot>(world, desc);
    constexpr std::uint16_t InJump = 1u << 1;
    float time = Start;
    float yaw = 0.0f;
    const auto expect = [&](std::initializer_list<bool> lefts) {
        bool rightBefore = false;
        for (const bool left : lefts) {
            const bb_command command = bot->Think(time);
            CHECK((YawBetween(yaw, command.view_angles.y) > 0.0f) == left);
            CHECK(((command.buttons & InJump) != 0) == rightBefore);
            yaw = command.view_angles.y;
            rightBefore = !left;
            time += Seconds;
        }
    };
    expect({ true, true, false, false, true, true, false });
    bot->SetAlive(false);
    bot->Think(time);
    time += Seconds;
    bot->SetAlive(true);
    expect({ true, true, false });
    constexpr float Gap = 1.0f;
    time += Gap;
    expect({ true, true, false, false, true, true });
    // A server that is late breaks nothing off.
    constexpr float Hitch = 2.0f * Seconds;
    time += Hitch;
    expect({ false, false, true });
    bot.reset();
    bb_model_destroy(model);
}

// Where the game ran other commands than the bot's, its network is told what they did, as a recording
// would tell it.
void TestToldWhatRan(bb_world *world) {
    constexpr int Drawn = RateZeroBin + 9;
    constexpr float Start = 100.0f;
    static constexpr float CommandSeconds = 0.01f;
    static constexpr int CommandsADecision = 4;
    static constexpr float PushedRate = -100.0f;
    static constexpr std::uint16_t InDuck = 1u << 2;
    constexpr std::uint16_t InReload = 1u << 13;
    // As the features' names have them.
    constexpr std::uint32_t PreviousSide = PreviousActionOffset + 5;
    constexpr std::uint32_t PreviousButtons = PreviousActionOffset + 7;
    // Enough of it for any speed or sum to outweigh a button's odds.
    constexpr float Sure = 1000.0f;
    const int pushed = RateBin(PushedRate);
    // It turns left and presses nothing. It fires after a turn at the rate that something else turned it,
    // ducks after a step to the right, jumps after a crouch and reloads after such a turn's sum.
    Network network = StillNetwork(4);
    network.sums = { 1 };
    Layer first(InputCount + 2, 4);
    first.Weight(0, FeatureInputs + static_cast<std::uint32_t>(pushed)) = 1.0f;
    first.Weight(1, PreviousSide) = 1.0f;
    first.Weight(2, PreviousButtons + ActionDuck) = 1.0f;
    first.Weight(3, InputCount) = -1.0f;
    network.layers[0] = first;
    Layer &outputs = network.layers[1];
    outputs.bias[OutputYaw + Drawn] = Certain;
    outputs.bias[OutputPitch + RateZeroBin] = Certain;
    const int answers[] = { ActionAttack, ActionDuck, ActionJump, ActionReload };
    for (std::uint32_t unit = 0; unit < std::size(answers); unit++) {
        outputs.Weight(OutputButtons + answers[unit], unit) = Sure;
    }

    bb_model *model = CreateModel(network);
    bb_bot_desc desc {};
    desc.model = model;
    auto lone = std::make_unique<LoneBot>(world, desc);
    LoneBot &bot = *lone;
    int commands = 0;
    // One decision's commands, each of them changed by run; returns the buttons that it drew.
    const auto decide = [&](auto run) {
        std::uint16_t buttons = 0;
        const std::uint32_t before = bot.Decisions();
        for (int index = 0; index < CommandsADecision; index++) {
            const float yaw = bot.Yaw();
            bb_command command = bot.Think(Start + static_cast<float>(commands) * CommandSeconds);
            buttons = command.buttons;
            if (run(yaw, index, command)) {
                bot.Overrule(command);
            }

            commands++;
        }

        CHECK(bot.Decisions() == before + 1);
        return buttons;
    };
    const auto asDrawn = [](float, int, bb_command &) {
        return false;
    };
    CHECK(decide(asDrawn) == 0);
    CHECK(decide(asDrawn) == 0);
    // Told of its own commands it goes on as before.
    CHECK(decide([](float, int, bb_command &) { return true; }) == 0);
    CHECK(decide(asDrawn) == 0);

    // Something else turns the view.
    CHECK(decide([](float yaw, int, bb_command &command) {
        command.view_angles.y = yaw + PushedRate * CommandSeconds;
        return true;
    }) == 0);
    CHECK(decide(asDrawn) == (InAttack | InReload));
    CHECK(decide(asDrawn) == 0);

    // Keys held to the middle of the window count, and a crouch that was over before it.
    CHECK(decide([](float, int, bb_command &command) {
        command.side_move = 400.0f;
        return true;
    }) == 0);
    CHECK(decide(asDrawn) == InDuck);
    // The crouch that the network drew itself is told as well.
    constexpr std::uint16_t InJump = 1u << 1;
    CHECK(decide(asDrawn) == InJump);
    CHECK(decide([](float, int index, bb_command &command) {
        command.buttons = index == 0 ? InDuck : 0;
        return true;
    }) == 0);
    CHECK(decide(asDrawn) == InJump);
    // One late in the window goes to the next decision.
    CHECK(decide([](float, int index, bb_command &command) {
        command.buttons = index + 1 == CommandsADecision ? InDuck : 0;
        return true;
    }) == 0);
    CHECK(decide([](float, int, bb_command &command) {
        command.buttons = 0;
        return true;
    }) == 0);
    CHECK(decide(asDrawn) == InJump);
    lone.reset();
    bb_model_destroy(model);
}

// A bot of the library itself, whose network's inputs can be read, and the view that it really had.
class ToldBot {
public:
    ToldBot(const World &world, const Model &model, double start = 100.0)
        : m_bot(world, BB_POLICY_LEARNED, &model, 1), m_time(start) {
        m_player.entity_index = SelfEntity;
        m_player.team = BB_TEAM_TERRORIST;
        m_player.flags = Alive;
        m_player.origin = { -400.0f, 0.0f, 36.0f };
        m_player.health = 100.0f;
    }

    // Goes on by a frame of so many seconds and runs the bot's command.
    void Frame(float seconds) {
        bb_command command {};
        CHECK(m_bot.Think(NextSnapshot(seconds, false), command) == BB_OK);
        View(command.view_angles);
    }

    // The game runs this command and not the bot's last one, or sets the view itself, which is no turn.
    void Overrule(const bb_command &command) {
        m_bot.Ran(command);
        // A decision in this frame has been counted already.
        m_decisionsBefore = m_bot.Decisions();
        View(command.view_angles);
    }

    void SetView(const bb_vec3 &angles) {
        m_player.view_angles = angles;
    }

    void Die(float seconds) {
        bb_command command {};
        m_player.flags = 0;
        CHECK(m_bot.Think(NextSnapshot(seconds, false), command) == BB_OK);
        m_player.flags = Alive;
    }

    // A frame whose snapshot is of no use: the game runs the host's own command.
    void Fail(float seconds, const bb_command &fallback) {
        bb_command command {};
        const bb_vec3 origin = m_player.origin;
        const bb_snapshot snapshot = NextSnapshot(seconds, true);
        CHECK(m_bot.Think(snapshot, command) == BB_INVALID_ARGUMENT);
        m_player.origin = origin;
        m_bot.Ran(fallback);
        View(fallback.view_angles);
    }

    // The degrees the view went from the decision before to the latest one, up and down and to the side.
    bb_vec3 LastTurn() const {
        return { m_atDecision.x - m_atDecisionBefore.x, m_atDecision.y - m_atDecisionBefore.y, 0.0f };
    }

    // The same from its first command to the latest decision.
    const bb_vec3 &AtDecision() const {
        return m_atDecision;
    }

    std::uint32_t Decisions() const {
        return m_bot.Decisions();
    }

    const PastTurns &Told() const {
        return m_bot.ToldTurns();
    }

    float ToldFeature(int feature) const {
        return m_bot.ToldFeatures()[static_cast<std::size_t>(feature)];
    }

    const bb_vec3 &Angles() const {
        return m_player.view_angles;
    }

private:
    bb_snapshot NextSnapshot(float seconds, bool useless) {
        constexpr double MillisecondsPerSecond = 1000.0;
        m_time += static_cast<double>(seconds);
        bb_snapshot snapshot {};
        snapshot.time = static_cast<float>(m_time);
        snapshot.players = &m_player;
        snapshot.player_count = 1;
        const double milliseconds = static_cast<double>(seconds) * MillisecondsPerSecond + 0.5;
        constexpr double MostMilliseconds = std::numeric_limits<std::uint8_t>::max();
        snapshot.fallback.msec = static_cast<std::uint8_t>(std::min(milliseconds, MostMilliseconds));
        if (useless) {
            m_player.origin.x = std::numeric_limits<float>::quiet_NaN();
        }

        m_decisionsBefore = m_bot.Decisions();
        return snapshot;
    }

    // The command's view takes the place of the last one, from which a decision in this frame set out.
    void View(const bb_vec3 &angles) {
        if (m_bot.Decisions() != m_decisionsBefore) {
            m_atDecisionBefore = m_atDecision;
            m_atDecision = m_turned;
        }

        m_turned.x += angles.x - m_player.view_angles.x;
        m_turned.y += std::remainder(angles.y - m_player.view_angles.y, 360.0f);
        m_player.view_angles = angles;
    }

    Bot m_bot;
    bb_player_state m_player {};
    double m_time;
    std::uint32_t m_decisionsBefore = 0;
    // Without the jump from 180 to -180 degrees.
    bb_vec3 m_turned {};
    bb_vec3 m_atDecision {};
    bb_vec3 m_atDecisionBefore {};
};

void LoadRoom(World &world) {
    const Bytes bsp = RoomMap();
    const Bytes nav = NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
    std::string error;
    CHECK(world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error));
}

void LoadModel(const Network &network, Model &model) {
    const Bytes file = FileOf(network);
    std::string error;
    CHECK(model.Load(file.data(), file.size(), error));
}

// Turns to both sides at any speed up to 480 degrees a second, up and down at up to 20, and new ones at
// every decision.
Network RestlessNetwork() {
    constexpr int FastestYaw = 12;
    constexpr int FastestPitch = 3;
    Network network = StillNetwork();
    network.seconds = DecisionSeconds;
    std::vector<float> &bias = network.layers[1].bias;
    for (int bin = -FastestYaw; bin <= FastestYaw; bin++) {
        bias[static_cast<std::size_t>(OutputYaw + RateZeroBin + bin)] = Certain;
    }

    for (int bin = -FastestPitch; bin <= FastestPitch; bin++) {
        bias[static_cast<std::size_t>(OutputPitch + RateZeroBin + bin)] = Certain;
    }

    return network;
}

// The degrees of a turn that the network is told of.
bb_vec3 ToldAngles(const PastTurn &turn) {
    return { turn.rates.pitch * turn.seconds, turn.rates.yaw * turn.seconds, 0.0f };
}

// Late frames, one and several in a row, at every point of a decision: each turn that the network is told of is
// the one that the view went through, and so is the sum of them.
void TestToldAngles(const World &world) {
    constexpr float Frame = 0.01f;
    constexpr int Before = 60;
    constexpr int After = 40;
    constexpr int Phases = 7;
    // The rates and the sums are told in half precision.
    static constexpr float Share = 0.002f;
    static constexpr float Degrees = 0.01f;
    Model model;
    LoadModel(RestlessNetwork(), model);
    const auto near = [](float told, float went) {
        return std::fabs(told - went) <= Degrees + Share * std::fabs(went);
    };
    for (const float late : { 0.05f, 0.07f, 0.1f, 0.2f }) {
        for (const int row : { 1, 2, 5 }) {
            int wrong = 0;
            for (int phase = 0; phase < Phases; phase++) {
                ToldBot bot(world, model);
                std::vector<bb_vec3> views;
                for (int frame = 0; frame < Before + phase + row + After; frame++) {
                    const std::uint32_t before = bot.Decisions();
                    const int lateFrame = frame - Before - phase;
                    bot.Frame(lateFrame >= 0 && lateFrame < row ? late : Frame);
                    if (bot.Decisions() == before) {
                        continue;
                    }

                    views.push_back(bot.AtDecision());
                    const PastTurns &told = bot.Told();
                    CHECK(told.Count() == std::min<std::size_t>(views.size() - 1, MaxPastTurns));
                    if (told.Count() == 0) {
                        continue;
                    }

                    const bb_vec3 last = ToldAngles(told[0]);
                    const bb_vec3 went = bot.LastTurn();
                    wrong += near(last.x, went.x) && near(last.y, went.y) ? 0 : 1;
                    float sum = 0.0f;
                    float way = 0.0f;
                    for (std::uint32_t turn = 0; turn < told.Count(); turn++) {
                        const float yaw = ToldAngles(told[turn]).y;
                        sum += yaw;
                        way += std::fabs(yaw);
                    }

                    const float cameFrom = views[views.size() - 1 - told.Count()].y;
                    CHECK(std::fabs(sum - (views.back().y - cameFrom)) <= Degrees * MaxPastTurns + Share * way);
                }
            }

            if (wrong != 0) {
                std::fprintf(stderr, "%d late frames of %.2f s: %d turns told wrongly\n", row, late, wrong);
            }

            CHECK(wrong == 0);
        }
    }
}

// On even frames a turn lasts from one decision to the next, to the last bit as recordings tell it, early and
// late in a map.
void TestToldOnEvenFrames(const World &world) {
    Model model;
    LoadModel(RestlessNetwork(), model);
    constexpr float PlayedSeconds = 20.0f;
    for (const double start : { 100.0, 3000.0 }) {
        for (const float frames : { 50.0f, 60.0f, 100.0f, 144.0f, 500.0f, 1000.0f }) {
            ToldBot bot(world, model, start);
            for (int frame = 0; frame < static_cast<int>(PlayedSeconds * frames); frame++) {
                const std::uint32_t before = bot.Decisions();
                bot.Frame(1.0f / frames);
                if (bot.Decisions() != before && bot.Told().Count() > 0) {
                    CHECK(bot.Told()[0].seconds == bot.ToldFeature(PreviousAgeFeature) * DecisionSeconds);
                }
            }
        }
    }
}

// The network is told of no longer time between two decisions than recordings hold.
void TestToldGap(const World &world) {
    constexpr float Frame = 0.01f;
    constexpr float LongestStep = 2.0f;
    constexpr float Rounding = 0.002f;
    constexpr int Before = 30;
    Model model;
    LoadModel(RestlessNetwork(), model);
    for (const float late : { 0.05f, 0.07f, 0.1f, 0.2f }) {
        ToldBot bot(world, model);
        for (int frame = 0; frame < Before; frame++) {
            bot.Frame(Frame);
        }

        // Each of two such frames in a row brings a decision, and the two are one frame apart.
        bot.Frame(late);
        const std::uint32_t before = bot.Decisions();
        bot.Frame(late);
        CHECK(bot.Decisions() == before + 1);
        const float expected = std::min(late / DecisionSeconds, LongestStep);
        CHECK(std::fabs(bot.ToldFeature(PreviousAgeFeature) - expected) < Rounding);
        CHECK(bot.Told().Count() > 1);
    }
}

// A view that is up against the steepest pitch does not go on, whatever was drawn.
void TestToldAtSteepestPitch(const World &world) {
    constexpr int Down = RateZeroBin + 10;
    constexpr float Frame = 0.01f;
    constexpr float Steepest = 89.0f;
    constexpr float Tolerance = 0.05f;
    constexpr int Frames = 100;
    Network network = StillNetwork();
    network.layers[1].bias[OutputYaw + RateZeroBin] = Certain;
    network.layers[1].bias[OutputPitch + Down] = Certain;
    Model model;
    LoadModel(network, model);
    ToldBot bot(world, model);
    int free = 0;
    int stopped = 0;
    for (int frame = 0; frame < Frames; frame++) {
        const std::uint32_t before = bot.Decisions();
        bot.Frame(Frame);
        if (bot.Decisions() == before || bot.Told().Count() == 0) {
            continue;
        }

        const PastTurn &told = bot.Told()[0];
        const float went = bot.LastTurn().x;
        CHECK(std::fabs(ToldAngles(told).x - went) < Tolerance);
        CHECK(told.bins.pitch == RateBin(told.rates.pitch));
        free += told.bins.pitch == Down ? 1 : 0;
        stopped += told.bins.pitch == RateZeroBin ? 1 : 0;
    }

    CHECK(bot.Angles().x == Steepest);
    CHECK(free > 5);
    CHECK(stopped > 5);
}

// When a snapshot is of no use the game runs the host's command, then and not a frame before.
void TestToldOfFallback(const World &world) {
    constexpr float Frame = 0.01f;
    constexpr int FramesADecision = 4;
    constexpr int Before = 5 * FramesADecision;
    constexpr float Pushed = 7.0f;
    constexpr float Tolerance = 0.05f;
    constexpr std::uint16_t InDuck = 1u << 2;
    constexpr int PreviousDuck = PreviousActionOffset + 7 + ActionDuck;
    Network network = RestlessNetwork();
    network.seconds = Seconds;
    Model model;
    LoadModel(network, model);
    for (int failed = 0; failed < FramesADecision; failed++) {
        for (const float pushed : { 0.0f, Pushed }) {
            ToldBot bot(world, model);
            // The first decision comes at once, each later one a step after.
            for (int frame = 0; frame <= Before + failed; frame++) {
                bot.Frame(Frame);
            }

            bb_command fallback {};
            fallback.view_angles = bot.Angles();
            fallback.view_angles.y += pushed;
            fallback.buttons = InDuck;
            bot.Fail(Frame, fallback);
            // A key that goes down after the middle of a decision belongs to the next one, and so it does if the
            // frame of a decision fails, which is then made a frame later.
            std::vector<bool> ducks;
            const std::uint32_t decided = bot.Decisions();
            while (bot.Decisions() < decided + 3) {
                const std::uint32_t before = bot.Decisions();
                bot.Frame(Frame);
                if (bot.Decisions() != before) {
                    CHECK(std::fabs(ToldAngles(bot.Told()[0]).y - bot.LastTurn().y) < Tolerance);
                    CHECK(std::fabs(ToldAngles(bot.Told()[0]).x - bot.LastTurn().x) < Tolerance);
                    ducks.push_back(bot.ToldFeature(PreviousDuck) != 0.0f);
                }
            }

            const bool early = failed == 0;
            CHECK(ducks[0] == early && ducks[1] == !early && !ducks[2]);
        }
    }
}

// The game sets the view, before, in or after a frame in which something else turned it: what is told is how the view
// was turned, and not that.
void TestToldOfSetView(const World &world) {
    constexpr float Frame = 0.01f;
    constexpr int FramesADecision = 4;
    constexpr int Before = 5 * FramesADecision;
    constexpr float Pushed = 7.0f;
    constexpr float Tolerance = 0.05f;
    Network network = RestlessNetwork();
    network.seconds = Seconds;
    Model model;
    LoadModel(network, model);
    for (int set = 0; set < 2 * FramesADecision; set++) {
        for (int pushed = 0; pushed < FramesADecision; pushed++) {
            for (const bool fails : { false, true }) {
                ToldBot bot(world, model);
                std::uint32_t told = 0;
                for (int frame = 0; frame < Before + 3 * FramesADecision; frame++) {
                    const std::uint32_t before = bot.Decisions();
                    if (frame == Before + set) {
                        bot.SetView({ -20.0f, 170.0f, 0.0f });
                    }

                    bb_command command {};
                    command.view_angles = bot.Angles();
                    command.view_angles.y += Pushed;
                    if (fails && frame == Before + pushed) {
                        bot.Fail(Frame, command);
                    } else {
                        bot.Frame(Frame);
                    }

                    if (bot.Decisions() != before && bot.Told().Count() > 0) {
                        CHECK(std::fabs(ToldAngles(bot.Told()[0]).y - bot.LastTurn().y) < Tolerance);
                        CHECK(std::fabs(ToldAngles(bot.Told()[0]).x - bot.LastTurn().x) < Tolerance);
                        told++;
                    }

                    if (!fails && frame == Before + pushed) {
                        command.view_angles = bot.Angles();
                        command.view_angles.y += Pushed;
                        bot.Overrule(command);
                    }
                }

                CHECK(told > 5);
            }
        }
    }
}

// A bot has one person's habits for a life, and in the next one another's; without any in its model it draws none.
void TestHabits(const World &world) {
    constexpr std::array<int, 2> HabitFeatures = { 14, 300 };
    constexpr int Rows = 4;
    constexpr int Lives = 60;
    constexpr int Frames = 30;
    constexpr float Frame = 0.01f;
    // Longer than two decisions of one episode are apart.
    constexpr float Gap = 0.5f;
    Network network = RestlessNetwork();
    Model without;
    LoadModel(network, without);
    network.habitFeatures = { 14, 300 };
    for (int row = 0; row < Rows; row++) {
        network.habits.push_back(static_cast<float>(row + 1));
        network.habits.push_back(static_cast<float>(-row - 1));
    }

    Model with;
    LoadModel(network, with);
    ToldBot plain(world, without);
    ToldBot bot(world, with);
    ToldBot same(world, with);
    std::array<int, Rows + 1> drawn {};
    for (int life = 0; life < Lives; life++) {
        float habit = 0.0f;
        for (int frame = 0; frame < Frames; frame++) {
            const float seconds = frame == Frames / 2 ? Gap : Frame;
            plain.Frame(seconds);
            bot.Frame(seconds);
            same.Frame(seconds);
            habit = frame == 0 ? bot.ToldFeature(HabitFeatures[0]) : habit;
            CHECK(bot.ToldFeature(HabitFeatures[0]) == habit && bot.ToldFeature(HabitFeatures[1]) == -habit);
            CHECK(same.ToldFeature(HabitFeatures[0]) == habit);
            CHECK(plain.ToldFeature(HabitFeatures[0]) == 0.0f && plain.ToldFeature(HabitFeatures[1]) == 0.0f);
        }

        drawn[static_cast<std::size_t>(habit)]++;
        plain.Die(Frame);
        bot.Die(Frame);
        same.Die(Frame);
    }

    CHECK(drawn[0] == 0);
    CHECK(std::all_of(drawn.begin() + 1, drawn.end(), [&](int count) {
        return count > Lives / Rows / 3;
    }));
}

// A world hands its table to the bots that know places, and takes only one of its own map.
void TestWorldPlaces(bb_world *world) {
    Random random(1);
    Network soft = MadeUpNetwork(random, 8, { 4, 8, 16 }, true);
    // So that no choice is certain and what it is told of places shows in what it draws.
    constexpr float Softness = 0.2f;
    for (const std::size_t layer : { 3, 5 }) {
        for (float &weight : soft.layers[layer].weights) {
            weight *= Softness;
        }
    }

    bb_model *placed = CreateModel(soft);
    bb_model *plain = CreateModel(StillNetwork());
    CHECK(bb_model_knows_places(placed) == 1);
    CHECK(bb_model_knows_places(plain) == 0 && bb_model_knows_places(nullptr) == 0);
    bb_coordinator *team = nullptr;
    CHECK(bb_coordinator_create(world, nullptr, 0, BB_TEAM_TERRORIST, 1, &team) == BB_OK);
    CHECK(bb_coordinator_plan_by_course(team, placed) == 1);
    CHECK(bb_coordinator_plan_by_course(team, plain) == 0 && bb_coordinator_plan_by_course(team, nullptr) == 0);
    CHECK(bb_coordinator_plan_by_course(nullptr, placed) == 0);
    bb_coordinator_destroy(team);

    CHECK(bb_world_has_places(nullptr) == 0 && bb_world_has_places(world) == 0);
    Bytes file = MadeUpPlaces(random);
    const auto size = static_cast<std::uint32_t>(file.size());
    CHECK(bb_world_load_places(nullptr, file.data(), size) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_places(world, nullptr, size) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_places(world, file.data(), size) == BB_INVALID_MAP_DATA);
    const auto turns = [world, placed] {
        constexpr int Frames = 1000;
        bb_bot_desc desc {};
        desc.model = placed;
        LoneBot bot(world, desc);
        std::vector<float> yaws;
        for (int frame = 0; frame < Frames; frame++) {
            yaws.push_back(bot.Think(100.0f + static_cast<float>(frame) * 0.01f).view_angles.y);
        }

        return yaws;
    };
    const std::vector<float> byShape = turns();
    constexpr std::size_t CrcAt = 12;
    Set(file, CrcAt, bb_world_map_crc(world));
    CHECK(bb_world_load_places(world, file.data(), size) == BB_OK);
    CHECK(bb_world_has_places(world) == 1);
    CHECK(turns() != byShape);
    // One that is refused leaves none.
    Set(file, CrcAt, TableCrc);
    CHECK(bb_world_load_places(world, file.data(), size) == BB_INVALID_MAP_DATA);
    CHECK(bb_world_has_places(world) == 0);
    CHECK(turns() == byShape);
    bb_model_destroy(plain);
    bb_model_destroy(placed);
}

bool WriteBytes(const std::string &path, const Bytes &data) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }

    const bool written = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    return std::fclose(file) == 0 && written;
}

Bytes ReadBytes(const std::string &path) {
    Bytes data;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return data;
    }

    for (int byte = std::fgetc(file); byte != EOF; byte = std::fgetc(file)) {
        data.push_back(static_cast<std::uint8_t>(byte));
    }

    std::fclose(file);
    return data;
}

// A replay gives the map's table only to a model that is told of places, says whether it did, and stops at
// one that does not fit.
void TestReplayPlaces(const std::string &parent, std::uint32_t mapCrc) {
    constexpr int Frames = 500;
    const std::string directory = parent + "/turn_network_replay";
    std::error_code failure;
    std::filesystem::remove_all(directory, failure);
    std::filesystem::create_directories(directory, failure);
    const std::string mapBase = directory + "/room";
    const std::string output = directory + "/result.txt";
    demo::ReplayInput input;
    input.modelPath = directory + "/placed.bbmodel";
    input.snapshotPath = directory + "/match.bbsnap";
    input.mapsDirectory = directory;
    Random random(1);
    Network soft = MadeUpNetwork(random, 8, { 4, 8, 16 }, true);
    // As in TestWorldPlaces.
    constexpr float Softness = 0.2f;
    for (const std::size_t layer : { 3, 5 }) {
        for (float &weight : soft.layers[layer].weights) {
            weight *= Softness;
        }
    }

    const Bytes bsp = RoomMap();
    CHECK(WriteBytes(mapBase + ".bsp", bsp));
    CHECK(WriteBytes(mapBase + ".nav", NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()))));
    CHECK(WriteBytes(input.modelPath, FileOf(soft)));

    demo::SnapshotFileHeader header;
    header.mapName = "room";
    header.gameDirectory = "cstrike";
    header.recorderEntity = 1;
    header.maxClients = 1;
    header.mapCrc = mapCrc;
    demo::SnapshotWriter writer;
    std::string error;
    CHECK(writer.Open(input.snapshotPath, header, error));
    for (int frame = 0; frame < Frames; frame++) {
        bb_player_state player {};
        player.entity_index = 1;
        player.team = BB_TEAM_TERRORIST;
        player.flags = BB_PLAYER_ALIVE | BB_PLAYER_ON_GROUND;
        player.origin = { -200.0f, 0.0f, 36.0f };
        player.health = 100.0f;
        bb_snapshot snapshot {};
        snapshot.time = 100.0f + static_cast<float>(frame) * 0.01f;
        snapshot.players = &player;
        snapshot.player_count = 1;
        CHECK(writer.Write(snapshot, demo::SnapshotCommands(), error));
    }

    CHECK(writer.Close(error));

    demo::ReplayStats stats;
    CHECK(ReplayRecording(input, output, stats, error));
    CHECK(stats.decisions > 0 && stats.knowsPlaces && !stats.hasPlaces);
    const Bytes byShape = ReadBytes(output);
    Bytes table = MadeUpPlaces(random);
    constexpr std::size_t CrcAt = 12;
    Set(table, CrcAt, mapCrc);
    CHECK(WriteBytes(mapBase + ".bbplaces", table));
    // Such a bot writes no decisions to a rollout file, so none is begun.
    input.rolloutPath = directory + "/result.bbroll";
    demo::ReplayStats refused;
    CHECK(!ReplayRecording(input, output, refused, error) && error.find("version 2") != std::string::npos);
    CHECK(!std::filesystem::exists(input.rolloutPath));
    input.rolloutPath.clear();
    demo::ReplayStats told;
    CHECK(ReplayRecording(input, output, told, error));
    CHECK(told.knowsPlaces && told.hasPlaces && !byShape.empty() && ReadBytes(output) != byShape);
    Set(table, CrcAt, mapCrc + 1);
    CHECK(WriteBytes(mapBase + ".bbplaces", table));
    CHECK(!ReplayRecording(input, output, told, error) && !error.empty() && ReadBytes(output).empty());
    std::filesystem::remove_all(directory, failure);
}

// An enemy that only its team knows of is not shown to the network, which learned from none.
void TestNoHearsay(bb_world *world) {
    bb_model *model = CreateModel(StillNetwork());
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = model;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);
    bb_coordinator *team = nullptr;
    CHECK(bb_coordinator_create(world, nullptr, 0, BB_TEAM_TERRORIST, 1, &team) == BB_OK);
    constexpr int EnemyEntity = 2;
    constexpr int Ak47 = 28;
    bb_player_state players[2] {};
    for (bb_player_state &player : players) {
        player.flags = Alive;
        player.health = 100.0f;
        player.weapon_id = Ak47;
        player.weapon_clip = 15;
    }

    players[0].entity_index = SelfEntity;
    players[0].team = BB_TEAM_TERRORIST;
    players[0].origin = { -400.0f, 0.0f, 36.0f };
    players[1].entity_index = EnemyEntity;
    players[1].team = BB_TEAM_CT;
    players[1].origin = { -200.0f, 0.0f, 36.0f };
    players[1].flags |= BB_PLAYER_FIRING;
    bb_round_state round {};
    round.time_remaining = 100.0f;
    constexpr float Start = 100.0f;
    constexpr float UpdateSeconds = 0.1f;
    constexpr int Updates = 20;
    for (int update = 0; update < Updates; update++) {
        const float time = Start + static_cast<float>(update) * UpdateSeconds;
        // The first moment is of the freeze period, after which the round is live.
        round.flags = update == 0 ? BB_ROUND_FREEZE_PERIOD : 0u;
        bb_coordinator_update(team, players, 2, &round, time);
        // The bot itself sees nobody.
        bb_snapshot snapshot {};
        snapshot.time = time;
        snapshot.players = players;
        snapshot.player_count = 1;
        snapshot.round = round;
        snapshot.team = team;
        bb_command command {};
        CHECK(bb_bot_think(bot, &snapshot, &command) == BB_OK);
        CHECK(bb_bot_known_enemies(bot, nullptr, 0) == 0);
    }

    bb_coordinator_destroy(team);
    bb_bot_destroy(bot);
    bb_model_destroy(model);
}

} // namespace

int main(int argumentCount, char **arguments) {
    if (argumentCount != 2) {
        std::fprintf(stderr, "usage: turn_network_tests <scratch directory>\n");
        return 2;
    }

    Random plain(1);
    TestNumbers(MadeUpNetwork(plain), TurnFileDigest, TurnLogits, { 0, 1, 2, 3, 3, 3, 3, 3 });
    Random told(1);
    Network withSums = MadeUpNetwork(told, 8, { 4, 8, 16 });
    withSums.seconds = DecisionSeconds;
    TestNumbers(withSums, ToldFileDigest, ToldLogits, { 0, 1, 2, 3, 5, 8, 12, 16 });
    Random placed(1);
    Network withPlaces = MadeUpNetwork(placed, 8, { 4, 8, 16 }, true);
    withPlaces.seconds = DecisionSeconds;
    TestNumbers(withPlaces, PlacedFileDigest, PlacedLogits, { 0, 1, 2, 3, 5, 8, 12, 16 });
    Random cells(3);
    const Bytes places = MadeUpPlaces(cells);
    CHECK(Digest(places) == PlacesFileDigest);
    PlaceTable table;
    CHECK(LoadsPlaces(places, table));
    TestNumbers(withPlaces, TabledFileDigest, TabledLogits, { 0, 1, 2, 3, 5, 8, 12, 16 }, &table);
    TestPastTurns();
    TestRefused();
    TestNotForEvaluate();
    TestToldRefused();
    TestPlacedRefused();
    TestPlacesRefused();
    TestPlaceNumbers();
    TestPitchFollowsYaw();
    TestClock();
    CHECK(bb_model_version(nullptr) == 0);
    CHECK(bb_model_decision_seconds(nullptr) == 0.0f);
    bb_world *world = CreateRoom();
    TestBotPace(world);
    TestAsDrawn(world, arguments[1]);
    TestToldTurns(world);
    TestToldWhatRan(world);
    TestNoHearsay(world);
    TestWorldPlaces(world);
    TestReplayPlaces(arguments[1], bb_world_map_crc(world));
    World room("room");
    LoadRoom(room);
    TestToldAngles(room);
    TestToldOnEvenFrames(room);
    TestToldGap(room);
    TestToldAtSteepestPitch(room);
    TestToldOfFallback(room);
    TestToldOfSetView(room);
    TestHabits(room);
    bb_world_destroy(world);
    return g_failures == 0 ? 0 : 1;
}
