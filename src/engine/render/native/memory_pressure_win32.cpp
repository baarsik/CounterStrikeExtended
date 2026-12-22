#include "memory_pressure.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace cse {
namespace render {
namespace {

// Rendering asks after every flush, which happens many times in a frame.
constexpr ULONGLONG kPollMilliseconds = 500;

}

struct MemoryPressureMonitor::Impl {
    HANDLE notification = nullptr;
    ULONGLONG lastPoll = 0;
    bool low = false;
};

MemoryPressureMonitor::MemoryPressureMonitor() : impl_(std::make_unique<Impl>()) {
    impl_->notification = CreateMemoryResourceNotification(LowMemoryResourceNotification);
}

MemoryPressureMonitor::~MemoryPressureMonitor() {
    if (impl_->notification) {
        CloseHandle(impl_->notification);
    }
}

bool MemoryPressureMonitor::Consume() {
    if (!impl_->notification) {
        return false;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - impl_->lastPoll < kPollMilliseconds) {
        return false;
    }
    impl_->lastPoll = now;
    BOOL low = FALSE;
    if (!QueryMemoryResourceNotification(impl_->notification, &low)) {
        return false;
    }
    // The notification stays signalled while memory is low. Dropping caches once per period avoids
    // uploading and discarding the same textures over and over.
    const bool started = low && !impl_->low;
    impl_->low = low != FALSE;
    return started;
}

}
}
