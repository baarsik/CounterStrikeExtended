// The logo of a player, and a cache that takes every logo.
#include "logo.h"

#include "tracked_memory.h"

#include "common.h"
#include "draw.h"
#include "mem.h"

#include <cstring>

namespace {
constexpr int DecalPictures = 3;
constexpr int LogoSide = 16;
constexpr int LogoLevels = 4;
constexpr int LogoHeaderBytes = 40;
constexpr int LogoPixelBytes = LogoSide * LogoSide * 85 / 64;
constexpr int LogoPaletteBytes = 2 + 256 * 3;
constexpr int LogoLumpBytes = LogoHeaderBytes + LogoPixelBytes + LogoPaletteBytes;
constexpr int LogoFileHeaderBytes = 12;
constexpr int LogoDirectoryBytes = 32;
static_assert(stand_in::LogoFileBytes == LogoFileHeaderBytes + LogoLumpBytes + LogoDirectoryBytes);
}

unsigned char* stand_in::MakeLogoFile() {
    constexpr int SizeOffset = 16;
    constexpr int LevelsOffset = 24;
    byte* file = static_cast<byte*>(Mem_ZeroMalloc(LogoFileBytes));
    const auto write = [file](int offset, int value) { std::memcpy(file + offset, &value, sizeof(value)); };
    std::memcpy(file, "WAD3", 4);
    write(4, 1);
    write(8, LogoFileHeaderBytes + LogoLumpBytes);
    write(LogoFileHeaderBytes + SizeOffset, LogoSide);
    write(LogoFileHeaderBytes + SizeOffset + 4, LogoSide);
    int offset = LogoHeaderBytes;
    for (int level = 0; level < LogoLevels; ++level) {
        write(LogoFileHeaderBytes + LevelsOffset + level * 4, offset);
        offset += (LogoSide >> level) * (LogoSide >> level);
    }
    const int directory = LogoFileHeaderBytes + LogoLumpBytes;
    write(directory, LogoFileHeaderBytes);
    write(directory + 4, LogoLumpBytes);
    write(directory + 8, LogoLumpBytes);
    return file;
}

qboolean CustomDecal_Validate(void*, int) {
    return 1;
}

qboolean CustomDecal_Init(cachewad_t* wad, void*, int, int) {
    wad->name = Mem_Strdup("custom");
    wad->cache = static_cast<cacheentry_t*>(Mem_ZeroMalloc(sizeof(cacheentry_t) * DecalPictures));
    wad->cacheMax = DecalPictures;
    wad->cacheCount = DecalPictures;
    wad->lumps = static_cast<lumpinfo_t*>(Mem_ZeroMalloc(sizeof(lumpinfo_t) * DecalPictures));
    wad->lumpCount = DecalPictures;
    return 1;
}

void Draw_FreeWad(cachewad_t* wad) {
    if (!wad) {
        return;
    }
    Mem_Free(wad->name);
    Mem_Free(wad->cache);
    Mem_Free(wad->lumps);
}
