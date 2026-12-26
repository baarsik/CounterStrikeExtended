// Counter-Strike Extended.exe, the program behind the shortcuts. It checks the
// app, Steam, the player's license and the game data on every launch. Then it
// starts the game, or explains in a window what is missing.

#include "app_environment.h"
#include "command_line.h"
#include "setup_window.h"
#include "windows_text.h"

#include "../common/game_data_directory.h"
#include "../common/interface_language_preference.h"
#include "../common/windows_path_text.h"

#include <cstdlib>
#include <system_error>
#include <windows.h>

#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

namespace {

using namespace cse::game_app;

constexpr wchar_t WindowTitle[] = L"Counter-Strike Extended";
constexpr wchar_t CounterStrikeAppText[] = L"10";

int Fail(const std::wstring& message) {
    MessageBoxW(nullptr, message.c_str(), WindowTitle, MB_OK | MB_ICONERROR);
    return EXIT_FAILURE;
}

// The game reads paths through the ANSI functions. Empty when it cannot use this one.
std::wstring GamePath(const std::filesystem::path& path) {
    return cse::windows_path::FromCodePage(cse::windows_path::AnsiPath(path.wstring()), CP_ACP);
}

void OpenAddress(const char* address) {
    ShellExecuteW(nullptr, L"open", Wide(address).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::filesystem::path ChosenFolder(IFileOpenDialog* dialog, HWND owner) {
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(Wide(Translate(TextId::ChooseFolderMessage)).c_str());
    dialog->SetOkButtonLabel(Wide(Translate(TextId::Import)).c_str());
    IShellItem* item = nullptr;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item))) {
        return {};
    }
    std::filesystem::path folder;
    wchar_t* path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        folder = path;
        CoTaskMemFree(path);
    }
    item->Release();
    return folder;
}

std::filesystem::path ChooseFolder(HWND owner) {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return {};
    }
    const std::filesystem::path folder = ChosenFolder(dialog, owner);
    dialog->Release();
    return folder;
}

// Folders in a spelling that the game can use.
struct GameFolders {
    std::wstring root;
    std::wstring userData;
};

// Explains the problem and returns false when the game cannot use one of the folders.
bool FindGameFolders(const AppPaths& paths, GameFolders& folders) {
    std::error_code problem;
    std::filesystem::create_directories(paths.userData, problem);
    if (problem) {
        Fail(Wide(Translate(TextId::SettingsFolderNotCreated,
            {paths.userData.u8string(), SystemMessage(static_cast<unsigned long>(problem.value()))})));
        return false;
    }
    folders.root = GamePath(paths.root);
    folders.userData = GamePath(paths.userData);
    if (folders.root.empty()) {
        Fail(Wide(Translate(TextId::AppFolderUnusable, {paths.root.u8string()})));
        return false;
    }
    if (folders.userData.empty()) {
        Fail(Wide(Translate(TextId::SettingsFolderUnusable, {paths.userData.u8string()})));
        return false;
    }
    return true;
}

int StartGame(const GameFolders& folders, const std::vector<std::string>& arguments, const wchar_t* tail) {
    const std::wstring runtime = folders.root + L"\\runtime";
    SetEnvironmentVariableW(Wide(cse::user_data::EnvironmentVariable).c_str(), folders.userData.c_str());
    if (cse::game_data::Directory() == nullptr) {
        const std::wstring gameData = folders.root + L'\\' + Wide(GameDataFolder);
        SetEnvironmentVariableW(Wide(cse::game_data::EnvironmentVariable).c_str(), gameData.c_str());
    }
    const std::wstring program = runtime + L"\\hl.exe";
    std::wstring command = L'"' + program + L'"';
    if (SelectedGame(arguments).empty()) {
        command += L" -game cstrike";
    }
    if (tail[0] != L'\0') {
        command += L' ';
        command += tail;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // The game expects its own folder as the working directory.
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, runtime.c_str(),
            &startup, &process)) {
        const std::string problem = SystemMessage(GetLastError());
        return Fail(Wide(Translate(TextId::NotStartedTitle) + ("\n\n" + problem)));
    }
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return EXIT_SUCCESS;
}

int Run(const AppPaths& paths) {
    const CommandLine line = ReadCommandLine(GetCommandLineW());
    // Steam identifies the game by these when it did not start the app itself.
    SetEnvironmentVariableW(L"SteamAppId", CounterStrikeAppText);
    SetEnvironmentVariableW(L"SteamGameId", CounterStrikeAppText);
    if (line.option == SteamStatusOption) {
        LimitSteamCheck();
        return static_cast<int>(QuerySteam(paths.steamLibrary, RequiredApps(SelectedGame(line.arguments))));
    }

    // First, so that nothing is copied to a folder that the game cannot use.
    GameFolders folders;
    if (!FindGameFolders(paths, folders)) {
        return EXIT_FAILURE;
    }
    const auto launch = std::make_shared<LaunchState>(LaunchProbes{
        [paths] { return IsAppIntact(paths.root); },
        [paths, line] { return QuerySteamSeparately(paths.entry, line.arguments); },
        IsSteamInstalled,
        [paths] { return CheckGameData(paths.gameData); },
    }, SteamDirectory, cse::game_data::Directory() != nullptr);
    const bool importAgain = line.option == ImportAgainOption;
    SetupServices services;
    services.check = [launch, importAgain](bool full) {
        const Problem problem = launch->FindProblem(full);
        // An ordinary launch does not wait for the drive with the Steam copy.
        return problem == Problem::None && !importAgain ? SetupSnapshot{} : launch->Snapshot(problem);
    };
    services.import = [paths](const SteamCopy& copy, const std::string& sourceType,
                          const std::function<bool(const ImportProgress&)>& keepGoing, std::string& problem) {
        return ImportGameData({copy.root, paths.root, sourceType, copy.buildId, AppVersion(paths.root)}, keepGoing,
            problem);
    };
    services.open = OpenAddress;
    services.chooseFolder = ChooseFolder;
    services.destination = paths.gameData;
    if (!SetupWindow(services, importAgain).Run()) {
        return EXIT_SUCCESS;
    }
    return StartGame(folders, line.arguments, line.tail);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    UseLanguage(ChooseLanguage(cse::interface_language::ReadSavedPreference(), PreferredLocales()));
    AppPaths paths;
    std::string error;
    if (!ResolveAppPaths(paths, error)) {
        return Fail(Wide(error));
    }
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const int result = Run(paths);
    if (SUCCEEDED(initialized)) {
        CoUninitialize();
    }
    return result;
}
