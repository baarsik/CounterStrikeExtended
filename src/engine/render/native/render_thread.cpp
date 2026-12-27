#include "render_thread.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#ifdef __APPLE__
#include <pthread.h>

// Exported by the Objective-C runtime; @autoreleasepool compiles to these calls.
extern "C" void* objc_autoreleasePoolPush();
extern "C" void objc_autoreleasePoolPop(void* pool);
#endif

namespace cse {
namespace render {
namespace {

// A thread other than the main one has no autorelease pool, so objects that the window system and the graphics driver
// autorelease would stay alive until the thread ends.
class WorkScope {
public:
    WorkScope() {
#ifdef __APPLE__
        pool_ = objc_autoreleasePoolPush();
#endif
    }

    ~WorkScope() {
#ifdef __APPLE__
        objc_autoreleasePoolPop(pool_);
#endif
    }

    WorkScope(const WorkScope&) = delete;
    WorkScope& operator=(const WorkScope&) = delete;

private:
#ifdef __APPLE__
    void* pool_ = nullptr;
#endif
};

void PrepareThread() {
#ifdef __APPLE__
    pthread_setname_np("cse.render");
    // The main thread waits for this one, so it needs the same scheduling class.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
#ifdef _WIN32
    SetThreadDescription(GetCurrentThread(), L"cse.render");
#endif
}

// Tells the owner that work completed. On Windows the owner also owns the game window: the graphics driver can send
// that window a message from the render thread and wait for the answer, so the owner answers while it waits.
class Completion {
public:
#ifdef _WIN32
    Completion() : event_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
        if (!event_) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Create render event");
        }
    }

    ~Completion() {
        CloseHandle(event_);
    }

    void Signal() {
        SetEvent(event_);
    }

    void Wait(std::unique_lock<std::mutex>& lock) {
        lock.unlock();
        // Without MWMO_INPUTAVAILABLE, a message that an earlier check already saw would not end the wait.
        const DWORD result = MsgWaitForMultipleObjectsEx(1, &event_, INFINITE, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0 + 1) {
            // Delivers sent messages only; posted ones stay queued for the event loop.
            MSG message;
            PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
        lock.lock();
    }

private:
    HANDLE event_;
#else
    Completion() = default;

    void Signal() {
        condition_.notify_one();
    }

    void Wait(std::unique_lock<std::mutex>& lock) {
        condition_.wait(lock);
    }

private:
    std::condition_variable condition_;
#endif

public:
    Completion(const Completion&) = delete;
    Completion& operator=(const Completion&) = delete;
};

}

struct RenderThread::Impl {
    std::mutex mutex;
    std::condition_variable posted;
    Completion completion;
    std::deque<Work> queue;
    // Both count work since construction. The queue holds the work between them, except the one in progress.
    Ticket lastPosted = 0;
    Ticket lastCompleted = 0;
    // The ticket the owner waits for, so that work nobody waits for wakes nobody.
    Ticket awaited = 0;
    bool stopping = false;
    // Written once under the mutex, before the flag that lets others read it.
    std::string failure;
    std::atomic<bool> failed{false};
    std::thread thread;

    bool Inline() const {
        return !thread.joinable() || std::this_thread::get_id() == thread.get_id();
    }

    // Must not throw: nothing on the thread would catch it. Taking a plain string spares the caller an allocation.
    void Fail(const char* reason) {
        const std::lock_guard<std::mutex> lock(mutex);
        if (failed.load(std::memory_order_relaxed)) {
            return;
        }
        try {
            failure = reason;
        } catch (const std::bad_alloc&) {
            // Short enough for the string to hold without allocating.
            failure = "Out of memory";
        }
        failed.store(true, std::memory_order_release);
    }

    // Leaves the work empty.
    void Execute(Work& work) {
        const WorkScope scope;
        try {
            if (!failed.load(std::memory_order_relaxed)) {
                work();
            }
        } catch (const std::bad_alloc&) {
            Fail("Out of memory on the render thread");
        } catch (const std::exception& error) {
            Fail(error.what());
        } catch (...) {
            Fail("Unknown exception on the render thread");
        }
        // Release what the work owns before the owner learns of its completion, and inside the scope, since releasing
        // a resource can autorelease objects too.
        work = nullptr;
    }

    void Loop() {
        PrepareThread();
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            posted.wait(lock, [this]() {
                return stopping || !queue.empty();
            });
            if (queue.empty()) {
                return;
            }
            Work work = std::move(queue.front());
            queue.pop_front();
            lock.unlock();
            Execute(work);
            lock.lock();
            ++lastCompleted;
            if (awaited != 0 && lastCompleted >= awaited) {
                awaited = 0;
                completion.Signal();
            }
        }
    }

    void WaitLocked(std::unique_lock<std::mutex>& lock, Ticket ticket) {
        while (lastCompleted < ticket) {
            awaited = ticket;
            completion.Wait(lock);
        }
        awaited = 0;
    }
};

RenderThread::RenderThread() : impl_(std::make_unique<Impl>()) {
}

RenderThread::~RenderThread() {
    Stop();
}

bool RenderThread::Start() {
    auto& state = *impl_;
    if (state.thread.joinable()) {
        return true;
    }
    state.stopping = false;
    try {
        // The new thread reads the state only under the mutex, after this assignment.
        const std::lock_guard<std::mutex> lock(state.mutex);
        state.thread = std::thread([impl = impl_.get()]() {
            impl->Loop();
        });
    } catch (const std::system_error&) {
        return false;
    }
    return true;
}

void RenderThread::Stop() {
    auto& state = *impl_;
    if (state.thread.joinable()) {
        // On Windows the queued work may need the owner to answer window messages, which join would not do.
        Drain();
        {
            const std::lock_guard<std::mutex> lock(state.mutex);
            state.stopping = true;
        }
        state.posted.notify_one();
        state.thread.join();
    }
    // Work that ran on the calling thread can have failed too, and would keep a thread started later from working.
    state.failure.clear();
    state.failed = false;
}

bool RenderThread::Started() const {
    return impl_->thread.joinable();
}

RenderThread::Ticket RenderThread::Post(Work work) {
    auto& state = *impl_;
    if (state.Inline()) {
        work();
        return 0;
    }
    Ticket ticket = 0;
    {
        std::unique_lock<std::mutex> lock(state.mutex);
        if (state.queue.size() >= kMaximumQueuedWork) {
            state.WaitLocked(lock, state.lastPosted - kMaximumQueuedWork / 2);
        }
        state.queue.push_back(std::move(work));
        // Moving a small function can leave a copy behind. Drop it while the thread still waits for the mutex, so that
        // what the work owns is released on that thread.
        work = nullptr;
        ticket = ++state.lastPosted;
    }
    state.posted.notify_one();
    return ticket;
}

bool RenderThread::Run(const Work& work) {
    if (impl_->Inline()) {
        work();
        return true;
    }
    bool ran = false;
    std::exception_ptr thrown;
    Wait(Post([&work, &ran, &thrown]() {
        ran = true;
        try {
            work();
        } catch (...) {
            thrown = std::current_exception();
        }
    }));
    if (thrown) {
        std::rethrow_exception(thrown);
    }
    return ran;
}

void RenderThread::Wait(Ticket ticket) {
    auto& state = *impl_;
    if (state.Inline()) {
        return;
    }
    std::unique_lock<std::mutex> lock(state.mutex);
    state.WaitLocked(lock, ticket);
}

void RenderThread::Drain() {
    auto& state = *impl_;
    if (state.Inline()) {
        return;
    }
    std::unique_lock<std::mutex> lock(state.mutex);
    state.WaitLocked(lock, state.lastPosted);
}

void RenderThread::Fail(const std::string& reason) {
    impl_->Fail(reason.c_str());
}

bool RenderThread::Failed(std::string& reason) const {
    if (!impl_->failed.load(std::memory_order_acquire)) {
        return false;
    }
    reason = impl_->failure;
    return true;
}

}
}
