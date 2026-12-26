#include "app_environment.h"
#include "file_list.h"
#include "game_data_import.h"
#include "game_data_receipt.h"
#include "import_platform.h"
#include "test_support.h"

#include <chrono>
#include <windows.h>

using namespace cse::game_app;
namespace fs = std::filesystem;

namespace {

bool Continue(const ImportProgress&) {
    return true;
}

struct Fixture {
    fs::path source;
    fs::path storage;
    fs::path gameData;
    std::string error;

    explicit Fixture(const fs::path& root)
        : source(root / "Half-Life"), storage(root / "App"), gameData(storage / GameDataFolder) {
        WriteGameFolder(source);
        fs::create_directories(storage);
    }

    ImportResult Import(const std::function<bool(const ImportProgress&)>& keepGoing = Continue) {
        return ImportGameData({source, storage, "steam", "123", "0.1"}, keepGoing, error);
    }

    int Leftovers() const {
        int count = 0;
        for (const auto& entry : fs::directory_iterator(storage)) {
            count += entry.is_directory() && entry.path().filename() != GameDataFolder;
        }
        return count;
    }
};

// Keeps other programs from using a file, like a virus scanner or a running game.
class OpenFile {
public:
    OpenFile(const fs::path& path, DWORD sharing)
        : file_(CreateFileW(path.c_str(), GENERIC_READ, sharing, nullptr, OPEN_ALWAYS, 0, nullptr)) {
        Require(file_ != INVALID_HANDLE_VALUE, "open fixture file");
    }

    ~OpenFile() {
        CloseHandle(file_);
    }

    OpenFile(const OpenFile&) = delete;
    OpenFile& operator=(const OpenFile&) = delete;

private:
    HANDLE file_;
};

void TestContents(const fs::path& root) {
    Fixture fixture(root / "contents");
    const char* copied[] = {"cstrike/config.cfg", "cstrike_hd/models/v_ak47.mdl", "valve_russian/titles.txt",
        "platform/config/x.vdf", "cstrike/sound/logs/door.wav", "valve/pak0.pak"};
    const char* skipped[] = {"cstrike/dlls/mp.DLL", "cstrike/cl_dlls/client.dll", "valve/setup.EXE",
        "valve/SAVE/quick.txt", "cstrike/Logs/L1.txt", "cstrike/own.DEM", "cstrike/addons/amxmodx/a.ini",
        "cstrike_downloads/maps/x.bsp", "czero/x.txt", "hw.dll", "hl.exe"};
    for (const char* name : copied) {
        WriteFile(fixture.source / name, name);
    }
    for (const char* name : skipped) {
        WriteFile(fixture.source / name, name);
    }
    const auto map = fixture.source / "cstrike/maps/de_dust2.bsp";
    fs::last_write_time(map, fs::file_time_type(fs::file_time_type::duration(132000000001234567)));
    SetFileAttributesW((fixture.source / "valve/pak0.pak").c_str(), FILE_ATTRIBUTE_READONLY);
    // Steam may run the original game during the import.
    const OpenFile inUse(fixture.source / "valve/halflife.wad", FILE_SHARE_READ);
    Require(fixture.Import() == ImportResult::Done, "import succeeds");
    for (const char* name : copied) {
        Require(ReadFile(fixture.gameData / name) == name, name);
    }
    for (const char* name : skipped) {
        Require(!fs::exists(fixture.gameData / name) && fs::exists(fixture.source / name), name);
    }
    Require(fs::last_write_time(fixture.gameData / "cstrike/maps/de_dust2.bsp") == fs::last_write_time(map),
        "modification time is exact");
    Require(!(GetFileAttributesW((fixture.gameData / "valve/pak0.pak").c_str()) & FILE_ATTRIBUTE_READONLY),
        "copies are writable");
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid && fixture.Leftovers() == 0, "import is valid");
    FileList receipt;
    Require(ReadFileList(fixture.gameData / ReceiptName, receipt), "receipt");
    Require(receipt.Property("source") == fs::canonical(fixture.source).u8string() && receipt.Property("steamBuildId") == "123",
        "the receipt names the source in UTF-8");
}

void TestDamage(const fs::path& root) {
    Fixture fixture(root / "damage");
    Require(CheckGameData(fixture.gameData) == GameDataState::Missing, "nothing imported");
    Require(fixture.Import() == ImportResult::Done, "import");
    const auto map = fixture.gameData / "cstrike/maps/de_dust2.bsp";
    const auto time = fs::last_write_time(map);
    const std::string bytes = ReadFile(map);
    WriteFile(map, bytes + "x");
    fs::last_write_time(map, time);
    Require(CheckGameData(fixture.gameData) == GameDataState::Damaged, "resized file");
    WriteFile(map, bytes);
    Require(CheckGameData(fixture.gameData) == GameDataState::Damaged, "modified file");
    fs::last_write_time(map, time);
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid, "restored file");
    fs::remove(map);
    Require(CheckGameData(fixture.gameData) == GameDataState::Damaged, "missing file");
    Require(fixture.Import() == ImportResult::Done && CheckGameData(fixture.gameData) == GameDataState::Valid,
        "importing again repairs the data");
    fs::remove_all(fixture.source / "valve");
    Require(fixture.Import() == ImportResult::SourceInvalid && !fixture.error.empty(), "incomplete source is refused");
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid, "a refused import keeps earlier data");
}

void TestInterruptions(const fs::path& root) {
    Fixture fixture(root / "interruptions");
    Require(fixture.Import([](const ImportProgress&) { return false; }) == ImportResult::Cancelled, "cancel at once");
    Require(!fs::exists(fixture.gameData) && fixture.Leftovers() == 0, "cancel leaves nothing behind");
    Require(fixture.Import() == ImportResult::Done, "import after a cancel");
    {
        const platform::FileLock lock(fixture.storage / "GameData.lock");
        Require(lock.Held() && fixture.Import() == ImportResult::Busy, "one import at a time");
    }
    {
        const OpenFile exclusive(fixture.source / "cstrike/cstrike.wad", 0);
        Require(fixture.Import() == ImportResult::Failed && fixture.error.find("cstrike.wad") != std::string::npos,
            "an unreadable file is named");
    }
    {
        // A running game keeps the earlier data in place.
        const OpenFile inUse(fixture.gameData / "cstrike/cstrike.wad", FILE_SHARE_READ);
        Require(fixture.Import() == ImportResult::Failed && !fixture.error.empty(), "a failed rename is reported");
        std::printf("while in use: %s\n", fixture.error.c_str());
    }
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid && fixture.Leftovers() == 0,
        "failures keep earlier data");
    fs::remove(fixture.gameData / ReceiptName);
    Require(fixture.Import() == ImportResult::Failed && fs::exists(fixture.gameData / "cstrike/cstrike.wad"),
        "files of others are never replaced");
    std::printf("files of others: %s\n", fixture.error.c_str());
    fixture.source = fixture.gameData;
    Require(fixture.Import() == ImportResult::SourceInvalid, "imported data is not a source");
}

void TestAppIntegrity(const fs::path& root) {
    const auto app = root / "integrity";
    Require(!IsAppIntact(app) && AppVersion(app).empty(), "an app without its list");
    std::vector<unsigned char> buffer(4096);
    FileList list{{{"version", "202612.2"}}, {}};
    for (const char* name : {"runtime/hl.exe", "runtime/cstrike/a.txt", "runtime/empty.txt"}) {
        const std::string text = std::string(name).find("empty") == std::string::npos ? name : "";
        WriteFile(app / name, text);
        list.files.push_back({name, text.size(), 0, platform::HashFile(app / name, buffer)});
    }
    WriteFile(app / "files.txt", FormatFileList(list));
    Require(IsAppIntact(app) && AppVersion(app) == "202612.2", "an intact app");
    WriteFile(app / "runtime/cstrike/added.txt", "x");
    Require(IsAppIntact(app), "added files do not matter");
    WriteFile(app / "runtime/hl.exe", "runtime/hl.exf");
    Require(!IsAppIntact(app), "a changed file");
    WriteFile(app / "runtime/hl.exe", "runtime/hl.exe");
    fs::remove(app / "runtime/empty.txt");
    Require(!IsAppIntact(app), "a missing file");
}

int TimeImport(const wchar_t* source, const wchar_t* storage) {
    using Clock = std::chrono::steady_clock;
    using Seconds = std::chrono::duration<double>;
    std::string error;
    const auto started = Clock::now();
    const ImportResult result = ImportGameData({source, storage, "steam", "", "0.1"}, Continue, error);
    const auto imported = Clock::now();
    const bool valid = CheckGameData(fs::path(storage) / GameDataFolder) == GameDataState::Valid;
    std::printf("result %d valid %d import %.2fs check %.3fs %s\n", static_cast<int>(result), valid,
        Seconds(imported - started).count(), Seconds(Clock::now() - imported).count(), error.c_str());
    return result == ImportResult::Done && valid ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 4 && std::wstring(argv[1]) == L"import") {
        return TimeImport(argv[2], argv[3]);
    }
    if (argc == 3 && std::wstring(argv[1]) == L"check") {
        const auto started = std::chrono::steady_clock::now();
        const bool intact = IsAppIntact(argv[2]);
        std::printf("intact %d %.3fs\n", intact,
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
        return intact ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    const auto root = PrepareRoot(fs::path(argv[1]).string().c_str());
    TestContents(root);
    TestDamage(root);
    TestInterruptions(root);
    TestAppIntegrity(root);
    std::puts("PASS: game data");
}
