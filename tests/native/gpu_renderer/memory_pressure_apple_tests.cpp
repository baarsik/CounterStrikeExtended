#include "memory_pressure.h"
#include "test_support.h"
#include <dispatch/dispatch.h>

using namespace cse::render;
using cse::render::fixture::Fail;
using cse::render::fixture::Original;

namespace {
dispatch_queue_t testQueue = nullptr;
dispatch_source_t testSource = nullptr;
}

extern "C" dispatch_source_t dispatch_source_create(dispatch_source_type_t type, uintptr_t handle,
    unsigned long mask, dispatch_queue_t queue) {
    const auto create = Original<decltype(&dispatch_source_create)>("dispatch_source_create");
    if (testQueue && type == DISPATCH_SOURCE_TYPE_MEMORYPRESSURE) {
        // A data source lets the fixture deliver a real dispatch event without stressing the host.
        testSource = create(DISPATCH_SOURCE_TYPE_DATA_ADD, 0, 0, testQueue);
        return testSource;
    }
    return create(type, handle, mask, queue);
}

int main() {
    testQueue = dispatch_queue_create("cse.test-memory-pressure", DISPATCH_QUEUE_SERIAL);
    {
        MemoryPressureMonitor monitor;
        if (!testSource) {
            Fail("The monitor did not subscribe to macOS memory pressure");
        }
        if (monitor.Consume()) {
            Fail("Pressure reported before any event");
        }
        for (unsigned period = 0; period < 3; ++period) {
            dispatch_source_merge_data(testSource, 1);
            constexpr Uint64 kDeadlineMilliseconds = 1000;
            const auto deadline = SDL_GetTicks() + kDeadlineMilliseconds;
            bool reported = false;
            while (!reported && SDL_GetTicks() < deadline) {
                reported = monitor.Consume();
                SDL_Delay(1);
            }
            if (!reported || monitor.Consume()) {
                Fail("Each pressure event must be reported exactly once");
            }
        }
    }
    dispatch_release(testQueue);
    std::puts("macOS memory pressure events are reported once each");
    return EXIT_SUCCESS;
}
