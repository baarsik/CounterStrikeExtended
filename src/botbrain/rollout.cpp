#include "rollout.h"

#include <cstring>
#include <vector>

#include "half.h"

namespace cse::botbrain {

namespace {

constexpr char RolloutMagic[8] = { 'B', 'B', 'R', 'O', 'L', 'L', '\0', '\0' };

// Little-endian fields into a byte buffer.
class Writer {
public:
    explicit Writer(std::vector<std::uint8_t> &bytes) : m_bytes(bytes) {
    }

    void U8(std::uint8_t value) {
        m_bytes.push_back(value);
    }

    void U16(std::uint16_t value) {
        constexpr int ByteBits = 8;
        U8(static_cast<std::uint8_t>(value));
        U8(static_cast<std::uint8_t>(value >> ByteBits));
    }

    void U32(std::uint32_t value) {
        constexpr int HalfBits = 16;
        U16(static_cast<std::uint16_t>(value));
        U16(static_cast<std::uint16_t>(value >> HalfBits));
    }

    void F32(float value) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        U32(bits);
    }

private:
    std::vector<std::uint8_t> &m_bytes;
};

} // namespace

Recorder::~Recorder() {
    if (m_file != nullptr) {
        std::fclose(m_file);
    }
}

bool Recorder::Open(const std::string &path, std::string &error) {
    if (m_file != nullptr) {
        std::fclose(m_file);
    }

    m_file = std::fopen(path.c_str(), "wb");
    if (m_file == nullptr) {
        error = "cannot create " + path;
        return false;
    }

    std::vector<std::uint8_t> header(RolloutMagic, RolloutMagic + sizeof(RolloutMagic));
    Writer writer(header);
    writer.U32(RolloutFileVersion);
    writer.U32(static_cast<std::uint32_t>(RolloutHeaderBytes));
    writer.U32(FeatureVersion);
    writer.U32(static_cast<std::uint32_t>(FeatureCount));
    writer.U32(static_cast<std::uint32_t>(OutputCount));
    writer.U32(static_cast<std::uint32_t>(RolloutRecordBytes));
    writer.F32(DecisionSeconds);
    header.resize(RolloutHeaderBytes, 0);
    if (std::fwrite(header.data(), 1, header.size(), m_file) != header.size()) {
        std::fclose(m_file);
        m_file = nullptr;
        error = "cannot write " + path;
        return false;
    }

    return true;
}

std::uint32_t Recorder::NextEpisode() {
    return m_episodes++;
}

void Recorder::Write(const RolloutRecord &record) {
    if (m_file == nullptr) {
        return;
    }

    std::vector<std::uint8_t> bytes;
    bytes.reserve(RolloutRecordBytes);
    Writer writer(bytes);
    writer.U32(record.episode);
    writer.F32(record.time);
    writer.F32(record.reward);
    writer.F32(record.temperature);
    writer.U8(record.yawBin);
    writer.U8(record.pitchBin);
    writer.U8(record.forward);
    writer.U8(record.side);
    writer.U8(record.walk);
    writer.U8(record.buttons);
    writer.U8(record.flags);
    writer.U8(record.overruled);
    for (const float feature : record.features) {
        writer.U16(FloatToHalf(feature));
    }

    for (const float offset : record.offsets) {
        writer.U16(FloatToHalf(offset));
    }

    if (std::fwrite(bytes.data(), 1, bytes.size(), m_file) != bytes.size()) {
        std::fclose(m_file);
        m_file = nullptr;
    }
}

} // namespace cse::botbrain
