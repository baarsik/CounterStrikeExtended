//========= Copyright © 1996-2001, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "voice_wavefile.h"
#include "filesystem.h"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace {
constexpr int kWaveTagBytes = 4;
constexpr std::uint32_t kWaveChunkHeaderBytes = kWaveTagBytes + sizeof(std::uint32_t);
// "RIFF", the RIFF payload length and "WAVE".
constexpr std::uint32_t kWaveRiffHeaderBytes = kWaveChunkHeaderBytes + kWaveTagBytes;
constexpr std::uint16_t kWavePcmFormatTag = 1;
constexpr unsigned int kWaveBitsPerByte = 8;

struct WavePcmFormat {
    std::uint16_t formatTag;
    std::uint16_t channels;
    std::uint32_t samplesPerSecond;
    std::uint32_t averageBytesPerSecond;
    std::uint16_t blockAlign;
    std::uint16_t bitsPerSample;
};
static_assert(sizeof(WavePcmFormat) == 16, "PCM WAVE fmt chunk layout");

bool ReadExact(FileHandle_t file, void* output, std::size_t bytes) {
    if (bytes > static_cast<std::size_t>(INT_MAX)) {
        return false;
    }
    const int requested = static_cast<int>(bytes);
    return FS_Read(output, requested, 1, file) == requested;
}

bool IsSupportedPcmFormat(const WavePcmFormat& format) {
    return format.formatTag == kWavePcmFormatTag && format.channels != 0 && format.samplesPerSecond != 0 &&
           format.samplesPerSecond <= static_cast<std::uint32_t>(INT_MAX) && format.bitsPerSample != 0 &&
           format.bitsPerSample % kWaveBitsPerByte == 0;
}

// Walks the RIFF chunks and reads the PCM payload of the first "data" chunk. Every read is bounded by the
// file size and must complete, so no uninitialised bytes can reach the caller.
bool ReadWaveChunks(FileHandle_t file, char*& data, int& dataBytes, int& bitsPerSample, int& channels,
    int& samplesPerSecond) {
    const unsigned int fileBytes = FS_Size(file);
    if (fileBytes < kWaveRiffHeaderBytes || fileBytes > static_cast<unsigned int>(INT_MAX)) {
        return false;
    }

    char riffTag[kWaveTagBytes];
    std::uint32_t riffBytes = 0;
    char waveTag[kWaveTagBytes];
    if (!ReadExact(file, riffTag, sizeof(riffTag)) || !ReadExact(file, &riffBytes, sizeof(riffBytes)) ||
        !ReadExact(file, waveTag, sizeof(waveTag)) || std::memcmp(riffTag, "RIFF", kWaveTagBytes) != 0 ||
        std::memcmp(waveTag, "WAVE", kWaveTagBytes) != 0) {
        return false;
    }

    // The RIFF length counts from the end of its chunk header; never walk past the file itself.
    std::uint32_t end = fileBytes;
    if (riffBytes < fileBytes - kWaveChunkHeaderBytes) {
        end = riffBytes + kWaveChunkHeaderBytes;
    }

    std::uint32_t offset = kWaveRiffHeaderBytes;
    bool formatRead = false;
    WavePcmFormat format{};
    while (offset <= end && end - offset >= kWaveChunkHeaderBytes) {
        char tag[kWaveTagBytes];
        std::uint32_t chunkBytes = 0;
        if (!ReadExact(file, tag, sizeof(tag)) || !ReadExact(file, &chunkBytes, sizeof(chunkBytes))) {
            return false;
        }
        offset += kWaveChunkHeaderBytes;
        const std::uint32_t remaining = end - offset;
        if (chunkBytes > remaining) {
            return false;
        }

        if (std::memcmp(tag, "fmt ", kWaveTagBytes) == 0) {
            if (chunkBytes < sizeof(format) || !ReadExact(file, &format, sizeof(format))) {
                return false;
            }
            formatRead = true;
        } else if (std::memcmp(tag, "data", kWaveTagBytes) == 0) {
            if (!formatRead || !IsSupportedPcmFormat(format) || chunkBytes == 0) {
                return false;
            }
            char* samples = new (std::nothrow) char[chunkBytes];
            if (!samples) {
                return false;
            }
            if (!ReadExact(file, samples, chunkBytes)) {
                delete[] samples;
                return false;
            }
            data = samples;
            dataBytes = static_cast<int>(chunkBytes);
            bitsPerSample = format.bitsPerSample;
            channels = format.channels;
            samplesPerSecond = static_cast<int>(format.samplesPerSecond);
            return true;
        }

        // RIFF chunks are padded to an even size; the final chunk may omit its pad byte.
        std::uint32_t skippedBytes = chunkBytes;
        if ((chunkBytes & 1) != 0 && chunkBytes < remaining) {
            ++skippedBytes;
        }
        offset += skippedBytes;
        FS_Seek(file, static_cast<int>(offset), FILESYSTEM_SEEK_HEAD);
    }
    return false;
}
}

static void WriteDWord(FileHandle_t file, std::uint32_t value) {
    FS_Write(&value, sizeof(value), 1, file);
}

static void WriteWord(FileHandle_t file, std::uint16_t value) {
    FS_Write(&value, sizeof(value), 1, file);
}

bool ReadWaveFile(
    const char* filename, char*& data, int& dataBytes, int& bitsPerSample, int& channels, int& samplesPerSecond) {
    FileHandle_t file = FS_Open(filename, "rb");
    if (!file) {
        return false;
    }

    const bool read = ReadWaveChunks(file, data, dataBytes, bitsPerSample, channels, samplesPerSecond);
    FS_Close(file);
    return read;
}

bool WriteWaveFile(
    const char* filename, const char* data, int dataBytes, int bitsPerSample, int channels, int samplesPerSecond) {
    constexpr int kChunkIdBytes = 4;
    constexpr int kRiffPrefixBytes = kChunkIdBytes + sizeof(std::uint32_t);
    constexpr std::uint32_t kPcmFormatBytes = 16;
    constexpr std::uint16_t kPcmFormatTag = 1;
    constexpr int kBitsPerByte = 8;
    FileHandle_t file = FS_Open(filename, "wb");
    if (!file) {
        return false;
    }

    FS_Write("RIFF", kChunkIdBytes, 1, file);
    WriteDWord(file, 0);
    FS_Write("WAVE", kChunkIdBytes, 1, file);

    FS_Write("fmt ", kChunkIdBytes, 1, file);
    WriteDWord(file, kPcmFormatBytes);
    WriteWord(file, kPcmFormatTag);
    WriteWord(file, static_cast<std::uint16_t>(channels));
    WriteDWord(file, static_cast<std::uint32_t>(samplesPerSecond));
    WriteDWord(file, static_cast<std::uint32_t>((bitsPerSample / kBitsPerByte) * channels * samplesPerSecond));
    WriteWord(file, static_cast<std::uint16_t>((bitsPerSample / kBitsPerByte) * channels));
    WriteWord(file, static_cast<std::uint16_t>(bitsPerSample));

    FS_Write("data", kChunkIdBytes, 1, file);
    WriteDWord(file, static_cast<std::uint32_t>(dataBytes));
    FS_Write(data, dataBytes, 1, file);

    const std::uint32_t riffPayloadBytes = FS_Tell(file) - kRiffPrefixBytes;
    FS_Seek(file, kChunkIdBytes, FILESYSTEM_SEEK_HEAD);
    WriteDWord(file, riffPayloadBytes);

    FS_Close(file);
    return true;
}
