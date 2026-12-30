#pragma once

// How the work of the render thread for one map went. The game's thread asks before each view. Work that is still
// queued when the map ends keeps the object of its own map.

#include <atomic>
#include <mutex>
#include <string>

namespace cse {

class EffectOutcome {
public:
    void Fail(const std::string& why) {
        const std::lock_guard<std::mutex> lock(mutex);
        reason = why;
        failed = true;
    }

    bool Failed() const {
        return failed;
    }

    std::string Reason() const {
        const std::lock_guard<std::mutex> lock(mutex);
        return reason;
    }

private:
    mutable std::mutex mutex;
    std::string reason;
    std::atomic<bool> failed{false};
};

} // namespace cse
