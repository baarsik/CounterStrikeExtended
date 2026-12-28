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

// What one team knows of a map: points of x, y, z and weight, cells of three coordinates, and for each of those
// SightSources rows of SightBinCount counts.
struct IntentTeamSights {
    std::vector<float> points;
    std::vector<std::int32_t> cells;
    std::vector<std::uint8_t> counts;
};

struct IntentMapSights {
    std::uint32_t crc = 0;
    std::array<IntentTeamSights, 2> teams;
};

struct IntentSights {
    cse::botbrain::SightUse use;
    IntentNetwork watcher;
    std::vector<IntentMapSights> maps;
};

// A file that ends with a hand, or with sights, if it is of a version that has them.
inline std::vector<std::uint8_t> IntentFile(const IntentTurnLaw &law, const IntentNetwork &looker,
    const IntentNetwork &expecter, const cse::botbrain::LookUse &use = {},
    std::uint32_t version = cse::botbrain::FirstUseFileVersion, const IntentHand &hand = {},
    const IntentSights &sights = {}) {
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

    if (version >= FirstChanceFileVersion) {
        putFloats({ use.sure });
    }

    const auto putNetwork = [&](const IntentNetwork &network) {
        putFloats(network.mean);
        putFloats(network.scale);
        putU32(static_cast<std::uint32_t>(network.layers.size()));
        for (const IntentLayer &layer : network.layers) {
            putU32(layer.inputs);
            putU32(layer.outputs);
            putFloats(layer.weights);
            putFloats(layer.bias);
        }
    };
    std::vector<const IntentNetwork *> networks = { &looker, &expecter };
    if (version >= FirstHandFileVersion) {
        networks.insert(networks.end(), { &hand[0], &hand[1] });
    }

    for (const IntentNetwork *network : networks) {
        putNetwork(*network);
    }

    if (version < FirstSightFileVersion) {
        return file;
    }

    putU32(static_cast<std::uint32_t>(sights.maps.size()));
    if (sights.maps.empty()) {
        return file;
    }

    const SightUse &with = sights.use;
    putFloats({ with.share, with.patience, with.reach, with.expect, with.pull, static_cast<float>(with.draws) });
    putNetwork(sights.watcher);
    for (const IntentMapSights &map : sights.maps) {
        putU32(map.crc);
        for (const IntentTeamSights &team : map.teams) {
            constexpr std::size_t PointValues = 4;
            constexpr std::size_t CellValues = 3;
            constexpr std::size_t CellCounts = SightSources * SightBinCount;
            putU32(static_cast<std::uint32_t>(team.points.size() / PointValues));
            putFloats(team.points);
            putU32(static_cast<std::uint32_t>(team.cells.size() / CellValues));
            for (std::size_t cell = 0; cell * CellValues < team.cells.size(); cell++) {
                for (std::size_t value = 0; value < CellValues; value++) {
                    putU32(static_cast<std::uint32_t>(team.cells[cell * CellValues + value]));
                }

                const auto counts = team.counts.begin() + static_cast<std::ptrdiff_t>(cell * CellCounts);
                file.insert(file.end(), counts, counts + static_cast<std::ptrdiff_t>(CellCounts));
            }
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
