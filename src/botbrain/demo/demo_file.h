#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "common/legacy_demo_records.h"

namespace cse::botbrain::demo {

// Frame records of demo protocol 5. Values are fixed by the file format.
enum class FrameType : std::uint8_t {
    Startup = 0,
    Normal = 1,
    JumpTime = 2,
    HudCommand = 3,
    ClientData = 4,
    Stop = 5,
    Event = 6,
    WeaponAnimation = 7,
    Sound = 8,
    ClientDllMessage = 9,
};

struct DemoHeader {
    std::int32_t demoProtocol = 0;
    std::int32_t netProtocol = 0;
    std::string mapName;
    std::string gameDirectory;
    std::uint32_t mapCrc = 0;
};

// Netchan sequence numbers stored with every message frame.
struct NetchanState {
    std::int32_t incomingSequence = 0;
    std::int32_t incomingAcknowledged = 0;
    std::int32_t incomingReliableAcknowledged = 0;
    std::int32_t incomingReliableSequence = 0;
    std::int32_t outgoingSequence = 0;
    std::int32_t reliableSequence = 0;
    std::int32_t lastReliableSequence = 0;
};

struct Frame {
    FrameType type = FrameType::Stop;
    float time = 0.0f;
    std::int32_t frameNumber = 0;
    std::size_t segment = 0;

    // Startup and Normal frames only.
    cse::demo::LegacyDemoFrame info {};
    NetchanState netchan {};
    const std::uint8_t *message = nullptr;
    std::size_t messageSize = 0;
};

// Reads a whole demo into memory and walks its frames segment by segment.
// Frame message pointers stay valid as long as the reader.
class DemoReader {
public:
    bool Open(const std::string &path, std::string &error);
    bool OpenMemory(std::vector<std::uint8_t> bytes, std::string &error);

    const DemoHeader &Header() const {
        return m_header;
    }

    // Returns false at the end of the demo or on error; error is empty at the end.
    bool Next(Frame &frame, std::string &error);

private:
    struct Segment {
        std::int32_t type = 0;
        std::size_t offset = 0;
        std::size_t length = 0;
    };

    bool Parse(std::string &error);

    std::vector<std::uint8_t> m_bytes;
    DemoHeader m_header;
    std::vector<Segment> m_segments;
    std::size_t m_segment = 0;
    std::size_t m_position = 0;
    bool m_inSegment = false;
};

} // namespace cse::botbrain::demo
