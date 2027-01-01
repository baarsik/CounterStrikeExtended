#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "model.h"

namespace cse::botbrain {

// Reads a file's 32-bit values in order; at its end it gives zeros and says so.
class ValueReader {
public:
    ValueReader(const std::uint8_t *data, std::size_t size) : m_data(data), m_size(size) {
    }

    std::uint32_t U32();
    // Reads count floats; false at the file's end or if one is not finite.
    bool Floats(float *values, std::size_t count);
    // Makes room only for what the file holds.
    bool Floats(std::vector<float> &values, std::size_t count);

    bool AtEnd() const {
        return !m_short && m_position == m_size;
    }

    // What is still to be read.
    const std::uint8_t *Next() const {
        return m_data + m_position;
    }

    // Whether more was read than there is.
    bool Short() const {
        return m_short;
    }

private:
    bool Take(std::size_t values);

    const std::uint8_t *m_data;
    std::size_t m_size;
    std::size_t m_position = 0;
    bool m_short = false;
};

// Reads a layer of so many inputs and, if outputs is not 0, of so many outputs. Returns null, or what
// is wrong.
const char *ReadLayer(ValueReader &reader, std::uint32_t inputs, std::uint32_t outputs, std::uint32_t mostOutputs,
    DenseLayer &layer);

// A multilayer perceptron with what its inputs are standardized by, as in a file of looks (.bbintent).
class ScaledNetwork {
public:
    // Reads one of so many inputs and outputs, at most MaxModelWidth each. Returns
    // null, or what is wrong, and then the network is not to be used.
    const char *Read(ValueReader &reader, std::uint32_t inputs, std::uint32_t outputs);

    bool Loaded() const {
        return !m_layers.empty();
    }

    void Run(const float *inputs, float *outputs) const;

private:
    std::vector<float> m_mean;
    std::vector<float> m_scale;
    std::vector<DenseLayer> m_layers;
};

} // namespace cse::botbrain
