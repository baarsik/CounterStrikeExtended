#pragma once

#include "game_data_import.h"
#include "setup_text.h"

#import <AppKit/AppKit.h>

#include <functional>
#include <string>

namespace cse::macos_app {

struct SetupSnapshot {
    Problem problem = Problem::None;
    SteamCopy copy;
    std::uint64_t importBytes = 0;
};

// Everything outside the window. Tests replace these with stand-ins.
struct SetupServices {
    // Runs the launch checks on a background thread. A full check also asks
    // Steam again when it already confirmed the license.
    std::function<SetupSnapshot(bool full)> check;
    // Imports on a background thread. The source type is "steam" or "folder".
    std::function<ImportResult(const SteamCopy& copy, const std::string& sourceType,
        const std::function<bool(const ImportProgress&)>& keepGoing, std::string& error)> import;
    std::function<void(NSString* address)> open;
    std::function<NSURL*()> chooseFolder;
    // Reopens the app, which repeats the checks and starts the game.
    std::function<void(void (^finished)(NSError* error))> launchGame;
    std::function<void()> quit;
};

} // namespace cse::macos_app

@interface CSESetupWindow : NSObject <NSWindowDelegate>

@property(nonatomic, readonly) NSWindow* window;
@property(nonatomic, readonly) cse::macos_app::SetupState state;
@property(nonatomic, readonly) NSTextField* titleLabel;
@property(nonatomic, readonly) NSTextField* messageLabel;
@property(nonatomic, readonly) NSButton* primaryButton;
@property(nonatomic, readonly) NSButton* secondaryButton;

- (instancetype)initWithServices:(cse::macos_app::SetupServices)services importAgain:(BOOL)importAgain;
- (void)start;
- (void)showState:(cse::macos_app::SetupState)state detail:(NSString*)detail;
// Cancels a running import. Calls the block once nothing is running.
- (void)stopThen:(void (^)(void))finished;

@end
