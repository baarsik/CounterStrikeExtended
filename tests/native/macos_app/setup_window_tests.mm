#import "setup_window.h"

#include "test_support.h"
#include "translation.h"

#include "../../../src/common/interface_language_catalogue.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

using namespace cse::game_app;
namespace fs = std::filesystem;

namespace {

// Stand-ins for Steam, the browser and the relaunch. The import is the real one.
struct World {
    std::mutex mutex;
    SetupSnapshot snapshot;
    std::vector<std::string> opened;
    std::atomic<int> launches{0};
    std::atomic<int> quits{0};
    std::atomic<int> imports{0};
    std::atomic<int> fullChecks{0};
    std::atomic<bool> holdImport{false};
    fs::path folder;
    fs::path userData;
    bool launchFails = false;

    void Set(Problem problem, CopyState copy = CopyState::NotInstalled, const fs::path& root = {}) {
        const std::lock_guard<std::mutex> guard(mutex);
        snapshot.problem = problem;
        snapshot.copy.state = copy;
        snapshot.copy.root = root;
        snapshot.importBytes = copy == CopyState::Installed ? 785000000 : 0;
    }

    SetupServices Services() {
        SetupServices services;
        services.check = [this](bool full) {
            const std::lock_guard<std::mutex> guard(mutex);
            fullChecks += full;
            return snapshot;
        };
        services.import = [this](const SteamCopy& copy, const std::string& type,
                              const std::function<bool(const ImportProgress&)>& keepGoing, std::string& error) {
            ++imports;
            return ImportGameData({copy.root, userData, type, copy.buildId, "0.1"}, [&](const ImportProgress& progress) {
                while (holdImport && keepGoing(progress)) {
                    [NSThread sleepForTimeInterval:0.01];
                }
                return keepGoing(progress);
            }, error);
        };
        services.open = [this](NSString* address) { opened.push_back(address.UTF8String); };
        services.chooseFolder = [this] {
            return folder.empty() ? nil : [NSURL fileURLWithPath:@(folder.c_str())];
        };
        services.launchGame = [this](void (^finished)(NSError*)) {
            ++launches;
            finished(launchFails ? [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileNoSuchFileError userInfo:nil]
                                 : nil);
        };
        services.quit = [this] { ++quits; };
        return services;
    }
};

bool WaitFor(const std::function<bool()>& condition) {
    constexpr NSTimeInterval Limit = 10;
    constexpr NSTimeInterval Step = 0.01;
    NSDate* end = [NSDate dateWithTimeIntervalSinceNow:Limit];
    while (!condition() && end.timeIntervalSinceNow > 0) {
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:Step]];
    }
    return condition();
}

void Snapshot(CSESetupWindow* setup, NSAppearanceName appearance, const fs::path& path) {
    setup.window.appearance = [NSAppearance appearanceNamed:appearance];
    NSView* view = setup.window.contentView.superview;
    [view layoutSubtreeIfNeeded];
    NSBitmapImageRep* image = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:image];
    NSData* data = [image representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    Require([data writeToFile:@(path.c_str()) atomically:YES], "write window picture");
}

void TestTexts(const fs::path& pictures) {
    World world;
    CSESetupWindow* setup = [[CSESetupWindow alloc] initWithServices:world.Services() importAgain:NO];
    struct Expected {
        SetupState state;
        const char* name;
        const char* title;
        const char* primary;
        const char* secondary;
        NSString* detail;
    };
    const Expected states[] = {
        {SetupState::Checking, "checking", "Checking Steam", "", "", nil},
        {SetupState::Found, "found", "Counter-Strike was found in Steam", "Import and Play", "Choose Folder…",
            @"Needs up to 785 MB of disk space."},
        {SetupState::ImportAgain, "import-again", "Import the game files again?", "Import Again", "Play", nil},
        {SetupState::Repair, "repair", "Some game files are missing or changed", "Repair and Play", "Choose Folder…",
            nil},
        {SetupState::NotInstalled, "not-installed", "Install Counter-Strike in Steam", "Open in Steam",
            "Choose Folder…", nil},
        {SetupState::Downloading, "downloading", "Steam is downloading Counter-Strike", "", "Choose Folder…", nil},
        {SetupState::NoSteam, "no-steam", "Steam is not installed", "Get Steam", "", nil},
        {SetupState::SteamNotRunning, "steam-not-running", "Steam is not running", "Open Steam", "", nil},
        {SetupState::SteamNotReady, "steam-not-ready", "Steam is not ready", "Open Steam", "Try Again", nil},
        {SetupState::NotOwned, "not-owned", "This Steam account does not own the game", "View in Steam Store",
            "Try Again", nil},
        {SetupState::AppDamaged, "app-damaged", "This copy of Counter-Strike Extended is damaged",
            "Open Download Page", "Quit", nil},
        {SetupState::Importing, "importing", "Copying game files", "Cancel", "", nil},
        {SetupState::Failed, "failed", "The game files could not be imported", "Try Again", "Choose Folder…",
            @"The import needs 1 GB of free disk space."},
    };
    for (const Expected& expected : states) {
        [setup showState:expected.state detail:expected.detail];
        Require([setup.titleLabel.stringValue isEqualToString:@(expected.title)], expected.title);
        Require(setup.primaryButton.hidden == (expected.primary[0] == '\0')
            && [setup.primaryButton.title isEqualToString:@(expected.primary)], expected.name);
        Require(setup.secondaryButton.hidden == (expected.secondary[0] == '\0')
            && [setup.secondaryButton.title isEqualToString:@(expected.secondary)], expected.name);
        Require(expected.state == SetupState::Failed || setup.messageLabel.stringValue.length > 0, "a message explains");
        const NSRect message = [setup.messageLabel convertRect:setup.messageLabel.bounds toView:nil];
        const NSRect button = [setup.primaryButton convertRect:setup.primaryButton.bounds toView:nil];
        Require(setup.messageLabel.hidden || setup.primaryButton.hidden || NSMinY(message) >= NSMaxY(button),
            "text does not cover the buttons");
        Snapshot(setup, NSAppearanceNameAqua, pictures / (std::string(expected.name) + ".png"));
        Snapshot(setup, NSAppearanceNameDarkAqua, pictures / (std::string(expected.name) + "-dark.png"));
    }
}

// Longer texts and buttons must fit too. The pictures are for review.
void TestLanguages(const fs::path& root, const fs::path& pictures) {
    World world;
    for (const auto& language : cse::interface_language::BundledLanguages) {
        Require(UseLanguage(language.id), language.id);
        CSESetupWindow* setup = [[CSESetupWindow alloc] initWithServices:world.Services() importAgain:NO];
        Require([setup.titleLabel.stringValue isEqualToString:@(Translate(TextId::CheckingTitle))], language.id);
        for (int state = 0; state <= static_cast<int>(SetupState::Failed); ++state) {
            [setup showState:static_cast<SetupState>(state) detail:nil];
            NSView* content = setup.window.contentView;
            for (NSControl* control in @[ setup.titleLabel, setup.messageLabel, setup.primaryButton,
                     setup.secondaryButton ]) {
                const NSRect frame = [control convertRect:control.bounds toView:content];
                Require(control.hidden || (NSContainsRect(content.bounds, frame)
                    && NSWidth(frame) + 1 >= control.intrinsicContentSize.width), language.id);
            }
            Snapshot(setup, NSAppearanceNameAqua,
                pictures / (std::string(language.id) + "-" + std::to_string(state) + ".png"));
        }
    }
    UseLanguage("polish");
    std::string problem;
    const auto keepGoing = [](const ImportProgress&) { return true; };
    Require(ImportGameData({root / "nothing", root / "Player0", "folder", "", ""}, keepGoing, problem)
            == ImportResult::SourceInvalid && problem == Translate(TextId::SourceNotGame),
        "import problems are translated");
    UseLanguage("english");
}

void TestStateMapping() {
    using Copy = CopyState;
    Require(StateFor(Problem::GameDataMissing, Copy::Installed) == SetupState::Found, "found");
    Require(StateFor(Problem::GameDataMissing, Copy::Downloading) == SetupState::Downloading, "downloading");
    Require(StateFor(Problem::GameDataMissing, Copy::NotInstalled) == SetupState::NotInstalled, "not installed");
    Require(StateFor(Problem::GameDataMissing, Copy::SteamMissing) == SetupState::NotInstalled, "no library yet");
    Require(StateFor(Problem::GameDataDamaged, Copy::Installed) == SetupState::Repair, "repair");
    Require(StateFor(Problem::GameDataDamaged, Copy::NotInstalled) == SetupState::NotInstalled, "repair needs a source");
    Require(StateFor(Problem::NotOwned, Copy::Installed) == SetupState::NotOwned, "license first");
}

void TestImport(const fs::path& root) {
    World world;
    world.userData = root / "Player";
    const auto source = root / "Half-Life";
    WriteGameFolder(source);
    world.Set(Problem::GameDataMissing, CopyState::Installed, source);
    CSESetupWindow* setup = [[CSESetupWindow alloc] initWithServices:world.Services() importAgain:NO];
    [setup start];
    Require(WaitFor([&] { return setup.state == SetupState::Found; }), "the Steam copy is offered");
    Require(world.imports == 0 && world.launches == 0, "nothing is copied before a click");

    world.holdImport = true;
    [setup.primaryButton performClick:nil];
    Require(setup.state == SetupState::Importing, "import starts");
    Require(WaitFor([&] { return world.imports == 1; }), "import runs");
    Require(world.fullChecks == 1, "the license is checked again before copying");
    [setup.primaryButton performClick:nil];
    Require(WaitFor([&] { return setup.state == SetupState::Found; }), "cancel returns to the offer");
    int leftovers = 0;
    for (const auto& entry : fs::directory_iterator(world.userData)) {
        leftovers += entry.is_directory();
    }
    Require(leftovers == 0 && world.launches == 0, "cancel leaves nothing behind");

    world.holdImport = false;
    [setup.primaryButton performClick:nil];
    Require(WaitFor([&] { return world.launches == 1 && world.quits == 1; }), "the game starts after the import");
    Require(CheckGameData(world.userData / GameDataFolder) == GameDataState::Valid, "imported data is valid");
    __block bool stopped = false;
    [setup stopThen:^{ stopped = true; }];
    Require(stopped, "an idle window stops at once");
}

// The main thread can be busy until the import has ended, and then runs the progress updates that waited for it.
void TestLateProgress(const fs::path& root) {
    World world;
    world.userData = root / "Player4";
    world.Set(Problem::GameDataMissing, CopyState::Installed, root / "Half-Life");
    std::atomic<bool> imported{false};
    SetupServices services = world.Services();
    services.import = [&](const SteamCopy&, const std::string&,
                          const std::function<bool(const ImportProgress&)>& keepGoing, std::string&) {
        ImportProgress progress;
        progress.doneBytes = 1;
        progress.totalBytes = 2;
        keepGoing(progress);
        imported = true;
        return ImportResult::Failed;
    };
    CSESetupWindow* setup = [[CSESetupWindow alloc] initWithServices:services importAgain:NO];
    [setup start];
    Require(WaitFor([&] { return setup.state == SetupState::Found; }), "found before a late update");
    [setup.primaryButton performClick:nil];
    constexpr NSTimeInterval Step = 0.01;
    constexpr NSTimeInterval ImportCleanup = 0.2;
    while (!imported) {
        [NSThread sleepForTimeInterval:Step];
    }
    [NSThread sleepForTimeInterval:ImportCleanup];
    Require(WaitFor([&] { return setup.state == SetupState::Failed; }), "a late update follows the import");
    [setup stopThen:^{}];
}

void TestLicenseLost(const fs::path& root) {
    World world;
    world.userData = root / "Player2";
    world.Set(Problem::GameDataMissing, CopyState::Installed, root / "Half-Life");
    CSESetupWindow* setup = [[CSESetupWindow alloc] initWithServices:world.Services() importAgain:NO];
    [setup start];
    Require(WaitFor([&] { return setup.state == SetupState::Found; }), "found");
    world.Set(Problem::NotOwned, CopyState::Installed, root / "Half-Life");
    [setup.primaryButton performClick:nil];
    Require(WaitFor([&] { return setup.state == SetupState::NotOwned; }), "no import without a license");
    Require(world.imports == 0 && !fs::exists(world.userData), "nothing was copied");
    [setup.primaryButton performClick:nil];
    Require(world.opened.back() == "steam://store/10", "store page");
    // The window continues by itself once the problem is solved.
    world.Set(Problem::None, CopyState::Installed, root / "Half-Life");
    Require(WaitFor([&] { return world.launches == 1; }), "the game starts when the license appears");
    [setup stopThen:^{}];
}

void TestOtherStates(const fs::path& root) {
    World world;
    world.userData = root / "Player3";
    world.Set(Problem::SteamNotRunning);
    CSESetupWindow* setup = [[CSESetupWindow alloc] initWithServices:world.Services() importAgain:YES];
    [setup start];
    Require(WaitFor([&] { return setup.state == SetupState::SteamNotRunning; }), "Steam closed");
    [setup.primaryButton performClick:nil];
    Require(world.opened.back() == "steam://open/main", "open Steam");
    world.Set(Problem::GameDataMissing);
    Require(WaitFor([&] { return setup.state == SetupState::NotInstalled; }), "waiting for the download");
    [setup.primaryButton performClick:nil];
    Require(world.opened.back() == "steam://install/10", "install page");
    world.folder = root;
    [setup.secondaryButton performClick:nil];
    Require(WaitFor([&] { return setup.state == SetupState::Failed; }), "a wrong folder is refused");
    world.folder.clear();
    [setup.secondaryButton performClick:nil];
    Require(setup.state == SetupState::Failed, "closing the folder panel changes nothing");
    world.Set(Problem::None, CopyState::Installed, root / "Half-Life");
    [setup.primaryButton performClick:nil];
    Require(WaitFor([&] { return setup.state == SetupState::ImportAgain; }), "Option offers another import");
    Require(world.launches == 0, "Option does not start the game by itself");
    world.launchFails = true;
    [setup.secondaryButton performClick:nil];
    Require(setup.state == SetupState::Failed && world.quits == 0, "a failed start keeps the window");
    [setup stopThen:^{}];

    // Quitting during an import waits for its cleanup.
    world.launchFails = false;
    world.holdImport = true;
    world.Set(Problem::GameDataMissing, CopyState::Installed, root / "Half-Life");
    setup = [[CSESetupWindow alloc] initWithServices:world.Services() importAgain:NO];
    [setup start];
    Require(WaitFor([&] { return setup.state == SetupState::Found; }), "found again");
    const int imports = world.imports;
    [setup.primaryButton performClick:nil];
    Require(WaitFor([&] { return world.imports == imports + 1; }), "import runs");
    const auto stopped = std::make_shared<bool>(false);
    [setup stopThen:^{ *stopped = true; }];
    Require(!*stopped && WaitFor([&] { return *stopped; }), "quitting waits for the import to stop");
    Require(!fs::exists(world.userData / GameDataFolder), "nothing half-copied remains");
}

} // namespace

int main(int, char** argv) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSApp.activationPolicy = NSApplicationActivationPolicyProhibited;
        NSApp.applicationIconImage = [[NSImage alloc] initWithContentsOfFile:@(argv[2])];
        const auto root = PrepareRoot(argv[1]);
        const auto pictures = fs::path(argv[1]) / "pictures";
        fs::create_directories(pictures);
        TestTexts(pictures);
        fs::create_directories(pictures / "languages");
        TestLanguages(root, pictures / "languages");
        TestStateMapping();
        TestImport(root);
        TestLateProgress(root);
        TestLicenseLost(root);
        TestOtherStates(root);
        std::puts("PASS: setup window");
    }
}
