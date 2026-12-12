#include "demo_file.h"

#include <cstdio>
#include <cstring>
#include <utility>

#include "byte_reader.h"

namespace cse::botbrain::demo {

namespace {

constexpr char DemoFileStamp[] = "HLDEMO";
constexpr std::int32_t SupportedDemoProtocol = 5;
// The engine never writes more directory entries than this.
constexpr std::int32_t MaxSegments = 1024;
constexpr std::size_t NetchanStateBytes = 7 * sizeof(std::int32_t);
constexpr std::size_t HudCommandBytes = 64;
// cl_demo_data_t after its frame header: origin, view angles, weapon bits and field of view.
constexpr std::size_t ClientDataBytes = 32;
// event_args_t as the Win32 client stores it.
constexpr std::size_t EventArgumentsBytes = 72;
// Event flags, index and delay, followed by the event arguments.
constexpr std::size_t EventBytes = 3 * sizeof(std::int32_t) + EventArgumentsBytes;
constexpr std::size_t WeaponAnimationBytes = 2 * sizeof(std::int32_t);
// Volume, attenuation, flags and pitch after the sample name.
constexpr std::size_t SoundTrailerBytes = 4 * sizeof(std::int32_t);
constexpr std::size_t MaxNetMessageBytes = 65536;
constexpr std::size_t ReadChunkBytes = 65536;

std::string FixedString(const char *bytes, std::size_t size) {
    std::size_t length = 0;
    while (length < size && bytes[length] != '\0') {
        length++;
    }

    return std::string(bytes, length);
}

bool SkipSized(ByteReader &reader) {
    const std::int32_t length = reader.ReadS32();
    return length >= 0 && reader.Skip(static_cast<std::size_t>(length));
}

} // namespace

bool DemoReader::Open(const std::string &path, std::string &error) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        error = "cannot open " + path;
        return false;
    }

    std::vector<std::uint8_t> bytes;
    std::uint8_t buffer[ReadChunkBytes];
    std::size_t count = 0;
    while ((count = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        bytes.insert(bytes.end(), buffer, buffer + count);
    }

    const bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed) {
        error = "cannot read " + path;
        return false;
    }

    return OpenMemory(std::move(bytes), error);
}

bool DemoReader::OpenMemory(std::vector<std::uint8_t> bytes, std::string &error) {
    m_bytes = std::move(bytes);
    m_header = DemoHeader {};
    m_segments.clear();
    m_segment = 0;
    m_position = 0;
    m_inSegment = false;
    return Parse(error);
}

bool DemoReader::Parse(std::string &error) {
    if (m_bytes.size() < sizeof(cse::demo::LegacyDemoHeader)) {
        error = "file is too small for a demo header";
        return false;
    }

    cse::demo::LegacyDemoHeader header;
    std::memcpy(&header, m_bytes.data(), sizeof(header));
    if (std::memcmp(header.szFileStamp, DemoFileStamp, sizeof(DemoFileStamp)) != 0) {
        error = "not a Half-Life demo";
        return false;
    }

    if (header.nDemoProtocol != SupportedDemoProtocol) {
        error = "unsupported demo protocol " + std::to_string(header.nDemoProtocol);
        return false;
    }

    m_header.demoProtocol = header.nDemoProtocol;
    m_header.netProtocol = header.nNetProtocolVersion;
    m_header.mapName = FixedString(header.szMapName, sizeof(header.szMapName));
    m_header.gameDirectory = FixedString(header.szDllDir, sizeof(header.szDllDir));
    m_header.mapCrc = header.mapCRC;

    if (header.nDirectoryOffset < 0 || static_cast<std::size_t>(header.nDirectoryOffset) >= m_bytes.size()) {
        error = "demo directory is missing; the recording may not have been stopped";
        return false;
    }

    ByteReader directory(m_bytes.data() + header.nDirectoryOffset, m_bytes.size() - header.nDirectoryOffset);
    const std::int32_t count = directory.ReadS32();
    if (count <= 0 || count > MaxSegments) {
        error = "invalid demo directory entry count";
        return false;
    }

    for (std::int32_t index = 0; index < count; index++) {
        cse::demo::LegacyDemoEntry entry;
        if (!directory.ReadBytes(&entry, sizeof(entry))) {
            error = "truncated demo directory";
            return false;
        }

        if (entry.nOffset < 0 || entry.nFileLength < 0
            || static_cast<std::size_t>(entry.nOffset) > m_bytes.size()
            || static_cast<std::size_t>(entry.nFileLength) > m_bytes.size() - entry.nOffset) {
            error = "demo segment lies outside the file";
            return false;
        }

        Segment segment;
        segment.type = entry.nEntryType;
        segment.offset = static_cast<std::size_t>(entry.nOffset);
        segment.length = static_cast<std::size_t>(entry.nFileLength);
        m_segments.push_back(segment);
    }

    return true;
}

bool DemoReader::Next(Frame &frame, std::string &error) {
    error.clear();

    while (m_segment < m_segments.size()) {
        const Segment &segment = m_segments[m_segment];
        if (!m_inSegment) {
            m_position = segment.offset;
            m_inSegment = true;
        }

        const std::size_t end = segment.offset + segment.length;
        if (m_position == end) {
            // Tolerate a segment that ends without a Stop frame.
            m_segment++;
            m_inSegment = false;
            continue;
        }

        ByteReader reader(m_bytes.data() + m_position, end - m_position);

        frame = Frame {};
        frame.segment = m_segment;
        frame.type = static_cast<FrameType>(reader.ReadU8());
        frame.time = reader.ReadF32();
        frame.frameNumber = reader.ReadS32();
        if (reader.Overflowed()) {
            error = "segment ends inside a frame header";
            return false;
        }

        bool ok = true;
        switch (frame.type) {
        case FrameType::Startup:
        case FrameType::Normal: {
            ok = reader.ReadBytes(&frame.info, sizeof(frame.info));
            NetchanState &netchan = frame.netchan;
            netchan.incomingSequence = reader.ReadS32();
            netchan.incomingAcknowledged = reader.ReadS32();
            netchan.incomingReliableAcknowledged = reader.ReadS32();
            netchan.incomingReliableSequence = reader.ReadS32();
            netchan.outgoingSequence = reader.ReadS32();
            netchan.reliableSequence = reader.ReadS32();
            netchan.lastReliableSequence = reader.ReadS32();
            static_assert(sizeof(NetchanState) == NetchanStateBytes, "netchan record changed");

            const std::int32_t length = reader.ReadS32();
            if (length < 0 || static_cast<std::size_t>(length) > MaxNetMessageBytes) {
                error = "invalid network message length";
                return false;
            }

            frame.messageSize = static_cast<std::size_t>(length);
            frame.message = reader.Take(frame.messageSize);
            ok = ok && !reader.Overflowed();
            break;
        }

        case FrameType::JumpTime:
            break;

        case FrameType::HudCommand:
            ok = reader.Skip(HudCommandBytes);
            break;

        case FrameType::ClientData:
            ok = reader.Skip(ClientDataBytes);
            break;

        case FrameType::Stop:
            m_segment++;
            m_inSegment = false;
            return true;

        case FrameType::Event:
            ok = reader.Skip(EventBytes);
            break;

        case FrameType::WeaponAnimation:
            ok = reader.Skip(WeaponAnimationBytes);
            break;

        case FrameType::Sound:
            reader.ReadS32();
            ok = SkipSized(reader) && reader.Skip(SoundTrailerBytes);
            break;

        case FrameType::ClientDllMessage:
            ok = SkipSized(reader);
            break;

        default:
            error = "unknown demo frame type " + std::to_string(static_cast<int>(frame.type));
            return false;
        }

        if (!ok) {
            error = "segment ends inside a frame";
            return false;
        }

        m_position += reader.Position();
        return true;
    }

    return false;
}

} // namespace cse::botbrain::demo
