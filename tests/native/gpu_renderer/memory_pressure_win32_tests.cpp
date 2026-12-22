#include "memory_pressure.h"
#include "test_support.h"
#include <windows.h>

using namespace cse::render;
using cse::render::fixture::Fail;

// Low memory cannot be provoked safely, so this checks the monitor against the notification it reads.
int main() {
    const HANDLE notification = CreateMemoryResourceNotification(LowMemoryResourceNotification);
    BOOL low = FALSE;
    if (!notification || !QueryMemoryResourceNotification(notification, &low)) {
        Fail("Windows supplies no low-memory notification");
    }
    MemoryPressureMonitor monitor;
    constexpr DWORD kPollMilliseconds = 100;
    constexpr unsigned kPolls = 20;
    unsigned reports = 0;
    for (unsigned poll = 0; poll < kPolls; ++poll) {
        reports += monitor.Consume() ? 1 : 0;
        Sleep(kPollMilliseconds);
    }
    BOOL stillLow = FALSE;
    if (!QueryMemoryResourceNotification(notification, &stillLow)) {
        Fail("Cannot query the low-memory notification again");
    }
    CloseHandle(notification);
    if (low == stillLow && reports != (low ? 1u : 0u)) {
        Fail("The monitor disagrees with the low-memory notification: reports=" + std::to_string(reports));
    }
    std::printf("Windows memory pressure: low=%d reports=%u\n", low, reports);
    return EXIT_SUCCESS;
}
