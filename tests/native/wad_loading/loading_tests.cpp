#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using qboolean = int;
#include "wad.h"

namespace {
std::vector<unsigned char> fileBytes;
unsigned char* loadedFile = nullptr;
int warnings = 0;

void Check(bool condition, const char* reason) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", reason);
        std::exit(EXIT_FAILURE);
    }
}

int LittleLong(int value) {
    return value;
}
}

[[noreturn]] void Sys_Error(const char*, ...) {
    throw std::runtime_error("Sys_Error");
}

void Con_Printf(const char*, ...) {
    ++warnings;
}

byte* COM_LoadFile(char*, int, int* length) {
    std::free(loadedFile);
    loadedFile = static_cast<unsigned char*>(std::malloc(fileBytes.size() + 1));
    std::memcpy(loadedFile, fileBytes.data(), fileBytes.size());
    loadedFile[fileBytes.size()] = 0;
    if (length) {
        *length = static_cast<int>(fileBytes.size());
    }
    return loadedFile;
}

byte* COM_LoadHunkFile(char* name) {
    return COM_LoadFile(name, 1, nullptr);
}

#define Q_strncpy std::strncpy
#define Q_strcmp std::strcmp
#define Q_strncmp std::strncmp

#include "actual_loader.inc"

namespace {
constexpr char PictureType = TYP_QPIC;
constexpr char DataType = 70;
constexpr int PictureWidth = 4;
constexpr int PictureHeight = 2;
constexpr int PictureBytes = 8 + PictureWidth * PictureHeight + 2 + 768;

struct Lump {
    std::string name;
    int position;
    char type;
};

// One picture follows the header, and the directory follows the picture.
void Author(const std::vector<Lump>& lumps, int width = PictureWidth, int height = PictureHeight) {
    wadinfo_t header = {{'W', 'A', 'D', '3'}, static_cast<int>(lumps.size()),
        static_cast<int>(sizeof(wadinfo_t)) + PictureBytes + 2};
    fileBytes.assign(static_cast<std::size_t>(header.infotableofs), 0);
    std::memcpy(fileBytes.data(), &header, sizeof(header));
    const int size[2] = {width, height};
    std::memcpy(fileBytes.data() + sizeof(header), size, sizeof(size));
    for (const Lump& lump : lumps) {
        lumpinfo_t record = {};
        record.filepos = lump.position;
        record.type = lump.type;
        std::memcpy(record.name, lump.name.data(), (lump.name.size() < sizeof(record.name)) ? lump.name.size()
            : sizeof(record.name));
        const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&record);
        fileBytes.insert(fileBytes.end(), bytes, bytes + sizeof(record));
    }
}

void SetHeader(int lumps, int directory) {
    wadinfo_t header = {{'W', 'A', 'D', '3'}, lumps, directory};
    std::memcpy(fileBytes.data(), &header, sizeof(header));
}

bool Load() {
    W_Shutdown();
    warnings = 0;
    char name[] = "gfx.wad";
    try {
        return W_LoadWadFile(name) == 0;
    } catch (const std::runtime_error&) {
        W_Shutdown();
        return false;
    }
}

bool Has(const char* name) {
    // An exact-size copy shows reads past the terminator.
    std::vector<char> copy(name, name + std::strlen(name) + 1);
    return W_GetLumpinfo(0, copy.data(), false) != nullptr;
}
}

int main() {
    constexpr int start = sizeof(wadinfo_t);
    const std::string fullName(WAD_LUMP_NAME_BYTES, 'F');

    Author({{"Lambda", start, PictureType}, {"conchars", start, DataType}, {fullName, start, DataType}});
    Check(Load() && warnings == 0 && Has("LAMBDA") && Has("conchars"), "valid lumps are found in any case");
    char lambda[] = "lambda";
    Check(W_GetLumpName(0, lambda) == loadedFile + start, "a lump resolves to its bytes");
    Check(Has(fullName.c_str()) && !Has("missing"), "a name that fills its record is found");
    bool refused = false;
    try {
        W_GetLumpNum(0, 3);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    Check(refused && W_GetLumpNum(0, 2) == loadedFile + start, "the lump after the last one is refused");

    for (const int position : {-1, INT32_MIN, INT32_MAX, start + PictureBytes * 2}) {
        Author({{"first", start, PictureType}, {"bad", position, PictureType}, {"data", position, DataType},
            {"last", start, PictureType}});
        Check(Load() && warnings == 2 && !Has("bad") && !Has("data"), "lumps outside the file are skipped");
        Check(Has("first") && Has("last") && W_GetLumpNum(0, 1) == loadedFile + start, "their neighbours stay");
    }

    const int sizes[][2] = {{-1, 1}, {1, -1}, {0x10000, 0x10000}, {INT32_MAX, INT32_MAX}, {4096, 1}};
    for (const auto& size : sizes) {
        Author({{"picture", start, PictureType}}, size[0], size[1]);
        Check(Load() && !Has("picture"), "a picture larger than the file is skipped");
    }

    // Loading rewrites the names in the directory, so a picture cannot keep its size there.
    const int nameOffset = static_cast<int>(offsetof(lumpinfo_t, name));
    const int secondRecord = start + PictureBytes + 2 + static_cast<int>(sizeof(lumpinfo_t));
    const std::string sizeInName("\x01\0\0\0\x01\0\0\0", 8);
    Author({{"first", start, PictureType}, {sizeInName, start, DataType},
        {"overlap", secondRecord + nameOffset, PictureType}, {"last", start, PictureType}});
    fileBytes.resize(fileBytes.size() + PictureBytes);
    Check(Load() && warnings == 1 && !Has("overlap"), "a picture with its size in the directory is skipped");
    Check(Has("first") && Has("last"), "the other lumps of that directory stay");

    Author({{"lambda", start, PictureType}});
    const int directory = static_cast<int>(fileBytes.size() - sizeof(lumpinfo_t));
    for (const int lumps : {2, 1000, INT32_MAX}) {
        SetHeader(lumps, directory);
        Check(Load() && Has("lambda"), "a directory is cut at the end of the file");
    }
    SetHeader(-1, directory);
    Check(Load() && !Has("lambda"), "a negative count has no lumps");
    for (const int offset : {-1, INT32_MIN, INT32_MAX, static_cast<int>(fileBytes.size()) + 1}) {
        SetHeader(1, offset);
        Check(Load() && !Has("lambda"), "a directory outside the file has no lumps");
    }

    for (std::size_t length = 0; length < sizeof(wadinfo_t); ++length) {
        fileBytes.assign(length, 'W');
        Check(!Load(), "a file shorter than its header is refused");
    }

    W_Shutdown();
    std::free(loadedFile);
    std::puts("PASS WAD lumps, damaged directories and pictures, and full-length names");
}
