#pragma once

#include <cstdint>

// Validation limits for fragment headers received from an untrusted peer. Both peers control every
// header field, so these checks keep reassembly inside the received packet and bound queued memory.
namespace netchan_fragments {

constexpr int StreamCount = 2;

// The high word of a fragment ID is its 1-based sequence number. The low word is the stream's count.
constexpr unsigned int NumberShift = 16;
constexpr std::uint32_t CountMask = 0xffff;

// Wire-format ceilings inherited from the engine.
constexpr unsigned int MaxFragments = 25000;
constexpr int MaxFragmentLength = 2048;
constexpr int MaxFragmentOffset = 16384;

// CL_GetFragmentSize clamps cl_dlmax to at least 16 bytes; servers use at least 256. Counts derived
// from this floor therefore admit every fragment series a stock sender can produce.
constexpr unsigned int MinimumFragmentBytes = 16;

// A reassembled normal-stream message must fit the 64 KiB network message buffer.
constexpr unsigned int MaxReassembledMessageBytes = 65536;
constexpr unsigned int MaxNormalFragments =
    (MaxReassembledMessageBytes + MinimumFragmentBytes - 1) / MinimumFragmentBytes;

// Servers accept only custom resources on the file stream. Custom decals are at most 20480 bytes
// (com_custom.cpp); the limit leaves headroom for other customization types.
constexpr int MaxCustomResourceBytes = 65536;
// File header: filename, compressor name and a 32-bit uncompressed size. MAX_PATH is 260 on Windows,
// 1024 on macOS and 4096 on Linux; net_chan.cpp asserts that its filename buffer fits this bound.
constexpr int FilenameBytes = 4096;
constexpr int CompressorNameBytes = 32;
constexpr int MaxFileHeaderBytes = FilenameBytes + CompressorNameBytes + static_cast<int>(sizeof(std::int32_t));
constexpr unsigned int MaxUploadFragments =
    (MaxCustomResourceBytes + MaxFileHeaderBytes + MinimumFragmentBytes - 1) / MinimumFragmentBytes;

// Servers can raise sv_filetransfermaxsize past the 24-bit resource-list size field, so downloads
// get a generous ceiling: far above any GoldSrc map or model, yet a bound on a hostile declared size.
constexpr int MaxDownloadBytes = 256 * 1024 * 1024;

// Outgoing file requests one channel can hold. A stock client asks for every missing resource at once, and the resource
// list has at most 1280 entries; twice that leaves room for names listed under two types.
constexpr int MaxWaitingFiles = 2 * 1280;
// Outgoing customizations are queued with their data. Each player has one, and a server has at most 32 players.
constexpr int MaxWaitingBuffers = 64;

constexpr unsigned int Number(std::uint32_t id) {
    return id >> NumberShift;
}

constexpr unsigned int Count(std::uint32_t id) {
    return id & CountMask;
}

constexpr unsigned int MaxCountForStream(int stream, bool serverReceiving) {
    if (stream == 0) {
        return MaxNormalFragments;
    }
    return serverReceiving ? MaxUploadFragments : MaxFragments;
}

constexpr int MaxFileBytes(bool customResource) {
    return customResource ? MaxCustomResourceBytes : MaxDownloadBytes;
}

// payloadStart is the read position after the fragment headers; packetSize is the packet's length.
// Streams must lie inside the packet in stream order without overlapping, because Netchan_Process
// removes each one from the payload and shifts the later offsets down by its length.
inline bool ValidateHeaders(const int (&present)[StreamCount], const std::uint32_t (&ids)[StreamCount],
    const int (&offsets)[StreamCount], const int (&lengths)[StreamCount], int payloadStart, int packetSize,
    bool serverReceiving) {
    if (payloadStart < 0 || packetSize < payloadStart) {
        return false;
    }

    int previousEnd = 0;
    for (int stream = 0; stream < StreamCount; ++stream) {
        if (!present[stream]) {
            continue;
        }

        const std::uint32_t id = ids[stream];
        if (id) {
            const unsigned int number = Number(id);
            const unsigned int count = Count(id);
            if (!number || !count || number > count || count > MaxCountForStream(stream, serverReceiving)) {
                return false;
            }
        }

        const int offset = offsets[stream];
        const int length = lengths[stream];
        if (offset < previousEnd || offset > MaxFragmentOffset || length < 0 || length > MaxFragmentLength) {
            return false;
        }

        const int end = offset + length;
        if (end > packetSize - payloadStart) {
            return false;
        }
        previousEnd = end;
    }

    return true;
}

}
