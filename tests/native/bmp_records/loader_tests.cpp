#include "../../../src/common/legacy_bmp_records.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(CSE_BMP_WINDOWS_REFERENCE)
#include <windows.h>
#else
using BITMAPFILEHEADER = cse_bmp::FileHeader;
using BITMAPINFOHEADER = cse_bmp::InfoHeader;
using RGBQUAD = cse_bmp::PaletteEntry;
constexpr std::uint32_t BI_RGB = cse_bmp::RgbCompression;
#endif

using byte = unsigned char;
using qboolean = int;
enum FileSystemSeek_t { FILESYSTEM_SEEK_HEAD, FILESYSTEM_SEEK_CURRENT, FILESYSTEM_SEEK_TAIL };
struct MemoryFile {
    std::vector<byte> bytes;
    std::size_t cursor = 0;
    int closes = 0;
    int reads = 0;
};
using FileHandle_t = MemoryFile*;

static int FS_Read(void* output, int size, int count, FileHandle_t file) {
    if (count != 1 || size < 0 || file->cursor > file->bytes.size()) {
        std::abort();
    }
    ++file->reads;
    const auto copied = (std::min)(static_cast<std::size_t>(size), file->bytes.size() - file->cursor);
    std::memcpy(output, file->bytes.data() + file->cursor, copied);
    file->cursor += copied;
    return static_cast<int>(copied);
}
static unsigned int FS_Size(FileHandle_t file) {
    return static_cast<unsigned int>(file->bytes.size());
}
static unsigned int FS_Tell(FileHandle_t file) {
    return static_cast<unsigned int>(file->cursor);
}
static void FS_Close(FileHandle_t file) {
    ++file->closes;
}
static void FS_Seek(FileHandle_t file, int position, FileSystemSeek_t origin) {
    const std::int64_t base = origin == FILESYSTEM_SEEK_HEAD ? 0
        : (origin == FILESYSTEM_SEEK_CURRENT ? static_cast<std::int64_t>(file->cursor)
            : static_cast<std::int64_t>(file->bytes.size()));
    if (base + position < 0 || static_cast<std::uint64_t>(base + position) > file->bytes.size()) {
        std::abort();
    }
    file->cursor = static_cast<std::size_t>(base + position);
}
static int allocationsBeforeFailure = -1;

static void* Mem_Malloc(std::size_t bytes) {
    if (allocationsBeforeFailure == 0) {
        return nullptr;
    }
    if (allocationsBeforeFailure > 0) {
        --allocationsBeforeFailure;
    }
    void* result = std::calloc(bytes, 1);
    if (!result) {
        std::abort();
    }
    return result;
}
static void Mem_Free(void* pointer) {
    std::free(pointer);
}
static void* Hunk_AllocName(int bytes, const char*) {
    if (bytes < 0) {
        std::abort();
    }
    return Mem_Malloc(static_cast<std::size_t>(bytes));
}
#define Q_memset std::memset
#include "loader_bodies.inc"
#undef Q_memset

static MemoryFile AuthoredBmp(int width, int height) {
    constexpr std::size_t PaletteEntries = 256;
    const std::size_t stride = (static_cast<std::size_t>(width) + 3) & ~std::size_t(3);
    cse_bmp::FileHeader file{};
    cse_bmp::InfoHeader info{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info) + PaletteEntries * sizeof(cse_bmp::PaletteEntry);
    file.bfSize = file.bfOffBits + static_cast<std::uint32_t>(stride * static_cast<std::size_t>(height));
    info.biSize = sizeof(info);
    info.biWidth = width;
    info.biHeight = height;
    info.biPlanes = 1;
    info.biBitCount = 8;
    info.biSizeImage = static_cast<std::uint32_t>(stride * static_cast<std::size_t>(height));
    MemoryFile result;
    result.bytes.resize(file.bfSize);
    std::memcpy(result.bytes.data(), &file, sizeof(file));
    std::memcpy(result.bytes.data() + sizeof(file), &info, sizeof(info));
    for (std::size_t index = 0; index < PaletteEntries; ++index) {
        const auto value = static_cast<byte>(index);
        const cse_bmp::PaletteEntry entry{value, static_cast<byte>(255 - value), static_cast<byte>(value ^ 0x55), 0};
        std::memcpy(result.bytes.data() + sizeof(file) + sizeof(info) + index * sizeof(entry), &entry, sizeof(entry));
    }
    for (std::size_t index = file.bfOffBits; index < result.bytes.size(); ++index) {
        result.bytes[index] = static_cast<byte>((index - file.bfOffBits) * 17 + 3);
    }
    return result;
}

// Independent RGBA expansion of an authored 8-bit image with four-byte row padding.
static std::vector<byte> ExpectedVguiRgba(const MemoryFile& file, int width, int height) {
    constexpr std::size_t PaletteOffset = sizeof(cse_bmp::FileHeader) + sizeof(cse_bmp::InfoHeader);
    cse_bmp::FileHeader header{};
    std::memcpy(&header, file.bytes.data(), sizeof(header));
    const std::size_t stride = (static_cast<std::size_t>(width) + 3) & ~std::size_t(3);
    std::vector<byte> rgba;
    for (int row = 0; row < height; ++row) {
        const std::size_t source = header.bfOffBits + static_cast<std::size_t>(height - row - 1) * stride;
        for (int column = 0; column < width; ++column) {
            const std::size_t entry = PaletteOffset + file.bytes[source + static_cast<std::size_t>(column)] * 4u;
            rgba.push_back(file.bytes[entry + 2]);
            rgba.push_back(file.bytes[entry + 1]);
            rgba.push_back(file.bytes[entry]);
            rgba.push_back(255);
        }
    }
    return rgba;
}

static cse_bmp::InfoHeader ReadInfo(const MemoryFile& file) {
    cse_bmp::InfoHeader info{};
    std::memcpy(&info, file.bytes.data() + sizeof(cse_bmp::FileHeader), sizeof(info));
    return info;
}

static void WriteInfo(MemoryFile& file, const cse_bmp::InfoHeader& info) {
    std::memcpy(file.bytes.data() + sizeof(cse_bmp::FileHeader), &info, sizeof(info));
}

// Malformed VGUI images must be rejected without touching the output beyond its size or reporting dimensions.
static bool VguiRejects(MemoryFile file, std::size_t outputBytes) {
    // Static, so the guard check lambda can read it without a capture under MSVC.
    static constexpr byte Guard = 0xcd;
    constexpr std::size_t GuardBytes = 16;
    std::vector<byte> output(outputBytes + GuardBytes, Guard);
    int width = 0;
    int height = 0;
    const int loaded = VGui_LoadBMP(&file, output.data(), static_cast<int>(outputBytes), &width, &height);
    return loaded == 0 && width == 0 && height == 0 && file.closes == 1
        && std::all_of(output.begin(), output.end(), [](byte value) { return value == Guard; });
}

static int MalformedVguiImages() {
    constexpr int Width = 5;
    constexpr int Height = 3;
    const std::size_t outputBytes = static_cast<std::size_t>(Width * Height) * 4;
    const MemoryFile valid = AuthoredBmp(Width, Height);
    MemoryFile file = valid;
    file.bytes.resize(file.bytes.size() - 1); // last padded row is truncated
    if (!VguiRejects(file, outputBytes)) {
        return 10;
    }
    if (!VguiRejects(valid, outputBytes - 1)) { // output buffer too small
        return 11;
    }
    file = valid;
    cse_bmp::FileHeader header{};
    std::memcpy(&header, file.bytes.data(), sizeof(header));
    header.bfOffBits = static_cast<std::uint32_t>(file.bytes.size());
    std::memcpy(file.bytes.data(), &header, sizeof(header));
    if (!VguiRejects(file, outputBytes)) {
        return 12;
    }
    header.bfOffBits = 2; // pixels cannot start inside the file prefix
    std::memcpy(file.bytes.data(), &header, sizeof(header));
    if (!VguiRejects(file, outputBytes)) {
        return 13;
    }
    file = valid;
    cse_bmp::InfoHeader info = ReadInfo(file);
    info.biBitCount = 24;
    WriteInfo(file, info);
    if (!VguiRejects(file, outputBytes)) {
        return 14;
    }
    file = valid;
    info = ReadInfo(file);
    info.biClrUsed = 257;
    WriteInfo(file, info);
    if (!VguiRejects(file, outputBytes)) {
        return 15;
    }
    file = valid;
    info = ReadInfo(file);
    info.biHeight = -Height;
    WriteInfo(file, info);
    if (!VguiRejects(file, outputBytes)) {
        return 16;
    }
    file = valid;
    info = ReadInfo(file);
    info.biWidth = 0x40000000; // width * height * 4 overflows 32 bits
    WriteInfo(file, info);
    if (!VguiRejects(file, outputBytes)) {
        return 17;
    }
    file.bytes.resize(sizeof(cse_bmp::FileHeader) + sizeof(cse_bmp::InfoHeader) - 1);
    if (!VguiRejects(file, outputBytes)) {
        return 18;
    }
    std::printf("vgui8-malformed-rejected\n");
    return 0;
}

static bool Bmp8Rejects(MemoryFile file, int allocations) {
    byte* palette = nullptr;
    byte* image = nullptr;
    int paletteCount = 0;
    int width = 1;
    int height = 1;
    allocationsBeforeFailure = allocations;
    LoadBMP8(&file, &palette, &paletteCount, &image, &width, &height);
    allocationsBeforeFailure = -1;
    return !palette && !image && width == 0 && height == 0 && file.closes == 1;
}

static int MalformedBmp8Images() {
    constexpr int Unlimited = -1;
    const MemoryFile valid = AuthoredBmp(5, 3);
    MemoryFile file = valid;
    cse_bmp::InfoHeader info = ReadInfo(file);
    info.biWidth = 0x10000; // the product wraps to 0x20000 in 32 bits
    info.biHeight = 0x10002;
    file.bytes.resize(file.bytes.size() + 0x20000);
    cse_bmp::FileHeader header{};
    std::memcpy(&header, file.bytes.data(), sizeof(header));
    header.bfSize = static_cast<std::uint32_t>(file.bytes.size());
    std::memcpy(file.bytes.data(), &header, sizeof(header));
    WriteInfo(file, info);
    if (!Bmp8Rejects(file, Unlimited)) {
        return 20;
    }
    file = valid;
    std::memcpy(&header, file.bytes.data(), sizeof(header));
    header.bfSize = sizeof(header); // the declared size ends before the pixels
    std::memcpy(file.bytes.data(), &header, sizeof(header));
    if (!Bmp8Rejects(file, Unlimited)) {
        return 21;
    }
    for (int allocations = 0; allocations < 2; ++allocations) {
        if (!Bmp8Rejects(valid, allocations)) {
            return 22;
        }
    }
    std::printf("bmp8-malformed-rejected\n");
    return 0;
}

static void PrintBytes(const byte* bytes, std::size_t count) {
    for (std::size_t index = 0; index < count; ++index) {
        std::printf("%02x", static_cast<unsigned int>(bytes[index]));
    }
    std::putchar('\n');
}

int main() {
    constexpr int MaximumWidth = 12;
    constexpr int MaximumHeight = 3;
    for (int height = 1; height <= MaximumHeight; ++height) {
        for (int width = 1; width <= MaximumWidth; ++width) {
            MemoryFile file = AuthoredBmp(width, height);
            byte* palette = nullptr;
            byte* image = nullptr;
            int decodedWidth = 0;
            int decodedHeight = 0;
            int paletteCount = 731;
            LoadBMP8(&file, &palette, &paletteCount, &image, &decodedWidth, &decodedHeight);
            if (!palette || !image || decodedWidth != width || decodedHeight != height || file.closes != 1
                || file.reads != 4 || paletteCount != 731) {
                return 1;
            }
            std::printf("bmp8 %d %d %d %d %zu\n", width, height, file.reads, file.closes, file.cursor);
            PrintBytes(palette, 256 * 3);
            const std::size_t stride = (static_cast<std::size_t>(width) + 3) & ~std::size_t(3);
            PrintBytes(image, stride * static_cast<std::size_t>(height));
            std::free(palette);
            Mem_Free(image);
            // Preserve the existing byte-count-vs-item-count failure in LoadBMP16.
            file = AuthoredBmp(width, height);
            if (LoadBMP16(&file, 1) || file.reads != 1 || file.cursor != sizeof(cse_bmp::FileHeader)
                || file.closes != 1) {
                return 2;
            }
            std::printf("bmp16-current-rejection %d %d %zu\n", width, height, file.cursor);
            // Every width, including those whose rows carry four-byte padding.
            file = AuthoredBmp(width, height);
            std::vector<byte> rgba(static_cast<std::size_t>(width * height) * 4);
            if (VGui_LoadBMP(&file, rgba.data(), static_cast<int>(rgba.size()), &decodedWidth, &decodedHeight) != 1
                || decodedWidth != width || decodedHeight != height || file.closes != 1 || file.reads != 2
                || rgba != ExpectedVguiRgba(file, width, height)) {
                return 3;
            }
            std::printf("vgui8 %d %d %d %d %zu\n", width, height, file.reads, file.closes, file.cursor);
            PrintBytes(rgba.data(), rgba.size());
        }
    }
    const int malformed = MalformedBmp8Images();
    return malformed ? malformed : MalformedVguiImages();
}
