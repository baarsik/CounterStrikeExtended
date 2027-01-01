#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "features.h"
#include "hand.h"
#include "model.h"
#include "places.h"
#include "course_plan.h"

namespace cse::botbrain {

// Limits of a version 2 model file, as MaxModelLayers and MaxModelWidth.
constexpr std::uint32_t TurnModelFileVersion = 2;
constexpr std::size_t TurnModelHeaderBytes = 256;
constexpr std::uint32_t MaxPastTurns = 16;
constexpr std::uint32_t MaxAimEdges = 32;
constexpr std::uint32_t MaxPitchWidth = 512;
constexpr std::uint32_t MaxTurnSums = 8;
// Features that a file's table of habits may set, and how many people's habits it may have.
constexpr std::uint32_t MaxHabits = 8;
constexpr std::uint32_t MaxHabitRows = 65536;
// The longest time between two decisions that a network is told of, in steps of DecisionSeconds. The
// export gives no label to a longer window, so .13 % of the training rows of professionals and .45 % of
// public players' hold more, for what the server's clock was off the player's. Told of 4 steps rather
// than 1, three networks turned a quarter to a third slower on recordings, and so bots went still just
// after a hitch; at 2 it is 5 to 7 %.
constexpr float LongestToldSteps = 2.0f;
// No faster than commands come, and no slower than the network can be told.
constexpr float MinTurnDecisionSeconds = 0.01f;
constexpr float MaxTurnDecisionSeconds = LongestToldSteps * DecisionSeconds;
static_assert(2.0f * MaxTurnDecisionSeconds <= MaxObservationGap, "two decisions are one episode");
// The feature that tells how long ago the previous decision was, in steps of DecisionSeconds.
constexpr int PreviousAgeFeature = PreviousActionOffset + 1;

// The rate bins a decision drew for the view.
struct TurnBins {
    int yaw = RateZeroBin;
    int pitch = RateZeroBin;
};

// A decision's turn as the next one is told of it.
struct PastTurn {
    TurnBins bins;
    // Mean rates in degrees per second, and for how long.
    TurnRates rates;
    float seconds = 0.0f;
};

// The turns before a decision, the latest first, as far back as the bot knows them.
class PastTurns {
public:
    void Clear() {
        m_count = 0;
    }

    void Add(const PastTurn &turn);
    // Adds the latest one, or forgets them all, as features that hold it as the previous decision say:
    // the trainers knew of turns only from there. bins are that turn's, and seconds how long the view went
    // at its rates. The trainers took the time between the two decisions for that. On even frames the two
    // are one, and then theirs is kept to the last bit. After a late frame they are not: a decision's rates
    // turn the view over the time since the command before it, which the frame has made long already.
    void Follow(const Features &features, const TurnBins &bins, float seconds);

    std::uint32_t Count() const {
        return m_count;
    }

    // index is below Count().
    const PastTurn &operator[](std::size_t index) const {
        return m_turns[index];
    }

private:
    std::array<PastTurn, MaxPastTurns> m_turns {};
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
// as bins, and in some files how fast and how far the view turned of late and what is known of the
// place, go through ReLU layers to the logits of Outputs, and a further layer that is told the yaw bin
// drawn corrects those of the pitch. People turn both ways at once, and drawn apart the two did not go
// together.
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

    // How many values the first layer sees.
    std::uint32_t InputCount() const {
        return m_hidden.empty() ? 0 : m_hidden.front().inputs;
    }

    // Whether it is told of places, by a map's table or, without one, by the shape of the place.
    bool KnowsPlaces() const {
        return m_knowsPlaces;
    }

    // Of how many people the file has the habits, 0 when bots of it have none.
    std::uint32_t HabitRows() const {
        return m_habitRows;
    }

    // Sets the features that tell the network of a person's habits to those of this row.
    void PutHabits(std::uint32_t row, Features &features) const;

    // How a coordinator reads its bots' ways, null when it is not to.
    const CoursePlan *Plan() const {
        return m_hasPlan ? &m_plan : nullptr;
    }

    // Writes InputCount() values. places is the map's table, null without one.
    void Inputs(const Features &features, const PastTurns &past, const PlaceTable *places, float *inputs) const;

    void Evaluate(const Features &features, const PastTurns &past, const PlaceTable *places, Thought &thought) const;
    // Adds to the pitch logits what this yaw bin makes of them; call it once for each Evaluate.
    void TellYaw(int yawBin, Thought &thought) const;

private:
    int AimBinCount() const {
        return 2 * static_cast<int>(m_aimEdges.size()) + 1;
    }

    // The bin of an angle in degrees: the middle one up to the first edge, then one more for each edge passed.
    int AimBin(float degrees) const;
    // Writes how fast the last turns were and how far the view came in the last few.
    void PutSpeedsAndSums(const PastTurns &past, float *inputs) const;

    float m_seconds = 0.0f;
    std::uint32_t m_turns = 0;
    std::vector<float> m_aimEdges;
    // Of how many turns the network is told the speed, and over how many it is told each sum.
    std::uint32_t m_speeds = 0;
    std::vector<std::uint32_t> m_sums;
    bool m_knowsPlaces = false;
    PlaceShape m_shape;
    // The features that a row of habits sets, and the rows one after another.
    std::vector<std::uint32_t> m_habitFeatures;
    std::uint32_t m_habitRows = 0;
    std::vector<float> m_habits;
    bool m_hasPlan = false;
    CoursePlan m_plan {};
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
