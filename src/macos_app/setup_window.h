#pragma once

#include "../game_app/launch_state.h"

#import <AppKit/AppKit.h>

#include <functional>
#include <string>

namespace cse::game_app {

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

} // namespace cse::game_app

@interface CSESetupWindow : NSObject <NSWindowDelegate>

@property(nonatomic, readonly) NSWindow* window;
@property(nonatomic, readonly) cse::game_app::SetupState state;
@property(nonatomic, readonly) NSTextField* titleLabel;
@property(nonatomic, readonly) NSTextField* messageLabel;
@property(nonatomic, readonly) NSButton* primaryButton;
@property(nonatomic, readonly) NSButton* secondaryButton;

- (instancetype)initWithServices:(cse::game_app::SetupServices)services importAgain:(BOOL)importAgain;
- (void)start;
- (void)showState:(cse::game_app::SetupState)state detail:(NSString*)detail;
// Cancels a running import. Calls the block once nothing is running.
- (void)stopThen:(void (^)(void))finished;

@end
