#include "net_chan_fragments.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {
namespace nf = netchan_fragments;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", message);
        std::abort();
    }
}

// The header length a stock sender writes for two fragment streams: 4+4 sequence words, then per
// stream a presence byte, a 32-bit ID and two 16-bit fields.
constexpr int PayloadStart = 8 + 2 * (1 + 4 + 2 + 2);

constexpr std::uint32_t Id(unsigned int number, unsigned int count) {
    return (static_cast<std::uint32_t>(number) << nf::NumberShift) | count;
}

struct Headers {
    int present[nf::StreamCount] = {};
    std::uint32_t ids[nf::StreamCount] = {};
    int offsets[nf::StreamCount] = {};
    int lengths[nf::StreamCount] = {};

    Headers& Stream(int stream, std::uint32_t id, int offset, int length) {
        present[stream] = 1;
        ids[stream] = id;
        offsets[stream] = offset;
        lengths[stream] = length;
        return *this;
    }

    bool Valid(int packetSize, bool serverReceiving = true) const {
        return nf::ValidateHeaders(present, ids, offsets, lengths, PayloadStart, packetSize, serverReceiving);
    }
};

void AcceptsStockLayouts() {
    constexpr int ReliablePrefix = 40;
    constexpr int NormalLength = 1024;
    constexpr int FileLength = 512;
    constexpr int Packet = PayloadStart + ReliablePrefix + NormalLength + FileLength + 16;

    Require(Headers{}.Valid(PayloadStart), "no fragment streams");
    Require(Headers{}.Stream(0, Id(1, 3), ReliablePrefix, NormalLength).Valid(Packet), "normal stream only");
    Require(Headers{}.Stream(1, Id(2, 2), ReliablePrefix, FileLength).Valid(Packet), "file stream only");
    Require(Headers{}
                .Stream(0, Id(1, 1), ReliablePrefix, NormalLength)
                .Stream(1, Id(1, 4), ReliablePrefix + NormalLength, FileLength)
                .Valid(Packet),
        "adjacent streams in stream order");
    Require(Headers{}.Stream(0, Id(1, 1), 0, 100).Valid(PayloadStart + 100), "fragment ending at the packet end");
    Require(Headers{}.Stream(0, 0, 0, 0).Valid(PayloadStart), "an empty stream with no ID is removed harmlessly");
}

void RejectsOutOfPacketAndOverlap() {
    constexpr int Packet = 6000;
    constexpr int Length = nf::MaxFragmentLength;

    // The original exploit: both streams at offset zero. Removing stream 0 shifts stream 1 negative.
    Require(!Headers{}.Stream(0, 0, 0, Length).Stream(1, 0, 0, Length).Valid(Packet), "overlapping streams");
    Require(!Headers{}.Stream(0, Id(1, 1), 0, Length).Stream(1, Id(1, 1), Length - 1, 1).Valid(Packet),
        "stream 1 starts inside stream 0");
    Require(!Headers{}.Stream(0, Id(1, 1), 100, 10).Stream(1, Id(1, 1), 50, 10).Valid(Packet),
        "stream 1 placed before stream 0");
    Require(!Headers{}.Stream(0, Id(1, 1), 0, 100).Valid(PayloadStart + 99), "fragment ends past the packet");
    Require(!Headers{}.Stream(1, Id(1, 1), nf::MaxFragmentOffset, 1).Valid(Packet), "offset past a short packet");
    Require(!Headers{}.Stream(0, Id(1, 1), -1, 10).Valid(Packet), "negative offset");
    Require(!Headers{}.Stream(0, Id(1, 1), 0, -1).Valid(Packet), "negative length");
    Require(!Headers{}.Stream(0, Id(1, 1), 0, nf::MaxFragmentLength + 1).Valid(nf::MaxFragmentOffset),
        "length above the wire ceiling");
    Require(!Headers{}.Valid(PayloadStart - 1), "packet shorter than its fragment headers");
}

void RejectsBadFragmentIds() {
    constexpr int Packet = 1400;

    Require(!Headers{}.Stream(0, Id(0, 4), 0, 10).Valid(Packet), "fragment number zero");
    Require(!Headers{}.Stream(0, Id(3, 0), 0, 10).Valid(Packet), "fragment count zero");
    Require(!Headers{}.Stream(0, Id(5, 4), 0, 10).Valid(Packet), "fragment number above its count");

    Require(Headers{}.Stream(0, Id(1, nf::MaxNormalFragments), 0, 10).Valid(Packet), "normal stream at its limit");
    Require(!Headers{}.Stream(0, Id(1, nf::MaxNormalFragments + 1), 0, 10).Valid(Packet),
        "normal stream above its limit");

    Require(Headers{}.Stream(1, Id(1, nf::MaxUploadFragments), 0, 10).Valid(Packet, true),
        "server upload at its limit");
    Require(!Headers{}.Stream(1, Id(1, nf::MaxUploadFragments + 1), 0, 10).Valid(Packet, true),
        "server upload above its limit");
    Require(Headers{}.Stream(1, Id(1, nf::MaxFragments), 0, 10).Valid(Packet, false),
        "client download at the wire ceiling");
    Require(!Headers{}.Stream(1, Id(1, nf::MaxFragments + 1), 0, 10).Valid(Packet, false),
        "client download above the wire ceiling");
}

void FileLimits() {
    constexpr int LargestStockDecal = 20480;
    constexpr int LargestStockFragment = 1024;

    Require(nf::MaxFileBytes(true) >= LargestStockDecal, "custom decals fit the upload limit");
    constexpr int LargestResourceListSize = (1 << 24) - 1;
    Require(nf::MaxFileBytes(false) > LargestResourceListSize, "downloads may exceed the resource-list size field");
    Require(nf::MaxUploadFragments * nf::MinimumFragmentBytes >=
            static_cast<unsigned int>(nf::MaxCustomResourceBytes + nf::MaxFileHeaderBytes),
        "upload fragment limit admits the largest upload at the smallest block size");
    Require(nf::MaxNormalFragments * nf::MinimumFragmentBytes >= nf::MaxReassembledMessageBytes,
        "normal fragment limit admits a full message at the smallest block size");
    Require(nf::MaxUploadFragments <= nf::MaxFragments && nf::MaxNormalFragments <= nf::MaxFragments,
        "derived limits stay within the wire ceiling");
    Require(static_cast<unsigned int>(LargestStockDecal / LargestStockFragment) < nf::MaxUploadFragments,
        "a stock decal upload is far below the limit");
}
}

int main() {
    AcceptsStockLayouts();
    RejectsOutOfPacketAndOverlap();
    RejectsBadFragmentIds();
    FileLimits();
    std::puts("netchan fragment validation: all checks passed");
    return 0;
}
