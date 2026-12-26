// Picture files that a server or a map can supply: TGA, BMP and WebP for skies, overviews, detail textures, the HUD and
// fonts. The first byte chooses who reads the file, the second how, and the rest is the file.
#include "client_pictures.h"

#include "engine_image.h"
#include "legacy_bmp_records.h"
#include "texture_upload.h"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using byte = unsigned char;
using qboolean = int;
constexpr qboolean TRUE = 1;
constexpr qboolean FALSE = 0;

namespace {
enum Reader { DetailTexture, Sky, MapOverview, MapOverviewBitmap, HudPicture, ClientPicture, ClientFont, ReaderCount };

// Bits of the second byte.
constexpr unsigned Fatal = 1 << 0;
constexpr unsigned InvertAlpha = 1 << 0;
constexpr unsigned SmallBuffer = 1 << 1;
constexpr unsigned Dither = 1 << 2;
constexpr unsigned NoPalettes = 1 << 3;
constexpr unsigned PalettesFull = 1 << 4;
constexpr unsigned CheckedByServer = 1 << 5;
// Adds the pixels of a large picture, so that the saved inputs can stay small.
constexpr unsigned AddPixels = 1 << 6;
constexpr std::size_t AddedPixels = 256 * 256;
constexpr std::size_t OptionBytes = 2;

std::vector<byte> pictureFile;
int openFiles = 0;
int liveBlocks = 0;
std::vector<byte> readBuffer;
byte* volatile readTarget = nullptr;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::abort();
    }
}

void* Allocate(std::size_t bytes) {
    void* block = std::malloc(bytes);
    if (block != nullptr) {
        ++liveBlocks;
    }
    return block;
}

void Release(void* block) {
    if (block != nullptr) {
        --liveBlocks;
    }
    std::free(block);
}
}

void ReadAll(const void* data, std::size_t size) {
    constexpr std::size_t PartBytes = 1 << 16;
    readBuffer.resize(PartBytes);
    readTarget = readBuffer.data();
    for (std::size_t offset = 0; offset < size; offset += PartBytes) {
        std::memcpy(readTarget, static_cast<const byte*>(data) + offset, (std::min)(PartBytes, size - offset));
    }
}

// The engine services that the loaders use.
struct OpenPicture {
    std::size_t position = 0;
};
using FileHandle_t = OpenPicture*;
enum FileSystemSeek_t { FILESYSTEM_SEEK_HEAD, FILESYSTEM_SEEK_CURRENT, FILESYSTEM_SEEK_TAIL };

FileHandle_t FS_Open(const char*, const char*) {
    ++openFiles;
    return new OpenPicture;
}

void FS_Close(FileHandle_t file) {
    --openFiles;
    delete file;
}

int FS_Read(void* output, int size, int count, FileHandle_t file) {
    Check(size >= 0 && count == 1, "a read has a size");
    const std::size_t copied = (std::min)(static_cast<std::size_t>(size), pictureFile.size() - file->position);
    if (copied > 0) {
        std::memcpy(output, pictureFile.data() + file->position, copied);
    }
    file->position += copied;
    return static_cast<int>(copied);
}

unsigned int FS_Size(FileHandle_t) {
    return static_cast<unsigned int>(pictureFile.size());
}

unsigned int FS_Tell(FileHandle_t file) {
    return static_cast<unsigned int>(file->position);
}

void FS_Seek(FileHandle_t, int, FileSystemSeek_t) {
    Check(false, "only the unused 16-bit loader moves in a file");
}

byte* COM_LoadFile(char*, int, int* length) {
    // The engine adds a zero to every file it loads, which would hide a read past the end.
    *length = static_cast<int>(pictureFile.size());
    byte* copy = static_cast<byte*>(Allocate(pictureFile.empty() ? 1 : pictureFile.size()));
    std::copy(pictureFile.begin(), pictureFile.end(), copy);
    return copy;
}

void COM_FreeFile(void* file) {
    Release(file);
}

void* Mem_Malloc(std::size_t bytes) {
    return Allocate(bytes);
}

void Mem_Free(void* block) {
    Release(block);
}

void* Hunk_AllocName(int, const char*) {
    Check(false, "only the unused 16-bit loader takes memory of the map");
    return nullptr;
}

void Con_Printf(const char*, ...) {}
void Con_DPrintf(const char*, ...) {}

[[noreturn]] void Sys_Error(const char* message, ...) {
    throw std::runtime_error(message);
}

struct cvar_t {
    float value;
};

using GLuint = unsigned int;
constexpr int GL_TEXTURE_2D = 0;
constexpr int GL_COLOR_INDEX8_EXT = 1;
constexpr int GL_COLOR_INDEX = 2;
constexpr int GL_UNSIGNED_BYTE = 3;
constexpr int GL_RGBA8 = 4;
constexpr int GL_RGB5_A1 = 5;
constexpr int GL_RGBA = 6;
constexpr int GL_TEXTURE_MIN_FILTER = 7;
constexpr int GL_TEXTURE_MAG_FILTER = 8;
constexpr int GL_LINEAR = 9;

void qglDeleteTextures(int, const GLuint*) {}
void qglTexParameterf(int, int, int) {}

void qglTexImage2D(int, int, int, int width, int height, int, int format, int, const void* pixels) {
    const std::size_t channels = format == GL_COLOR_INDEX ? 1 : cse::image::RgbaChannels;
    ReadAll(pixels, static_cast<std::size_t>(width) * height * channels);
}

int GL_GenTexture() {
    return 1;
}

void GL_Bind(int) {}

void VideoMode_GetCurrentVideoMode(int* width, int* height, int* bitsPerPixel) {
    *width = 640;
    *height = 480;
    *bitsPerPixel = 32;
}

qboolean LoadTGA2(char*, byte*, int, int*, int*, qboolean);
qboolean LoadTGA(char*, byte*, int, int*, int*);

using BITMAPFILEHEADER = cse_bmp::FileHeader;
using BITMAPINFOHEADER = cse_bmp::InfoHeader;
using RGBQUAD = cse_bmp::PaletteEntry;
constexpr std::uint32_t BI_RGB = cse_bmp::RgbCompression;

#define Q_memset std::memset
#define Q_memcpy std::memcpy
#define Q_strcmp std::strcmp
#define Q_strcpy std::strcpy
#define Q_strncpy std::strncpy
// Counts the blocks of the loaders, so that one that a refused file leaves behind is noticed on every system.
#define malloc Allocate
#define free Release

#include "loader_bodies.inc"

constexpr int MAX_QPATH = 64;
constexpr int MAP_IMAGE_SIZE = 3 * 1024 * 1024;
#ifndef MAX_PATH
constexpr int MAX_PATH = 260;
#endif
qboolean gLoadSky = TRUE;
int qglColorTableEXT = 1;
cvar_t gl_palette_tex = {1.0f};
cvar_t gl_dither = {0.0f};
byte texgammatable[256];
struct {
    char skyName[32];
} movevars;
bool palettesFull = false;

void GL_PaletteClearSky() {}

short GL_PaletteAdd(byte* palette, qboolean) {
    constexpr std::size_t PaletteBytes = 256 * 3;
    ReadAll(palette, PaletteBytes);
    return palettesFull ? -1 : 0;
}

#include "targa_and_sky.inc"

struct model_t {
    bool needload;
};
model_t overview;
model_t* Mod_FindName(bool, const char*) {
    return &overview;
}
void ChooseOverview(const char**) {}
struct {
    void (*LoadMapSprite)(const char**);
} g_engdstAddrs = {ChooseOverview};
void Q_strlwr(char*) {}

void R_LoadOverviewSpriteModel(model_t*, byte* tiles, int columns, int rows) {
    constexpr std::size_t TileBytes = 128 * 128 * cse::image::RgbaChannels;
    ReadAll(tiles, columns * rows * TileBytes);
}

#include "map_picture.inc"

#undef malloc
#undef free

// Files that a server checks may not be replaced, which changes the order in which the loaders try the formats.
constexpr int force_exactfile = 0;
struct consistency_t {
    char* filename;
    int issound;
    int check_type;
};
struct {
    int num_consistency;
    consistency_t consistency_list[1];
} cl;

struct Texture {
    int _wide;
    int _tall;
};
class IEngineSurface {};
class EngineSurface : public IEngineSurface {
public:
    void refreshFileTextures();
    void drawSetTextureFile(int id, const char* filename, int hardwareFilter, bool forceReload);
    void drawSetTexture(int) {}
    void drawSetTextureRGBA(int, const char* pixels, int width, int height, int, int);
};
cvar_t fs_perf_warnings = {1.0f};
Texture* staticGetTextureById(int) {
    return nullptr;
}
bool IsPowerOfTwo(int value) {
    return value > 0 && (value & (value - 1)) == 0;
}

#include "image_policy.inc"
#include "surface.inc"

void EngineSurface::refreshFileTextures() {
    cse::engine_image::RefreshFileTextures(this);
}

void EngineSurface::drawSetTextureRGBA(int, const char* pixels, int width, int height, int, int) {
    Check(width > 0 && height > 0, "a HUD picture has a size");
    const int paddedWidth = SurfaceTexturePowerOfTwo(width);
    const int paddedHeight = SurfaceTexturePowerOfTwo(height);
    const std::uint32_t* padded = SurfacePadTexture(pixels, width, height, paddedWidth, paddedHeight);
    ReadAll(padded, static_cast<std::size_t>(paddedWidth) * paddedHeight * SURFACE_PIXEL_BYTES);
    delete[] padded;
}

namespace {
void LoadDetailTexture(unsigned options) {
    constexpr int DetailImageBytes = 1024 * 1024;
    constexpr int SmallImageBytes = 16 * 16 * cse::image::RgbaChannels;
    const int capacity = options & SmallBuffer ? SmallImageBytes : DetailImageBytes;
    byte* pixels = static_cast<byte*>(std::malloc(capacity));
    int width = 0;
    int height = 0;
    char path[] = "gfx/detail/picture.tga";
    qboolean loaded = FALSE;
    try {
        loaded = LoadTGA2(path, pixels, capacity, &width, &height, options & Fatal);
    } catch (const std::runtime_error&) {
        // The engine closes with a message.
    }
    if (loaded) {
        const std::size_t bytes = static_cast<std::size_t>(width) * height * cse::image::RgbaChannels;
        Check(width > 0 && height > 0 && bytes <= static_cast<std::size_t>(capacity), "a texture fits its buffer");
        ReadAll(pixels, bytes);
        // The renderer makes a smaller copy for every distance.
        while (width > 1 || height > 1) {
            Check(texture_upload::MipMap(pixels, bytes, width, height, texture_upload::kRgbaChannels),
                "a loaded texture can be made smaller");
            width = (std::max)(1, width / 2);
            height = (std::max)(1, height / 2);
        }
    }
    std::free(pixels);
}

void LoadHudPicture(unsigned options) {
    char checkedPath[] = "gfx/vgui/picture.tga";
    cl.num_consistency = options & CheckedByServer ? 1 : 0;
    cl.consistency_list[0] = {checkedPath, FALSE, force_exactfile};
    EngineSurface surface;
    surface.drawSetTextureFile(1, "gfx/vgui/picture", TRUE, false);
    cl.num_consistency = 0;
    // The engine loads such pictures again when it leaves the server.
    surface.refreshFileTextures();
    cse::engine_image::ForgetFileTextures(&surface);
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < OptionBytes) {
        return 0;
    }
    const Reader reader = static_cast<Reader>(data[0] % ReaderCount);
    const unsigned options = data[1];
    pictureFile.assign(data + OptionBytes, data + size);
    if (options & AddPixels) {
        for (std::size_t pixel = 0; pixel < AddedPixels; ++pixel) {
            pictureFile.push_back(static_cast<byte>(pixel));
        }
    }
    cl.num_consistency = 0;
    gLoadSky = TRUE;
    std::strcpy(movevars.skyName, "night");
    gl_dither.value = options & Dither ? 1.0f : 0.0f;
    gl_palette_tex.value = options & NoPalettes ? 0.0f : 1.0f;
    palettesFull = (options & PalettesFull) != 0;

    switch (reader) {
        case DetailTexture:
            LoadDetailTexture(options);
            break;
        case Sky:
            R_LoadSkys();
            R_LoadSkys();
            break;
        case MapOverview:
            R_LoadMapSprite("overviews/map.tga");
            break;
        case MapOverviewBitmap:
            R_LoadMapSprite("overviews/map.bmp");
            break;
        case HudPicture:
            LoadHudPicture(options);
            break;
        case ClientPicture:
            ShowClientPicture(pictureFile, (options & InvertAlpha) != 0);
            break;
        default:
            LoadClientFont(pictureFile);
            break;
    }
    Check(openFiles == 0 && liveBlocks == 0, "a picture leaves no file and no memory behind");
    return 0;
}
