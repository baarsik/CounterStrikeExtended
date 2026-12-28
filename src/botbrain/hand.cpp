#include "hand.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace cse::botbrain {

namespace {

// A decision's rate in a network's inputs: what a hand does at any speed looks alike.
float Squashed(float rate) {
    constexpr float Scale = 5.0f;
    return std::copysign(std::log1p(std::fabs(rate) / RateBinEdges[0]) / Scale, rate);
}

// A rate below the slowest bin is none.
float Seen(float rate) {
    return std::fabs(rate) < RateBinEdges[0] ? 0.0f : rate;
}

using Inputs = std::array<float, HandInputCount + RateBinCount>;
using RateLogits = std::array<float, RateBinCount>;

int DrawRateBin(const RateLogits &logits, float uniform) {
    const float top = *std::max_element(logits.begin(), logits.end());
    std::array<float, RateBinCount> sums;
    float sum = 0.0f;
    for (std::size_t bin = 0; bin < sums.size(); bin++) {
        sum += std::exp(logits[bin] - top);
        sums[bin] = sum;
    }

    const auto drawn = std::lower_bound(sums.begin(), sums.end(), uniform * sum);
    return std::min(static_cast<int>(drawn - sums.begin()), RateBinCount - 1);
}

// A rate of a bin, even over its logarithm: slower turns are the more frequent ones.
float RateIn(int bin, float uniform) {
    if (bin == RateZeroBin) {
        return 0.0f;
    }

    float low = 0.0f;
    float high = 0.0f;
    RateBinRange(std::max(bin, 2 * RateZeroBin - bin), low, high);
    const float rate = low * std::pow(high / low, uniform);
    return bin > RateZeroBin ? rate : -rate;
}

float SpeedBetween(float before, float after) {
    return before * after > 0.0f ? 2.0f * before * after / (before + after) : 0.0f;
}

} // namespace

void HandMemory::Moved(const TurnRates &rates) {
    constexpr std::array<float, HandBusySpans> BusySeconds = { 1.0f, 4.0f, 16.0f };
    const TurnRates seen { Seen(rates.yaw), Seen(rates.pitch) };
    std::move_backward(m_past.begin(), m_past.end() - 1, m_past.end());
    m_past[0] = seen;
    const std::array<bool, 3> rests = { seen.yaw == 0.0f, seen.pitch == 0.0f, seen.yaw == 0.0f && seen.pitch == 0.0f };
    for (std::size_t index = 0; index < rests.size(); index++) {
        m_still[index] = rests[index] ? m_still[index] + DecisionSeconds : 0.0f;
    }

    for (std::size_t span = 0; span < BusySeconds.size(); span++) {
        const float kept = std::exp(-DecisionSeconds / BusySeconds[span]);
        TurnRates &busy = m_busy[span];
        busy.yaw = busy.yaw * kept + (1.0f - kept) * std::fabs(Squashed(seen.yaw));
        busy.pitch = busy.pitch * kept + (1.0f - kept) * std::fabs(Squashed(seen.pitch));
    }
}

const char *HandModel::Read(ValueReader &reader) {
    const char *error = m_yaw.Read(reader, HandInputCount, RateBinCount);
    return error != nullptr ? error : m_pitch.Read(reader, HandInputCount + RateBinCount, RateBinCount);
}

TurnRates HandModel::Draw(const HandMemory &memory, const HandTurn &turn, Random &random) const {
    assert(Loaded());
    constexpr std::array<float, HandWayScales> WayDegrees = { 1.5f, 8.0f, 50.0f };
    constexpr float FreshSeconds = 0.15f;
    constexpr float LongestUntil = 1.0f;
    constexpr float SizeScale = 5.0f;
    constexpr float StillSeconds = 0.3f;
    Inputs inputs {};
    std::size_t next = 0;
    const auto put = [&inputs, &next](float value) {
        inputs[next++] = value;
    };
    for (const float way : { turn.yaw, turn.pitch }) {
        for (const float degrees : WayDegrees) {
            put(std::tanh(way / degrees));
        }
    }

    for (const auto axis : { &TurnRates::yaw, &TurnRates::pitch }) {
        for (const TurnRates &past : memory.m_past) {
            put(Squashed(past.*axis));
        }
    }

    const bool turns = turn.until > 0.0f;
    put(std::exp(-turn.since / FreshSeconds));
    put(std::exp(-turn.since));
    put(turns ? 1.0f : 0.0f);
    put(std::min(turn.until, LongestUntil));
    for (const float way : { turn.yaw, turn.pitch }) {
        put(turns ? Squashed(way / std::max(turn.until, DecisionSeconds)) : 0.0f);
    }

    put(std::log1p(turn.size) / SizeScale);
    put(turn.speed);
    put(turn.forward);
    put(turn.left);
    for (const float still : memory.m_still) {
        put(std::exp(-still / StillSeconds));
    }

    for (const float still : memory.m_still) {
        put(std::log1p(still));
    }

    for (const TurnRates &busy : memory.m_busy) {
        put(busy.yaw);
        put(busy.pitch);
    }

    assert(next == static_cast<std::size_t>(HandInputCount));
    RateLogits logits;
    TurnRates rates;
    m_yaw.Run(inputs.data(), logits.data());
    const int yawBin = DrawRateBin(logits, random.Uniform());
    rates.yaw = RateIn(yawBin, random.Uniform());
    // Yaw and pitch go together, so the pitch is drawn knowing the yaw.
    inputs[static_cast<std::size_t>(HandInputCount + yawBin)] = 1.0f;
    m_pitch.Run(inputs.data(), logits.data());
    const int pitchBin = DrawRateBin(logits, random.Uniform());
    rates.pitch = RateIn(pitchBin, random.Uniform());
    return rates;
}

TurnRates SpeedBetween(const TurnRates &before, const TurnRates &after) {
    return { SpeedBetween(before.yaw, after.yaw), SpeedBetween(before.pitch, after.pitch) };
}

} // namespace cse::botbrain
