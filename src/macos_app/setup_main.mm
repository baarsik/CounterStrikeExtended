// The window that explains why the game cannot start yet and imports its data.

#import "setup_window.h"

#include "app_environment.h"

#include "../common/game_data_directory.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace cse::macos_app;

namespace {

// The launch checks of the entry program, for repeated use by the window.
class LaunchState {
public:
    LaunchState(AppPaths paths, std::vector<std::string> arguments)
        : paths_(std::move(paths)), arguments_(std::move(arguments)) {}

    SetupSnapshot Check(bool full) {
        SetupSnapshot snapshot;
        snapshot.problem = CheckLaunch({
            [this] { return Intact(); },
            [this, full] { return Steam(full); },
            IsSteamInstalled,
            [this] { return CheckGameData(paths_.gameData); },
        }, cse::game_data::Directory() != nullptr);
        snapshot.copy = FindSteamCopy(SteamDirectory());
        if (snapshot.copy.state == CopyState::Installed) {
            snapshot.importBytes = ImportSize(snapshot.copy.root);
        }
        return snapshot;
    }

    const AppPaths& Paths() const {
        return paths_;
    }

private:
    bool Intact() {
        if (!intact_) {
            intact_ = IsAppIntact(paths_.bundle);
        }
        return intact_;
    }

    // While connected, Steam treats Counter-Strike as running and may hold back
    // its download, so a confirmed license is not asked for again.
    SteamStatus Steam(bool full) {
        if (full || !licensed_) {
            const SteamStatus status = QuerySteamSeparately(paths_.entry, arguments_);
            licensed_ = status == SteamStatus::Ready;
            return status;
        }
        return SteamStatus::Ready;
    }

    AppPaths paths_;
    std::vector<std::string> arguments_;
    std::atomic<bool> intact_{false};
    std::atomic<bool> licensed_{false};
};

NSURL* ChooseFolder() {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseDirectories = YES;
    panel.canChooseFiles = NO;
    panel.message = @"Choose the Half-Life folder that contains the “cstrike” and “valve” folders.";
    panel.prompt = @"Import";
    return [panel runModal] == NSModalResponseOK ? panel.URL : nil;
}

void LaunchGame(const AppPaths& paths, NSArray<NSString*>* arguments, void (^finished)(NSError*)) {
    NSWorkspaceOpenConfiguration* configuration = [NSWorkspaceOpenConfiguration configuration];
    configuration.createsNewApplicationInstance = YES;
    configuration.arguments = arguments;
    NSMutableDictionary<NSString*, NSString*>* environment = [NSMutableDictionary dictionary];
    [NSProcessInfo.processInfo.environment enumerateKeysAndObjectsUsingBlock:^(NSString* name, NSString* value, BOOL*) {
        if ([name hasPrefix:@"CSE_"] && ![name isEqualToString:@(ImportAgainVariable)]) {
            environment[name] = value;
        }
    }];
    environment[@(SkipOptionKeyVariable)] = @"1";
    configuration.environment = environment;
    [NSWorkspace.sharedWorkspace openApplicationAtURL:[NSURL fileURLWithPath:@(paths.bundle.c_str())]
                                        configuration:configuration
                                    completionHandler:^(NSRunningApplication*, NSError* error) {
                                        dispatch_async(dispatch_get_main_queue(), ^{
                                            finished(error);
                                        });
                                    }];
}

} // namespace

@interface CSESetupDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic) CSESetupWindow* setup;
@end

@implementation CSESetupDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    [self.setup start];
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)application {
    __block BOOL stopped = NO;
    __block BOOL waiting = NO;
    [self.setup stopThen:^{
        stopped = YES;
        if (waiting) {
            [application replyToApplicationShouldTerminate:YES];
        }
    }];
    waiting = !stopped;
    return stopped ? NSTerminateNow : NSTerminateLater;
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)application {
    return YES;
}

@end

int main(int argc, char** argv) {
    @autoreleasepool {
        AppPaths paths;
        std::string error;
        if (!ResolveAppPaths(paths, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return EXIT_FAILURE;
        }
        NSMutableArray<NSString*>* arguments = [NSMutableArray array];
        for (int index = 1; index < argc; ++index) {
            [arguments addObject:[NSFileManager.defaultManager
                stringWithFileSystemRepresentation:argv[index] length:std::strlen(argv[index])]];
        }
        const auto launch = std::make_shared<LaunchState>(paths, std::vector<std::string>(argv + 1, argv + argc));
        NSString* version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
        const std::string appVersion = version ? version.UTF8String : "";

        SetupServices services;
        services.check = [launch](bool full) { return launch->Check(full); };
        services.import = [launch, appVersion](const SteamCopy& copy, const std::string& sourceType,
                              const std::function<bool(const ImportProgress&)>& keepGoing, std::string& problem) {
            return ImportGameData({copy.root, launch->Paths().userData, sourceType, copy.buildId, appVersion},
                keepGoing, problem);
        };
        services.open = [](NSString* address) {
            [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:address]];
        };
        services.chooseFolder = ChooseFolder;
        services.launchGame = [launch, arguments](void (^finished)(NSError*)) {
            LaunchGame(launch->Paths(), arguments, finished);
        };
        services.quit = [] { [NSApp terminate:nil]; };

        NSApplication* application = NSApplication.sharedApplication;
        application.activationPolicy = NSApplicationActivationPolicyRegular;
        NSMenu* menu = [[NSMenu alloc] init];
        NSMenuItem* applicationItem = [menu addItemWithTitle:@"" action:nil keyEquivalent:@""];
        applicationItem.submenu = [[NSMenu alloc] init];
        [applicationItem.submenu addItemWithTitle:@"Quit Counter-Strike Extended"
                                           action:@selector(terminate:)
                                    keyEquivalent:@"q"];
        application.mainMenu = menu;
        CSESetupDelegate* delegate = [[CSESetupDelegate alloc] init];
        const BOOL importAgain = std::getenv(ImportAgainVariable) != nullptr;
        delegate.setup = [[CSESetupWindow alloc] initWithServices:services importAgain:importAgain];
        application.delegate = delegate;
        [application run];
    }
    return EXIT_SUCCESS;
}
