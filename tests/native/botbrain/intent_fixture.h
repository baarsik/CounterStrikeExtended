#pragma once

// Made-up files of held looks (.bbintent), as tools/botbrain_intent.py writes them.

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "features.h"
#include "intent.h"
#include "little_endian.h"

namespace botbrain_fixture {

struct IntentLayer {
    std::uint32_t inputs = 0;
    std::uint32_t outputs = 0;
    std::vector<float> weights;    // outputs rows of inputs
    std::vector<float> bias;
};

struct IntentNetwork {
    std::vector<float> mean;
    std::vector<float> scale;
    std::vector<IntentLayer> layers;
};

// The parabola of a turn's time, then the edges between the tenths of turns about it.
using IntentTurnLaw = std::vector<float>;

// The networks of the yaw and the pitch rates.
using IntentHand = std::array<IntentNetwork, 2>;

// A file that ends with a hand if it is of a version that has one.
inline std::vector<std::uint8_t> IntentFile(const IntentTurnLaw &law, const IntentNetwork &looker,
    const IntentNetwork &expecter, const cse::botbrain::LookUse &use = {},
    std::uint32_t version = cse::botbrain::FirstUseFileVersion, const IntentHand &hand = {}) {
    using namespace cse::botbrain;
    const char magic[] = "BBINTENT";
    std::vector<std::uint8_t> file(magic, magic + sizeof(magic) - 1);
    const auto putU32 = [&file](std::uint32_t value) {
        file.resize(file.size() + sizeof(value));
        PutU32(file, file.size() - sizeof(value), value);
    };
    const auto putFloats = [&file](const std::vector<float> &values) {
        for (const float value : values) {
            file.resize(file.size() + sizeof(value));
            PutF32(file, file.size() - sizeof(value), value);
        }
    };
    for (const std::uint32_t value : { version, FeatureVersion, static_cast<std::uint32_t>(IntentInputCount),
             static_cast<std::uint32_t>(IntentOutputCount), static_cast<std::uint32_t>(LookCandidateCount),
             static_cast<std::uint32_t>(LookYawBinCount), static_cast<std::uint32_t>(LookPitchBinCount),
             static_cast<std::uint32_t>(LookTurnBinCount) }) {
        putU32(value);
    }

    putFloats(law);
    if (version >= FirstUseFileVersion) {
        putFloats({ use.temperature, use.spread, use.expect, use.nearYaw, use.nearPitch, use.pull,
            static_cast<float>(use.draws) });
    }

    std::vector<const IntentNetwork *> networks = { &looker, &expecter };
    if (version >= FirstHandFileVersion) {
        networks.insert(networks.end(), { &hand[0], &hand[1] });
    }

    for (const IntentNetwork *network : networks) {
        putFloats(network->mean);
        putFloats(network->scale);
        putU32(static_cast<std::uint32_t>(network->layers.size()));
        for (const IntentLayer &layer : network->layers) {
            putU32(layer.inputs);
            putU32(layer.outputs);
            putFloats(layer.weights);
            putFloats(layer.bias);
        }
    }

    return file;
}

// A network that says the same of everything.
inline IntentNetwork ConstantNetwork(std::size_t inputs, const std::vector<float> &outputs) {
    IntentNetwork network;
    network.mean.assign(inputs, 0.0f);
    network.scale.assign(inputs, 1.0f);
    network.layers.push_back({ static_cast<std::uint32_t>(inputs), static_cast<std::uint32_t>(outputs.size()),
        std::vector<float>(inputs * outputs.size(), 0.0f), outputs });
    return network;
}

inline IntentNetwork ConstantIntent(const std::vector<float> &outputs) {
    return ConstantNetwork(static_cast<std::size_t>(cse::botbrain::IntentInputCount), outputs);
}

} // namespace botbrain_fixture
