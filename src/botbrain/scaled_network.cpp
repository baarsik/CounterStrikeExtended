#include "scaled_network.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <utility>

#include "little_endian.h"

namespace cse::botbrain {

std::uint32_t ValueReader::U32() {
    if (!Take(1)) {
        return 0;
    }

    const std::uint32_t value = ReadU32(m_data + m_position);
    m_position += sizeof(value);
    return value;
}

bool ValueReader::Floats(float *values, std::size_t count) {
    if (!Take(count)) {
        return false;
    }

    bool finite = true;
    for (std::size_t index = 0; index < count; index++) {
        values[index] = ReadF32(m_data + m_position);
        m_position += sizeof(float);
        finite = finite && std::isfinite(values[index]);
    }

    return finite;
}

bool ValueReader::Floats(std::vector<float> &values, std::size_t count) {
    if (!Take(count)) {
        return false;
    }

    values.resize(count);
    return Floats(values.data(), count);
}

bool ValueReader::Take(std::size_t values) {
    m_short = m_short || values > (m_size - m_position) / sizeof(float);
    return !m_short;
}

const char *ReadLayer(ValueReader &reader, std::uint32_t inputs, std::uint32_t outputs, std::uint32_t mostOutputs,
    DenseLayer &layer) {
    layer.inputs = reader.U32();
    layer.outputs = reader.U32();
    if (reader.Short()) {
        return "truncated model layer";
    }

    if (layer.inputs != inputs || layer.outputs == 0 || layer.outputs > mostOutputs
        || (outputs != 0 && layer.outputs != outputs)) {
        return "model layer sizes do not chain";
    }

    std::vector<float> rows;
    if (!reader.Floats(rows, static_cast<std::size_t>(layer.inputs) * layer.outputs)
        || !reader.Floats(layer.bias, layer.outputs)) {
        return "truncated or non-finite model weights";
    }

    layer.SetWeights(rows);
    return nullptr;
}

const char *ScaledNetwork::Read(ValueReader &reader, std::uint32_t inputs, std::uint32_t outputs) {
    m_layers.clear();
    if (!reader.Floats(m_mean, inputs) || !reader.Floats(m_scale, inputs)) {
        return "truncated or non-finite normalization of looks";
    }

    const std::uint32_t layerCount = reader.U32();
    if (layerCount == 0 || layerCount > MaxModelLayers) {
        return "unsupported layer count of looks";
    }

    std::vector<float> rows;
    for (std::uint32_t index = 0; index < layerCount; index++) {
        DenseLayer layer;
        layer.inputs = reader.U32();
        layer.outputs = reader.U32();
        const bool last = index + 1 == layerCount;
        if (layer.inputs != inputs || layer.outputs == 0 || layer.outputs > MaxModelWidth
            || (last && layer.outputs != outputs)) {
            return "layer sizes of looks do not chain";
        }

        if (!reader.Floats(rows, static_cast<std::size_t>(layer.inputs) * layer.outputs)
            || !reader.Floats(layer.bias, layer.outputs)) {
            return "truncated or non-finite weights of looks";
        }

        layer.SetWeights(rows);
        inputs = layer.outputs;
        m_layers.push_back(std::move(layer));
    }

    return nullptr;
}

void ScaledNetwork::Run(const float *inputs, float *outputs) const {
    assert(Loaded() && m_mean.size() <= MaxModelWidth);
    // Two layers' worth of activations, at most 32 KiB of stack.
    std::array<float, MaxModelWidth> first;
    std::array<float, MaxModelWidth> second;
    float *current = first.data();
    float *next = second.data();
    for (std::size_t index = 0; index < m_mean.size(); index++) {
        current[index] = (inputs[index] - m_mean[index]) * m_scale[index];
    }

    for (std::size_t index = 0; index < m_layers.size(); index++) {
        const DenseLayer &layer = m_layers[index];
        const bool hidden = index + 1 < m_layers.size();
        std::fill(next, next + layer.outputs, 0.0f);
        layer.AddInputs(0, layer.inputs, current, next);
        for (std::size_t output = 0; output < layer.outputs; output++) {
            const float sum = next[output] + layer.bias[output];
            next[output] = hidden ? std::max(sum, 0.0f) : sum;
        }

        std::swap(current, next);
    }

    std::copy(current, current + m_layers.back().outputs, outputs);
}

} // namespace cse::botbrain
