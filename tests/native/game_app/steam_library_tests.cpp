#include "steam_library.h"
#include "test_support.h"

#include <random>

using namespace cse::game_app;
namespace fs = std::filesystem;

namespace {

void WriteManifest(const fs::path& library, const std::string& flags, const std::string& directory) {
    WriteFile(library / "steamapps/appmanifest_10.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"10\"\n\t\"StateFlags\"\t\t\""
        + flags + "\"\n\t\"installdir\"\t\t\"" + directory + "\"\n\t\"buildid\"\t\t\"12934623\"\n"
        "\t\"InstalledDepots\"\n\t{\n\t\t\"11\"\n\t\t{\n\t\t\t\"size\"\t\t\"1\"\n\t\t}\n\t}\n}\n");
}

// Steam writes paths in UTF-8 and escapes backslashes.
std::string SteamText(const fs::path& path) {
    std::string text;
    for (const char character : path.u8string()) {
        text.append(character == '\\' ? 2 : 1, character);
    }
    return text;
}

void WriteLibraries(const fs::path& steam, const std::string& body) {
    WriteFile(steam / "steamapps/libraryfolders.vdf", "\"libraryfolders\"\n{\n" + body + "}\n");
}

CopyState StateOf(const fs::path& steam) {
    return FindSteamCopy(steam).state;
}

void TestStates(const fs::path& root) {
    const auto steam = root / "Steam";
    Require(StateOf(steam) == CopyState::SteamMissing, "no Steam directory");
    fs::create_directories(steam / "steamapps");
    Require(StateOf(steam) == CopyState::NotInstalled, "no manifest");
    WriteManifest(steam, "1026", "Half-Life");
    Require(StateOf(steam) == CopyState::Downloading, "download in progress");
    WriteManifest(steam, "4", "Half-Life");
    Require(StateOf(steam) == CopyState::NotInstalled, "manifest without its files");
    const auto game = steam / "steamapps/common/Half-Life";
    WriteGameFolder(game);
    for (const char* flags : {"4", "68"}) {
        WriteManifest(steam, flags, "Half-Life");
        const SteamCopy copy = FindSteamCopy(steam);
        Require(copy.state == CopyState::Installed && copy.root == game && copy.buildId == "12934623", "installed copy");
    }
    WriteFile(game / "valve/gfx.wad", "");
    Require(!IsGameFolder(game) && StateOf(steam) == CopyState::NotInstalled, "an empty required file is incomplete");
}

void TestLibraries(const fs::path& root) {
    const auto steam = root / "Steam2";
    const auto external = root / "Volumes/Gry na dysku";
    WriteGameFolder(external / "steamapps/common/Half-Life");
    WriteManifest(external, "4", "Half-Life");
    WriteManifest(steam, "1026", "Half-Life");
    WriteLibraries(steam, "\"0\"\n{\n\"path\" \"" + SteamText(steam) + "\"\n}\n// comment\n\"1\"\n{\n\"path\" \""
        + SteamText(external) + "\"\n\"apps\"\n{\n\"10\" \"1\"\n}\n}\n");
    Require(FindSteamCopy(steam).root == external / "steamapps/common/Half-Life",
        "an installed copy in another library wins over a download");
    WriteLibraries(steam, "\"1\" \"" + SteamText(external) + "\"\n");
    Require(StateOf(steam) == CopyState::Installed, "older library list format");
    WriteLibraries(steam, "\"1\"\n{\n\"path\" \"../Volumes\"\n}\n");
    Require(StateOf(steam) == CopyState::Downloading, "relative library is ignored");
}

void TestUntrustedInput(const fs::path& root) {
    const auto steam = root / "Steam3";
    WriteGameFolder(steam / "steamapps/common/Half-Life");
    WriteGameFolder(steam / "steamapps");
    WriteGameFolder(steam / "steamapps/common");
    WriteGameFolder(steam / "steamapps/outside");
    WriteGameFolder(steam / "steamapps/common/a/b");
    for (const char* name : {"..", ".", "", "../outside", "/tmp", "a/b", "a\\\\b", "C:", "Half-Life:a",
             "Half-Life.", "Half-Life "}) {
        WriteManifest(steam, "4", name);
        Require(StateOf(steam) == CopyState::NotInstalled, "install directory cannot leave the library");
    }
    for (const char* flags : {"", "x", "4x", "-4", "99999999999999999999"}) {
        WriteManifest(steam, flags, "Half-Life");
        Require(StateOf(steam) != CopyState::Installed, "malformed state flags");
    }

    const auto manifest = steam / "steamapps/appmanifest_10.acf";
    std::string nested;
    constexpr int Blocks = 100;
    for (int block = 0; block < Blocks; ++block) {
        nested += "\"AppState\" {";
    }
    constexpr std::size_t OversizedBytes = 5 * 1024 * 1024;
    for (const std::string& text : {std::string("\"AppState\" { \"StateFlags\" \"4"), std::string("\"AppState\" {"),
             std::string("}"), std::string("\""), std::string("\"a\\"), nested, std::string(OversizedBytes, ' ')}) {
        WriteFile(manifest, text);
        WriteFile(steam / "steamapps/libraryfolders.vdf", text);
        Require(StateOf(steam) == CopyState::NotInstalled, "malformed text is not an installation");
    }
    std::mt19937 random(1);
    constexpr int Rounds = 500;
    constexpr char Alphabet[] = "\"{}\\/ \n\tAppState4installdir";
    for (int round = 0; round < Rounds; ++round) {
        std::string noise;
        constexpr std::size_t NoiseBytes = 300;
        for (std::size_t index = 0; index < NoiseBytes; ++index) {
            noise += Alphabet[random() % (sizeof(Alphabet) - 1)];
        }
        WriteFile(manifest, noise);
        WriteFile(steam / "steamapps/libraryfolders.vdf", noise);
        FindSteamCopy(steam);
    }
}

} // namespace

int main(int, char** argv) {
    const auto root = PrepareRoot(argv[1]);
    TestStates(root);
    TestLibraries(root);
    TestUntrustedInput(root);
    std::puts("PASS: steam library");
}
