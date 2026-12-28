#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace cse {
namespace render {

// Runs renderer work in the order it was posted, on one thread of its own. Before Start and after Stop the same calls
// run the work at once on the calling thread, so callers need no separate single-threaded path.
//
// One owner thread makes every call except Fail. Work may itself use Post, Run, Wait and Drain: nested work runs
// immediately, and waiting returns at once.
class RenderThread {
public:
    using Work = std::function<void()>;
    // Identifies posted work. Work completes in ticket order, and zero names no work.
    using Ticket = std::uint64_t;

    // Posting waits once this much work is queued. A frame posts far less, so this only bounds the queue when the
    // owner posts without pacing itself.
    static constexpr std::size_t kMaximumQueuedWork = 256;

    RenderThread();
    // Stops the thread.
    ~RenderThread();
    RenderThread(const RenderThread&) = delete;
    RenderThread& operator=(const RenderThread&) = delete;

    // False when the thread cannot be created; work then keeps running on the calling thread.
    bool Start();
    // Completes the queued work, ends the thread and forgets a failure.
    void Stop();
    bool Started() const;

    // An exception thrown by work on the thread becomes a failure, since nobody waits for the work. Work that runs
    // at once throws to the caller.
    Ticket Post(Work work);
    // Waits for the work and everything before it, and rethrows what the work threw. False when an earlier failure
    // kept the work from running.
    bool Run(const Work& work);
    // On Windows, every wait answers messages that other threads send to the owner's windows. A window procedure must
    // not wait for the render thread then: the work may be the sender, which continues only after the answer.
    void Wait(Ticket ticket);
    // Waits for all posted work.
    void Drain();

    // Called by work. The first failure is kept, and posted work after it is dropped without running. Work that runs at
    // once on the calling thread is never dropped, so there the caller checks Failed.
    void Fail(const std::string& reason);
    // True after a failure, whose reason replaces the text.
    bool Failed(std::string& reason) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
}
