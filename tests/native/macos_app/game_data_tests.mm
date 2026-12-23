#include "game_data_import.h"
#include "game_data_receipt.h"
#include "test_support.h"

#import <Foundation/Foundation.h>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace cse::macos_app;
namespace fs = std::filesystem;

namespace {

bool Continue(const ImportProgress&) {
    return true;
}

struct Fixture {
    fs::path source;
    fs::path userData;
    fs::path gameData;
    std::string error;

    explicit Fixture(const fs::path& root)
        : source(root / "Half-Life"), userData(root / "Player"), gameData(userData / GameDataFolder) {
        WriteGameFolder(source);
    }

    ImportResult Import(const std::function<bool(const ImportProgress&)>& keepGoing = Continue) {
        return ImportGameData({source, userData, "steam", "123", "0.1"}, keepGoing, error);
    }

    int Leftovers() const {
        int count = 0;
        for (const auto& entry : fs::directory_iterator(userData)) {
            const std::string name = entry.path().filename().string();
            count += name.rfind("GameData.importing-", 0) == 0 || name.rfind("GameData.previous-", 0) == 0;
        }
        return count;
    }
};

timespec ModifiedTime(const fs::path& path) {
    struct stat information{};
    Require(stat(path.c_str(), &information) == 0, "stat fixture file");
    return information.st_mtimespec;
}

void TestContents(const fs::path& root) {
    Fixture fixture(root / "contents");
    const char* copied[] = {"cstrike/config.cfg", "cstrike_hd/models/v_ak47.mdl", "valve_russian/titles.txt",
        "platform/config/x.vdf", "cstrike/maps/graphs/a.nod", "cstrike/sound/logs/door.wav", "valve/pak0.pak"};
    const char* skipped[] = {"cstrike/dlls/cs.DLL", "cstrike/cl_dlls/client.dylib", "valve/dlls/hl.so",
        "valve/setup.EXE", "valve/SAVE/quick.txt", "valve/save.SAV", "cstrike/Logs/L1.txt", "cstrike/x.log",
        "cstrike/own.DEM", "cstrike/Custom.HPK", "cstrike/tempdecal.wad", "cstrike/addons/amxmodx/a.ini",
        "cstrike_downloads/maps/x.bsp", "czero/x.txt", "hw.dylib", "readme.txt"};
    for (const char* name : copied) {
        WriteFile(fixture.source / name, name);
    }
    for (const char* name : skipped) {
        WriteFile(fixture.source / name, name);
    }
    WriteFile(root / "secret/key.txt", "secret");
    fs::create_symlink(root / "secret/key.txt", fixture.source / "cstrike/link.txt");
    fs::create_directory_symlink(root / "secret", fixture.source / "cstrike/linked");
    fs::create_directory_symlink(root / "secret", fixture.source / "cstrike_german");
    const timespec times[] = {{1000000000, 123456789}, {1100000000, 987654321}};
    Require(utimensat(AT_FDCWD, (fixture.source / "cstrike/maps/de_dust2.bsp").c_str(), times, 0) == 0, "set times");
    chmod((fixture.source / "valve/pak0.pak").c_str(), 0444);

    std::uint64_t last = 0;
    std::uint64_t total = 0;
    Require(fixture.Import([&](const ImportProgress& progress) {
        Require(progress.doneBytes >= last && progress.doneBytes <= progress.totalBytes, "progress only grows");
        last = progress.doneBytes;
        total = progress.totalBytes;
        return true;
    }) == ImportResult::Done, "import succeeds");
    Require(last == total && total == ImportSize(fixture.source) * 2, "progress reaches the end");
    for (const char* name : copied) {
        Require(ReadFile(fixture.gameData / name) == name, name);
    }
    for (const char* name : skipped) {
        Require(!fs::exists(fixture.gameData / name), name);
        Require(fs::exists(fixture.source / name), "the source is untouched");
    }
    for (const char* name : {"cstrike/link.txt", "cstrike/linked", "cstrike_german"}) {
        Require(!fs::exists(fs::symlink_status(fixture.gameData / name)), "links are not copied");
    }
    const timespec modified = ModifiedTime(fixture.gameData / "cstrike/maps/de_dust2.bsp");
    Require(modified.tv_sec == times[1].tv_sec && modified.tv_nsec == times[1].tv_nsec, "modification time is exact");
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid && fixture.Leftovers() == 0, "import is valid");
    NSNumber* excluded = nil;
    NSURL* url = [NSURL fileURLWithPath:@(fixture.gameData.c_str())];
    Require([url getResourceValue:&excluded forKey:NSURLIsExcludedFromBackupKey error:nil] && excluded.boolValue,
        "game data is excluded from backups");
}

void TestValidation(const fs::path& root) {
    Fixture fixture(root / "validation");
    Require(CheckGameData(fixture.gameData) == GameDataState::Missing, "nothing imported");
    Require(fixture.Import() == ImportResult::Done, "import");
    WriteFile(fixture.source / "cstrike/cstrike.wad", "updated by Steam");
    fs::remove_all(fixture.source / "valve");
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid, "later Steam changes do not matter");
    Require(fixture.Import() == ImportResult::SourceInvalid && !fixture.error.empty(), "incomplete source is refused");
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid, "a refused import keeps earlier data");

    const auto map = fixture.gameData / "cstrike/maps/de_dust2.bsp";
    const std::string bytes = ReadFile(map);
    const timespec original = ModifiedTime(map);
    const timespec restore[] = {original, original};
    WriteFile(map, bytes + "x");
    utimensat(AT_FDCWD, map.c_str(), restore, 0);
    Require(CheckGameData(fixture.gameData) == GameDataState::Damaged, "resized file");
    WriteFile(map, bytes);
    Require(CheckGameData(fixture.gameData) == GameDataState::Damaged, "modified file");
    utimensat(AT_FDCWD, map.c_str(), restore, 0);
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid, "restored file");
    fs::remove(map);
    Require(CheckGameData(fixture.gameData) == GameDataState::Damaged, "missing file");
    fs::create_symlink(fixture.gameData / "valve/gfx.wad", map);
    Require(CheckGameData(fixture.gameData) == GameDataState::Damaged, "file replaced by a link");

    WriteGameFolder(fixture.source);
    Require(fixture.Import() == ImportResult::Done && CheckGameData(fixture.gameData) == GameDataState::Valid,
        "importing again repairs the data");
    const auto receipt = fixture.gameData / ReceiptName;
    for (const char* text : {"", "{", "[]", "{\"schema\":2,\"files\":[{}]}", "{\"schema\":1,\"files\":[]}",
             "{\"schema\":1,\"files\":[1]}", "{\"schema\":\"1\",\"files\":[{}]}",
             "{\"schema\":1,\"files\":[{\"path\":\"../x\",\"size\":1,\"modified\":1}]}",
             "{\"schema\":1,\"files\":[{\"path\":\"/etc/hosts\",\"size\":1,\"modified\":1}]}"}) {
        WriteFile(receipt, text);
        Require(CheckGameData(fixture.gameData) == GameDataState::Missing, "unusable receipt");
    }
}

void TestInterruptions(const fs::path& root) {
    Fixture fixture(root / "interruptions");
    Require(fixture.Import([](const ImportProgress&) { return false; }) == ImportResult::Cancelled, "cancel at once");
    Require(!fs::exists(fixture.gameData) && fixture.Leftovers() == 0, "cancel leaves nothing behind");
    Require(fixture.Import() == ImportResult::Done, "import after a cancel");
    WriteFile(fixture.source / "cstrike/new.txt", "new");
    Require(fixture.Import([](const ImportProgress& progress) {
        return progress.doneBytes * 2 < progress.totalBytes;
    }) == ImportResult::Cancelled, "cancel after copying");
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid && fixture.Leftovers() == 0
        && !fs::exists(fixture.gameData / "cstrike/new.txt"), "cancel keeps earlier data");

    WriteFile(fixture.userData / "GameData.importing-OLD/cstrike/x.txt", "partial");
    WriteFile(fixture.userData / "cstrike/config.cfg", "player");
    Require(fixture.Import() == ImportResult::Done && fixture.Leftovers() == 0, "leftovers are removed");
    Require(ReadFile(fixture.gameData / "cstrike/new.txt") == "new", "a new import replaces the data");
    Require(ReadFile(fixture.userData / "cstrike/config.cfg") == "player", "player files are untouched");

    const int lock = open((fixture.userData / "GameData.lock").c_str(), O_RDWR);
    Require(lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) == 0, "hold the lock");
    Require(fixture.Import() == ImportResult::Busy, "one import at a time");
    close(lock);

    const auto unreadable = fixture.source / "cstrike/new.txt";
    chmod(unreadable.c_str(), 0);
    Require(fixture.Import() == ImportResult::Failed && fixture.error.find("cstrike/new.txt") != std::string::npos,
        "an unreadable file is named");
    chmod(unreadable.c_str(), 0644);
    chmod((fixture.source / "cstrike/maps").c_str(), 0);
    Require(fixture.Import() != ImportResult::Done, "an unreadable directory fails");
    chmod((fixture.source / "cstrike/maps").c_str(), 0755);
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid && fixture.Leftovers() == 0,
        "failures keep earlier data");

    Require(chflags(fixture.gameData.c_str(), UF_IMMUTABLE) == 0, "block the final rename");
    Require(fixture.Import() == ImportResult::Failed && !fixture.error.empty(), "a failed rename is reported");
    chflags(fixture.gameData.c_str(), 0);
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid && fixture.Leftovers() == 0,
        "a failed rename keeps earlier data");

    fixture.source = fixture.gameData;
    Require(fixture.Import() == ImportResult::SourceInvalid, "imported data is not a source");
    Require(CheckGameData(fixture.gameData) == GameDataState::Valid, "imported data survives being chosen");
}

void TestNoSpace(const fs::path& root, const fs::path& volume) {
    Fixture fixture(root / "space");
    fixture.userData = volume / "Player";
    fixture.gameData = fixture.userData / GameDataFolder;
    Require(fixture.Import() == ImportResult::NoSpace && fixture.error.find("free disk space") != std::string::npos,
        "a small volume is refused before copying");
    Require(!fs::exists(fixture.gameData) && fixture.Leftovers() == 0, "nothing is left on the volume");
}

} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc == 4 && std::string(argv[1]) == "import") {
            std::string error;
            const auto started = NSDate.date;
            const ImportResult result = ImportGameData({argv[2], argv[3], "steam", "", "0.1"}, Continue, error);
            const double imported = -started.timeIntervalSinceNow;
            const auto checking = NSDate.date;
            const bool valid = CheckGameData(fs::path(argv[3]) / GameDataFolder) == GameDataState::Valid;
            std::printf("result %d valid %d import %.2fs check %.3fs %s\n", static_cast<int>(result), valid, imported,
                -checking.timeIntervalSinceNow, error.c_str());
            return result == ImportResult::Done && valid ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        const auto root = PrepareRoot(argv[1]);
        if (argc == 3) {
            TestNoSpace(root, argv[2]);
        } else {
            TestContents(root);
            TestValidation(root);
            TestInterruptions(root);
        }
        std::puts("PASS: game data");
    }
}
