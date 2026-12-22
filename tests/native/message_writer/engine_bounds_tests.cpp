// Actual engine bit writer, float and block readers and extension helper from src/engine/common.cpp.
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using byte = unsigned char;
using qboolean = int;

#include "actual_sizebuf_types.inc"

namespace {
constexpr byte Guard = 0xa5;
constexpr int GuardBytes = 8;

void Check(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
} // namespace

sizebuf_t net_message;
int msg_readcount = 0;
qboolean msg_badread = 0;
constexpr int MESSAGE_READ_ERROR = -1;

[[noreturn]] void Sys_Error(const char* format, ...) {
    std::fprintf(stderr, "FAIL: unexpected Sys_Error %s\n", format);
    std::exit(1);
}
void Con_Printf(const char*, ...) {}
void Con_DPrintf(const char*, ...) {}

void Q_memcpy(void* destination, const void* source, int count) {
    if (count > 0) {
        std::memcpy(destination, source, static_cast<std::size_t>(count));
    }
}

int Q_strcmp(const char* first, const char* second) {
    return std::strcmp(first, second);
}

int LittleLong(int value) {
    return value;
}

char* COM_FileExtension(const char* path) {
    const char* dot = std::strrchr(path, '.');
    return const_cast<char*>(dot ? dot + 1 : "");
}

#include "actual_engine_bits.inc"

namespace {
struct Buffer {
    std::vector<byte> storage;
    sizebuf_t message;

    Buffer(int capacity, int used, std::mt19937& random)
        : storage(static_cast<std::size_t>(capacity + GuardBytes * 2), Guard), message{} {
        for (int index = 0; index < capacity; ++index) {
            storage[static_cast<std::size_t>(GuardBytes + index)] = static_cast<byte>(random());
        }
        message.buffername = "bits";
        message.flags = FSB_ALLOWOVERFLOW;
        message.data = storage.data() + GuardBytes;
        message.maxsize = capacity;
        message.cursize = used;
    }

    bool GuardsIntact() const {
        for (std::size_t index = 0; index < static_cast<std::size_t>(GuardBytes); ++index) {
            if (storage[index] != Guard || storage[storage.size() - 1 - index] != Guard) {
                return false;
            }
        }
        return true;
    }
};

void Append(std::vector<bool>& bits, std::uint32_t value, int count) {
    // A value that does not fit is written as the largest one.
    if (count < 32 && value >= (1u << count)) {
        value = (1u << count) - 1;
    }
    for (int bit = 0; bit < count; ++bit) {
        bits.push_back((value >> bit & 1) != 0);
    }
}

void WriteRandomBits() {
    constexpr int Sequences = 400000;
    constexpr int MaxCapacity = 64;
    std::mt19937 random(1);
    int fitted = 0;
    int full = 0;
    int overflowed = 0;
    for (int sequence = 0; sequence < Sequences; ++sequence) {
        const int capacity = 1 + static_cast<int>(random() % MaxCapacity);
        const int used = static_cast<int>(random() % static_cast<unsigned int>(capacity + 1));
        Buffer buffer(capacity, used, random);
        const std::vector<byte> before(buffer.message.data, buffer.message.data + used);
        std::vector<bool> bits;

        MSG_StartBitWriting(&buffer.message);
        const unsigned int writes = 1 + random() % 40;
        const unsigned int widthLimit = random() % 2 ? 32 : 9;
        for (unsigned int write = 0; write < writes; ++write) {
            std::uint32_t value = random();
            switch (random() % 4) {
            case 0:
                MSG_WriteOneBit(static_cast<int>(value & 1));
                bits.push_back((value & 1) != 0);
                break;
            case 1: {
                const int limit = 1023;
                const int number = static_cast<int>(value % (2 * limit + 1)) - limit;
                MSG_WriteSBits(number, 11);
                bits.push_back(number < 0);
                Append(bits, static_cast<std::uint32_t>(number < 0 ? -number : number), 10);
                break;
            }
            default: {
                const int width = 1 + static_cast<int>(random() % widthLimit);
                if (width < 32 && random() % 8) {
                    value &= (1u << width) - 1;
                }
                MSG_WriteBits(value, width);
                Append(bits, value, width);
                break;
            }
            }
        }
        MSG_EndBitWriting(&buffer.message);

        Check(!MSG_IsBitWriting(), "the bit writer is released at the end of every message");
        Check(buffer.GuardsIntact(), "bytes outside the buffer are untouched");
        const int bytes = static_cast<int>((bits.size() + CHAR_BIT - 1) / CHAR_BIT);
        const bool fits = used + bytes <= capacity;
        Check(fits == !(buffer.message.flags & FSB_OVERFLOWED), "the overflow flag reports a message that is too long");
        if (!fits) {
            ++overflowed;
            continue;
        }
        ++fitted;
        full += used + bytes == capacity;
        Check(buffer.message.cursize == used + bytes, "the message size covers every bit");
        Check(std::memcmp(before.data(), buffer.message.data, before.size()) == 0, "earlier bytes are kept");
        for (int index = 0; index < bytes * CHAR_BIT; ++index) {
            const bool expected = index < static_cast<int>(bits.size()) && bits[static_cast<std::size_t>(index)];
            const bool actual = (buffer.message.data[used + index / CHAR_BIT] >> (index % CHAR_BIT) & 1) != 0;
            Check(expected == actual, "each bit is stored in order and the last byte is padded with zeros");
        }
    }
    Check(fitted > 10000 && full > 1000 && overflowed > 10000, "the sequences cover fitting, full and long messages");
}

void SetMessage(std::vector<byte>& bytes, int position) {
    net_message = sizebuf_t{};
    net_message.data = bytes.data();
    net_message.maxsize = static_cast<int>(bytes.size());
    net_message.cursize = net_message.maxsize;
    msg_readcount = position;
    msg_badread = 0;
}

void ReadValues() {
    std::vector<byte> bytes = {9, 0, 0, 0xc0, 0x3f};
    SetMessage(bytes, 1);
    Check(MSG_ReadFloat() == 1.5f && msg_readcount == 5 && !msg_badread, "a complete float is read");
    for (int position = 2; position <= 5; ++position) {
        SetMessage(bytes, position);
        Check(MSG_ReadFloat() == 0.0f, "a truncated float reads as zero");
        Check(msg_badread && msg_readcount == position, "a truncated float is a bad read");
    }

    byte output[8];
    std::memset(output, Guard, sizeof(output));
    SetMessage(bytes, 1);
    Check(MSG_ReadBuf(4, output) == 1 && msg_readcount == 5 && !msg_badread, "a complete block is read");
    Check(std::memcmp(output, bytes.data() + 1, 4) == 0 && output[4] == Guard, "a block has its own length");
    for (const int size : {5, INT_MAX, INT_MAX - 1, -1, INT_MIN}) {
        std::memset(output, Guard, sizeof(output));
        SetMessage(bytes, 1);
        Check(MSG_ReadBuf(size, output) == MESSAGE_READ_ERROR, "a block outside the message is refused");
        Check(msg_badread && msg_readcount == 1 && output[0] == Guard, "a refused block changes nothing");
    }
}

void AddExtensions() {
    constexpr int PathBytes = 12;
    struct Case {
        const char* path;
        const char* extension;
        const char* expected;
    };
    const Case cases[] = {
        {"demo", ".dem", "demo.dem"}, {"demo", "dem", "demo.dem"}, {"demo.dem", ".dem", "demo.dem"},
        {"demo.dem", "dem", "demo.dem"}, {"demo.x", ".dem", "demo.x.dem"}, {"1234567", ".dem", "1234567.dem"},
        {"12345678", ".dem", "12345678.de"}, {"12345678901", ".dem", "12345678901"},
    };
    for (const Case& item : cases) {
        std::vector<char> path(PathBytes);
        std::strcpy(path.data(), item.path);
        COM_AddExtension(path.data(), item.extension, PathBytes);
        Check(std::strcmp(path.data(), item.expected) == 0, "an extension is added within the path buffer");
    }
}
} // namespace

int main() {
    WriteRandomBits();
    ReadValues();
    AddExtensions();
    std::printf("engine message bounds passed\n");
    return 0;
}
