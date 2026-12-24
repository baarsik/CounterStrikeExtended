#import <Foundation/Foundation.h>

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

}
}
