#pragma once

// Checks for the WAD files that decals and other cached pictures are read from. The includer provides miptex_t
// (bspfile.h) and lumpinfo_t (wad.h).

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cse {
namespace decal_lumps {

constexpr int kPaletteColors = 256;
constexpr int kPaletteChannels = 3;
constexpr int kPaletteBytes = kPaletteColors * kPaletteChannels;
constexpr int kColorCountBytes = sizeof(std::uint16_t);
// Zeros behind each texture in memory. The readers look at all 256 colors even when the file has fewer.
constexpr int kPaddingBytes = kColorCountBytes + kPaletteBytes;

// The number of directory entries that are really in the file.
inline int DirectoryLumps(int fileBytes, int tableOffset, int count) {
    if (tableOffset < 0 || tableOffset > fileBytes || count <= 0) {
        return 0;
    }
    const int available = (fileBytes - tableOffset) / static_cast<int>(sizeof(lumpinfo_t));
    return count < available ? count : available;
}

inline bool LumpInFile(const lumpinfo_t& lump, int fileBytes) {
    return lump.filepos >= 0 && lump.size >= 0 && lump.filepos <= fileBytes && lump.size <= fileBytes - lump.filepos;
}

// Whether the pixels, all mip levels and the palette of a texture are inside its lump and the padding behind it.
inline bool TextureInLump(const unsigned char* lump, int lumpBytes) {
    if (lumpBytes < static_cast<int>(sizeof(miptex_t))) {
        return false;
    }
    miptex_t texture;
    std::memcpy(&texture, lump, sizeof(texture));
    const std::int64_t width = static_cast<std::int32_t>(texture.width);
    const std::int64_t height = static_cast<std::int32_t>(texture.height);
    // The pixels follow the header; some readers do not look at the offset.
    if (width <= 0 || height <= 0 || width > lumpBytes / height || texture.offsets[0] != sizeof(texture)) {
        return false;
    }
    const std::int64_t pixels = width * height;
    const std::int64_t colorCount = static_cast<std::int64_t>(sizeof(texture)) + pixels + (pixels >> 2) +
        (pixels >> 4) + (pixels >> 6);
    if (colorCount > lumpBytes - kColorCountBytes) {
        return false;
    }
    std::uint16_t colors;
    std::memcpy(&colors, lump + colorCount, sizeof(colors));
    return colors <= kPaletteColors;
}

} // namespace decal_lumps
} // namespace cse
