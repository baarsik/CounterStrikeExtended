// Opens a map's texture WADs, good and damaged, through the engine's own loader.
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "textures.h"
#include "bspfile.h"
#include "wad.h"

using FileHandle_t = void*;
enum FileSystemSeek_t { FILESYSTEM_SEEK_HEAD };

namespace {
struct OpenFile {
    const std::string* bytes;
    std::size_t position = 0;
};

std::map<std::string, std::string> files;
int openFiles = 0;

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

[[noreturn]] void Sys_Error(const char* format, ...) {
    char text[1024];
    va_list values;
    va_start(values, format);
    std::vsnprintf(text, sizeof(text), format, values);
    va_end(values);
    throw std::runtime_error(text);
}

FileHandle_t FS_Open(const char* name, const char*) {
    const auto file = files.find(name);
    if (file == files.end()) {
        return nullptr;
    }
    ++openFiles;
    return new OpenFile{&file->second};
}

void FS_Close(FileHandle_t file) {
    --openFiles;
    delete static_cast<OpenFile*>(file);
}

unsigned int FS_Size(FileHandle_t file) {
    return static_cast<unsigned int>(static_cast<OpenFile*>(file)->bytes->size());
}

void FS_Seek(FileHandle_t file, int position, FileSystemSeek_t) {
    static_cast<OpenFile*>(file)->position = static_cast<std::size_t>(position);
}

int FS_Read(void* output, int size, int count, FileHandle_t handle) {
    OpenFile* file = static_cast<OpenFile*>(handle);
    const std::size_t wanted = static_cast<std::size_t>(size) * count;
    const std::size_t left = file->bytes->size() - std::min(file->position, file->bytes->size());
    const std::size_t read = std::min(wanted, left);
    std::memcpy(output, file->bytes->data() + file->position, read);
    file->position += read;
    return static_cast<int>(read);
}

qboolean COM_FileBase_s(const char* path, char* output, int size) {
    std::string name = path;
    name = name.substr(name.find_last_of('/') + 1);
    name = name.substr(0, name.find_last_of('.'));
    if (name.empty() || static_cast<int>(name.size()) >= size) {
        return 0;
    }
    std::strcpy(output, name.c_str());
    return 1;
}

void Con_DPrintf(const char*, ...) {}
void Con_SafePrintf(const char*, ...) {}

void* Mem_Realloc(void* memory, std::size_t bytes) {
    return std::realloc(memory, bytes);
}

void Mem_Free(void* memory) {
    std::free(memory);
}

#define Q_strncpy std::strncpy
#define Q_strcat std::strcat
#define Q_strstr std::strstr
#define Q_strcmp std::strcmp
#define Q_strncmp std::strncmp
#define Q_strcasecmp strcasecmp
#if defined(_MSC_VER)
#define strcasecmp _stricmp
#endif

#include "actual_textures.inc"

namespace {
constexpr int TEXTURE_BYTES = 64;

std::string Wad(const std::vector<std::string>& names) {
    wadinfo_t header = {
        {'W', 'A', 'D', '3'}, static_cast<int>(names.size()), static_cast<int>(sizeof(wadinfo_t)) + TEXTURE_BYTES};
    std::string bytes(reinterpret_cast<const char*>(&header), sizeof(header));
    bytes += std::string(TEXTURE_BYTES, 't');
    for (const std::string& name : names) {
        lumpinfo_t lump = {};
        lump.filepos = sizeof(wadinfo_t);
        lump.disksize = TEXTURE_BYTES;
        std::memcpy(lump.name, name.data(), std::min(name.size(), sizeof(lump.name)));
        bytes.append(reinterpret_cast<const char*>(&lump), sizeof(lump));
    }
    return bytes;
}

bool Open(const std::string& path) {
    std::vector<char> copy(path.begin(), path.end());
    copy.push_back('\0');
    return TEX_InitFromWad(copy.data()) != 0;
}

int Load(const std::string& name, int destinationBytes) {
    std::vector<char> copy(name.begin(), name.end());
    copy.resize(WAD_LUMP_NAME_BYTES + 1);
    std::vector<byte> destination(destinationBytes);
    return TEX_LoadLump(copy.data(), destination.data(), destinationBytes);
}

void CheckError(const std::string& text, const std::string& damagedWad) {
    if (TEX_GetError() != text || TEX_GetDamagedWad() != damagedWad) {
        std::fprintf(stderr, "error \"%s\", damaged \"%s\"\n", TEX_GetError(), TEX_GetDamagedWad());
        Check(false, "the error names the problem and the file");
    }
}

void Close() {
    TEX_CleanupWadInfo();
    Check(openFiles == 0, "every WAD is closed");
}

void TestGoodWads() {
    files = {{"first.wad", Wad({"brick"})}, {"second.wad", Wad({"stone", "wood"})}, {"empty.wad", Wad({})}};
    Check(Open("\\half-life\\valve\\first.wad;empty.wad;c:/x/second.wad;"), "good WADs open");
    Check(Load("BRICK", TEXTURE_BYTES) == TEXTURE_BYTES && Load("wood", TEXTURE_BYTES) == TEXTURE_BYTES,
        "textures of every WAD load");
    Check(Load("glass", TEXTURE_BYTES) == 0, "a texture that no WAD has is missing");
    Close();
    Check(Open("tempdecal.wad;pldecal.wad"), "decal WADs are not opened");
    Close();
}

void TestNamesWithDots() {
    files = {{"walls.v2.wad", Wad({"brick"})}, {"settings.cfg", "not a WAD"}};
    Check(Open("maps/walls.v2.wad"), "a WAD with a dot in its name opens");
    Close();
    Check(!Open("settings.cfg.wad"), "a file that is not a WAD must not open");
    Close();
    CheckError("Couldn't open settings.cfg.wad, which the map needs", "");
    // The longest names must not lose the extension.
    for (int length = 250; length < 270; ++length) {
        const std::string name(length, 'a');
        files = {{name.substr(0, 255), "not a WAD"}, {name.substr(0, 259), "not a WAD"}};
        Check(!Open(name + ".wad"), "a file without the extension must not open");
        Close();
        Check(TEX_GetDamagedWad()[0] == '\0', "a file that is not a WAD was reported as damaged");
    }
}

void TestMissingWad() {
    files = {{"first.wad", Wad({"brick"})}};
    Check(!Open("first.wad;absent.wad"), "a missing WAD is reported to the map loader");
    Close();
    CheckError("Couldn't open absent.wad, which the map needs", "");
}

void TestDamagedWad() {
    const std::string good = Wad({"brick", "stone"});
    std::string negative = good;
    constexpr int NO_LUMPS = -1;
    std::memcpy(&negative[offsetof(wadinfo_t, numlumps)], &NO_LUMPS, sizeof(NO_LUMPS));
    for (const std::string& bytes :
        {std::string(), good.substr(0, sizeof(wadinfo_t) - 1), good.substr(0, good.size() / 2),
            good.substr(0, good.size() - 1), std::string(good.size(), '<'), negative}) {
        files = {{"first.wad", good}, {"bad.wad", bytes}};
        Check(!Open("first.wad;bad.wad"), "a damaged WAD is reported to the map loader");
        Close();
        CheckError("bad.wad is damaged", "bad.wad");
    }
    files = {{"bad.wad", good}};
    Check(Open("bad.wad") && Load("stone", TEXTURE_BYTES) == TEXTURE_BYTES, "the repaired WAD opens afterwards");
    Close();
}

void TestTooManyWads() {
    std::string path;
    files.clear();
    for (int index = 0; index <= TEX_MAX_WADS; ++index) {
        const std::string name = std::to_string(index) + ".wad";
        files[name] = Wad({"brick"});
        path += name + ";";
    }
    Check(!Open(path), "too many WADs are reported to the map loader");
    Close();
    CheckError("The map uses more than 128 WAD files", "");
}

void TestOversizedTexture() {
    files = {{"first.wad", Wad({"brick"})}, {"second.wad", Wad({"stone"})}};
    Check(Open("first.wad;second.wad"), "the WADs open");
    Check(Load("stone", TEXTURE_BYTES - 1) < 0, "a texture that does not fit is reported to the map loader");
    CheckError("The texture stone in second.wad is damaged", "second.wad");
    Check(Load("brick", TEXTURE_BYTES) == TEXTURE_BYTES, "another texture loads");
    TEX_RejectLump("brick");
    Close();
    CheckError("The texture brick in first.wad is damaged", "first.wad");
}
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {{"good", TestGoodWads}, {"names-with-dots", TestNamesWithDots},
        {"missing", TestMissingWad},
        {"damaged", TestDamagedWad}, {"too-many", TestTooManyWads}, {"oversized-texture", TestOversizedTexture}};
    const auto test = cases.find(argc > 1 ? argv[1] : "");
    Check(test != cases.end(), "unknown case");
    try {
        test->second();
    } catch (const std::runtime_error& error) {
        std::fprintf(stderr, "FAIL: the game closed: %s\n", error.what());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
