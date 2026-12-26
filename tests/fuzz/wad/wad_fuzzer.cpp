// Loads any bytes as gfx.wad and reads every picture the way the renderer does.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>

using qboolean = int;
#include "wad.h"

namespace {
constexpr std::size_t PaletteBytes = sizeof(short) + 256 * 3;

const std::uint8_t* fileBytes = nullptr;
std::size_t fileLength = 0;
std::vector<byte> loadedFile;
volatile unsigned readBytes = 0;

int LittleLong(int value) {
    return value;
}
}

[[noreturn]] void Sys_Error(const char*, ...) {
    throw std::runtime_error("Sys_Error");
}

void Con_Printf(const char*, ...) {}

byte* COM_LoadFile(char*, int, int* length) {
    // The engine ends every loaded file with a zero.
    loadedFile = std::vector<byte>(fileLength + 1);
    std::memcpy(loadedFile.data(), fileBytes, fileLength);
    if (length) {
        *length = static_cast<int>(fileLength);
    }
    return loadedFile.data();
}

#define Q_strncpy std::strncpy
#define Q_strcmp std::strcmp
#define Q_strncmp std::strncmp

#include "actual_loader.inc"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    fileBytes = data;
    fileLength = size;
    W_Shutdown();
    char name[] = "gfx.wad";
    try {
        const int wad = W_LoadWadFile(name);
        for (int lump = 0; lump < wads[wad].wad_numlumps; ++lump) {
            if (wads[wad].wad_lumps[lump].type != TYP_QPIC) {
                continue;
            }
            int dimensions[2];
            const byte* picture = static_cast<const byte*>(W_GetLumpNum(wad, lump));
            std::memcpy(dimensions, picture, sizeof(dimensions));
            const std::size_t pixels =
                static_cast<std::size_t>(dimensions[0]) * static_cast<std::size_t>(dimensions[1]);
            const byte* start = picture + offsetof(qpic_t, data);
            readBytes = readBytes + start[0] + start[pixels + PaletteBytes - 1];
        }
    } catch (const std::runtime_error&) {
        // The engine closes with a message.
    }
    return 0;
}
