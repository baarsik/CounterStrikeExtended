// A start without -headless, for fixtures that build engine code which asks.
#include "../../../src/engine/headless.h"

bool cse::headless::Enabled() {
    return false;
}

bool cse::headless::IgnoresEvent(const SDL_Event&) {
    return false;
}

bool cse::headless::Shown() {
    return false;
}
