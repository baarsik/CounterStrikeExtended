#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <new>
#include <vector>

namespace {
constexpr std::size_t kRiffHeaderBytes = 44;
constexpr std::size_t kRiffSizeOffset = 4;
constexpr std::size_t kFormatSizeOffset = 16;
constexpr std::size_t kFormatTagOffset = 20;
constexpr std::size_t kFormatChunkOffset = 12;
constexpr std::size_t kDataChunkOffset = 36;
constexpr std::size_t kDataSizeOffset = 40;
constexpr std::size_t kTruncatedReadSlack = 16;
constexpr std::size_t kApproxHeaderBytes = 128;
constexpr std::size_t kDwordBytes = 4;
constexpr int kCallLimit = 100;

struct MemoryFile {
    std::vector<unsigned char> bytes;
    std::size_t position = 0;
    unsigned int reportedSize = 0;
    int opens = 0;
    int closes = 0;
    int reads = 0;
    int writes = 0;
    bool missing = false;
    bool allowShortReads = false;
};
MemoryFile memoryFile;
int diagnostics = 0;

void Check(bool condition, const char* reason) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", reason);
        std::exit(EXIT_FAILURE);
    }
}
}

using FileHandle_t = MemoryFile*;
enum FileSystemSeek_t { FILESYSTEM_SEEK_HEAD };
FileHandle_t FS_Open(const char*, const char* mode) {
    ++memoryFile.opens;
    if (memoryFile.missing) {
        return nullptr;
    }
    memoryFile.position = 0;
    if (mode[0] == 'w') {
        memoryFile.bytes.clear();
    }
    return &memoryFile;
}
void FS_Close(FileHandle_t current) {
    Check(current == &memoryFile, "Foreign close");
    ++memoryFile.closes;
}
int FS_Read(void* output, int size, int count, FileHandle_t current) {
    Check(current == &memoryFile && size >= 0 && count == 1, "Invalid read");
    Check(++memoryFile.reads < kCallLimit, "Read loop");
    std::size_t bytes = static_cast<std::size_t>(size);
    const std::size_t available =
        memoryFile.position <= memoryFile.bytes.size() ? memoryFile.bytes.size() - memoryFile.position : 0;
    Check(memoryFile.allowShortReads || bytes <= available,
        "Fixture forbids short reads and uninitialized-byte comparisons");
    bytes = std::min(bytes, available);
    if (bytes != 0) {
        std::memcpy(output, memoryFile.bytes.data() + memoryFile.position, bytes);
    }
    memoryFile.position += bytes;
    return static_cast<int>(bytes);
}
int FS_Write(const void* input, int size, int count, FileHandle_t current) {
    Check(current == &memoryFile && size >= 0 && count == 1, "Invalid write");
    Check(++memoryFile.writes < kCallLimit, "Write loop");
    const std::size_t bytes = static_cast<std::size_t>(size);
    if (memoryFile.position + bytes > memoryFile.bytes.size()) {
        memoryFile.bytes.resize(memoryFile.position + bytes);
    }
    std::memcpy(memoryFile.bytes.data() + memoryFile.position, input, bytes);
    memoryFile.position += bytes;
    return count;
}
void FS_Seek(FileHandle_t current, int offset, FileSystemSeek_t origin) {
    Check(current == &memoryFile && offset >= 0 && origin == FILESYSTEM_SEEK_HEAD, "Invalid seek");
    memoryFile.position = static_cast<std::size_t>(offset);
}
unsigned int FS_Size(FileHandle_t current) {
    Check(current == &memoryFile, "Foreign size");
    return memoryFile.reportedSize;
}
unsigned int FS_Tell(FileHandle_t current) {
    Check(current == &memoryFile, "Foreign tell");
    return static_cast<unsigned int>(memoryFile.position);
}
#if !defined(_WIN32)
int _strnicmp(const char* left, const char* right, std::size_t count) {
    for (std::size_t index = 0; index < count; ++index) {
        unsigned char a = static_cast<unsigned char>(left[index]);
        unsigned char b = static_cast<unsigned char>(right[index]);
        if (a >= 'A' && a <= 'Z') {
            a = static_cast<unsigned char>(a + ('a' - 'A'));
        }
        if (b >= 'A' && b <= 'Z') {
            b = static_cast<unsigned char>(b + ('a' - 'A'));
        }
        if (a != b || a == 0) {
            return static_cast<int>(a) - static_cast<int>(b);
        }
    }
    return 0;
}
#endif
void Con_Printf(const char*, ...) {
    ++diagnostics;
}

#include "actual_wave.inc"

namespace {
void PutDword(std::vector<unsigned char>& bytes, std::size_t offset, std::uint32_t value) {
    for (std::size_t index = 0; index < kDwordBytes; ++index) {
        constexpr unsigned int kBitsPerByte = 8;
        bytes[offset + index] = static_cast<unsigned char>(value >> (index * kBitsPerByte));
    }
}
void PrintBytes(const char* label, const std::vector<unsigned char>& bytes) {
    std::printf("%s=", label);
    for (const unsigned char byte : bytes) {
        std::printf("%02x", static_cast<unsigned int>(byte));
    }
    std::putchar('\n');
}
void Reset() {
    memoryFile = MemoryFile{};
    diagnostics = 0;
}
void CheckClosed() {
    Check(memoryFile.opens == 1 && memoryFile.closes == 1, "File ownership differs");
}
void TestWrite() {
    constexpr char kPcm[]{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x08};
    constexpr unsigned char kExpected[]{
        0x52, 0x49, 0x46, 0x46, 0x2c, 0, 0, 0, 0x57, 0x41, 0x56, 0x45,
        0x66, 0x6d, 0x74, 0x20, 0x10, 0, 0, 0, 1, 0, 2, 0,
        0x44, 0xac, 0, 0, 0x10, 0xb1, 2, 0, 4, 0, 0x10, 0,
        0x64, 0x61, 0x74, 0x61, 8, 0, 0, 0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x08
    };
    Reset();
    Check(WriteWaveFile("owned", kPcm, sizeof(kPcm), 16, 2, 44100), "Write failed");
    Check(memoryFile.bytes.size() == kRiffHeaderBytes + sizeof(kPcm), "Wave record width differs");
    Check(std::equal(memoryFile.bytes.begin(), memoryFile.bytes.end(), std::begin(kExpected)), "Wave output bytes differ");
    CheckClosed();
    PrintBytes("written", memoryFile.bytes);
}
void PutWord(std::vector<unsigned char>& bytes, std::size_t offset, std::uint16_t value) {
    constexpr unsigned int kBitsPerByte = 8;
    constexpr std::uint16_t kByteMask = 0xff;
    bytes[offset] = static_cast<unsigned char>(value & kByteMask);
    bytes[offset + 1] = static_cast<unsigned char>(value >> kBitsPerByte);
}
std::vector<unsigned char> ValidVoiceWave() {
    constexpr char kPcm[]{1, 2, 3, 4, 5, 6, 7, 8};
    Reset();
    Check(WriteWaveFile("owned", kPcm, sizeof(kPcm), 16, 1, 11025), "Voice write failed");
    return memoryFile.bytes;
}
bool ReadVoiceWave(const std::vector<unsigned char>& bytes, unsigned int reportedSize, bool allowShortReads) {
    Reset();
    memoryFile.bytes = bytes;
    memoryFile.reportedSize = reportedSize;
    memoryFile.allowShortReads = allowShortReads;
    char marker = 0;
    char* pcm = &marker;
    int dataBytes = -1;
    int bits = -2;
    int channels = -3;
    int samples = -4;
    const bool read = ReadWaveFile("owned", pcm, dataBytes, bits, channels, samples);
    CheckClosed();
    if (!read) {
        Check(pcm == &marker && dataBytes == -1 && bits == -2 && channels == -3 && samples == -4,
            "Rejected read mutates outputs");
        return false;
    }
    const std::size_t pcmOffset = bytes.size() - static_cast<std::size_t>(dataBytes);
    Check(dataBytes == 8 && bits == 16 && channels == 1 && samples == 11025, "Read metadata differs");
    Check(std::memcmp(pcm, bytes.data() + pcmOffset, static_cast<std::size_t>(dataBytes)) == 0, "PCM differs");
    delete[] pcm;
    return true;
}
bool ReadVoiceWave(const std::vector<unsigned char>& bytes) {
    return ReadVoiceWave(bytes, static_cast<unsigned int>(bytes.size()), false);
}
void TestRead() {
    const std::vector<unsigned char> valid = ValidVoiceWave();
    Check(ReadVoiceWave(valid), "Written wave does not read back");
    std::printf("read=%zu\n", valid.size());

    // Every truncation is rejected before any read can run past the file.
    for (std::size_t size = 0; size < valid.size(); ++size) {
        const std::vector<unsigned char> truncated(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(size));
        Check(!ReadVoiceWave(truncated), "Truncated wave accepted");
    }
    for (const std::size_t offset : {std::size_t{0}, std::size_t{8}, kFormatChunkOffset, kDataChunkOffset}) {
        std::vector<unsigned char> damaged = valid;
        damaged[offset] = '?';
        Check(!ReadVoiceWave(damaged), "Damaged chunk tag accepted");
    }
    for (const std::uint32_t dataBytes : {std::uint32_t{0}, std::uint32_t{9}, std::uint32_t{0xffffffffu}}) {
        std::vector<unsigned char> damaged = valid;
        PutDword(damaged, kDataSizeOffset, dataBytes);
        Check(!ReadVoiceWave(damaged), "Invalid data length accepted");
    }
    {
        std::vector<unsigned char> damaged = valid;
        PutDword(damaged, kFormatSizeOffset, 15);
        Check(!ReadVoiceWave(damaged), "Short fmt chunk accepted");
    }
    {
        constexpr std::uint16_t kFloatFormatTag = 3;
        std::vector<unsigned char> damaged = valid;
        PutWord(damaged, kFormatTagOffset, kFloatFormatTag);
        Check(!ReadVoiceWave(damaged), "Non-PCM format accepted");
    }
    {
        // A file system that reports more bytes than it delivers must not yield uninitialized PCM.
        std::vector<unsigned char> damaged = valid;
        PutDword(damaged, kRiffSizeOffset, static_cast<std::uint32_t>(damaged.size() + kTruncatedReadSlack - 8));
        PutDword(damaged, kDataSizeOffset, static_cast<std::uint32_t>(8 + kTruncatedReadSlack));
        Check(!ReadVoiceWave(damaged, static_cast<unsigned int>(damaged.size() + kTruncatedReadSlack), true),
            "Short PCM read accepted");
    }
    {
        // data before fmt.
        std::vector<unsigned char> reordered = valid;
        std::rotate(reordered.begin() + kFormatChunkOffset, reordered.begin() + kDataChunkOffset, reordered.end());
        Check(!ReadVoiceWave(reordered), "Data before fmt accepted");
    }
    {
        // Odd-sized unknown chunks are skipped with their pad byte; extended fmt chunks are accepted.
        constexpr unsigned char kJunk[]{'J', 'U', 'N', 'K', 1, 0, 0, 0, 'x', 0};
        std::vector<unsigned char> padded = valid;
        padded.insert(padded.begin() + kDataChunkOffset, std::begin(kJunk), std::end(kJunk));
        PutDword(padded, kRiffSizeOffset, static_cast<std::uint32_t>(padded.size() - 8));
        Check(ReadVoiceWave(padded), "Padded unknown chunk rejected");
        std::vector<unsigned char> extended = valid;
        extended.insert(extended.begin() + kDataChunkOffset, 2, 0);
        PutDword(extended, kFormatSizeOffset, 18);
        PutDword(extended, kRiffSizeOffset, static_cast<std::uint32_t>(extended.size() - 8));
        Check(ReadVoiceWave(extended), "Extended fmt chunk rejected");
    }
}
void TestApprox() {
    struct Case { unsigned int size; std::uint32_t average; unsigned int expected; };
    constexpr Case kCases[]{
        {176528, 176400, 1002}, {136, 8, 1000}, {127, 1000, 0xffffffffu},
        {0xffffffffu, 0xffffffffu, 1000}, {128, 1, 0}, {128, 0, 0}
    };
    for (const Case& entry : kCases) {
        Reset();
        memoryFile.bytes.resize(kApproxHeaderBytes);
        std::memcpy(memoryFile.bytes.data(), "RIFF", 4);
        std::memcpy(memoryFile.bytes.data() + 8, "WAVEfmt ", 8);
        PutDword(memoryFile.bytes, 28, entry.average);
        memoryFile.reportedSize = entry.size;
        const unsigned int actual = COM_GetApproxWavePlayLength("owned");
        Check(actual == entry.expected, "Approximate duration differs");
        Check(diagnostics == (entry.average == 0 ? 1 : 0), "Duration diagnostic differs");
        CheckClosed();
        std::printf("approx=%u,%u,%u\n", entry.size, entry.average, actual);
    }
    for (const std::size_t offset : {std::size_t{0}, std::size_t{8}, std::size_t{12}}) {
        Reset();
        memoryFile.bytes.resize(kApproxHeaderBytes);
        std::memcpy(memoryFile.bytes.data(), "RIFF", 4);
        std::memcpy(memoryFile.bytes.data() + 8, "WAVEfmt ", 8);
        memoryFile.bytes[offset] = 'x';
        Check(COM_GetApproxWavePlayLength("owned") == 0, "Invalid signature accepted");
        CheckClosed();
    }
}
void TestMissing() {
    Reset();
    memoryFile.missing = true;
    Check(COM_GetApproxWavePlayLength("missing") == 0, "Missing duration differs");
    Check(memoryFile.opens == 1 && memoryFile.closes == 0, "Missing ownership differs");
    Reset();
    memoryFile.missing = true;
    char* pcm = nullptr;
    int bytes = 1;
    int bits = 2;
    int channels = 3;
    int samples = 4;
    Check(!ReadWaveFile("missing", pcm, bytes, bits, channels, samples), "Missing read accepted");
    Check(pcm == nullptr && bytes == 1 && bits == 2 && channels == 3 && samples == 4,
        "Missing read mutates outputs");
    Check(!WriteWaveFile("missing", "", 0, 8, 1, 22050), "Missing write accepted");
    Check(memoryFile.opens == 2 && memoryFile.closes == 0, "Missing voice ownership differs");
}
}

int main() {
    static_assert(sizeof(FormatChunk) == 24, "Win32 WAVE fmt record");
    static_assert(offsetof(FormatChunk, chunkSize) == 4, "Chunk length offset");
    static_assert(offsetof(FormatChunk, dwSamplesPerSec) == 12, "Sample rate offset");
    static_assert(offsetof(FormatChunk, dwAvgBytesPerSec) == 16, "Byte rate offset");
    TestWrite();
    TestRead();
    TestApprox();
    TestMissing();
    std::puts("PASS actual WAVE readers, writer, fixed records and voice chunk validation");
}
