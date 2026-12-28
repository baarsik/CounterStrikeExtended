#include "render_thread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#ifdef __APPLE__
#include <objc/runtime.h>

extern "C" id objc_autorelease(id object);
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using cse::render::RenderThread;

namespace {

// Makes every allocation of the current thread through operator new fail.
thread_local bool failAllocations = false;

}

void* operator new(std::size_t size) {
    void* const memory = failAllocations ? nullptr : std::malloc(std::max<std::size_t>(size, 1));
    if (!memory) {
        throw std::bad_alloc();
    }
    return memory;
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept {
    std::free(memory);
}

namespace {

// How long a check watches for something that must not happen. A slow machine can only make such a check miss a defect,
// never fail without one.
constexpr std::chrono::milliseconds kWatchTime(50);

void Require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

// Opens once and then lets everyone through. A latch that never opens hangs the test, which CTest ends.
class Latch {
public:
    void Open() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            open_ = true;
        }
        condition_.notify_all();
    }

    void Wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait(lock, [this]() {
            return open_;
        });
    }

    bool OpensWithin(std::chrono::milliseconds time) {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, time, [this]() {
            return open_;
        });
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    bool open_ = false;
};

// Opens the latch of blocked work when a check fails, so that the destructor of the render thread can finish. Declare
// it after the render thread, and the latch before.
class OpenAtExit {
public:
    explicit OpenAtExit(Latch& latch) : latch_(latch) {}

    ~OpenAtExit() {
        latch_.Open();
    }

    OpenAtExit(const OpenAtExit&) = delete;
    OpenAtExit& operator=(const OpenAtExit&) = delete;

private:
    Latch& latch_;
};

// Sets the flag when the thread that called Mark ends.
class ThreadEndMark {
public:
    static void Mark(std::atomic<bool>& ended) {
        thread_local ThreadEndMark mark;
        mark.ended_ = &ended;
    }

    ~ThreadEndMark() {
        if (ended_) {
            *ended_ = true;
        }
    }

private:
    std::atomic<bool>* ended_ = nullptr;
};

void RequireStart(RenderThread& thread) {
    Require(thread.Start() && thread.Started(), "the render thread must start");
}

void RequireHealthy(const RenderThread& thread) {
    std::string reason = "unchanged";
    Require(!thread.Failed(reason) && reason == "unchanged", "no failure and no reason expected");
}

void RequireFailure(const RenderThread& thread, const std::string& expected) {
    std::string reason;
    Require(thread.Failed(reason) && reason == expected, "the first failure must be kept");
}

template<class Error, class Call>
void RequireThrows(const std::string& expected, Call call) {
    bool caught = false;
    try {
        call();
    } catch (const Error& error) {
        caught = error.what() == expected;
    }
    Require(caught, "the caller must receive the exception of the work");
}

void TestOrder() {
    constexpr int kWorkCount = 1000;
    RenderThread thread;
    RequireStart(thread);
    Require(thread.Start(), "starting twice must be harmless");
    std::vector<int> order;
    std::vector<std::thread::id> threads;
    RenderThread::Ticket previous = 0;
    for (int index = 0; index < kWorkCount; ++index) {
        const auto ticket = thread.Post([&order, &threads, index]() {
            order.push_back(index);
            threads.push_back(std::this_thread::get_id());
        });
        Require(ticket > previous, "tickets must increase");
        previous = ticket;
    }
    thread.Drain();
    std::vector<int> expected(kWorkCount);
    std::iota(expected.begin(), expected.end(), 0);
    Require(order == expected, "work must run in the order it was posted");
    Require(threads.front() != std::this_thread::get_id(), "work must leave the calling thread");
    Require(std::count(threads.begin(), threads.end(), threads.front()) == kWorkCount, "one thread must run all work");
    RequireHealthy(thread);
}

void TestRun() {
    static constexpr int kAnswer = 42;
    RenderThread thread;
    RequireStart(thread);
    int posted = 0;
    int result = 0;
    thread.Post([&posted]() {
        posted = kAnswer;
    });
    Require(thread.Run([&posted, &result]() {
        result = posted;
    }), "Run must report that the work ran");
    Require(result == kAnswer, "Run must return after the work and everything before it");
    RequireThrows<std::out_of_range>("run", [&thread]() {
        thread.Run([]() {
            throw std::out_of_range("run");
        });
    });
    RequireHealthy(thread);
    Require(thread.Run([]() {}), "work must still run after an exception that Run returned");
}

void TestWait() {
    Latch gate;
    std::atomic<int> completed{0};
    RenderThread thread;
    RequireStart(thread);
    const OpenAtExit release(gate);
    const auto first = thread.Post([&completed]() {
        ++completed;
    });
    const auto second = thread.Post([&completed]() {
        ++completed;
    });
    const auto blocked = thread.Post([&gate, &completed]() {
        gate.Wait();
        ++completed;
    });
    thread.Wait(second);
    Require(completed == 2, "Wait must return after its work while later work is blocked");
    thread.Wait(first);
    thread.Wait(0);
    Require(completed == 2, "waiting for completed work must return at once");
    gate.Open();
    thread.Wait(blocked);
    Require(completed == 3, "Wait must return only after its work");
}

void TestDrain() {
    constexpr int kWorkCount = 100;
    Latch gate;
    int completed = 0;
    RenderThread thread;
    RequireStart(thread);
    const OpenAtExit release(gate);
    thread.Drain();
    thread.Post([&gate]() {
        gate.Wait();
    });
    for (int index = 0; index < kWorkCount; ++index) {
        thread.Post([&completed]() {
            ++completed;
        });
    }
    gate.Open();
    thread.Drain();
    Require(completed == kWorkCount, "Drain must wait for all posted work");
    thread.Drain();
}

void TestQueueLimit() {
    constexpr std::size_t kExtraWork = RenderThread::kMaximumQueuedWork * 2;
    Latch started;
    Latch gate;
    std::vector<std::size_t> order;
    std::atomic<std::size_t> completed{0};
    RenderThread thread;
    RequireStart(thread);
    const OpenAtExit release(gate);
    const auto work = [&order, &completed](std::size_t index) {
        return [&order, &completed, index]() {
            order.push_back(index);
            ++completed;
        };
    };
    thread.Post([&started, &gate]() {
        started.Open();
        gate.Wait();
    });
    started.Wait();
    // None of these may wait: the gate is still closed, so a wait would never end.
    for (std::size_t index = 0; index < RenderThread::kMaximumQueuedWork; ++index) {
        thread.Post(work(index));
    }
    Require(completed == 0, "the queue must be full before the next post");
    Latch returned;
    std::atomic<bool> returnedEarly{false};
    std::thread releaser([&gate, &returned, &returnedEarly]() {
        returnedEarly = returned.OpensWithin(kWatchTime);
        gate.Open();
    });
    thread.Post(work(RenderThread::kMaximumQueuedWork));
    const std::size_t completedAtReturn = completed;
    returned.Open();
    releaser.join();
    Require(!returnedEarly && completedAtReturn > 0, "posting to a full queue must wait for room");
    for (std::size_t index = 1; index <= kExtraWork; ++index) {
        thread.Post(work(RenderThread::kMaximumQueuedWork + index));
    }
    thread.Drain();
    std::vector<std::size_t> expected(RenderThread::kMaximumQueuedWork + 1 + kExtraWork);
    std::iota(expected.begin(), expected.end(), std::size_t{0});
    Require(order == expected, "a full queue must keep all work and its order");
}

void TestWorkIsDestroyedFirst() {
    constexpr int kRepetitions = 2000;
    RenderThread thread;
    RequireStart(thread);
    std::thread::id renderer;
    thread.Run([&renderer]() {
        renderer = std::this_thread::get_id();
    });
    for (int repetition = 0; repetition < kRepetitions; ++repetition) {
        const auto resource = std::make_shared<int>(repetition);
        const auto ticket = thread.Post([resource]() {});
        thread.Wait(ticket);
        Require(resource.use_count() == 1, "completed work must have released what it owned");
        std::thread::id releasedOn;
        std::shared_ptr<int> last(new int(repetition), [&releasedOn](int* value) {
            delete value;
            releasedOn = std::this_thread::get_id();
        });
        thread.Wait(thread.Post([owned = std::move(last)]() {}));
        Require(releasedOn == renderer, "the render thread must release what the work owned");
    }
    thread.Post([&thread]() {
        thread.Fail("dropped");
    });
    const auto resource = std::make_shared<int>(0);
    thread.Wait(thread.Post([resource]() {}));
    Require(resource.use_count() == 1, "dropped work must have released what it owned");
}

void TestFirstFailure() {
    RenderThread thread;
    RequireStart(thread);
    bool ranAfterFailure = false;
    thread.Post([&thread]() {
        thread.Fail("first");
        thread.Fail("second");
        throw std::runtime_error("third");
    });
    const auto dropped = thread.Post([&ranAfterFailure]() {
        ranAfterFailure = true;
    });
    thread.Wait(dropped);
    RequireFailure(thread, "first");
    Require(!thread.Run([&ranAfterFailure]() {
        ranAfterFailure = true;
    }), "Run must report that a failure kept the work from running");
    // More than the queue holds, to check that dropped work makes room.
    for (std::size_t index = 0; index < RenderThread::kMaximumQueuedWork * 2; ++index) {
        thread.Post([&ranAfterFailure]() {
            ranAfterFailure = true;
        });
    }
    thread.Drain();
    Require(!ranAfterFailure, "work after a failure must be dropped");
    RequireFailure(thread, "first");
}

void TestExceptionsBecomeFailures() {
    const auto failure = [](RenderThread::Work work) {
        RenderThread thread;
        RequireStart(thread);
        thread.Post(std::move(work));
        thread.Drain();
        std::string reason;
        Require(thread.Failed(reason) && !thread.Run([]() {}), "an exception in posted work must be a failure");
        return reason;
    };
    Require(failure([]() {
        throw std::runtime_error("posted");
    }) == "posted", "a failure must carry the text of the exception");
    Require(failure([]() {
        throw std::bad_alloc();
    }) == "Out of memory on the render thread", "a failed allocation needs its own reason");
    Require(failure([]() {
        throw 1;
    }) == "Unknown exception on the render thread", "any type of exception must become a failure");
}

void TestFailureWithoutMemory() {
    constexpr std::size_t kLongReason = 1000;
    const std::string longReason(kLongReason, 'x');
    RenderThread thread;
    RequireStart(thread);
    thread.Post([]() {
        failAllocations = true;
        throw std::bad_alloc();
    });
    thread.Drain();
    RequireFailure(thread, "Out of memory");
    Require(!thread.Run([]() {}), "a failure without memory must still drop later work");
    thread.Stop();
    RequireStart(thread);
    thread.Post([&thread, &longReason]() {
        failAllocations = true;
        thread.Fail(longReason);
    });
    thread.Drain();
    RequireFailure(thread, "Out of memory");
}

void TestStopCompletesWork() {
    constexpr int kWorkCount = 100;
    Latch started;
    Latch gate;
    std::atomic<bool> ended{false};
    int completed = 0;
    RenderThread thread;
    thread.Stop();
    RequireStart(thread);
    const OpenAtExit release(gate);
    thread.Post([&started, &gate, &ended]() {
        ThreadEndMark::Mark(ended);
        started.Open();
        gate.Wait();
    });
    started.Wait();
    for (int index = 0; index < kWorkCount; ++index) {
        thread.Post([&completed]() {
            ++completed;
        });
    }
    std::thread releaser([&gate]() {
        gate.Open();
    });
    thread.Stop();
    releaser.join();
    Require(completed == kWorkCount, "Stop must complete the queued work");
    Require(ended && !thread.Started(), "Stop must end the thread");
    thread.Stop();
}

void TestRestart() {
    RenderThread thread;
    RequireStart(thread);
    int completed = 0;
    const auto beforeStop = thread.Post([&completed]() {
        ++completed;
    });
    thread.Stop();
    RequireStart(thread);
    const auto afterStop = thread.Post([&completed]() {
        ++completed;
    });
    Require(afterStop > beforeStop, "tickets must keep increasing after a restart");
    thread.Wait(beforeStop);
    thread.Wait(afterStop);
    Require(completed == 2, "a restarted thread must run work");
    thread.Post([&thread]() {
        thread.Fail("before restart");
    });
    thread.Drain();
    RequireFailure(thread, "before restart");
    thread.Stop();
    RequireHealthy(thread);
    RequireStart(thread);
    RequireHealthy(thread);
    Require(thread.Run([&completed]() {
        ++completed;
    }) && completed == 3, "a restart must forget the failure");
    thread.Post([&thread]() {
        thread.Fail("after restart");
    });
    thread.Drain();
    RequireFailure(thread, "after restart");
}

void TestDestructorStops() {
    constexpr int kWorkCount = 100;
    std::atomic<bool> ended{false};
    int completed = 0;
    {
        RenderThread thread;
        RequireStart(thread);
        thread.Post([&ended]() {
            ThreadEndMark::Mark(ended);
        });
        for (int index = 0; index < kWorkCount; ++index) {
            thread.Post([&completed]() {
                ++completed;
            });
        }
    }
    Require(completed == kWorkCount && ended, "the destructor must complete the work and end the thread");
    const RenderThread neverStarted;
    Require(!neverStarted.Started(), "a new object must have no thread");
}

// Every kind of call, with the results it gives.
std::vector<std::string> CallResults(RenderThread& thread) {
    std::vector<std::string> results;
    const auto note = [&results](const char* text) {
        return [&results, text]() {
            results.push_back(text);
        };
    };
    thread.Post(note("posted"));
    thread.Wait(thread.Post(note("waited for")));
    results.push_back(thread.Run(note("run")) ? "ran" : "dropped");
    try {
        thread.Run([]() {
            throw std::runtime_error("thrown");
        });
        results.push_back("nothing thrown");
    } catch (const std::runtime_error& error) {
        results.push_back(error.what());
    }
    thread.Post([&thread, &note]() {
        note("outer begins")();
        thread.Post(note("inner"));
        thread.Drain();
        note("outer ends")();
    });
    thread.Drain();
    std::string reason;
    results.push_back(thread.Failed(reason) ? "failed" : "healthy");
    return results;
}

void RequireInline(RenderThread& thread) {
    const auto caller = std::this_thread::get_id();
    std::thread::id postedOn;
    std::thread::id ranOn;
    Require(!thread.Started(), "inline work needs a stopped thread");
    Require(thread.Post([&postedOn]() {
        postedOn = std::this_thread::get_id();
    }) == 0, "work that already ran needs no ticket");
    Require(postedOn == caller, "Post must run inline work before it returns");
    Require(thread.Run([&ranOn]() {
        ranOn = std::this_thread::get_id();
    }) && ranOn == caller, "Run must run inline work on the calling thread");
    RequireThrows<std::out_of_range>("inline post", [&thread]() {
        thread.Post([]() {
            throw std::out_of_range("inline post");
        });
    });
    RequireThrows<std::out_of_range>("inline run", [&thread]() {
        thread.Run([]() {
            throw std::out_of_range("inline run");
        });
    });
    RequireHealthy(thread);
}

void TestInlineMode() {
    RenderThread thread;
    RequireInline(thread);
    const auto before = CallResults(thread);
    RequireStart(thread);
    const auto started = CallResults(thread);
    thread.Stop();
    RequireInline(thread);
    const auto after = CallResults(thread);
    const std::vector<std::string> expected = {
        "posted", "waited for", "run", "ran", "thrown", "outer begins", "inner", "outer ends", "healthy"};
    Require(before == expected && after == expected, "inline work must give the expected results");
    Require(started == expected, "the thread must give the same results as inline work");
    thread.Post([&thread]() {
        thread.Fail("inline");
    });
    RequireFailure(thread, "inline");
    bool ran = false;
    Require(thread.Run([&ran]() {
        ran = true;
    }) && ran, "inline work must run even after a failure");
    thread.Stop();
    RequireHealthy(thread);
    RequireStart(thread);
    Require(thread.Run([]() {}), "Stop must forget the failure of inline work");
}

void TestNestedCalls() {
    Latch queued;
    std::vector<std::string> order;
    RenderThread thread;
    RequireStart(thread);
    const OpenAtExit release(queued);
    thread.Post([&thread, &queued, &order]() {
        // Later work is queued by now, and nested work must still come before it.
        queued.Wait();
        const auto renderer = std::this_thread::get_id();
        Require(thread.Post([&thread, &order, renderer]() {
            Require(std::this_thread::get_id() == renderer, "nested work must stay on its thread");
            thread.Run([&order]() {
                order.push_back("nested twice");
            });
            order.push_back("nested post");
        }) == 0, "nested work must run at once");
        Require(thread.Run([&order]() {
            order.push_back("nested run");
        }), "a nested Run must report that the work ran");
        RequireThrows<std::out_of_range>("nested", [&thread]() {
            thread.Run([]() {
                throw std::out_of_range("nested");
            });
        });
        thread.Wait(2);
        thread.Drain();
        order.push_back("outer");
    });
    const auto later = thread.Post([&order]() {
        order.push_back("later");
    });
    Require(later == 2, "the nested wait must name the later work");
    queued.Open();
    thread.Drain();
    RequireHealthy(thread);
    const std::vector<std::string> expected = {"nested twice", "nested post", "nested run", "outer", "later"};
    Require(order == expected, "nested work must run before the outer work continues");
    thread.Post([&thread]() {
        thread.Post([]() {
            throw std::runtime_error("nested failure");
        });
    });
    thread.Drain();
    RequireFailure(thread, "nested failure");
}

void TestRepeatedRestarts() {
    constexpr int kRestarts = 1000;
    constexpr int kFailurePeriod = 3;
    constexpr int kWorkCount = 4;
    RenderThread thread;
    int completed = 0;
    int expected = 0;
    for (int restart = 0; restart < kRestarts; ++restart) {
        RequireStart(thread);
        for (int index = 0; index < restart % kWorkCount; ++index) {
            thread.Post([&completed]() {
                ++completed;
            });
            ++expected;
        }
        if (restart % kFailurePeriod == 0) {
            thread.Post([&thread]() {
                thread.Fail("restart");
            });
        }
        thread.Stop();
        Require(completed == expected, "each stop must complete its work");
        RequireHealthy(thread);
    }
    for (int restart = 0; restart < kRestarts; ++restart) {
        RenderThread temporary;
        RequireStart(temporary);
        temporary.Post([&completed]() {
            ++completed;
        });
    }
    Require(completed == expected + kRestarts, "each destructor must complete its work");
}

// Hands plain memory back and forth as frames do, so that ThreadSanitizer sees every missing synchronization.
void TestTwoThreadStress() {
    constexpr std::uint64_t kFrames = 20000;
    constexpr std::size_t kFramesInFlight = 3;
    constexpr std::size_t kFrameValues = 16;
    constexpr std::uint64_t kRunPeriod = 7;
    constexpr std::uint64_t kDrainPeriod = 31;
    struct Frame {
        std::array<std::uint64_t, kFrameValues> input{};
        std::uint64_t output = 0;
        std::uint64_t expected = 0;
        RenderThread::Ticket ticket = 0;
    };
    RenderThread thread;
    RequireStart(thread);
    std::array<Frame, kFramesInFlight> frames;
    std::uint64_t rendered = 0;
    for (std::uint64_t index = 0; index < kFrames; ++index) {
        auto& frame = frames[index % kFramesInFlight];
        thread.Wait(frame.ticket);
        Require(frame.output == frame.expected, "a frame must be complete before its memory is used again");
        std::iota(frame.input.begin(), frame.input.end(), index);
        frame.expected = std::accumulate(frame.input.begin(), frame.input.end(), std::uint64_t{0});
        frame.ticket = thread.Post([&frame, &rendered]() {
            frame.output = std::accumulate(frame.input.begin(), frame.input.end(), std::uint64_t{0});
            ++rendered;
        });
        if (index % kRunPeriod == 0) {
            std::uint64_t seen = 0;
            Require(thread.Run([&rendered, &seen]() {
                seen = rendered;
            }) && seen == index + 1, "Run must see every earlier frame");
        }
        if (index % kDrainPeriod == 0) {
            thread.Drain();
            Require(rendered == index + 1, "Drain must complete every frame");
        }
    }
    // Without waiting, so that the queue fills up and empties again.
    for (std::uint64_t index = 0; index < kFrames; ++index) {
        thread.Post([&rendered]() {
            ++rendered;
        });
    }
    thread.Drain();
    Require(rendered == kFrames * 2, "no work may be lost or repeated");
    RequireHealthy(thread);
}

#ifdef __APPLE__
std::atomic<int> deallocatedObjects{0};

void CountDeallocation(id object, SEL) {
    ++deallocatedObjects;
    object_dispose(object);
}

// The window system and Metal autorelease objects both while work runs and when the work releases its resources.
void TestAutoreleasedObjects() {
    const auto type = objc_allocateClassPair(objc_getClass("NSObject"), "CseRenderThreadTestObject", 0);
    Require(type && class_addMethod(type, sel_registerName("dealloc"),
        reinterpret_cast<IMP>(CountDeallocation), "v@:"), "the test class must be created");
    objc_registerClassPair(type);
    const auto autorelease = [type]() {
        objc_autorelease(class_createInstance(type, 0));
    };
    RenderThread thread;
    RequireStart(thread);
    thread.Wait(thread.Post(autorelease));
    Require(deallocatedObjects == 1, "objects that work autoreleases must be gone when it completes");
    std::shared_ptr<int> resource(new int(0), [autorelease](int* value) {
        delete value;
        autorelease();
    });
    thread.Wait(thread.Post([owned = std::move(resource)]() {}));
    Require(deallocatedObjects == 2, "objects that the end of the work autoreleases must be gone when it completes");
}
#endif

#ifdef _WIN32
constexpr UINT kSentMessage = WM_APP;
constexpr UINT kPostedMessage = WM_APP + 1;
constexpr LRESULT kMessageAnswer = 7;

struct WindowLog {
    DWORD owner = 0;
    int sent = 0;
    int posted = 0;
    bool wrongThread = false;
};

WindowLog windowLog;

LRESULT CALLBACK TestWindowProcedure(HWND window, UINT message, WPARAM wide, LPARAM extra) {
    if (message != kSentMessage && message != kPostedMessage) {
        return DefWindowProcW(window, message, wide, extra);
    }
    windowLog.wrongThread = windowLog.wrongThread || GetCurrentThreadId() != windowLog.owner;
    if (message == kPostedMessage) {
        ++windowLog.posted;
        return 0;
    }
    ++windowLog.sent;
    return kMessageAnswer;
}

class TestWindow {
public:
    TestWindow() {
        WNDCLASSW type{};
        type.lpfnWndProc = TestWindowProcedure;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"CseRenderThreadTest";
        Require(RegisterClassW(&type) != 0, "the test window class must be registered");
        window_ = CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance,
            nullptr);
        Require(window_ != nullptr, "the test window must be created");
        windowLog = {};
        windowLog.owner = GetCurrentThreadId();
    }

    ~TestWindow() {
        DestroyWindow(window_);
        UnregisterClassW(L"CseRenderThreadTest", GetModuleHandleW(nullptr));
    }

    TestWindow(const TestWindow&) = delete;
    TestWindow& operator=(const TestWindow&) = delete;

    HWND Handle() const {
        return window_;
    }

private:
    HWND window_ = nullptr;
};

void TestWindowMessagesDuringWaits() {
    constexpr int kRepetitions = 1000;
    const TestWindow window;
    const HWND handle = window.Handle();
    RenderThread thread;
    RequireStart(thread);
    int answers = 0;
    const auto send = [handle, &answers]() {
        if (SendMessageW(handle, kSentMessage, 0, 0) == kMessageAnswer) {
            ++answers;
        }
    };
    int expected = 0;
    Require(PostMessageW(handle, kPostedMessage, 0, 0) != 0, "the message must be posted");
    for (int repetition = 0; repetition < kRepetitions; ++repetition) {
        Require(thread.Run(send), "Run must complete work that sends a message");
        thread.Wait(thread.Post(send));
        thread.Post(send);
        thread.Post(send);
        thread.Drain();
        expected += 4;
        Require(answers == expected && windowLog.sent == expected, "every message must be answered");
    }
    // Posting to a full queue waits as well.
    for (std::size_t index = 0; index < RenderThread::kMaximumQueuedWork * 2; ++index) {
        thread.Post(send);
        ++expected;
    }
    thread.Stop();
    Require(answers == expected && windowLog.sent == expected, "Stop must answer messages while it waits");
    Require(!windowLog.wrongThread, "the window's thread must answer its messages");
    Require(windowLog.posted == 0, "waiting must leave posted messages to the event loop");
    MSG message;
    Require(PeekMessageW(&message, handle, kPostedMessage, kPostedMessage, PM_REMOVE) != 0,
        "the posted message must still be queued");
}
#endif

void RunCase(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& error) {
        throw std::runtime_error(std::string(name) + ": " + error.what());
    }
    std::printf("PASS %s\n", name);
    std::fflush(stdout);
}

}

int main() {
    try {
        RunCase("order", TestOrder);
        RunCase("run", TestRun);
        RunCase("wait", TestWait);
        RunCase("drain", TestDrain);
        RunCase("queue-limit", TestQueueLimit);
        RunCase("work-is-destroyed-first", TestWorkIsDestroyedFirst);
        RunCase("first-failure", TestFirstFailure);
        RunCase("exceptions-become-failures", TestExceptionsBecomeFailures);
        RunCase("failure-without-memory", TestFailureWithoutMemory);
        RunCase("stop-completes-work", TestStopCompletesWork);
        RunCase("restart", TestRestart);
        RunCase("destructor-stops", TestDestructorStops);
        RunCase("inline-mode", TestInlineMode);
        RunCase("nested-calls", TestNestedCalls);
        RunCase("repeated-restarts", TestRepeatedRestarts);
        RunCase("two-thread-stress", TestTwoThreadStress);
#ifdef __APPLE__
        RunCase("autoreleased-objects", TestAutoreleasedObjects);
#endif
#ifdef _WIN32
        RunCase("window-messages-during-waits", TestWindowMessagesDuringWaits);
#endif
        std::puts("render thread fixtures passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
    return 0;
}
