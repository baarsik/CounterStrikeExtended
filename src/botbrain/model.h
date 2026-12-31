#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "features.h"

namespace cse::botbrain {

// A learned policy: a multilayer perceptron from standardized features to the
// logits of every action part. Model files ("BBMODEL", version 1) come from
// tools/botbrain_train.py; docs/bot-brain.md describes the layout. Those of version 2
// hold a TurnNetwork (turn_network.h).
constexpr std::uint32_t ModelFileVersion = 1;
constexpr std::size_t ModelHeaderBytes = 128;
// Limits that keep a malformed file from asking for unbounded work; the width
// also bounds the activations Evaluate keeps on the stack.
constexpr std::uint32_t MaxModelLayers = 8;
constexpr std::uint32_t MaxModelWidth = 4096;
static_assert(FeatureCount <= static_cast<int>(MaxModelWidth));

// Output layout: logits of the yaw and pitch rate bins, the forward and side
// keys, then one logit each for walk and every button.
constexpr int OutputYaw = 0;
constexpr int OutputPitch = OutputYaw + RateBinCount;
constexpr int OutputForward = OutputPitch + RateBinCount;
constexpr int OutputSide = OutputForward + MoveClassCount;
constexpr int OutputWalk = OutputSide + MoveClassCount;
constexpr int OutputButtons = OutputWalk + 1;
constexpr int OutputCount = OutputButtons + ActionButtonCount;

using Outputs = std::array<float, OutputCount>;

// One fully connected layer of a network, for the policy and the coordinator.
struct DenseLayer {
    std::uint32_t inputs = 0;
    std::uint32_t outputs = 0;
    // inputs rows of outputs values, the transpose of a model file's order. An
    // output's sum must be added up in the order of its inputs, which leaves a
    // compiler nothing to do side by side; the outputs do not depend on each
    // other. So AddInputs goes over all outputs for a few inputs at a time:
    // compilers vectorize that without being allowed to reorder a sum, and
    // every sum comes out the same, to the last bit, as one output at a time.
    std::vector<float> weights;
    std::vector<float> bias;

    // Takes the weights in a model file's order, outputs rows of inputs
    // values, for the inputs and outputs set before.
    void SetWeights(const std::vector<float> &rows);

    // Adds to each of the outputs' sums its weights times values, which holds
    // the count inputs from first on, in their order. Leaves out inputs of 0:
    // the hidden layers of a policy of 512 x 512 gave 83% and 93% of them in a
    // replayed match. sums must not overlap values.
    void AddInputs(std::uint32_t first, std::uint32_t count, const float *values, float *sums) const;
};

class TurnNetwork;

class Model {
public:
    // Reads a model file from memory, of version 1 or 2; on failure the model stays empty.
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);

    // The same for whoever calls Evaluate: refuses one of version 2, whose network goes by past turns too.
    bool LoadForEvaluate(const std::uint8_t *data, std::size_t size, std::string &error);

    bool Loaded() const {
        return !m_layers.empty() || m_turnNetwork != nullptr;
    }

    // The network of a version 2 file, which plays by itself; null for version 1.
    const TurnNetwork *GetTurnNetwork() const {
        return m_turnNetwork.get();
    }

    // Of a model of version 1.
    void Evaluate(const Features &features, Outputs &outputs) const;

private:
    std::vector<float> m_mean;
    std::vector<float> m_scale;
    std::vector<DenseLayer> m_layers;
    std::shared_ptr<const TurnNetwork> m_turnNetwork;
};

// A small deterministic generator, so a seeded bot repeats its choices.
class Random {
public:
    explicit Random(std::uint64_t seed = 0) : m_state(seed) {
    }

    std::uint64_t Next();
    // Uniform in [0, 1).
    float Uniform();

private:
    std::uint64_t m_state;
};

// The temperature at which draws follow the distribution the model learned.
constexpr float ModelTemperature = 1.0f;
// The onset at which a bot starts to act as often as the model learned.
constexpr float ModelOnset = 1.0f;

// Draws an index from logits[0..count) by softmax.
int SampleSoftmax(const float *logits, int count, float temperature, Random &random);
// Draws a coin that comes up as often as the logistic function of logit.
bool SampleLogistic(float logit, float temperature, Random &random);
// Draws a rate bin, then a rate inside it. previous is the rate the last
// decision drew, 0 for none.
float SampleRate(const float *logits, float temperature, Random &random, float previous, int &bin);

// The shortest time over which a look bias turns the view to its point,
// unless the bias says otherwise.
constexpr float DefaultLookSeconds = 0.25f;

// How a bot's situation shifts the model's odds before a draw. Each factor
// multiplies the odds of some choices against the rest; 1 leaves them as the
// model learned.
struct Bias {
    // After a previous action held still: starting to pitch or to press a
    // movement key (above 0, at most ModelOnset).
    float onset = ModelOnset;
    // After a previous action held the yaw still: starting to turn it (above 0).
    float yawOnset = ModelOnset;
    // After a previous action that held forward and back still: starting to
    // press one of them (above 0, at most ModelOnset).
    float forwardOnset = ModelOnset;
    // Pressing forward (above 0).
    float forward = ModelOnset;
    // After a previous action that did not fire: starting to fire (above 0).
    float attackOnset = ModelOnset;
    // After a previous action that held forward: letting go of it (above 0).
    float forwardRelease = ModelOnset;
    // After a previous action that held a movement key: letting go of the
    // last one, to stand (above 0). After one that held none: pressing one
    // again (above 0).
    float stopBegin = ModelOnset;
    float stopLeave = ModelOnset;
    // The degrees of yaw from the view to where the bot's way leads, and the
    // factor on the odds of the pairs of movement keys that run along it,
    // within 45 degrees; those that run more than 90 degrees off it are
    // divided by it (above 0). Pressing none, and running across, keep theirs.
    float wayYaw = 0.0f;
    float way = ModelOnset;
    // Turning toward a point this many degrees of yaw and pitch from the
    // crosshair, at a rate that would not pass it within lookSeconds; 0
    // leaves an axis as learned.
    float lookYaw = 0.0f;
    float lookPitch = 0.0f;
    float lookSeconds = DefaultLookSeconds;
    // The factor on the odds of those turns against the other turns; holding
    // still keeps the odds the model gave it (above 0).
    float look = ModelOnset;
    // The factor on the odds of the turns as fast as those that would pass
    // the point within lookSeconds, toward it or away from it (above 0, at
    // most ModelOnset). Below ModelOnset the slowest turn to either side is
    // never one of them, however near the point is.
    float lookPassing = ModelOnset;
    // With a point lookPitch degrees away, the factor on the odds of holding
    // the pitch still against every other pitch rate (above 0).
    float lookPitchHold = ModelOnset;
    // Turning the yaw further in the direction of spinYaw, positive to the
    // left and 0 for neither (above 0).
    float spinYaw = 0.0f;
    float spin = ModelOnset;
    // The factor on the odds of every pitch rate but holding still, and on
    // those of pitch rates of fastPitchRate degrees a second or more on top
    // (above 0).
    float pitchMove = ModelOnset;
    float fastPitch = ModelOnset;
    float fastPitchRate = 0.0f;
    // The degrees of yaw and pitch from the crosshair to the end of the look
    // the bot holds, and the factor on the odds of each rate that, held for a
    // decision, leaves it (above 0, at most ModelOnset; ModelOnset for no
    // look). Turning toward it and holding still keep their odds.
    float goalYaw = 0.0f;
    float goalPitch = 0.0f;
    float rein = ModelOnset;
};

// What a draw chose from: the logits after every bias, before the
// temperature, and the rate bins drawn. A learner replaying a decision draws
// from the same odds by adding logits - outputs to its own outputs.
struct Draw {
    Outputs logits {};
    int yawBin = RateZeroBin;
    int pitchBin = RateZeroBin;
};

// Draws an action from a model's outputs: a rate bin and a rate inside it for
// yaw and pitch, a class for each movement key and a coin per flag. The view
// rate, movement key and walk logits are divided by temperature first, which
// must be positive: below ModelTemperature likely choices grow likelier.
// Buttons are drawn as learned: a lower temperature would make the rare
// presses, such as firing and crouching, rarer still.
// With a previous action, bias.onset and bias.yawOnset scale the odds of
// starting to act where that action held still, leaving the odds among the
// ways to start as they were, bias.attackOnset those of starting to fire
// where it did not fire, and bias.forwardRelease those of letting go of
// forward where it held forward; bias.forward, bias.look, bias.lookPassing,
// bias.lookPitchHold, bias.spin, bias.rein and bias.way apply with or without one.
// draw, when given, receives what the draw chose from.
Action SampleAction(const Outputs &outputs, Random &random, float temperature = ModelTemperature,
    const Action *previous = nullptr, const Bias &bias = Bias(), Draw *draw = nullptr);

} // namespace cse::botbrain
