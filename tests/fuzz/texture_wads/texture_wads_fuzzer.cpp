// Opens any bytes as the texture WADs that a map names, then loads every texture of them as the map loaders do.
// An input starts with the list of WAD names, as the map has it, up to a zero byte. Two bytes with the size of the
// first file follow, then the two files. The first, third, ... name opens the first file, and every other name the
// second.
#include "model.h"
#include "textures.cpp"
#include "engine_studio.h"
#include "brush_model_loading.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {
constexpr int WadFiles = 2;

struct OpenedFile {
    const std::vector<byte>* bytes;
    std::size_t position;
};

std::vector<byte> wads[WadFiles];
int openedFiles = 0;
int openFiles = 0;
volatile unsigned readBytes = 0;

int SameLong(int value) {
    return value;
}

short SameShort(short value) {
    return value;
}

void Check(bool condition) {
    if (!condition) {
        std::abort();
    }
}

void Print(const char* format, va_list values) {
    char text[1024];
    std::vsnprintf(text, sizeof(text), format, values);
    readBytes = readBytes + static_cast<unsigned char>(text[0]);
}
}

int (*LittleLong)(int) = SameLong;
short (*LittleShort)(short) = SameShort;

// Only the list of a map's textures can be too long, and nothing here fills it.
void Sys_Error(const char*, ...) {
    std::abort();
}

void Con_DPrintf(const char* format, ...) {
    va_list values;
    va_start(values, format);
    Print(format, values);
    va_end(values);
}

void Con_SafePrintf(const char* format, ...) {
    va_list values;
    va_start(values, format);
    Print(format, values);
    va_end(values);
}

void* Mem_Realloc(void* memory, std::size_t bytes) {
    return std::realloc(memory, bytes);
}

void Mem_Free(void* memory) {
    std::free(memory);
}

FileHandle_t FS_Open(const char* name, const char*) {
    if (std::strncmp(name, "missing", std::strlen("missing")) == 0) {
        return FileHandle_t();
    }
    ++openFiles;
    return reinterpret_cast<FileHandle_t>(new OpenedFile{&wads[openedFiles++ % WadFiles], 0});
}

void FS_Close(FileHandle_t file) {
    --openFiles;
    delete reinterpret_cast<OpenedFile*>(file);
}

unsigned int FS_Size(FileHandle_t file) {
    return static_cast<unsigned int>(reinterpret_cast<OpenedFile*>(file)->bytes->size());
}

void FS_Seek(FileHandle_t file, int position, FileSystemSeek_t) {
    reinterpret_cast<OpenedFile*>(file)->position = static_cast<std::size_t>(position);
}

int FS_Read(void* output, int size, int count, FileHandle_t handle) {
    OpenedFile* file = reinterpret_cast<OpenedFile*>(handle);
    const std::size_t left = file->bytes->size() - std::min(file->position, file->bytes->size());
    const std::size_t bytes = std::min(static_cast<std::size_t>(size) * count, left);
    if (bytes > 0) {
        std::memcpy(output, file->bytes->data() + file->position, bytes);
    }
    file->position += bytes;
    return static_cast<int>(bytes);
}

#include "strings.inc"

namespace {
// Reads what Mod_LoadTextures of either program reads. Returns false when it refuses the map.
bool UseTexture(const char* name) {
    // The larger textures of the game need more, and here their size only decides which of them are refused.
    constexpr int BufferBytes = 4096;
    // The name comes from the map, whose check wants it to end in a zero byte.
    char mapName[WAD_LUMP_NAME_BYTES] = {};
    std::memcpy(mapName, name, sizeof(mapName) - 1);
    const std::unique_ptr<byte[]> buffer(new byte[BufferBytes]);
    const int bytes = TEX_LoadLump(mapName, buffer.get(), BufferBytes);
    if (bytes == 0) {
        return true;
    }
    if (bytes > 0) {
        // A buffer of the exact size, so that the address checks see a read past the texture.
        const std::vector<byte> texture(buffer.get(), buffer.get() + bytes);
        if (BrushModelLoading::Miptex(texture.data(), texture.size())) {
            const auto header = ModelLoading::Read<miptex_t>(texture.data());
            if (header.offsets[0] != 0) {
                const std::size_t pixels = static_cast<std::size_t>(header.width) * header.height /
                    BrushModelLoading::MipDivisor * BrushModelLoading::MipScale;
                const byte* palette = texture.data() + sizeof(miptex_t) + pixels;
                const std::size_t entries = ModelLoading::Read<unsigned short>(palette);
                for (std::size_t index = 0; index < pixels; ++index) {
                    readBytes = readBytes + texture[sizeof(miptex_t) + index];
                }
                for (std::size_t index = 0; index < entries * ModelLoading::PaletteChannels; ++index) {
                    readBytes = readBytes + palette[sizeof(unsigned short) + index];
                }
                return true;
            }
        }
        TEX_RejectLump(mapName);
    }
    Check(TEX_GetError()[0] != 0 && TEX_GetDamagedWad()[0] != 0);
    return false;
}

void UseWads() {
    constexpr int MostTextures = 64;
    TEX_AddAnimatingTextures();
    char unknown[] = "no such texture";
    UseTexture(unknown);
    for (int index = 0; index < std::min(nTexLumps, MostTextures); ++index) {
        // The loaders stop at the first bad texture. The next one shows as much, because loading changes no state.
        UseTexture(lumpinfo[index].lump.name);
    }
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    // The loaders have room for this many characters of the list.
    constexpr std::size_t PathBytes = 1024;
    const std::uint8_t* end = std::find(data, data + std::min(size, PathBytes - 1), 0);
    std::string path(data, end);
    std::size_t position = std::min<std::size_t>(end - data + 1, size);
    std::uint16_t firstBytes = 0;
    if (size - position >= sizeof(firstBytes)) {
        std::memcpy(&firstBytes, data + position, sizeof(firstBytes));
        position += sizeof(firstBytes);
    }
    const std::size_t split = position + std::min<std::size_t>(firstBytes, size - position);
    wads[0].assign(data + position, data + split);
    wads[1].assign(data + split, data + size);
    openedFiles = 0;
    s_wadError[0] = 0;
    s_damagedWad[0] = 0;
    s_lastLumpWad = 0;
    if (TEX_InitFromWad(path.data())) {
        UseWads();
    } else {
        Check(TEX_GetError()[0] != 0);
    }
    TEX_CleanupWadInfo();
    Check(openFiles == 0 && !lumpinfo);
    return 0;
}
