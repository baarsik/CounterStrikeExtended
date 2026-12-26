#include "app_environment.h"

#include "../common/user_data_directory.h"
#include "../game_app/game_data_import.h"
#include "../game_app/import_platform.h"
#include "../game_app/translation.h"
#include "file_list.h"
#include "windows_text.h"

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <system_error>
#include <thread>
#include <vector>
#include <windows.h>

#include <objbase.h>
#include <shlobj.h>

namespace cse::game_app {
namespace {

constexpr wchar_t AppFileList[] = L"files.txt";
#if defined(_DEBUG)
constexpr wchar_t UserDataFolder[] = L"CounterStrikeExtended Debug";
#else
constexpr wchar_t UserDataFolder[] = L"CounterStrikeExtended";
#endif
// The longest path Windows supports.
constexpr DWORD PathCapacity = 32768;

// An inherited directory wins and is made absolute, as on macOS.
bool ResolveUserData(std::filesystem::path& directory, std::string& error) {
    const std::wstring variable = Wide(user_data::EnvironmentVariable);
    std::wstring inherited(PathCapacity, L'\0');
    const DWORD length = GetEnvironmentVariableW(variable.c_str(), inherited.data(), PathCapacity);
    if (length > 0 && length < PathCapacity) {
        inherited.resize(length);
        std::error_code problem;
        directory = std::filesystem::absolute(inherited, problem);
        if (problem) {
            error = Translate(TextId::PlayerFolderNotResolved, {platform::Describe(problem)});
        }
        return !problem;
    }
    wchar_t* folder = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &folder);
    if (SUCCEEDED(result)) {
        directory = std::filesystem::path(folder) / UserDataFolder;
    } else {
        error = Translate(TextId::AppDataNotLocated, {SystemMessage(static_cast<unsigned long>(result))});
    }
    CoTaskMemFree(folder);
    return SUCCEEDED(result);
}

std::filesystem::path RegistryPath(HKEY root, const wchar_t* key, const wchar_t* name) {
    std::wstring value(PathCapacity, L'\0');
    DWORD bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    // Steam is a 32-bit program, so its machine-wide key is in the 32-bit view.
    constexpr DWORD Flags = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY;
    if (RegGetValueW(root, key, name, Flags, nullptr, value.data(), &bytes) != ERROR_SUCCESS) {
        return {};
    }
    value.resize(std::wcslen(value.c_str()));
    return std::filesystem::path(value).make_preferred();
}

} // namespace

bool ResolveAppPaths(AppPaths& paths, std::string& error) {
    std::wstring executable(PathCapacity, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), PathCapacity);
    if (length == 0 || length >= PathCapacity) {
        error = Translate(TextId::AppNotLocated);
        return false;
    }
    executable.resize(length);
    paths.entry = executable;
    paths.root = paths.entry.parent_path();
    paths.runtime = paths.root / "runtime";
    paths.steamLibrary = paths.runtime / "steam_api64.dll";
    paths.gameData = paths.root / GameDataFolder;
    return ResolveUserData(paths.userData, error);
}

std::string AppVersion(const std::filesystem::path& root) {
    FileList list;
    return ReadFileList(root / AppFileList, list) ? list.Property("version") : std::string();
}

bool IsAppIntact(const std::filesystem::path& root) {
    FileList list;
    if (!ReadFileList(root / AppFileList, list)) {
        return false;
    }
    std::atomic<std::size_t> next{0};
    std::atomic<bool> intact{true};
    std::vector<std::thread> workers;
    const unsigned int count = std::max(1u, std::thread::hardware_concurrency());
    for (unsigned int worker = 0; worker < count; ++worker) {
        workers.emplace_back([&] {
            constexpr std::size_t BufferBytes = 1024 * 1024;
            std::vector<unsigned char> buffer(BufferBytes);
            for (std::size_t index = next++; index < list.files.size() && intact; index = next++) {
                const ReceiptFile& file = list.files[index];
                const auto path = root / std::filesystem::u8path(file.path);
                platform::FileDetails details;
                if (!platform::ReadFileDetails(path, details) || details.size != file.size
                    || platform::HashFile(path, buffer) != file.sha256) {
                    intact = false;
                }
            }
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }
    return intact;
}

bool IsSteamInstalled() {
    return !SteamDirectory().empty();
}

std::vector<std::string> PreferredLocales() {
    ULONG count = 0;
    ULONG length = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length)) {
        return {};
    }
    std::wstring names(length, L'\0');
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &length)) {
        return {};
    }
    // Each name ends with a null character, and an empty name ends the list.
    std::vector<std::string> locales;
    for (const wchar_t* name = names.c_str(); *name != L'\0'; name += std::wcslen(name) + 1) {
        locales.push_back(Utf8(name));
    }
    return locales;
}

std::filesystem::path SteamDirectory() {
    // The user's key follows a Steam folder that was moved. The machine's key exists before Steam first runs.
    for (const auto& directory : {RegistryPath(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"),
             RegistryPath(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath")}) {
        std::error_code problem;
        if (!directory.empty() && std::filesystem::is_regular_file(directory / "steam.exe", problem)) {
            // Steam stores the path in lowercase.
            const auto spelled = std::filesystem::canonical(directory, problem);
            return problem ? directory : spelled;
        }
    }
    return {};
}

} // namespace cse::game_app
