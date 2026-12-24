#import <AppKit/AppKit.h>

namespace cse {
namespace headless {

void PreventAppNap() {
    // macOS slows down the timers of an app without a visible window. The activity lasts until the process ends.
    static id<NSObject> activity = nil;
    if (!activity) {
        activity = [NSProcessInfo.processInfo
            beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                              reason:@"Automated game session"];
    }
}

void StayOutOfDock() {
    // Inside an app bundle the process would otherwise be a regular app. The window of a prohibited one can still be put
    // on screen, without bringing the app to the front.
    constexpr NSApplicationActivationPolicy Policy = NSApplicationActivationPolicyProhibited;
    if (NSApp) {
        [NSApp setActivationPolicy:Policy];
        return;
    }
    // SDL creates the application later, and needs it to be of its own class. This is the first moment after that.
    static id observer = nil;
    if (!observer) {
        observer = [NSNotificationCenter.defaultCenter
            addObserverForName:NSApplicationWillFinishLaunchingNotification
                        object:nil
                         queue:nil
                    usingBlock:^([[maybe_unused]] NSNotification* notification) {
                        [NSApp setActivationPolicy:Policy];
                    }];
    }
}

}
}
