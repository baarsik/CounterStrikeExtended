// The window that explains why the game cannot start yet and imports its data.

#import "setup_window.h"

#include "app_environment.h"

#include "../common/game_data_directory.h"
#include "../common/interface_language_preference.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace cse::game_app;

namespace {

NSURL* ChooseFolder() {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseDirectories = YES;
    panel.canChooseFiles = NO;
    panel.message = @(Translate(TextId::ChooseFolderMessage));
    panel.prompt = @(Translate(TextId::Import));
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
        UseLanguage(ChooseLanguage(cse::interface_language::ReadSavedPreference(), PreferredLocales()));
        NSMutableArray<NSString*>* arguments = [NSMutableArray array];
        for (int index = 1; index < argc; ++index) {
            [arguments addObject:[NSFileManager.defaultManager
                stringWithFileSystemRepresentation:argv[index] length:std::strlen(argv[index])]];
        }
        const std::vector<std::string> values(argv + 1, argv + argc);
        const auto launch = std::make_shared<LaunchState>(LaunchProbes{
            [paths] { return IsAppIntact(paths.bundle); },
            [paths, values] { return QuerySteamSeparately(paths.entry, values); },
            IsSteamInstalled,
            [paths] { return CheckGameData(paths.gameData); },
        }, SteamDirectory, cse::game_data::Directory() != nullptr);
        NSString* version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
        const std::string appVersion = version ? version.UTF8String : "";

        SetupServices services;
        services.check = [launch](bool full) { return launch->Snapshot(launch->FindProblem(full)); };
        services.import = [paths, appVersion](const SteamCopy& copy, const std::string& sourceType,
                              const std::function<bool(const ImportProgress&)>& keepGoing, std::string& problem) {
            return ImportGameData({copy.root, paths.userData, sourceType, copy.buildId, appVersion},
                keepGoing, problem);
        };
        services.open = [](NSString* address) {
            [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:address]];
        };
        services.chooseFolder = ChooseFolder;
        services.launchGame = [paths, arguments](void (^finished)(NSError*)) {
            LaunchGame(paths, arguments, finished);
        };
        services.quit = [] { [NSApp terminate:nil]; };

        NSApplication* application = NSApplication.sharedApplication;
        application.activationPolicy = NSApplicationActivationPolicyRegular;
        NSMenu* menu = [[NSMenu alloc] init];
        NSMenuItem* applicationItem = [menu addItemWithTitle:@"" action:nil keyEquivalent:@""];
        applicationItem.submenu = [[NSMenu alloc] init];
        [applicationItem.submenu addItemWithTitle:@(Translate(TextId::QuitApp))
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
