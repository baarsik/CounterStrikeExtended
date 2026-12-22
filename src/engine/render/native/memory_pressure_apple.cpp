#include "memory_pressure.h"
#include <atomic>
#include <dispatch/dispatch.h>

namespace cse {
namespace render {
namespace {

using PressureFlag = std::shared_ptr<std::atomic_bool>;

}

struct MemoryPressureMonitor::Impl {
    PressureFlag pending = std::make_shared<std::atomic_bool>(false);
    dispatch_source_t source = nullptr;
};

MemoryPressureMonitor::MemoryPressureMonitor() : impl_(std::make_unique<Impl>()) {
    auto context = std::make_unique<PressureFlag>(impl_->pending);
    impl_->source = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
        DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
        dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
    if (!impl_->source) {
        return;
    }
    // The asynchronous source owns its flag reference through cancellation.
    // GPU retirement stays on the render thread.
    dispatch_set_context(impl_->source, context.release());
    dispatch_source_set_event_handler_f(impl_->source, [](void* data) {
        (*static_cast<PressureFlag*>(data))->store(true, std::memory_order_relaxed);
    });
    dispatch_source_set_cancel_handler_f(impl_->source, [](void* data) {
        delete static_cast<PressureFlag*>(data);
    });
    dispatch_activate(impl_->source);
}

MemoryPressureMonitor::~MemoryPressureMonitor() {
    if (impl_->source) {
        dispatch_source_cancel(impl_->source);
        dispatch_release(impl_->source);
    }
}

bool MemoryPressureMonitor::Consume() {
    return impl_->pending->load(std::memory_order_relaxed) &&
        impl_->pending->exchange(false, std::memory_order_relaxed);
}

}
}
