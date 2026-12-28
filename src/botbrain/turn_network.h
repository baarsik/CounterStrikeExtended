#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "features.h"
#include "model.h"

namespace cse::botbrain {

// Limits of a version 2 model file, as MaxModelLayers and MaxModelWidth.
constexpr std::uint32_t TurnModelFileVersion = 2;
constexpr std::size_t TurnModelHeaderBytes = 256;
constexpr std::uint32_t MaxPastTurns = 16;
constexpr std::uint32_t MaxAimEdges = 32;
constexpr std::uint32_t MaxPitchWidth = 512;
// No faster than commands come, and slow enough that two decisions are one episode.
constexpr float MinTurnDecisionSeconds = 0.01f;
constexpr float MaxTurnDecisionSeconds = 0.5f * MaxObservationGap;

// The rate bins a decision drew for the view.
struct TurnBins {
    int yaw = RateZeroBin;
    int pitch = RateZeroBin;
};

// The turns before a decision, the latest first, as far back as the bot knows them.
class PastTurns {
public:
    void Clear() {
        m_count = 0;
    }

    void Add(const TurnBins &turn);

    std::uint32_t Count() const {
        return m_count;
    }

    // index is below Count().
    const TurnBins &operator[](std::size_t index) const {
        return m_turns[index];
    }

private:
    std::array<TurnBins, MaxPastTurns> m_turns {};
    std::uint32_t m_count = 0;
};

// When decisions are due: every step on a clock that runs on, however often the bot is asked, so
// that a server's frames move single decisions but not their number.
class DecisionClock {
public:
    // Whether one is due now. One late by a step or more, and a time that went back, start the
    // clock again.
    bool Due(double time, double step);

    void Reset() {
        m_running = false;
    }

private:
    bool m_running = false;
    // In double precision: a sum of steps in single precision runs 0.1 % slow after 20 minutes.
    double m_next = 0.0;
};

// The network of a version 2 model file: the features, the last turns and the nearest enemy's angles
// as bins go through ReLU layers to the logits of Outputs, and a further layer that is told the yaw bin
// drawn corrects those of the pitch. People turn both ways at once, and drawn apart the two
// did not go together.
class TurnNetwork {
public:
    // What the network made of one moment.
    struct Thought {
        Outputs outputs {};
        // The sums of the layer that is yet to be told the yaw.
        std::array<float, MaxPitchWidth> pitch {};
    };

    // Reads a whole model file of version 2; on failure the network is not to be used.
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);

    // Seconds from one decision to the next.
    float Seconds() const {
        return m_seconds;
    }

    std::uint32_t Turns() const {
        return m_turns;
    }

    void Evaluate(const Features &features, const PastTurns &past, Thought &thought) const;
    // Adds to the pitch logits what this yaw bin makes of them; call it once for each Evaluate.
    void TellYaw(int yawBin, Thought &thought) const;

private:
    int AimBinCount() const {
        return 2 * static_cast<int>(m_aimEdges.size()) + 1;
    }

    // The bin of an angle in degrees: the middle one up to the first edge, then one more for each edge passed.
    int AimBin(float degrees) const;

    float m_seconds = 0.0f;
    std::uint32_t m_turns = 0;
    std::vector<float> m_aimEdges;
    std::vector<float> m_mean;
    std::vector<float> m_scale;
    std::vector<DenseLayer> m_hidden;
    DenseLayer m_output;
    // Its inputs are the last hidden layer, then a flag for each yaw bin.
    DenseLayer m_told;
    DenseLayer m_pitch;
};

// Draws an action as the odds stand: the yaw, then the pitch that the network gives with that yaw, the
// rest each on its own. previous is as for SampleAction. drawn receives the bins of the turn.
Action DrawAction(const TurnNetwork &network, TurnNetwork::Thought &thought, Random &random, const Action *previous,
    TurnBins &drawn);

} // namespace cse::botbrain
