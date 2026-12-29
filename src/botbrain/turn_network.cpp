#include "turn_network.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <functional>
#include <iterator>
#include <utility>

#include "half.h"
#include "scaled_network.h"

namespace cse::botbrain {

namespace {

// As in features.cpp: a player slot's angles are shares of these many degrees.
constexpr float AimYawScale = 180.0f;
constexpr float AimPitchScale = 90.0f;
// And the previous decision's rates and its age.
constexpr float PreviousRateScale = 360.0f;
constexpr float PreviousAgeScale = DecisionSeconds;
constexpr int PreviousYawRateFeature = PreviousActionOffset + 2;
constexpr int PreviousPitchRateFeature = PreviousActionOffset + 3;
constexpr float FlagSet = 0.5f;
// The trainers cut the standardized features here.
constexpr float MaxScaledFeature = 30.0f;

// A rate, or an angle, so that slow turns differ as much as fast ones: about 0 to 3 up to 2000. Rounded
// as the trainers kept it.
float LogSpeed(float degrees) {
    constexpr float Slow = 5.0f;
    constexpr float Scale = 0.5f;
    return RoundToHalf(std::copysign(std::log1p(std::fabs(degrees) / Slow), degrees) * Scale);
}

// What a layer makes of the values before the bias is added.
void Sum(const DenseLayer &layer, const float *values, float *sums) {
    std::fill(sums, sums + layer.outputs, 0.0f);
    layer.AddInputs(0, layer.inputs, values, sums);
}

} // namespace

void PastTurns::Add(const PastTurn &turn) {
    std::move_backward(m_turns.begin(), m_turns.end() - 1, m_turns.end());
    m_turns.front() = turn;
    m_count = std::min(m_count + 1, MaxPastTurns);
}

void PastTurns::Follow(const Features &features, const TurnBins &bins, float seconds) {
    // A command says how long it is in whole milliseconds, so the two times agree to one at best.
    constexpr float EvenSeconds = 0.001f;
    const auto feature = [&features](int index) {
        return features[static_cast<std::size_t>(index)];
    };
    if (feature(PreviousActionOffset) <= FlagSet) {
        Clear();
        return;
    }

    const float between = feature(PreviousAgeFeature) * PreviousAgeScale;
    Add({ bins,
        { feature(PreviousYawRateFeature) * PreviousRateScale, feature(PreviousPitchRateFeature) * PreviousRateScale },
        std::fabs(between - seconds) <= EvenSeconds ? between : seconds });
}

bool DecisionClock::Due(double time, double step) {
    // Times of commands 10 ms apart, kept in single precision, land a little either side of a step.
    constexpr double Slack = 0.0005;
    const bool runs = m_running && time - m_next < step && m_next - time <= step + Slack;
    if (runs && time < m_next - Slack) {
        return false;
    }

    m_next = runs ? m_next + step : time + step;
    m_running = true;
    return true;
}

bool TurnNetwork::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    const auto fail = [&error](const char *reason) {
        error = reason;
        return false;
    };

    if (data == nullptr || size < TurnModelHeaderBytes) {
        return fail("truncated model header");
    }

    // The header's words in their order.
    ValueReader header(data, TurnModelHeaderBytes);
    constexpr int MagicWords = 2;
    for (int word = 0; word < MagicWords; word++) {
        header.U32();
    }

    const std::uint32_t version = header.U32();
    const std::uint32_t headerBytes = header.U32();
    if (version != TurnModelFileVersion || headerBytes != TurnModelHeaderBytes) {
        return fail("unexpected model header size");
    }

    const std::uint32_t featureVersion = header.U32();
    const std::uint32_t featureCount = header.U32();
    const std::uint32_t rateBins = header.U32();
    const std::uint32_t buttons = header.U32();
    float seconds = 0.0f;
    const bool secondsFinite = header.Floats(&seconds, 1);
    const std::uint32_t layerCount = header.U32();
    const std::uint32_t outputCount = header.U32();
    const std::uint32_t edgeCount = header.U32();
    if (featureVersion != FeatureVersion || featureCount != static_cast<std::uint32_t>(FeatureCount)
        || rateBins != static_cast<std::uint32_t>(RateBinCount)
        || buttons != static_cast<std::uint32_t>(ActionButtonCount)
        || outputCount != static_cast<std::uint32_t>(OutputCount)
        || edgeCount != static_cast<std::uint32_t>(RateBinEdgeCount)) {
        return fail("the model was trained for different features or actions");
    }

    std::array<float, RateBinEdgeCount> rateEdges {};
    if (!header.Floats(rateEdges.data(), rateEdges.size())
        || !std::equal(rateEdges.begin(), rateEdges.end(), std::begin(RateBinEdges))) {
        return fail("the model was trained with different rate bins");
    }

    if (!secondsFinite || seconds < MinTurnDecisionSeconds || seconds > MaxTurnDecisionSeconds) {
        return fail("unsupported time between the model's decisions");
    }

    const std::uint32_t turns = header.U32();
    const std::uint32_t aimEdgeCount = header.U32();
    if (turns > MaxPastTurns || aimEdgeCount == 0 || aimEdgeCount > MaxAimEdges) {
        return fail("unsupported number of past turns or aim bins");
    }

    std::vector<float> aimEdges;
    if (!header.Floats(aimEdges, aimEdgeCount) || aimEdges.front() <= 0.0f
        || std::adjacent_find(aimEdges.begin(), aimEdges.end(), std::greater_equal<float>()) != aimEdges.end()) {
        return fail("the edges of the model's aim bins do not rise");
    }

    // Files without speeds and sums have 0 for both, and so has one whose edges leave no room for them.
    const std::uint32_t speeds = header.U32();
    const std::uint32_t sumCount = header.U32();
    if (speeds > MaxPastTurns || sumCount > MaxTurnSums) {
        return fail("unsupported number of the model's speeds or sums");
    }

    std::vector<std::uint32_t> sums(sumCount);
    std::uint32_t shorter = 0;
    for (std::uint32_t &sum : sums) {
        sum = header.U32();
        if (sum <= shorter || sum > MaxPastTurns) {
            return fail("the lengths of the model's sums do not rise");
        }

        shorter = sum;
    }

    // All 0 in files from before places, habits and plans.
    const std::uint32_t placeInputs = header.U32();
    const std::uint32_t habitCount = header.U32();
    if ((placeInputs != 0 && placeInputs != static_cast<std::uint32_t>(PlaceInputs)) || habitCount > MaxHabits) {
        return fail("unsupported number of the model's place inputs or habits");
    }

    std::vector<std::uint32_t> habitFeatures(habitCount);
    for (std::size_t index = 0; index < habitFeatures.size(); index++) {
        habitFeatures[index] = header.U32();
        if (habitFeatures[index] >= featureCount || (index > 0 && habitFeatures[index] <= habitFeatures[index - 1])) {
            return fail("the features of the model's habits do not rise");
        }
    }

    const std::uint32_t habitRows = header.U32();
    if (habitRows > MaxHabitRows || (habitRows == 0) != (habitCount == 0)) {
        return fail("unsupported number of people's habits in the model");
    }

    const std::uint32_t planSize = header.U32();
    if (planSize != 0 && planSize != CoursePlanSize) {
        return fail("unsupported size of the model's plan");
    }

    // Whatever a later file puts there would be left out of what the bot does.
    const std::uint8_t *headerEnd = data + TurnModelHeaderBytes;
    if (std::any_of(header.Next(), headerEnd, [](std::uint8_t byte) {
            return byte != 0;
        })) {
        return fail("unknown settings in the model header");
    }

    // The layer of outputs and at least one before it, which the pitch's layer goes on from.
    if (layerCount < 2 || layerCount > MaxModelLayers) {
        return fail("unsupported model layer count");
    }

    m_seconds = seconds;
    m_turns = turns;
    m_aimEdges = std::move(aimEdges);
    m_speeds = speeds;
    m_sums = std::move(sums);
    m_knowsPlaces = placeInputs != 0;
    m_habitFeatures = std::move(habitFeatures);
    m_habitRows = habitRows;
    m_hasPlan = planSize != 0;
    ValueReader reader(data + TurnModelHeaderBytes, size - TurnModelHeaderBytes);
    if (!reader.Floats(m_mean, FeatureCount) || !reader.Floats(m_scale, FeatureCount)) {
        return fail("truncated or non-finite model normalization");
    }

    constexpr std::uint32_t MostInputs =
        FeatureCount + MaxPastTurns * 2 * RateBinCount + 2 * (2 * MaxAimEdges + 1) + 2 * (MaxPastTurns + MaxTurnSums)
        + PlaceInputs;
    static_assert(MostInputs <= MaxModelWidth);
    std::uint32_t inputs = static_cast<std::uint32_t>(FeatureCount) + m_turns * 2 * RateBinCount
        + 2 * static_cast<std::uint32_t>(AimBinCount()) + 2 * (m_speeds + sumCount) + placeInputs;
    const char *wrong = nullptr;
    m_hidden.clear();
    for (std::uint32_t index = 0; index + 1 < layerCount && wrong == nullptr; index++) {
        DenseLayer layer;
        wrong = ReadLayer(reader, inputs, 0, MaxModelWidth, layer);
        inputs = layer.outputs;
        m_hidden.push_back(std::move(layer));
    }

    if (wrong == nullptr) {
        wrong = ReadLayer(reader, inputs, OutputCount, OutputCount, m_output);
    }

    if (wrong == nullptr) {
        wrong = ReadLayer(reader, inputs + RateBinCount, 0, MaxPitchWidth, m_told);
    }

    if (wrong == nullptr) {
        wrong = ReadLayer(reader, m_told.outputs, RateBinCount, RateBinCount, m_pitch);
    }

    if (wrong == nullptr && m_knowsPlaces) {
        wrong = m_shape.Read(reader);
    }

    if (wrong != nullptr) {
        return fail(wrong);
    }

    if (!reader.Floats(m_habits, static_cast<std::size_t>(habitRows) * habitCount)
        || (m_hasPlan && !reader.Floats(m_plan.data(), m_plan.size()))) {
        return fail("truncated or non-finite habits or plan of the model");
    }

    return reader.AtEnd() || fail("unexpected data after the model");
}

int TurnNetwork::AimBin(float degrees) const {
    const float off = std::fabs(degrees);
    const auto passed = std::lower_bound(m_aimEdges.begin(), m_aimEdges.end(), off) - m_aimEdges.begin();
    const int middle = static_cast<int>(m_aimEdges.size());
    return degrees >= 0.0f ? middle + static_cast<int>(passed) : middle - static_cast<int>(passed);
}

void TurnNetwork::PutSpeedsAndSums(const PastTurns &past, float *inputs) const {
    // The trainers added up the angle times this.
    constexpr float SumScale = 2.0f;
    for (std::uint32_t turn = 0; turn < std::min(m_speeds, past.Count()); turn++) {
        inputs[turn] = LogSpeed(past[turn].rates.yaw);
        inputs[m_speeds + turn] = LogSpeed(past[turn].rates.pitch);
    }

    // Of the turns known, however few.
    float *sums = inputs + static_cast<std::size_t>(2) * m_speeds;
    float yaw = 0.0f;
    float pitch = 0.0f;
    std::uint32_t added = 0;
    for (std::size_t index = 0; index < m_sums.size(); index++) {
        for (; added < std::min(m_sums[index], past.Count()); added++) {
            yaw += past[added].rates.yaw * past[added].seconds;
            pitch += past[added].rates.pitch * past[added].seconds;
        }

        sums[2 * index] = LogSpeed(yaw * SumScale);
        sums[2 * index + 1] = LogSpeed(pitch * SumScale);
    }
}

void TurnNetwork::PutHabits(std::uint32_t row, Features &features) const {
    assert(row < m_habitRows);
    const float *habits = m_habits.data() + static_cast<std::size_t>(row) * m_habitFeatures.size();
    for (std::size_t index = 0; index < m_habitFeatures.size(); index++) {
        features[m_habitFeatures[index]] = habits[index];
    }
}

void TurnNetwork::Inputs(const Features &features, const PastTurns &past, const PlaceTable *places,
    float *inputs) const {
    std::fill(inputs, inputs + InputCount(), 0.0f);
    for (std::size_t index = 0; index < features.size(); index++) {
        inputs[index] =
            std::clamp((features[index] - m_mean[index]) * m_scale[index], -MaxScaledFeature, MaxScaledFeature);
    }

    // A turn that is not known has no flag, nor has an enemy that is not there.
    const auto flag = [inputs](std::size_t input) {
        inputs[input] = 1.0f;
    };
    std::size_t offset = features.size();
    for (std::uint32_t turn = 0; turn < std::min(m_turns, past.Count()); turn++) {
        const std::size_t bins = offset + static_cast<std::size_t>(turn) * 2 * RateBinCount;
        flag(bins + static_cast<std::size_t>(past[turn].bins.yaw));
        flag(bins + RateBinCount + static_cast<std::size_t>(past[turn].bins.pitch));
    }

    offset += static_cast<std::size_t>(m_turns) * 2 * RateBinCount;
    const auto enemy = [&features](int feature) {
        return features[static_cast<std::size_t>(PlayerOffset + feature)];
    };
    if (enemy(PlayerPresentFeature) > FlagSet) {
        flag(offset + static_cast<std::size_t>(AimBin(enemy(PlayerAimYawFeature) * AimYawScale)));
        flag(offset + static_cast<std::size_t>(AimBinCount() + AimBin(enemy(PlayerAimPitchFeature) * AimPitchScale)));
    }

    offset += static_cast<std::size_t>(2) * static_cast<std::size_t>(AimBinCount());
    PutSpeedsAndSums(past, inputs + offset);
    if (!m_knowsPlaces) {
        return;
    }

    offset += 2 * (m_speeds + m_sums.size());
    if (places != nullptr) {
        places->Put(features, inputs + offset);
    } else {
        m_shape.Put(features, inputs + offset);
    }
}

void TurnNetwork::Evaluate(const Features &features, const PastTurns &past, const PlaceTable *places,
    Thought &thought) const {
    assert(!m_hidden.empty());
    // Two layers' worth of activations, at most 32 KiB of stack.
    std::array<float, MaxModelWidth> first;
    std::array<float, MaxModelWidth> second;
    float *current = first.data();
    float *next = second.data();
    Inputs(features, past, places, current);
    for (const DenseLayer &layer : m_hidden) {
        Sum(layer, current, next);
        for (std::size_t output = 0; output < layer.outputs; output++) {
            next[output] = std::max(next[output] + layer.bias[output], 0.0f);
        }

        std::swap(current, next);
    }

    Sum(m_output, current, thought.outputs.data());
    for (std::size_t output = 0; output < thought.outputs.size(); output++) {
        thought.outputs[output] += m_output.bias[output];
    }

    std::copy(m_told.bias.begin(), m_told.bias.end(), thought.pitch.begin());
    m_told.AddInputs(0, m_hidden.back().outputs, current, thought.pitch.data());
}

void TurnNetwork::TellYaw(int yawBin, Thought &thought) const {
    constexpr float Drawn = 1.0f;
    m_told.AddInputs(m_hidden.back().outputs + static_cast<std::uint32_t>(yawBin), 1, &Drawn, thought.pitch.data());
    for (std::size_t output = 0; output < m_told.outputs; output++) {
        thought.pitch[output] = std::max(thought.pitch[output], 0.0f);
    }

    std::array<float, RateBinCount> added;
    std::copy(m_pitch.bias.begin(), m_pitch.bias.end(), added.begin());
    m_pitch.AddInputs(0, m_pitch.inputs, thought.pitch.data(), added.data());
    for (std::size_t bin = 0; bin < added.size(); bin++) {
        thought.outputs[OutputPitch + bin] += added[bin];
    }
}

Action DrawAction(const TurnNetwork &network, TurnNetwork::Thought &thought, Random &random, const Action *previous,
    TurnBins &drawn) {
    const float *logits = thought.outputs.data();
    const float yawBefore = previous != nullptr ? previous->yawRate : 0.0f;
    const float pitchBefore = previous != nullptr ? previous->pitchRate : 0.0f;
    Action action;
    action.yawRate = SampleRate(logits + OutputYaw, ModelTemperature, random, yawBefore, drawn.yaw);
    network.TellYaw(drawn.yaw, thought);
    action.pitchRate = SampleRate(logits + OutputPitch, ModelTemperature, random, pitchBefore, drawn.pitch);
    action.forward = SampleSoftmax(logits + OutputForward, MoveClassCount, ModelTemperature, random);
    action.side = SampleSoftmax(logits + OutputSide, MoveClassCount, ModelTemperature, random);
    action.walk = SampleLogistic(logits[OutputWalk], ModelTemperature, random);
    action.buttons = 0;
    for (int button = 0; button < ActionButtonCount; button++) {
        if (SampleLogistic(logits[OutputButtons + button], ModelTemperature, random)) {
            action.buttons = static_cast<std::uint8_t>(action.buttons | (1u << button));
        }
    }

    return action;
}

} // namespace cse::botbrain
