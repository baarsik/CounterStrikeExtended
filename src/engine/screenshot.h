#pragma once

#include "filesystem.h"
#include "../common/image_codec.h"

#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

namespace cse {
namespace capture {

// The WebP bitstream limits each image dimension to 16383 pixels.
constexpr int MaximumDimension = 16383;

inline bool AllocateRGB(int width, int height, std::vector<unsigned char>& pixels) {
    pixels.clear();
    if (width <= 0 || height <= 0 || width > MaximumDimension || height > MaximumDimension) {
        return false;
    }
    const std::size_t rowBytes = static_cast<std::size_t>(width) * image::RgbChannels;
    if (static_cast<std::size_t>(height) > image::MaximumDecodedBytes / rowBytes) {
        return false;
    }
    try {
        pixels.resize(rowBytes * height);
    } catch (const std::bad_alloc&) {
        return false;
    }
    return true;
}

inline bool WriteWebP(const char* filename, const std::vector<unsigned char>& encoded) {
    if (encoded.empty() || encoded.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    constexpr const char* CapturePathID = "GAMECONFIG";
    FileHandle_t file = FS_OpenPathID(filename, "wb", CapturePathID);
    if (!file) {
        return false;
    }
    const int length = static_cast<int>(encoded.size());
    bool written = FS_Write(encoded.data(), length, 1, file) == length;
    FS_Flush(file);
    written = written && FS_IsOk(file);
    FS_Close(file);
    if (!written) {
        FS_RemoveFile(filename, CapturePathID);
    }
    return written;
}

} // namespace capture
} // namespace cse
