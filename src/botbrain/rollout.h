#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include "features.h"
#include "model.h"

namespace cse::botbrain {

// Rollouts: what learned bots decided and what came of it, for learning
// from play (tools/botbrain_rl.py). A rollout file ("BBROLL", version 1)
// holds a header, then one record per decision in the order decisions were
// made; docs/bot-brain.md describes the layout.
constexpr std::uint32_t RolloutFileVersion = 1;
constexpr std::size_t RolloutHeaderBytes = 64;

// RolloutRecord::flags.
enum RolloutFlag : std::uint8_t {
    // The episode's last decision: the bot died or left its team. A bot
    // destroyed alive leaves its episode cut short, without this flag.
    RolloutEnd = 1u << 0,
    // The bot held the fire it drew, with no enemy in sight lately.
    RolloutFireHeld = 1u << 1,
};

struct RolloutRecord {
    std::uint32_t episode = 0;
    float time = 0.0f;
    // What the host credited to the decision while it held.
    float reward = 0.0f;
    float temperature = ModelTemperature;
    std::uint8_t yawBin = RateZeroBin;
    std::uint8_t pitchBin = RateZeroBin;
    std::uint8_t forward = MoveNone;
    std::uint8_t side = MoveNone;
    std::uint8_t walk = 0;
    std::uint8_t buttons = 0;          // as drawn, ActionButton bits
    std::uint8_t flags = 0;            // RolloutFlag bits
    std::uint8_t overruled = 0;        // bb_part bits the host replaced while the decision held
    Features features {};
    // What the biases added to the model's logits for the draw.
    Outputs offsets {};
};

constexpr std::size_t RolloutRecordBytes = 4 * sizeof(std::uint32_t) + 8 * sizeof(std::uint8_t)
    + sizeof(std::uint16_t) * (FeatureCount + OutputCount);

// Writes the decisions of the bots that share it to one rollout file.
class Recorder {
public:
    Recorder() = default;
    Recorder(const Recorder &) = delete;
    Recorder &operator=(const Recorder &) = delete;
    ~Recorder();

    // Creates path, replacing a file there, and writes the header.
    bool Open(const std::string &path, std::string &error);
    // A number no earlier episode of this recorder had.
    std::uint32_t NextEpisode();
    // Stops recording after the first write that fails.
    void Write(const RolloutRecord &record);

private:
    std::FILE *m_file = nullptr;
    std::uint32_t m_episodes = 0;
};

} // namespace cse::botbrain
