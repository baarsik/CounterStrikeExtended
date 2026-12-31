#include "model.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <utility>

#include "turn_network.h"

namespace cse::botbrain {

namespace {

constexpr char ModelMagic[8] = { 'B', 'B', 'M', 'O', 'D', 'E', 'L', '\0' };
// Header field offsets.
constexpr std::size_t VersionOffset = 8;
constexpr std::size_t HeaderSizeOffset = 12;
constexpr std::size_t FeatureVersionOffset = 16;
constexpr std::size_t FeatureCountOffset = 20;
constexpr std::size_t RateBinCountOffset = 24;
constexpr std::size_t ButtonCountOffset = 28;
constexpr std::size_t DecisionSecondsOffset = 32;
constexpr std::size_t LayerCountOffset = 36;
constexpr std::size_t OutputCountOffset = 40;
constexpr std::size_t RateEdgeCountOffset = 44;
constexpr std::size_t RateEdgesOffset = 48;
static_assert(RateEdgesOffset + RateBinEdgeCount * sizeof(float) <= ModelHeaderBytes);

class Cursor {
public:
    Cursor(const std::uint8_t *data, std::size_t size) : m_data(data), m_size(size) {
    }

    bool Has(std::size_t bytes) const {
        return bytes <= m_size - m_position;
    }

    std::uint32_t U32() {
        std::uint32_t value = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            value |= static_cast<std::uint32_t>(m_data[m_position++]) << shift;
        }

        return value;
    }

    float F32() {
        const std::uint32_t bits = U32();
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    // Reads count floats; false if any is not finite.
    bool Floats(std::size_t count, std::vector<float> &values) {
        values.resize(count);
        bool finite = true;
        for (float &value : values) {
            value = F32();
            finite = finite && std::isfinite(value);
        }

        return finite;
    }

    void Seek(std::size_t position) {
        m_position = position;
    }

    std::size_t Position() const {
        return m_position;
    }

    std::size_t Size() const {
        return m_size;
    }

private:
    const std::uint8_t *m_data;
    std::size_t m_size;
    std::size_t m_position = 0;
};

// Adds four inputs' weights times their values to every output's sum, in the
// order of the inputs. Values and not references, so that a compiler can tell
// that writing the sums does not change them.
void AddBatch(const float *row0, const float *row1, const float *row2, const float *row3, float factor0,
    float factor1, float factor2, float factor3, std::size_t outputs, float *sums) {
    for (std::size_t output = 0; output < outputs; output++) {
        float sum = sums[output] + row0[output] * factor0;
        sum += row1[output] * factor1;
        sum += row2[output] * factor2;
        sums[output] = sum + row3[output] * factor3;
    }
}

} // namespace

void DenseLayer::SetWeights(const std::vector<float> &rows) {
    assert(rows.size() == static_cast<std::size_t>(inputs) * outputs);
    weights.resize(rows.size());
    for (std::size_t output = 0; output < outputs; output++) {
        for (std::size_t input = 0; input < inputs; input++) {
            weights[input * outputs + output] = rows[output * inputs + input];
        }
    }
}

void DenseLayer::AddInputs(std::uint32_t first, std::uint32_t count, const float *values, float *sums) const {
    assert(first <= inputs && count <= inputs - first);
    // Inputs added in one pass over the outputs, so that each sum is loaded and
    // stored once for all of them. Four leave registers to spare on 32-bit x86,
    // which has eight.
    constexpr std::size_t BatchInputs = 4;
    // Read before the loops over the outputs: a compiler that takes the sums
    // for something that may overlap it could not vectorize them.
    const std::size_t width = outputs;
    std::array<const float *, BatchInputs> rows {};
    std::array<float, BatchInputs> factors {};
    std::size_t batched = 0;
    for (std::uint32_t index = 0; index < count; index++) {
        // Finite weights times 0 add nothing.
        if (values[index] == 0.0f) {
            continue;
        }

        rows[batched] = weights.data() + static_cast<std::size_t>(first + index) * width;
        factors[batched] = values[index];
        batched++;
        if (batched == BatchInputs) {
            AddBatch(rows[0], rows[1], rows[2], rows[3], factors[0], factors[1], factors[2], factors[3], width, sums);
            batched = 0;
        }
    }

    for (std::size_t index = 0; index < batched; index++) {
        const float *row = rows[index];
        const float factor = factors[index];
        for (std::size_t output = 0; output < width; output++) {
            sums[output] += row[output] * factor;
        }
    }
}

bool Model::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    m_mean.clear();
    m_scale.clear();
    m_layers.clear();
    m_turnNetwork.reset();
    if (data == nullptr || size < ModelHeaderBytes || std::memcmp(data, ModelMagic, sizeof(ModelMagic)) != 0) {
        error = "not a bot brain model file";
        return false;
    }

    Cursor cursor(data, size);
    cursor.Seek(VersionOffset);
    const std::uint32_t version = cursor.U32();
    if (version == TurnModelFileVersion) {
        const auto network = std::make_shared<TurnNetwork>();
        if (!network->Load(data, size, error)) {
            return false;
        }

        m_turnNetwork = network;
        return true;
    }

    if (version != ModelFileVersion) {
        error = "unsupported model file version";
        return false;
    }

    cursor.Seek(HeaderSizeOffset);
    const std::uint32_t headerBytes = cursor.U32();
    cursor.Seek(FeatureVersionOffset);
    const std::uint32_t featureVersion = cursor.U32();
    cursor.Seek(FeatureCountOffset);
    const std::uint32_t featureCount = cursor.U32();
    cursor.Seek(RateBinCountOffset);
    const std::uint32_t rateBins = cursor.U32();
    cursor.Seek(ButtonCountOffset);
    const std::uint32_t buttons = cursor.U32();
    cursor.Seek(DecisionSecondsOffset);
    const float decisionSeconds = cursor.F32();
    cursor.Seek(LayerCountOffset);
    const std::uint32_t layerCount = cursor.U32();
    cursor.Seek(OutputCountOffset);
    const std::uint32_t outputCount = cursor.U32();
    cursor.Seek(RateEdgeCountOffset);
    const std::uint32_t edgeCount = cursor.U32();
    if (headerBytes != ModelHeaderBytes) {
        error = "unexpected model header size";
        return false;
    }

    // A model is only valid for the features and actions it was trained on.
    if (featureVersion != FeatureVersion || featureCount != static_cast<std::uint32_t>(FeatureCount)
        || rateBins != static_cast<std::uint32_t>(RateBinCount)
        || buttons != static_cast<std::uint32_t>(ActionButtonCount) || decisionSeconds != DecisionSeconds
        || outputCount != static_cast<std::uint32_t>(OutputCount)
        || edgeCount != static_cast<std::uint32_t>(RateBinEdgeCount)) {
        error = "the model was trained for different features or actions";
        return false;
    }

    cursor.Seek(RateEdgesOffset);
    for (float edge : RateBinEdges) {
        if (cursor.F32() != edge) {
            error = "the model was trained with different rate bins";
            return false;
        }
    }

    if (layerCount == 0 || layerCount > MaxModelLayers) {
        error = "unsupported model layer count";
        return false;
    }

    cursor.Seek(ModelHeaderBytes);
    const std::size_t features = static_cast<std::size_t>(FeatureCount);
    if (!cursor.Has(2 * features * sizeof(float)) || !cursor.Floats(features, m_mean)
        || !cursor.Floats(features, m_scale)) {
        error = "truncated or non-finite model normalization";
        m_mean.clear();
        m_scale.clear();
        return false;
    }

    std::uint32_t inputs = static_cast<std::uint32_t>(FeatureCount);
    std::vector<DenseLayer> layers(layerCount);
    std::vector<float> rows;
    for (std::uint32_t index = 0; index < layerCount; index++) {
        DenseLayer &layer = layers[index];
        if (!cursor.Has(2 * sizeof(std::uint32_t))) {
            error = "truncated model layer";
            return false;
        }

        layer.inputs = cursor.U32();
        layer.outputs = cursor.U32();
        const bool last = index + 1 == layerCount;
        if (layer.inputs != inputs || layer.outputs == 0 || layer.outputs > MaxModelWidth
            || (last && layer.outputs != static_cast<std::uint32_t>(OutputCount))) {
            error = "model layer sizes do not chain";
            return false;
        }

        const std::size_t weights = static_cast<std::size_t>(layer.inputs) * layer.outputs;
        if (!cursor.Has((weights + layer.outputs) * sizeof(float)) || !cursor.Floats(weights, rows)
            || !cursor.Floats(layer.outputs, layer.bias)) {
            error = "truncated or non-finite model weights";
            return false;
        }

        layer.SetWeights(rows);
        inputs = layer.outputs;
    }

    if (cursor.Position() != cursor.Size()) {
        error = "unexpected data after the model";
        return false;
    }

    m_layers = std::move(layers);
    return true;
}

bool Model::LoadForEvaluate(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (!Load(data, size, error)) {
        return false;
    }

    if (m_turnNetwork != nullptr) {
        m_turnNetwork.reset();
        error = "a model of version 2 cannot be evaluated on single decisions";
        return false;
    }

    return true;
}

void Model::Evaluate(const Features &features, Outputs &outputs) const {
    assert(m_turnNetwork == nullptr);
    outputs.fill(0.0f);
    if (m_layers.empty()) {
        return;
    }

    // Two layers' worth of activations, at most 32 KiB of stack.
    std::array<float, MaxModelWidth> first;
    std::array<float, MaxModelWidth> second;
    float *current = first.data();
    float *next = second.data();
    for (std::size_t index = 0; index < features.size(); index++) {
        current[index] = (features[index] - m_mean[index]) * m_scale[index];
    }

    for (std::size_t index = 0; index < m_layers.size(); index++) {
        const DenseLayer &layer = m_layers[index];
        const bool hidden = index + 1 < m_layers.size();
        const std::size_t width = layer.outputs;
        const float *bias = layer.bias.data();
        std::fill(next, next + width, 0.0f);
        layer.AddInputs(0, layer.inputs, current, next);
        for (std::size_t output = 0; output < width; output++) {
            const float sum = next[output] + bias[output];
            next[output] = hidden ? std::max(sum, 0.0f) : sum;
        }

        std::swap(current, next);
    }

    std::copy(current, current + OutputCount, outputs.begin());
}

std::uint64_t Random::Next() {
    // SplitMix64.
    m_state += 0x9E3779B97F4A7C15ull;
    std::uint64_t value = m_state;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

float Random::Uniform() {
    // The top 24 bits fill a float's mantissa exactly.
    constexpr int MantissaBits = 24;
    constexpr float Scale = 1.0f / static_cast<float>(1u << MantissaBits);
    return static_cast<float>(Next() >> (64 - MantissaBits)) * Scale;
}

int SampleSoftmax(const float *logits, int count, float temperature, Random &random) {
    const float largest = *std::max_element(logits, logits + count);
    float total = 0.0f;
    for (int index = 0; index < count; index++) {
        total += std::exp((logits[index] - largest) / temperature);
    }

    // Rounding can leave a little of the total unspent: the draw then falls
    // to the last likely index, never to an unlikely one at the end.
    float remaining = random.Uniform() * total;
    int likely = 0;
    for (int index = 0; index < count; index++) {
        const float weight = std::exp((logits[index] - largest) / temperature);
        remaining -= weight;
        if (remaining < 0.0f) {
            return index;
        }

        if (weight > 0.0f) {
            likely = index;
        }
    }

    return likely;
}

bool SampleLogistic(float logit, float temperature, Random &random) {
    return random.Uniform() < 1.0f / (1.0f + std::exp(-logit / temperature));
}

float SampleRate(const float *logits, float temperature, Random &random, float previous, int &bin) {
    // Players' turning speeds rise and fall smoothly through a turn. Drawn
    // anywhere in its bin, a bot's speed went up, down and up again from one
    // decision to the next a third more than players' did. A rate drawn in
    // the bin of the last one stays this near it; one in another bin is
    // drawn anywhere in it, as pulling it toward the last rate too slowed the
    // bot's turns onto what it looked for.
    constexpr float RateCarry = 0.7f;
    bin = SampleSoftmax(logits, RateBinCount, temperature, random);
    if (bin == RateZeroBin) {
        return 0.0f;
    }

    float low = 0.0f;
    float high = 0.0f;
    RateBinRange(bin, low, high);
    const float drawn = low + (high - low) * random.Uniform();
    if (previous < low || previous >= high) {
        return drawn;
    }

    return previous * RateCarry + drawn * (1.0f - RateCarry);
}

// What a bot's way makes of the odds of a pair of movement keys, by classes.
static float WayFactor(int forward, int side, const Bias &bias) {
    // Where each pair takes a player, in degrees to the left of its view: back, none and forward, each with left,
    // none and right.
    constexpr float KeyYaws[MoveClassCount][MoveClassCount] = {
        { 135.0f, 180.0f, -135.0f },
        { 90.0f, 0.0f, -90.0f },
        { 45.0f, 0.0f, -45.0f },
    };
    constexpr float FullCircle = 360.0f;
    constexpr float AlongDegrees = 45.0f;
    constexpr float BackDegrees = 90.0f;
    if (forward == MoveNone && side == MoveNone) {
        return ModelOnset;
    }

    const float off = std::fabs(std::remainder(KeyYaws[forward][side] - bias.wayYaw, FullCircle));
    return off <= AlongDegrees ? bias.way : off > BackDegrees ? ModelOnset / bias.way : ModelOnset;
}

Action SampleAction(const Outputs &outputs, Random &random, float temperature, const Action *previous,
    const Bias &bias, Draw *draw) {
    assert(temperature > 0.0f);
    assert(bias.onset > 0.0f && bias.onset <= ModelOnset);
    assert(bias.forwardOnset > 0.0f && bias.forwardOnset <= ModelOnset);
    assert(bias.yawOnset > 0.0f && bias.forward > 0.0f && bias.attackOnset > 0.0f && bias.forwardRelease > 0.0f
        && bias.look > 0.0f && bias.lookSeconds > 0.0f && bias.lookPitchHold > 0.0f && bias.spin > 0.0f
        && bias.pitchMove > 0.0f && bias.fastPitch > 0.0f);
    assert(bias.stopBegin > 0.0f && bias.stopLeave > 0.0f);
    assert(bias.way > 0.0f);
    assert(bias.lookPassing > 0.0f && bias.lookPassing <= ModelOnset);
    assert(bias.rein > 0.0f && bias.rein <= ModelOnset);
    Outputs logits = outputs;
    // Scaling the odds of a choice by a factor after the temperature divides
    // the logits.
    const auto scale = [&](int index, float factor) {
        logits[static_cast<std::size_t>(index)] += std::log(factor) * temperature;
    };

    // The odds of every choice but holding still.
    const auto scaleStarts = [&](int start, int count, int still, float factor) {
        if (factor == ModelOnset) {
            return;
        }

        for (int index = 0; index < count; index++) {
            if (index != still) {
                scale(start + index, factor);
            }
        }
    };

    constexpr int MoveForward = MoveNone + 1;
    if (previous != nullptr) {
        if (previous->yawRate == 0.0f) {
            scaleStarts(OutputYaw, RateBinCount, RateZeroBin, bias.yawOnset);
        }

        if (previous->pitchRate == 0.0f) {
            scaleStarts(OutputPitch, RateBinCount, RateZeroBin, bias.onset);
        }

        if (previous->forward == MoveNone) {
            scaleStarts(OutputForward, MoveClassCount, MoveNone, bias.forwardOnset);
        } else if (previous->forward == MoveForward && bias.forwardRelease != ModelOnset) {
            scale(OutputForward + MoveNone, bias.forwardRelease);
        }

        if (previous->side == MoveNone) {
            scaleStarts(OutputSide, MoveClassCount, MoveNone, bias.onset);
            if (previous->forward == MoveNone) {
                scaleStarts(OutputForward, MoveClassCount, MoveNone, bias.stopLeave);
                scaleStarts(OutputSide, MoveClassCount, MoveNone, bias.stopLeave);
            } else if (bias.stopBegin != ModelOnset) {
                scale(OutputForward + MoveNone, bias.stopBegin);
            }
        }
    }

    if (bias.forward != ModelOnset) {
        scale(OutputForward + MoveForward, bias.forward);
    }

    // Against the other turns, look scales the odds of the rates that turn
    // toward a point error degrees away without passing it within lookSeconds,
    // and lookPassing those of the rates as fast as would pass it, toward it
    // or away from it. A rate bin is as fast as that if at its slowest rate
    // the view would turn further than error within lookSeconds, so a bin and
    // its mirror image always count alike; with a lookPassing below ModelOnset the
    // slowest bin on either side never is. Holding still keeps the share the
    // model gave it.
    const auto scaleTowards = [&](int start, float error) {
        if (bias.look == ModelOnset || error == 0.0f) {
            return;
        }

        const float *rates = logits.data() + start;
        const float top = *std::max_element(rates, rates + RateBinCount);
        const float fastest = std::fabs(error) / bias.lookSeconds;
        const bool slowed = bias.lookPassing != ModelOnset;
        float turns = 0.0f;
        float scaledTurns = 0.0f;
        for (int bin = 0; bin < RateBinCount; bin++) {
            if (bin == RateZeroBin) {
                continue;
            }

            float low = 0.0f;
            float high = 0.0f;
            RateBinRange(bin, low, high);
            const bool towards = error > 0.0f ? low >= 0.0f : high <= 0.0f;
            const float slowest = std::min(std::fabs(low), std::fabs(high));
            const bool slowestBin = bin == RateZeroBin + 1 || bin == RateZeroBin - 1;
            const bool passing = slowest > fastest && !(slowed && slowestBin);
            const float weight = std::exp((rates[bin] - top) / temperature);
            turns += weight;
            if (towards && !passing) {
                scale(start + bin, bias.look);
                scaledTurns += weight * bias.look;
            } else if (slowed && passing) {
                scale(start + bin, bias.lookPassing);
                scaledTurns += weight * bias.lookPassing;
            } else {
                scaledTurns += weight;
            }
        }

        // Turns too unlikely to weigh anything leave holding still as it is.
        if (turns > 0.0f && scaledTurns > 0.0f) {
            scale(start + RateZeroBin, scaledTurns / turns);
        }
    };

    scaleTowards(OutputYaw, bias.lookYaw);
    scaleTowards(OutputPitch, bias.lookPitch);
    if (bias.lookPitch != 0.0f && bias.lookPitchHold != ModelOnset) {
        scale(OutputPitch + RateZeroBin, bias.lookPitchHold);
    }

    if (bias.spin != ModelOnset && bias.spinYaw != 0.0f) {
        const int first = bias.spinYaw > 0.0f ? RateZeroBin + 1 : 0;
        const int last = bias.spinYaw > 0.0f ? RateBinCount : RateZeroBin;
        for (int bin = first; bin < last; bin++) {
            scale(OutputYaw + bin, bias.spin);
        }
    }

    if (bias.pitchMove != ModelOnset || bias.fastPitch != ModelOnset) {
        for (int bin = 0; bin < RateBinCount; bin++) {
            if (bin == RateZeroBin) {
                continue;
            }

            float low = 0.0f;
            float high = 0.0f;
            RateBinRange(bin, low, high);
            const bool fast = std::min(std::fabs(low), std::fabs(high)) >= bias.fastPitchRate;
            scale(OutputPitch + bin, bias.pitchMove * (fast ? bias.fastPitch : ModelOnset));
        }
    }

    // At its slowest rate for a decision, a turn leaves a look if it goes away
    // from it or passes it by more than PassDegrees. Within HeldDegrees of the
    // look, only what ends farther off than that goes away. Replayed on 900
    // professionals' ways at a rein of 0.3, the policy then spent 31 per cent of
    // its resting time in rests over 2 s (they 30) and swung back 4.9 times a
    // minute (they 7.0). A rein that also charged slow turns toward a far look
    // gave 24 per cent and 9.6 swings: it left only flicks.
    const auto reinIn = [&](int start, float error) {
        constexpr float HeldDegrees = 4.0f;
        constexpr float PassDegrees = 3.0f;
        const float off = std::fabs(error);
        for (int bin = 0; bin < RateBinCount; bin++) {
            if (bin == RateZeroBin) {
                continue;
            }

            float low = 0.0f;
            float high = 0.0f;
            RateBinRange(bin, low, high);
            const float turned = std::min(std::fabs(low), std::fabs(high)) * DecisionSeconds;
            const bool towards = bin > RateZeroBin ? error > 0.0f : error < 0.0f;
            const bool leaves = towards ? turned > off + PassDegrees : off > HeldDegrees || off + turned > HeldDegrees;
            if (leaves) {
                scale(start + bin, bias.rein);
            }
        }
    };

    if (bias.rein != ModelOnset) {
        reinIn(OutputYaw, bias.goalYaw);
        reinIn(OutputPitch, bias.goalPitch);
    }

    Action action;
    int yawBin = RateZeroBin;
    int pitchBin = RateZeroBin;
    const float previousYaw = previous != nullptr ? previous->yawRate : 0.0f;
    const float previousPitch = previous != nullptr ? previous->pitchRate : 0.0f;
    action.yawRate = SampleRate(logits.data() + OutputYaw, temperature, random, previousYaw, yawBin);
    action.pitchRate = SampleRate(logits.data() + OutputPitch, temperature, random, previousPitch, pitchBin);
    // The side key is the last one held once the draw holds neither forward nor back.
    const bool lastSide = previous != nullptr && previous->side != MoveNone && bias.stopBegin != ModelOnset;
    if (bias.way != ModelOnset) {
        // The way weighs the two movement keys together. The key ahead is drawn by what its pairs weigh, and the
        // side key by its own pair with it, so both are drawn as ever and a learner is told the odds of each.
        for (int forward = 0; forward < MoveClassCount; forward++) {
            Outputs sides = logits;
            if (lastSide && forward == MoveNone) {
                sides[static_cast<std::size_t>(OutputSide + MoveNone)] += std::log(bias.stopBegin) * temperature;
            }

            const float *side = sides.data() + OutputSide;
            const float top = *std::max_element(side, side + MoveClassCount);
            float all = 0.0f;
            float weighed = 0.0f;
            for (int index = 0; index < MoveClassCount; index++) {
                const float share = std::exp((side[index] - top) / temperature);
                all += share;
                weighed += share * WayFactor(forward, index, bias);
            }

            scale(OutputForward + forward, weighed / all);
        }
    }

    action.forward = SampleSoftmax(logits.data() + OutputForward, MoveClassCount, temperature, random);
    if (lastSide && action.forward == MoveNone) {
        scale(OutputSide + MoveNone, bias.stopBegin);
    }

    if (bias.way != ModelOnset) {
        for (int index = 0; index < MoveClassCount; index++) {
            scale(OutputSide + index, WayFactor(action.forward, index, bias));
        }
    }

    action.side = SampleSoftmax(logits.data() + OutputSide, MoveClassCount, temperature, random);
    action.walk = SampleLogistic(outputs[OutputWalk], temperature, random);
    const bool firing = previous == nullptr || (previous->buttons & (1u << ActionAttack)) != 0;
    if (!firing && bias.attackOnset != ModelOnset) {
        logits[static_cast<std::size_t>(OutputButtons + ActionAttack)] += std::log(bias.attackOnset) * ModelTemperature;
    }

    for (int button = 0; button < ActionButtonCount; button++) {
        if (SampleLogistic(logits[static_cast<std::size_t>(OutputButtons + button)], ModelTemperature, random)) {
            action.buttons = static_cast<std::uint8_t>(action.buttons | (1u << button));
        }
    }

    if (draw != nullptr) {
        draw->logits = logits;
        draw->yawBin = yawBin;
        draw->pitchBin = pitchBin;
    }

    return action;
}

} // namespace cse::botbrain
