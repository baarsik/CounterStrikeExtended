// Actual engine sizebuf printing and bit-string reading from src/engine/common.cpp.
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using byte = unsigned char;
using qboolean = int;
#define Q_strlen(text) static_cast<int>(std::strlen(text))
#define Q_memcpy(destination, source, length) std::memcpy(destination, source, static_cast<std::size_t>(length))

#include "actual_sizebuf_types.inc"

namespace {
void Check(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

// Controlled bit source: whole bytes from a test vector, then a sticky bad read like the engine reader.
std::vector<byte> bitBytes;
std::size_t bitCursor = 0;
} // namespace

qboolean msg_badread = 0;

[[noreturn]] void Sys_Error(const char* format, ...) {
    std::fprintf(stderr, "FAIL: unexpected Sys_Error %s\n", format);
    std::exit(1);
}
void Con_Printf(const char*, ...) {}
void Con_DPrintf(const char*, ...) {}

std::uint32_t MSG_ReadBits(int numbits) {
    Check(numbits == CHAR_BIT, "bit strings are read a byte at a time");
    if (msg_badread) {
        return 1;
    }
    if (bitCursor >= bitBytes.size()) {
        msg_badread = 1;
        return 1;
    }
    return bitBytes[bitCursor++];
}

#include "actual_engine_messages.inc"

namespace {
constexpr int BitStringBufferSize = 8192; // MSG_ReadBitString's static buffer
constexpr byte Guard = 0xa5;
constexpr int GuardBytes = 8;

void ReadBitStrings() {
    for (const std::size_t length : {std::size_t(0), std::size_t(1), std::size_t(BitStringBufferSize - 1),
                                     std::size_t(BitStringBufferSize), std::size_t(BitStringBufferSize * 3)}) {
        bitBytes.assign(length, 'x');
        bitBytes.push_back(0);
        bitBytes.push_back('n');
        bitBytes.push_back(0);
        bitCursor = 0;
        msg_badread = 0;
        const std::string first = MSG_ReadBitString();
        const std::size_t kept = length < BitStringBufferSize - 1 ? length : BitStringBufferSize - 1;
        Check(first == std::string(kept, 'x'), "bit string is truncated to its buffer");
        Check(bitCursor == length + 1 && !msg_badread, "whole string and terminator are consumed");
        Check(std::string(MSG_ReadBitString()) == "n", "next string stays in sync after truncation");
    }
    bitBytes.assign(BitStringBufferSize * 2, 'y');
    bitCursor = 0;
    msg_badread = 0;
    const std::string unterminated = MSG_ReadBitString();
    Check(msg_badread && unterminated == std::string(BitStringBufferSize - 1, 'y'),
          "an unterminated string stops at the end of the message within its buffer");
}

std::vector<byte> PrintInto(int initialSize, const std::vector<byte>& initial, const char* text, int maxsize,
                            sizebuf_t& buffer) {
    std::vector<byte> storage(static_cast<std::size_t>(maxsize + GuardBytes * 2), Guard);
    std::memcpy(storage.data() + GuardBytes, initial.data(), initial.size());
    buffer = sizebuf_t{"fixture", 0, storage.data() + GuardBytes, maxsize, initialSize};
    SZ_Print(&buffer, text);
    return storage;
}

void PrintToSizebufs() {
    constexpr int Capacity = 32;
    sizebuf_t buffer{};
    // An empty buffer has no previous byte; the guard before it is zero to expose a read of it.
    std::vector<byte> storage(static_cast<std::size_t>(Capacity + GuardBytes * 2), Guard);
    storage[GuardBytes - 1] = 0;
    buffer = sizebuf_t{"fixture", 0, storage.data() + GuardBytes, Capacity, 0};
    SZ_Print(&buffer, "abc");
    Check(buffer.cursize == 4 && std::memcmp(storage.data() + GuardBytes, "abc", 4) == 0,
          "printing to an empty sizebuf writes the text and terminator at its start");
    Check(storage[GuardBytes - 1] == 0, "printing to an empty sizebuf leaves the byte before it untouched");
    SZ_Print(&buffer, "de");
    Check(buffer.cursize == 6 && std::memcmp(storage.data() + GuardBytes, "abcde", 6) == 0,
          "a following print overwrites the previous terminator");

    storage = PrintInto(2, {'q', 'r'}, "s", Capacity, buffer);
    Check(buffer.cursize == 4 && std::memcmp(storage.data() + GuardBytes, "qrs", 4) == 0,
          "printing after unterminated bytes appends a new string");
    for (int index = 0; index < GuardBytes; ++index) {
        Check(storage[static_cast<std::size_t>(index)] == Guard &&
                  storage[static_cast<std::size_t>(GuardBytes + Capacity + index)] == Guard,
              "sizebuf guards are untouched");
    }
}
} // namespace

int main() {
    ReadBitStrings();
    PrintToSizebufs();
    std::printf("engine message reader and printer passed\n");
    return 0;
}
