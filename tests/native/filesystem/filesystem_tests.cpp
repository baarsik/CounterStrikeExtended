#include "basefilesystem.h"
#include "../public/native_module.h"
#include "../../../src/common/game_data_directory.h"
#include "../../../src/engine/map_catalog.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#if defined(__APPLE__)
extern IFileSystem* g_pFileSystem;
void FS_Rename(const char* originalName, const char* newName);
void FS_Unlink(const char* fileName);
#endif

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

void WriteFile(const std::filesystem::path& path, const std::string& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    Require(output.good(), "write owned fixture file");
}

void Write32(std::ofstream& output, std::uint32_t value) {
    constexpr int bitsPerByte = 8;
    constexpr std::size_t diskIntegerBytes = 4;
    unsigned char bytes[diskIntegerBytes] = {};
    for (std::size_t index = 0; index < diskIntegerBytes; ++index) {
        bytes[index] = static_cast<unsigned char>(value >> (index * bitsPerByte));
    }
    output.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
}

void WritePack(const std::filesystem::path& path,
    const std::vector<std::pair<std::string, std::string>>& entries) {
    constexpr std::uint32_t headerBytes = 12;
    constexpr std::uint32_t directoryRecordBytes = 64;
    constexpr std::size_t diskNameBytes = 56;
    std::uint32_t directoryOffset = headerBytes;
    for (const auto& entry : entries) {
        directoryOffset += static_cast<std::uint32_t>(entry.second.size());
    }
    std::ofstream output(path, std::ios::binary);
    output.write("PACK", 4);
    Write32(output, directoryOffset);
    Write32(output, static_cast<std::uint32_t>(entries.size()) * directoryRecordBytes);
    for (const auto& entry : entries) {
        output.write(entry.second.data(), static_cast<std::streamsize>(entry.second.size()));
    }
    std::uint32_t position = headerBytes;
    for (const auto& entry : entries) {
        char name[diskNameBytes] = {};
        Require(entry.first.size() < sizeof(name), "fixture pack name fits unchanged disk record");
        std::memcpy(name, entry.first.data(), entry.first.size());
        output.write(name, sizeof(name));
        Write32(output, position);
        Write32(output, static_cast<std::uint32_t>(entry.second.size()));
        position += static_cast<std::uint32_t>(entry.second.size());
    }
    Require(output.good(), "write literal little-endian PACK fixture");
}

void IgnoreWarning(const char*, ...) {}

class Module {
public:
    explicit Module(const char* path)
        : module_(cse_platform::LoadModule(path, cse_platform::ModuleFallback::None)), path_(path) {
        Require(module_ != nullptr, "load actual filesystem module");
        const auto factory = reinterpret_cast<CreateInterfaceFn>(
            cse_platform::GetSymbol(module_, cse_platform::InterfaceFactorySymbol));
        Require(factory != nullptr, "actual module exports CreateInterface");
        int code = IFACE_FAILED;
        filesystem = static_cast<IFileSystem*>(factory("VFileSystem009", &code));
        Require(filesystem && code == IFACE_OK, "get actual filesystem interface");
        Require(factory("VFileSystemThatDoesNotExist", &code) == nullptr && code == IFACE_FAILED,
            "factory rejects unknown interface version");
        filesystem->SetWarningFunc(IgnoreWarning);
        filesystem->Mount();
    }

    ~Module() {
        filesystem->RemoveAllSearchPaths();
        filesystem->Unmount();
        cse_platform::UnloadModule(module_);
        Require(cse_platform::FindLoadedModule(path_) == nullptr, "actual filesystem module unloads after final release");
    }

    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;
    IFileSystem* filesystem = nullptr;

private:
    void* module_;
    const char* path_;
};

std::string Read(IFileSystem* filesystem, const char* name, const char* pathID = nullptr) {
    FileHandle_t file = filesystem->Open(name, "rb", pathID);
    Require(file != nullptr, "open virtual file");
    if (sizeof(void*) == 8) {
        Require(reinterpret_cast<std::uintptr_t>(file) > UINT32_MAX, "file handle retains native high address");
    }
    const unsigned int length = filesystem->Size(file);
    std::string bytes(length, '\0');
    Require(filesystem->Read(bytes.data(), static_cast<int>(bytes.size()), file) == static_cast<int>(bytes.size()),
        "read complete virtual file");
    filesystem->Close(file);
    return bytes;
}

void TestSearch(IFileSystem* filesystem, const std::filesystem::path& root) {
    const auto game = root / "game";
    const auto fallback = root / "fallback";
    WriteFile(game / "same.txt", "game");
    WriteFile(fallback / "same.txt", "fallback");
    WriteFile(fallback / "fallback.txt", "fallback-only");
    filesystem->AddSearchPath(game.string().c_str(), "GAME");
    filesystem->AddSearchPath(fallback.string().c_str(), "FALLBACK");
    filesystem->AddSearchPath(game.string().c_str(), "GAME");
    Require(Read(filesystem, "same.txt") == "game", "first path wins; duplicate insertion is harmless");
    Require(Read(filesystem, "same.txt", "FALLBACK") == "fallback", "explicit ID selects fallback");
    Require(Read(filesystem, "fallback.txt") == "fallback-only", "missing game file falls through to fallback");
    Require(filesystem->Open("fallback.txt", "rb", "GAME") == nullptr, "GAME ID excludes fallback paths");
    Require(filesystem->RemoveSearchPath(game.string().c_str()), "remove game search path");
    Require(Read(filesystem, "same.txt") == "fallback", "removing first path exposes fallback");
    filesystem->RemoveAllSearchPaths();
    Require(!filesystem->FileExists("same.txt"), "remove all paths clears lookup");
}

void TestFiles(IFileSystem* filesystem, const std::filesystem::path& root) {
    std::filesystem::create_directories(root);
    filesystem->AddSearchPath(root.string().c_str(), "GAME");
    filesystem->CreateDirHierarchy("created/sub", "GAME");
    FileHandle_t file = filesystem->Open("created/sub/output.txt", "wb", "GAME");
    Require(file != nullptr, "write through game search path");
    Require(filesystem->Write("first", 5, file) == 5, "write returns byte count");
    filesystem->Flush(file);
    filesystem->Close(file);
    file = filesystem->Open("created/sub/output.txt", "ab", "GAME");
    Require(file && filesystem->Write("-last", 5, file) == 5, "append through VFS");
    filesystem->Close(file);
    Require(Read(filesystem, "created/sub/output.txt") == "first-last", "append retains original bytes");
    file = filesystem->Open("created/sub/output.txt", "rb", "GAME");
    filesystem->Seek(file, 2, FILESYSTEM_SEEK_HEAD);
    Require(filesystem->Tell(file) == 2, "seek from head");
    filesystem->Seek(file, 1, FILESYSTEM_SEEK_CURRENT);
    Require(filesystem->Tell(file) == 3, "seek from current position");
    filesystem->Seek(file, -4, FILESYSTEM_SEEK_TAIL);
    char bytes[4] = {};
    Require(filesystem->Read(bytes, sizeof(bytes), file) == static_cast<int>(sizeof(bytes))
        && std::string(bytes, sizeof(bytes)) == "last", "seek from end returns expected bytes");
    filesystem->Close(file);
    filesystem->RemoveFile("created/sub/output.txt", "GAME");
    Require(!filesystem->FileExists("created/sub/output.txt"), "remove file through VFS");
}

void TestPack(IFileSystem* filesystem, const std::filesystem::path& root) {
    static_assert(sizeof(CBaseFileSystem::packfile_t) == 64);
    static_assert(sizeof(CBaseFileSystem::packheader_t) == 12);
    static_assert(sizeof(CBaseFileSystem::packfile64_t) == 128);
    static_assert(sizeof(CBaseFileSystem::packheader64_t) == 20);
    std::filesystem::create_directories(root);
    WritePack(root / "pak0.pak", {{"same.txt", "pak-zero"}, {"only-zero.txt", "zero"}});
    WritePack(root / "pak1.pak", {{"same.txt", "pak-one"}, {"only-one.txt", "one"}});
    WriteFile(root / "same.txt", "loose");
    filesystem->AddSearchPath(root.string().c_str(), "GAME");
    Require(Read(filesystem, "same.txt") == "loose", "source policy: loose files precede automatic packs");
    Require(Read(filesystem, "only-zero.txt") == "zero", "read literal 32-bit PACK directory");
    Require(Read(filesystem, "only-one.txt") == "one", "later-numbered automatic pack loads");
    std::filesystem::remove(root / "same.txt");
    Require(Read(filesystem, "same.txt") == "pak-one", "higher-numbered pack precedes earlier pack");
    Require(filesystem->Open("only-one.txt", "rb", "GAME") == nullptr,
        "automatic packs retain their existing empty path ID");
    FileHandle_t firstView = filesystem->Open("same.txt", "rb", nullptr);
    FileHandle_t secondView = filesystem->Open("only-one.txt", "rb", nullptr);
    Require(firstView && secondView, "two pack views share the mounted archive stream");
    filesystem->Close(firstView);
    filesystem->Seek(secondView, 0, FILESYSTEM_SEEK_HEAD);
    char remaining[3] = {};
    Require(filesystem->Read(remaining, sizeof(remaining), secondView) == static_cast<int>(sizeof(remaining))
        && std::string(remaining, sizeof(remaining)) == "one", "closing one view retains the peer's pack stream");
    filesystem->Close(secondView);
    filesystem->RemoveAllSearchPaths();
    Require(!filesystem->FileExists("only-one.txt"), "removing mounted archives clears their virtual entries");
    filesystem->AddSearchPath(root.string().c_str(), "GAME");
    Require(Read(filesystem, "only-zero.txt") == "zero", "archive can reopen after all prior views and mounts detach");
}

struct PackRecord {
    std::string name;
    std::int32_t position;
    std::int32_t length;
};

constexpr std::int32_t PackHeaderBytes = 12;
constexpr std::int32_t PackRecordBytes = 64;
constexpr std::size_t PackNameBytes = 56;
constexpr std::int32_t WholeDirectory = -1;

// The directory follows the header and the contents follow the directory.
void WriteRawPack(const std::filesystem::path& path, const std::vector<PackRecord>& records,
    const std::string& contents, std::int32_t directoryBytes = WholeDirectory,
    std::int32_t directoryOffset = PackHeaderBytes) {
    if (directoryBytes == WholeDirectory) {
        directoryBytes = static_cast<std::int32_t>(records.size()) * PackRecordBytes;
    }
    std::ofstream output(path, std::ios::binary);
    output.write("PACK", 4);
    Write32(output, static_cast<std::uint32_t>(directoryOffset));
    Write32(output, static_cast<std::uint32_t>(directoryBytes));
    for (const PackRecord& record : records) {
        char name[PackNameBytes] = {};
        std::memcpy(name, record.name.data(), (std::min)(record.name.size(), sizeof(name)));
        output.write(name, sizeof(name));
        Write32(output, static_cast<std::uint32_t>(record.position));
        Write32(output, static_cast<std::uint32_t>(record.length));
    }
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    Require(output.good(), "write authored PACK fixture");
}

void Write64(std::ofstream& output, std::int64_t value) {
    constexpr int halfBits = 32;
    Write32(output, static_cast<std::uint32_t>(value));
    Write32(output, static_cast<std::uint32_t>(static_cast<std::uint64_t>(value) >> halfBits));
}

void WriteRawPack64(const std::filesystem::path& path, std::int64_t directoryOffset, std::int64_t directoryBytes,
    std::int64_t position, std::int64_t length, const std::string& contents) {
    constexpr std::size_t nameBytes = 112;
    std::ofstream output(path, std::ios::binary);
    output.write("PK64", 4);
    Write64(output, directoryOffset);
    Write64(output, directoryBytes);
    const std::string name = std::string("wide.txt") + std::string(nameBytes - std::strlen("wide.txt"), '\0');
    output.write(name.data(), static_cast<std::streamsize>(name.size()));
    Write64(output, position);
    Write64(output, length);
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    Require(output.good(), "write authored PK64 fixture");
}

void TestMalformedPack(IFileSystem* filesystem, const std::filesystem::path& root) {
    std::filesystem::create_directories(root);
    const auto pack = root / "authored.pak";
    const std::string packName = pack.string();
    const std::string contents = "contents";
    constexpr std::int32_t firstContent = PackHeaderBytes + PackRecordBytes;
    const auto contentBytes = static_cast<std::int32_t>(contents.size());
    const PackRecord valid = {"valid.txt", firstContent, contentBytes};
    const auto mount = [&] {
        filesystem->RemoveAllSearchPaths();
        // AddPackFile requires a footer, so mount through the numbered automatic pack instead.
        std::filesystem::rename(pack, root / "pak0.pak");
        filesystem->AddSearchPath(root.string().c_str(), "GAME");
    };

    WriteRawPack(pack, {valid}, contents);
    mount();
    Require(Read(filesystem, "valid.txt") == contents, "a well-formed directory still loads");

    // A directory length that is not a multiple of the record size holds one record, not a longer read.
    WriteRawPack(pack, {valid}, contents + std::string(PackRecordBytes, 'x'), PackRecordBytes * 2 - 1);
    mount();
    Require(Read(filesystem, "valid.txt") == contents, "trailing directory bytes are ignored");

    for (const std::int32_t directoryBytes : {-PackRecordBytes, INT32_MIN, 0, PackRecordBytes - 1}) {
        WriteRawPack(pack, {valid}, contents, directoryBytes);
        mount();
        Require(!filesystem->FileExists("valid.txt"), "a pack without a complete record is not mounted");
    }

    for (const std::int32_t directoryOffset : {-1, INT32_MIN, INT32_MAX, firstContent}) {
        WriteRawPack(pack, {valid}, contents, WholeDirectory, directoryOffset);
        mount();
        Require(!filesystem->FileExists("valid.txt"), "a directory outside the file is not mounted");
    }

    // The last record has no terminator and its position has no zero byte.
    constexpr std::int32_t secondContent = firstContent + PackRecordBytes;
    const PackRecord moved = {"valid.txt", secondContent, contentBytes};
    WriteRawPack(pack, {moved, {std::string(PackNameBytes, 'N'), 0x01010101, 0x01010101}}, contents);
    mount();
    Require(Read(filesystem, "valid.txt") == contents, "a bad record does not hide the good one");
    WriteRawPack(pack, {moved, {std::string(PackNameBytes, 'N'), secondContent, contentBytes}}, contents);
    mount();
    Require(Read(filesystem, std::string(PackNameBytes - 1, 'n').c_str()) == contents, "a full name is terminated");

    const std::vector<std::pair<std::int32_t, std::int32_t>> outside = {
        {-1, 1}, {secondContent, -1}, {secondContent, contentBytes + 1}, {INT32_MAX, INT32_MAX}, {0, INT32_MAX}};
    for (const auto& range : outside) {
        WriteRawPack(pack, {moved, {"outside.txt", range.first, range.second}}, contents);
        mount();
        Require(Read(filesystem, "valid.txt") == contents, "the records beside a bad range still load");
        Require(!filesystem->FileExists("outside.txt"), "a record outside the file is not mounted");
    }

    constexpr std::int64_t header64Bytes = 20;
    constexpr std::int64_t record64Bytes = 128;
    constexpr std::int64_t firstContent64 = header64Bytes + record64Bytes;
    WriteRawPack64(pack, header64Bytes, record64Bytes, firstContent64, contentBytes, contents);
    mount();
    Require(Read(filesystem, "wide.txt") == contents, "a well-formed 64-bit directory still loads");
    const std::vector<std::pair<std::int64_t, std::int64_t>> directories = {{header64Bytes, INT64_MIN},
        {header64Bytes, INT64_MAX}, {header64Bytes, (std::int64_t(1) << 32) * record64Bytes + record64Bytes},
        {INT64_MAX, record64Bytes}, {INT64_MIN, record64Bytes}};
    for (const auto& directory : directories) {
        WriteRawPack64(pack, directory.first, directory.second, firstContent64, contentBytes, contents);
        mount();
        Require(!filesystem->FileExists("wide.txt"), "an impossible 64-bit directory is not mounted");
    }
    WriteRawPack64(pack, header64Bytes, record64Bytes, INT64_MAX, INT64_MAX, contents);
    mount();
    Require(!filesystem->FileExists("wide.txt"), "an overflowing 64-bit range is not mounted");

    for (const std::string& prefix : {std::string(), std::string("PA"), std::string("PK64\0\0\0\0\0\0\0\0", 12)}) {
        WriteFile(pack, prefix);
        mount();
        Require(!filesystem->FileExists("valid.txt"), "a truncated header is not mounted");
    }

    filesystem->RemoveAllSearchPaths();
    WriteFile(pack, "short");
    Require(!filesystem->AddPackFile(packName.c_str(), "GAME"), "a file shorter than the footer has no pack");
}

void TestBounds(IFileSystem* filesystem, const std::filesystem::path& root) {
    WriteFile(root / "maps/present.txt", "present");
    filesystem->AddSearchPath(root.string().c_str(), "GAME");
    Require(filesystem->Open("maps", "rb", nullptr) == nullptr, "a directory does not open as a file");
    Require(filesystem->OpenFromCacheForRead("maps", "rb", nullptr) == nullptr, "nor does it open from the cache");

    FileHandle_t file = filesystem->Open("maps/present.txt", "rb", nullptr);
    Require(file != nullptr, "open the file beside it");
    char bytes[16] = {};
    Require(filesystem->Read(bytes, 0, file) == 0 && filesystem->IsOk(file), "an empty read succeeds");
    Require(filesystem->Read(bytes, -1, file) == 0 && bytes[0] == '\0', "a negative read copies nothing");
    Require(filesystem->Tell(file) == 0, "a negative read does not move the file");
    filesystem->Close(file);

    file = filesystem->Open("maps/written.txt", "wb", nullptr);
    Require(file != nullptr, "open a file for writing");
    Require(filesystem->Write("x", -1, file) == 0 && filesystem->Write("x", 0, file) == 0
        && filesystem->Write("x", 1, file) == 1, "only positive writes copy bytes");
    filesystem->Close(file);
    Require(Read(filesystem, "maps/written.txt") == "x", "the file holds the positive write only");

    const std::string longName(FS_FILE_LOOKUP_CAPACITY, 'n');
    Require(!filesystem->FileExists(longName.c_str()), "a name longer than the lookup buffer does not exist");

    std::filesystem::create_directories(root / "cs_downloads");
    WriteFile(root / "cs_downloads/module.DLL", "module");
    const std::string downloads = (root / "cs_downloads").string();
    filesystem->AddSearchPath(downloads.c_str(), "DOWNLOADS");
    char local[FS_FILE_LOOKUP_CAPACITY] = {};
    for (const char* name : {"module.dll", "module.DLL", "module.Dll"}) {
        Require(filesystem->GetLocalPath(name, local, sizeof(local)) == nullptr,
            "a downloaded library is not found with any extension case");
    }
    WriteFile(root / "module.DLL", "module");
    Require(filesystem->GetLocalPath("module.DLL", local, sizeof(local)) != nullptr, "a game library is still found");

#if defined(_WIN32)
    Require(filesystem->Open("maps/present.txt:stream", "rb", nullptr) == nullptr, "a stream name is not opened");
#endif
#if defined(__APPLE__)
    g_pFileSystem = filesystem;
    FS_Unlink("maps/missing.txt");
    FS_Unlink("maps/present.txt");
    g_pFileSystem = nullptr;
    Require(!filesystem->FileExists("maps/present.txt"), "a present file is removed");
#endif
}

void TestFind(IFileSystem* filesystem, const std::filesystem::path& root) {
    const auto first = root / "first";
    const auto second = root / "second";
    WriteFile(first / "folder/a.txt", "a");
    WriteFile(first / "folder/same.txt", "first");
    WriteFile(second / "folder/b.txt", "b");
    WriteFile(second / "folder/same.txt", "second");
    filesystem->AddSearchPath(first.string().c_str(), "GAME");
    filesystem->AddSearchPath(second.string().c_str(), "FALLBACK");
    FileFindHandle_t handle = -1;
    std::vector<std::string> names;
    const char* name = filesystem->FindFirst("folder/*.txt", &handle, nullptr);
    while (name) {
        names.emplace_back(name);
        name = filesystem->FindNext(handle);
    }
    filesystem->FindClose(handle);
    for (const auto& found : names) {
        std::printf("Find result: %s\n", found.c_str());
    }
#if !defined(_WIN32)
    Require(names == std::vector<std::string>({"same.txt", "a.txt", "same.txt", "b.txt"}),
        "preserve POSIX reverse-alphabetic traversal and duplicate results across paths");
#else
    std::vector<std::string> expected;
    for (const auto& directory : {first, second}) {
        WIN32_FIND_DATAA data = {};
        const std::string wildcard = (directory / "folder/*.txt").string();
        HANDLE native = ::FindFirstFileA(wildcard.c_str(), &data);
        Require(native != INVALID_HANDLE_VALUE, "enumerate independent native Windows fixture baseline");
        do {
            expected.emplace_back(data.cFileName);
        } while (::FindNextFileA(native, &data));
        ::FindClose(native);
    }
    Require(names == expected && std::count(names.begin(), names.end(), "same.txt") == 2,
        "preserve native Windows order and duplicate results across search paths");
#endif
    name = filesystem->FindFirst("folder/*.txt", &handle, "GAME");
    Require(name != nullptr, "begin path-ID limited search");
    filesystem->FindClose(handle);

    WriteFile(first / "save/level.v2.Hl1", "state");
    WriteFile(first / "save/level.v2.Hl1.bak", "backup");
    name = filesystem->FindFirst("save/*.HL?", &handle, "GAME");
    Require(name && std::string(name) == "level.v2.Hl1", "save enumeration includes dotted map basenames");
    Require(!filesystem->FindNext(handle), "save enumeration excludes backup extensions");
    filesystem->FindClose(handle);

    // first (GAME), second (FALLBACK), third (GAME), then first again under FALLBACK.
    const auto third = root / "third";
    WriteFile(third / "folder/c.txt", "c");
    filesystem->AddSearchPath(third.string().c_str(), "GAME");
    filesystem->AddSearchPath(first.string().c_str(), "FALLBACK");
    const auto findAll = [filesystem](const char* pathID) {
        std::vector<std::string> found;
        FileFindHandle_t findHandle = -1;
        const char* foundName = filesystem->FindFirst("folder/*.txt", &findHandle, pathID);
        while (foundName) {
            found.emplace_back(foundName);
            foundName = filesystem->FindNext(findHandle);
        }
        if (findHandle != -1) {
            filesystem->FindClose(findHandle);
        }
        std::sort(found.begin(), found.end());
        return found;
    };
    Require(findAll("GAME") == std::vector<std::string>({"a.txt", "c.txt", "same.txt"}),
        "path-ID limited search skips paths with another ID instead of stopping");
    Require(findAll(nullptr) == std::vector<std::string>({"a.txt", "b.txt", "c.txt", "same.txt", "same.txt"}),
        "directory registered under two path IDs is enumerated once");
}

void TestCase(IFileSystem* filesystem, const std::filesystem::path& root) {
    WriteFile(root / "MixedDir/Upper.TXT", "mixed");
    WriteFile(root / "CaseTwin.txt", "UPPER-ONLY");
    WriteFile(root / "casetwin.txt", "lower");
    const bool caseSensitive = std::filesystem::file_size(root / "CaseTwin.txt") == 10;
    std::printf("Underlying fixture case-sensitive: %s\n", caseSensitive ? "yes" : "no");
#if defined(__APPLE__)
    Require(caseSensitive, "macOS case qualification requires actual case-sensitive fixture volume");
#endif
    filesystem->AddSearchPath(root.string().c_str(), "GAME");
    Require(Read(filesystem, "MixedDir/Upper.TXT") == "mixed", "exact spelling works");
    char localPath[4096]{};
    Require(filesystem->GetLocalPath("mixeddir/upper.txt", localPath, sizeof(localPath)) != nullptr,
        "resolve the existing loose file using its VFS spelling");
    std::ifstream localFile(localPath, std::ios::binary);
    std::string localContents;
    localFile >> localContents;
    Require(localContents == "mixed", "native consumers can open the path returned by the VFS");
    Require(Read(filesystem, "mixeddir/upper.txt") == "mixed", "existing POSIX fallback descends directories");
    if (caseSensitive) {
        Require(Read(filesystem, "CaseTwin.txt") == "UPPER-ONLY", "exact upper-case file wins before folding");
        Require(Read(filesystem, "casetwin.txt") == "lower", "exact lower-case file remains distinct");
    }
#if defined(__APPLE__)
    WriteFile(root / "CStrike/Maps/de_mixed.BSP", "mixed-case map");
    WritePack(root / "CStrike/pak0.pak", {{"maps/de_packed.bsp", "packed map"}});
    WriteFile(root / "cstrike_other_mod/maps/de_other.bsp", "other mod map");
    const auto activeGamePath = (root / "cstrike").string();
    const auto otherGamePath = (root / "cstrike_other_mod").string();
    filesystem->AddSearchPath(activeGamePath.c_str(), "GAME");
    filesystem->AddSearchPathNoWrite(otherGamePath.c_str(), "GAME_FALLBACK");
    Require(filesystem->GetLocalPath("maps/de_mixed.BSP", localPath, sizeof(localPath)) != nullptr &&
        cse::maps::IsGameMapPath(localPath, root.c_str(), "cstrike", "english"),
        "catalog accepts the mounted game's correctly resolved mixed-case map");
    Require(filesystem->GetLocalPath("maps/de_other.bsp", localPath, sizeof(localPath)) != nullptr &&
        !cse::maps::IsGameMapPath(localPath, root.c_str(), "cstrike", "english"),
        "catalog rejects a fallback game whose directory shares the active name");
    Require(filesystem->GetLocalPath("maps/de_packed.bsp", localPath, sizeof(localPath)) != nullptr &&
        cse::maps::IsGameMapPath(localPath, root.c_str(), "cstrike", "english"),
        "catalog accepts the synthesized map path from the active game's pack");

    WriteFile(root / "cstrike/maps/de_exact.bsp", "exact-case map");
    const auto twinGamePath = (root / "CStrike").string();
    filesystem->AddSearchPathNoWrite(twinGamePath.c_str(), "GAME_FALLBACK");
    Require(filesystem->GetLocalPath("maps/de_mixed.BSP", localPath, sizeof(localPath)) != nullptr &&
        !cse::maps::IsGameMapPath(localPath, root.c_str(), "cstrike", "english"),
        "catalog rejects a distinct case-sensitive sibling of an exact game directory");

    WriteFile(root / "save/quick.SAV", "previous slot");
    WriteFile(root / "custom.hp2", "temporary archive");
    g_pFileSystem = filesystem;
    FS_Rename("SAVE/quick.sav", "SAVE/quick01.sav");
    FS_Rename("custom.hp2", "custom.hpk");
    g_pFileSystem = nullptr;
    Require(!std::filesystem::exists(root / "save/quick.SAV"), "rotate the selected save");
    Require(Read(filesystem, "save/quick01.sav") == "previous slot", "backup uses the actual save directory");
    Require(Read(filesystem, "custom.hpk") == "temporary archive", "rename a root-level temporary HPAK");
#endif
    Require(filesystem->Open("missing.txt", "rb", nullptr) == nullptr, "missing file fails safely");
}

void TestLong(IFileSystem* filesystem, const std::filesystem::path& root) {
    std::filesystem::path directory = root;
#if defined(_WIN32)
    constexpr int segments = 2;
#else
    constexpr int segments = 8;
#endif
    for (int index = 0; index < segments; ++index) {
        directory /= "segment-012345678901234567890123456789";
    }
    WriteFile(directory / "long.txt", "long");
#if !defined(_WIN32)
    Require(directory.string().size() > 260, "POSIX fixture exceeds legacy Windows path size");
#endif
    filesystem->AddSearchPath(directory.string().c_str(), "GAME");
    Require(Read(filesystem, "long.txt") == "long", "open through long search path");
    char local[4096] = {};
    Require(filesystem->GetLocalPath("long.txt", local, sizeof(local)) != nullptr,
        "resolve local path through actual VFS");
    Require(std::filesystem::equivalent(directory / "long.txt", local), "local-path result retains the actual file");
}

void TestHandles(IFileSystem* filesystem, const std::filesystem::path& root) {
    WriteFile(root / "handle.txt", "owned");
    filesystem->AddSearchPath(root.string().c_str(), "GAME");
    FileHandle_t file = filesystem->Open("handle.txt", "rb", nullptr);
    Require(file != nullptr, "open owned native handle");
    filesystem->Close(file);
    filesystem->Close(nullptr);
}

void TestUnloadFind(IFileSystem* filesystem, const std::filesystem::path& root) {
    WriteFile(root / "find/a.txt", "a");
    WriteFile(root / "find/b.txt", "b");
    WriteFile(root / "find/c.txt", "c");
    filesystem->AddSearchPath(root.string().c_str(), "GAME");
    FileFindHandle_t handle = -1;
    Require(filesystem->FindFirst("find/*.txt", &handle, nullptr) != nullptr,
        "module owns an active enumeration when its consumer detaches");
}


void SetEnvironment(const char* name, const std::string& value) {
#if defined(_WIN32)
    Require(_putenv_s(name, value.c_str()) == 0, "set environment variable");
#else
    Require(setenv(name, value.c_str(), 1) == 0, "set environment variable");
#endif
}

void ClearEnvironment(const char* name) {
#if defined(_WIN32)
    Require(_putenv_s(name, "") == 0, "clear environment variable");
#else
    Require(unsetenv(name) == 0, "clear environment variable");
#endif
}

void SetUserDataDirectory(const std::filesystem::path& directory) {
    SetEnvironment(cse::user_data::EnvironmentVariable, directory.string());
}

void ClearUserDataDirectory() {
    ClearEnvironment(cse::user_data::EnvironmentVariable);
}

std::string ReadNative(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void WriteVirtual(IFileSystem* filesystem, const char* name, const char* pathID, const std::string& bytes) {
    FileHandle_t file = filesystem->Open(name, "wb", pathID);
    Require(file != nullptr, "open virtual file for writing");
    Require(filesystem->Write(bytes.data(), static_cast<int>(bytes.size()), file) == static_cast<int>(bytes.size()),
        "write complete virtual file");
    filesystem->Close(file);
}

// Mirrors FileSystem_SetGameDirectory with a user data directory: each writable
// user directory precedes its read-only runtime counterpart.
void TestUserData(IFileSystem* filesystem, const std::filesystem::path& root) {
    const auto runtime = root / "runtime";
    const auto user = root / "user";
    const auto runtimeGame = runtime / "cstrike";
    const auto userGame = user / "cstrike";
    WriteFile(runtimeGame / "config.cfg", "default");
    WriteFile(runtimeGame / "shipped.cfg", "shipped");
    WriteFile(userGame / "config.cfg", "player");
    WriteFile(userGame / "plugin.dylib", "untrusted");
    SetUserDataDirectory(user);
    Require(std::filesystem::path(cse::user_data::Path("cstrike")) == userGame, "relative paths join user data");
    Require(cse::user_data::Path(runtimeGame.string().c_str()) == runtimeGame.string(), "absolute paths are unchanged");
    Require(cse::user_data::Contains(userGame.string().c_str()) && !cse::user_data::Contains(runtime.string().c_str())
        && !cse::user_data::Contains((root / "user-other").string().c_str()), "user data containment is per directory");
    filesystem->AddSearchPath(userGame.string().c_str(), "GAME");
    filesystem->AddSearchPathNoWrite(runtimeGame.string().c_str(), "GAME");
    filesystem->AddSearchPath(user.string().c_str(), "BASE");
    filesystem->AddSearchPathNoWrite(runtime.string().c_str(), "BASE");

    Require(Read(filesystem, "config.cfg") == "player", "user configuration overrides runtime default");
    Require(Read(filesystem, "shipped.cfg") == "shipped", "runtime files remain readable");

    WriteVirtual(filesystem, "config.cfg", "GAME", "updated");
    Require(ReadNative(userGame / "config.cfg") == "updated", "GAME write lands in user game directory");
    Require(ReadNative(runtimeGame / "config.cfg") == "default", "GAME write leaves runtime default unchanged");
    WriteVirtual(filesystem, "shipped.cfg", "GAME", "edited");
    Require(ReadNative(userGame / "shipped.cfg") == "edited", "editing a runtime file copies it to user data");
    Require(ReadNative(runtimeGame / "shipped.cfg") == "shipped", "edited runtime file stays unchanged");
    WriteVirtual(filesystem, "base.txt", "BASE", "base");
    Require(ReadNative(user / "base.txt") == "base", "BASE write lands in user data root");
    WriteVirtual(filesystem, "unnamed.txt", nullptr, "unnamed");
    Require(ReadNative(userGame / "unnamed.txt") == "unnamed", "unnamed write uses first writable path");
    WriteVirtual(filesystem, "unmounted.txt", "GAMEDOWNLOAD", "unmounted");
    Require(ReadNative(userGame / "unmounted.txt") == "unmounted", "unmounted path ID writes to user data");
    Require(!std::filesystem::exists(runtime / "base.txt") && !std::filesystem::exists(runtimeGame / "unnamed.txt")
        && !std::filesystem::exists(runtimeGame / "unmounted.txt"), "runtime directory receives no writes");

    filesystem->RemoveFile("shipped.cfg", "GAME");
    Require(!std::filesystem::exists(userGame / "shipped.cfg"), "remove deletes the user copy");
    Require(Read(filesystem, "shipped.cfg") == "shipped", "removing the user copy restores the runtime file");

    constexpr std::size_t LocalPathBytes = 1024;
    char localPath[LocalPathBytes] = {};
    Require(filesystem->GetLocalPath("plugin.dylib", localPath, sizeof(localPath)) == nullptr,
        "modules are never resolved from user data");
    Require(filesystem->GetLocalPath("config.cfg", localPath, sizeof(localPath)) != nullptr
        && std::filesystem::equivalent(localPath, userGame / "config.cfg"), "local path resolves the user copy");

    const auto runtimeRoot = runtime.string();
    const auto userMap = (userGame / "maps/de_user.bsp").string();
    const auto downloadedMap = (user / "cstrike_downloads/maps/de_download.bsp").string();
    const auto addonMap = (user / "cstrike_addon/maps/de_addon.bsp").string();
    std::filesystem::create_directories(userGame / "maps");
    std::filesystem::create_directories(user / "cstrike_downloads/maps");
    std::filesystem::create_directories(user / "cstrike_addon/maps");
    Require(cse::maps::IsGameMapPath(userMap.c_str(), runtimeRoot.c_str(), "cstrike", "english"),
        "user game maps are listed");
    Require(cse::maps::IsGameMapPath(downloadedMap.c_str(), runtimeRoot.c_str(), "cstrike", "english"),
        "user downloads are listed");
    Require(!cse::maps::IsGameMapPath(addonMap.c_str(), runtimeRoot.c_str(), "cstrike", "english"),
        "only user game and download directories are listed");

    ClearUserDataDirectory();
    Require(!cse::maps::IsGameMapPath(userMap.c_str(), runtimeRoot.c_str(), "cstrike", "english"),
        "user maps need an active user data directory");
    filesystem->RemoveAllSearchPaths();
    filesystem->AddSearchPathNoWrite(runtimeGame.string().c_str(), "GAME");
    WriteVirtual(filesystem, "legacy.txt", "GAME", "legacy");
    Require(ReadNative(runtimeGame / "legacy.txt") == "legacy",
        "without user data a named read-only path keeps its legacy write target");
}

// Mirrors FileSystem_SetGameDirectory with user data and imported game data:
// player files, then the runtime, then the read-only game data.
void TestGameData(IFileSystem* filesystem, const std::filesystem::path& root) {
    const auto runtime = root / "runtime";
    const auto user = root / "user";
    const auto data = root / "data";
    const std::string base = runtime.string();
    const auto counterpart = [&base](const std::filesystem::path& path) {
        return std::filesystem::path(cse::game_data::Counterpart(path.string().c_str(), base.c_str()));
    };
    WriteFile(user / "cstrike/all.txt", "player");
    WriteFile(runtime / "cstrike/all.txt", "app");
    WriteFile(data / "cstrike/all.txt", "imported");
    WriteFile(runtime / "cstrike/both.txt", "app");
    WriteFile(data / "cstrike/both.txt", "imported");
    WriteFile(data / "cstrike/only.txt", "imported");
    WriteFile(data / "cstrike/plugin.dylib", "untrusted");
    WriteFile(data / "valve/gfx/vgui/mouse.tga", "cursor");
    WriteFile(root / "runtime-other/cstrike/x.txt", "x");

    Require(cse::game_data::Directory() == nullptr, "game data is optional");
    Require(counterpart(runtime / "cstrike").empty(), "no counterpart without game data");
    SetEnvironment(cse::game_data::EnvironmentVariable, "relative/data");
    Require(cse::game_data::Directory() == nullptr, "game data must be an absolute path");
    SetEnvironment(cse::game_data::EnvironmentVariable, data.string());
    SetUserDataDirectory(user);
    Require(counterpart(runtime / "cstrike") == data / "cstrike", "game directory has a counterpart");
    Require(std::filesystem::equivalent(counterpart(runtime), data), "base directory has a counterpart");
    Require(counterpart("cstrike") == data / "cstrike", "runtime-relative path has a counterpart");
    Require(counterpart(runtime / "cstrike_hd").empty(), "missing directory has no counterpart");
    Require(counterpart(runtime / "cstrike/both.txt").empty(), "a file is not a mount");
    Require(counterpart(root / "runtime-other/cstrike").empty(), "sibling of the runtime has no counterpart");
    Require(counterpart(runtime / "../data/cstrike").empty(), "parent references have no counterpart");
    Require(cse::game_data::Contains((data / "cstrike").string().c_str())
        && !cse::game_data::Contains((root / "data-other").string().c_str()), "containment is per directory");

    filesystem->AddSearchPath((user / "cstrike").string().c_str(), "GAME");
    filesystem->AddSearchPathNoWrite((runtime / "cstrike").string().c_str(), "GAME");
    filesystem->AddSearchPathNoWrite(counterpart(runtime / "cstrike").string().c_str(), "GAME");
    filesystem->AddSearchPath(user.string().c_str(), "BASE");
    filesystem->AddSearchPathNoWrite(base.c_str(), "BASE");
    filesystem->AddSearchPathNoWrite(counterpart(runtime).string().c_str(), "BASE");
    Require(Read(filesystem, "all.txt") == "player", "player files come first");
    Require(Read(filesystem, "both.txt") == "app", "app files override imported data");
    Require(Read(filesystem, "only.txt") == "imported", "imported data is readable");
    Require(Read(filesystem, "valve/gfx/vgui/mouse.tga") == "cursor", "base-relative imported file is readable");
    WriteVirtual(filesystem, "only.txt", "GAME", "edited");
    Require(ReadNative(user / "cstrike/only.txt") == "edited", "editing imported data saves a player copy");
    Require(ReadNative(data / "cstrike/only.txt") == "imported", "imported data stays unchanged");

    constexpr std::size_t LocalPathBytes = 1024;
    char localPath[LocalPathBytes] = {};
    Require(filesystem->GetLocalPath("plugin.dylib", localPath, sizeof(localPath)) == nullptr,
        "modules are never resolved from game data");
    Require(filesystem->GetLocalPath("both.txt", localPath, sizeof(localPath)) != nullptr,
        "ordinary files still resolve");

    const auto listed = [&base](const std::filesystem::path& map) {
        std::filesystem::create_directories(map.parent_path());
        return cse::maps::IsGameMapPath(map.string().c_str(), base.c_str(), "cstrike", "russian");
    };
    Require(listed(data / "cstrike/maps/de_dust2.bsp"), "imported maps are listed");
    Require(listed(data / "cstrike_hd/maps/hd.bsp"), "imported HD maps are listed");
    Require(listed(data / "cstrike_russian/maps/ru.bsp"), "imported language maps are listed");
    Require(!listed(data / "cstrike_downloads/maps/x.bsp"), "game data has no download directory");
    Require(!listed(data / "valve/maps/x.bsp"), "maps of another game are not listed");
    Require(listed(runtime / "cstrike/maps/app.bsp") && listed(user / "cstrike/maps/own.bsp"),
        "runtime and player maps stay listed");
    ClearEnvironment(cse::game_data::EnvironmentVariable);
    Require(!listed(data / "cstrike/maps/de_dust2.bsp"), "imported maps need an active game data directory");
    ClearUserDataDirectory();
}
}

int main(int argc, char** argv) {
    Require(argc == 4, "module, owned fixture directory and scenario are required");
    const std::filesystem::path root = argv[2];
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const std::string scenario = argv[3];
    if (scenario == "lifecycle") {
        constexpr int repetitions = 64;
        for (int repetition = 0; repetition < repetitions; ++repetition) {
            Module module(argv[1]);
            TestFiles(module.filesystem, root);
        }
    } else if (scenario == "mount-lifecycle") {
        Module module(argv[1]);
        constexpr int repetitions = 64;
        for (int repetition = 0; repetition < repetitions; ++repetition) {
            TestFiles(module.filesystem, root);
            module.filesystem->RemoveAllSearchPaths();
            module.filesystem->Unmount();
            module.filesystem->Mount();
        }
    } else {
        Module module(argv[1]);
        if (scenario == "module") {
            char version[32] = {};
            module.filesystem->GetInterfaceVersion(version, sizeof(version));
            Require(std::strcmp(version, "Stdio") == 0, "actual module identifies stdio backend");
        } else if (scenario == "search") {
            TestSearch(module.filesystem, root);
        } else if (scenario == "files") {
            TestFiles(module.filesystem, root);
        } else if (scenario == "pack") {
            TestPack(module.filesystem, root);
        } else if (scenario == "pack-malformed") {
            TestMalformedPack(module.filesystem, root);
        } else if (scenario == "bounds") {
            TestBounds(module.filesystem, root);
        } else if (scenario == "find") {
            TestFind(module.filesystem, root);
        } else if (scenario == "case") {
            TestCase(module.filesystem, root);
        } else if (scenario == "long") {
            TestLong(module.filesystem, root);
        } else if (scenario == "handles") {
            TestHandles(module.filesystem, root);
        } else if (scenario == "unload-find") {
            TestUnloadFind(module.filesystem, root);
        } else if (scenario == "user-data") {
            TestUserData(module.filesystem, root);
        } else if (scenario == "game-data") {
            TestGameData(module.filesystem, root);
        } else {
            Require(false, "unknown filesystem scenario");
        }
    }
    std::printf("PASS: filesystem %s\n", scenario.c_str());
    return EXIT_SUCCESS;
}
