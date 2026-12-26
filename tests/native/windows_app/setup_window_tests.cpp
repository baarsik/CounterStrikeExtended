#include "setup_window.h"
#include "test_support.h"
#include "translation.h"
#include "windows_text.h"

#include <mutex>
#include <thread>
#include <vector>

using namespace cse::game_app;
namespace fs = std::filesystem;

namespace {

// Stand-ins for Steam and the browser. The import is the real one.
struct World {
    std::mutex mutex;
    SetupSnapshot snapshot;
    std::vector<std::string> opened;
    fs::path folder;
    fs::path storage;
    std::atomic<int> imports{0};
    std::atomic<int> fullChecks{0};
    std::atomic<bool> holdCheck{false};
    std::atomic<bool> holdImport{false};

    void Set(Problem problem, CopyState copy = CopyState::NotInstalled, const fs::path& root = {}) {
        const std::lock_guard<std::mutex> guard(mutex);
        snapshot.problem = problem;
        snapshot.copy.state = copy;
        snapshot.copy.root = root;
        snapshot.importBytes = copy == CopyState::Installed ? 785000000 : 0;
    }

    std::string LastOpened() {
        const std::lock_guard<std::mutex> guard(mutex);
        return opened.empty() ? std::string() : opened.back();
    }

    SetupServices Services() {
        SetupServices services;
        services.check = [this](bool full) {
            while (holdCheck) {
                Sleep(1);
            }
            const std::lock_guard<std::mutex> guard(mutex);
            fullChecks += full;
            return snapshot;
        };
        services.import = [this](const SteamCopy& copy, const std::string& type,
                              const std::function<bool(const ImportProgress&)>& keepGoing, std::string& error) {
            ++imports;
            const ImportResult result = ImportGameData({copy.root, storage, type, copy.buildId, "0.1"},
                [&](const ImportProgress& progress) {
                    while (holdImport && keepGoing(progress)) {
                        Sleep(1);
                    }
                    return keepGoing(progress);
                }, error);
            if (result == ImportResult::Done) {
                Set(Problem::None, CopyState::Installed, copy.root);
            }
            return result;
        };
        services.open = [this](const char* address) {
            const std::lock_guard<std::mutex> guard(mutex);
            opened.push_back(address);
        };
        services.chooseFolder = [this](HWND) { return folder; };
        services.destination = L"D:\\Games\\Counter-Strike Extended\\GameData";
        return services;
    }
};

bool WaitFor(const std::function<bool()>& condition) {
    constexpr int LimitMilliseconds = 10000;
    constexpr DWORD StepMilliseconds = 5;
    const ULONGLONG end = GetTickCount64() + LimitMilliseconds;
    while (!condition()) {
        if (GetTickCount64() > end) {
            return false;
        }
        Sleep(StepMilliseconds);
    }
    return true;
}

// Runs the window like the app does, on a thread of its own.
class Session {
public:
    Session(World& world, bool importAgain) : window_(world.Services(), importAgain) {
        thread_ = std::thread([this] {
            play_ = window_.Run();
            finished_ = true;
        });
    }

    ~Session() {
        thread_.join();
    }

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void Await(SetupState state, const char* message) {
        Require(WaitFor([&] { return window_.State() == state && window_.Handle() != nullptr; }), message);
        // Let the page finish opening.
        SendMessageW(window_.Handle(), WM_NULL, 0, 0);
    }

    void Click(int button) {
        PostMessageW(window_.Handle(), TDM_CLICK_BUTTON, static_cast<WPARAM>(button), 0);
    }

    void AwaitEnd(bool play, const char* message) {
        Require(WaitFor([&] { return finished_.load(); }) && play_ == play, message);
    }

    HWND Handle() const {
        return window_.Handle();
    }

private:
    SetupWindow window_;
    std::thread thread_;
    std::atomic<bool> finished_{false};
    bool play_ = false;
};

void Picture(HWND window, const fs::path& path) {
    // Task dialogs fade in and draw their progress bars over time.
    constexpr DWORD SettleMilliseconds = 400;
    Sleep(SettleMilliseconds);
    RECT bounds{};
    GetWindowRect(window, &bounds);
    BITMAPINFOHEADER header{};
    header.biSize = sizeof(header);
    header.biWidth = bounds.right - bounds.left;
    header.biHeight = bounds.bottom - bounds.top;
    header.biPlanes = 1;
    header.biBitCount = 32;
    void* bits = nullptr;
    const HDC screen = GetDC(nullptr);
    const HDC memory = CreateCompatibleDC(screen);
    const HBITMAP bitmap =
        CreateDIBSection(memory, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
    Require(bitmap != nullptr, "create picture");
    const HGDIOBJ previous = SelectObject(memory, bitmap);
    constexpr UINT RenderFullContent = 2;
    PrintWindow(window, memory, RenderFullContent);
    GdiFlush();
    const DWORD bytes = static_cast<DWORD>(header.biWidth * header.biHeight * 4);
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(header);
    file.bfSize = file.bfOffBits + bytes;
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file), sizeof(file));
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    output.write(static_cast<const char*>(bits), bytes);
    SelectObject(memory, previous);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
}

void TestNoWindow() {
    World world;
    world.Set(Problem::None);
    Session session(world, false);
    session.AwaitEnd(true, "the game starts without a window");
    Require(session.Handle() == nullptr, "no window was opened");
}

void TestStates(const fs::path& root, const fs::path& pictures) {
    struct Expected {
        Problem problem;
        CopyState copy;
        SetupState state;
        const char* name;
        const char* opened; // By the first button. Empty: not tested here.
    };
    const Expected cases[] = {
        {Problem::GameDataMissing, CopyState::Installed, SetupState::Found, "found", ""},
        {Problem::GameDataDamaged, CopyState::Installed, SetupState::Repair, "repair", ""},
        {Problem::GameDataMissing, CopyState::Downloading, SetupState::Downloading, "downloading", ""},
        {Problem::GameDataMissing, CopyState::NotInstalled, SetupState::NotInstalled, "not-installed", InstallAddress},
        {Problem::NoSteam, CopyState::SteamMissing, SetupState::NoSteam, "no-steam", SteamDownloadAddress},
        {Problem::SteamNotRunning, CopyState::Installed, SetupState::SteamNotRunning, "steam-not-running",
            SteamAddress},
        {Problem::SteamNotReady, CopyState::Installed, SetupState::SteamNotReady, "steam-not-ready", SteamAddress},
        {Problem::NotOwned, CopyState::NotInstalled, SetupState::NotOwned, "not-owned", StoreAddress},
        {Problem::AppDamaged, CopyState::Installed, SetupState::AppDamaged, "app-damaged", DownloadAddress},
    };
    for (const Expected& expected : cases) {
        World world;
        world.Set(expected.problem, expected.copy, root / "Half-Life");
        Session session(world, false);
        session.Await(expected.state, expected.name);
        Picture(session.Handle(), pictures / (std::string(expected.name) + ".bmp"));
        if (expected.opened[0] != '\0') {
            session.Click(PrimaryButton);
            Require(WaitFor([&] { return world.LastOpened() == expected.opened; }), expected.opened);
        }
        session.Click(IDCANCEL);
        session.AwaitEnd(false, "closing the window does not start the game");
    }
}

BOOL CALLBACK FindText(HWND window, LPARAM text) {
    // Longer than the text of any button.
    constexpr int CaptionCapacity = 256;
    wchar_t caption[CaptionCapacity];
    GetWindowTextW(window, caption, CaptionCapacity);
    auto& wanted = *reinterpret_cast<std::wstring*>(text);
    if (wanted == caption) {
        wanted.clear();
    }
    return TRUE;
}

bool HasButton(HWND window, TextId text) {
    std::wstring wanted = Wide(Translate(text));
    EnumChildWindows(window, FindText, reinterpret_cast<LPARAM>(&wanted));
    return wanted.empty();
}

// The pictures are for review.
void TestLanguage(const char* language, const fs::path& root, const fs::path& pictures) {
    Require(UseLanguage(language), language);
    World world;
    world.Set(Problem::GameDataMissing, CopyState::Installed, root / "Half-Life");
    Session session(world, false);
    session.Await(SetupState::Found, language);
    Picture(session.Handle(), pictures / "found.bmp");
    Require(HasButton(session.Handle(), TextId::ImportAndPlay)
        && HasButton(session.Handle(), TextId::ChooseFolder), language);
    world.holdCheck = true;
    world.folder = root;
    session.Click(SecondaryButton);
    session.Await(SetupState::Importing, language);
    world.holdCheck = false;
    session.Await(SetupState::Failed, language);
    world.holdCheck = true;
    session.Click(PrimaryButton);
    session.Await(SetupState::Checking, language);
    Require(HasButton(session.Handle(), TextId::Cancel), "Cancel is in the language of the window");
    Picture(session.Handle(), pictures / "checking.bmp");
    world.holdCheck = false;
    session.Await(SetupState::Found, language);
    session.Click(IDCANCEL);
    session.AwaitEnd(false, "closing the window does not start the game");
}

void TestImport(const fs::path& root, const fs::path& pictures) {
    World world;
    world.storage = root / "App";
    fs::create_directories(world.storage);
    world.Set(Problem::GameDataMissing, CopyState::Installed, root / "Half-Life");
    world.holdCheck = true;
    Session session(world, false);
    session.Await(SetupState::Checking, "a slow check shows a window");
    Picture(session.Handle(), pictures / "checking.bmp");
    world.holdCheck = false;
    session.Await(SetupState::Found, "the Steam copy is offered");
    Require(world.imports == 0, "nothing is copied before a click");

    const int fullChecks = world.fullChecks;
    world.holdImport = true;
    session.Click(PrimaryButton);
    session.Await(SetupState::Importing, "import starts");
    Require(WaitFor([&] { return world.imports == 1; }), "import runs");
    Require(world.fullChecks == fullChecks + 1, "the license is checked again before copying");
    Picture(session.Handle(), pictures / "importing.bmp");
    session.Click(PrimaryButton);
    session.Await(SetupState::Found, "cancel returns to the offer");
    Require(!fs::exists(world.storage / GameDataFolder), "cancel leaves nothing behind");

    world.holdImport = false;
    world.folder = root;
    session.Click(SecondaryButton);
    session.Await(SetupState::Failed, "a wrong folder is refused");
    Picture(session.Handle(), pictures / "failed.bmp");
    world.folder.clear();
    session.Click(SecondaryButton);
    SendMessageW(session.Handle(), WM_NULL, 0, 0);
    session.Await(SetupState::Failed, "closing the folder dialog changes nothing");

    world.folder = root / "Half-Life";
    world.holdCheck = true;
    session.Click(SecondaryButton);
    session.Await(SetupState::Importing, "a chosen folder is imported");
    world.holdCheck = false;
    session.AwaitEnd(true, "the game starts after the import");
    Require(CheckGameData(world.storage / GameDataFolder) == GameDataState::Valid, "imported data is valid");
}

void TestLicenseLost(const fs::path& root) {
    World world;
    world.storage = root / "App2";
    world.Set(Problem::GameDataMissing, CopyState::Installed, root / "Half-Life");
    Session session(world, false);
    session.Await(SetupState::Found, "found");
    world.Set(Problem::NotOwned, CopyState::Installed, root / "Half-Life");
    session.Click(PrimaryButton);
    session.Await(SetupState::NotOwned, "no import without a license");
    Require(world.imports == 0 && !fs::exists(world.storage), "nothing was copied");
    // The window continues by itself once the problem is solved.
    world.Set(Problem::None, CopyState::Installed, root / "Half-Life");
    session.AwaitEnd(true, "the game starts when the license appears");
}

void TestImportAgain(const fs::path& root, const fs::path& pictures) {
    World world;
    world.storage = root / "App3";
    fs::create_directories(world.storage);
    world.Set(Problem::None, CopyState::Installed, root / "Half-Life");
    {
        Session session(world, true);
        session.Await(SetupState::ImportAgain, "another import is offered");
        Picture(session.Handle(), pictures / "import-again.bmp");
        session.Click(PrimaryButton);
        session.AwaitEnd(true, "the game starts after another import");
        Require(world.imports == 1, "imported once");
    }
    Session session(world, true);
    session.Await(SetupState::ImportAgain, "offered again");
    session.Click(SecondaryButton);
    session.AwaitEnd(true, "Play starts the game");
    Require(world.imports == 1, "Play does not import");
}

void TestCloseDuringImport(const fs::path& root) {
    World world;
    world.storage = root / "App4";
    fs::create_directories(world.storage);
    world.Set(Problem::GameDataMissing, CopyState::Installed, root / "Half-Life");
    world.holdImport = true;
    Session session(world, false);
    session.Await(SetupState::Found, "found");
    session.Click(PrimaryButton);
    Require(WaitFor([&] { return world.imports == 1; }), "import runs");
    session.Click(IDCANCEL);
    session.AwaitEnd(false, "closing waits for the import to stop");
    for (const auto& entry : fs::directory_iterator(world.storage)) {
        Require(!entry.is_directory(), "nothing half-copied remains");
    }
}

} // namespace

int main(int, char** argv) {
    const std::string part = argv[2];
    const auto root = PrepareRoot(argv[1]);
    const auto pictures = fs::path(argv[1]) / "pictures";
    fs::create_directories(pictures);
    WriteGameFolder(root / "Half-Life");
    if (part == "states") {
        TestNoWindow();
        TestStates(root, pictures);
    } else if (part != "behavior") {
        TestLanguage(part.c_str(), root, pictures);
    } else {
        TestImport(root, pictures);
        TestLicenseLost(root);
        TestImportAgain(root, pictures);
        TestCloseDuringImport(root);
    }
    std::puts("PASS: setup window");
}
