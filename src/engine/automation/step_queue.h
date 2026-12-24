#pragma once

#include <deque>
#include <functional>
#include <optional>
#include <string>

namespace cse::automation {

// Failed ends a step like Done; a step that wraps another uses it to tell a failure that was already reported from
// a success.
enum class StepResult { Running, Done, Failed };

// The frame that runs a step: the engine's outer frame, or the VGUI frame, which injected input needs.
enum class Runner { Engine, Vgui };

// Marks survive a failure, so a script waiting for its mark still learns that the batch ended. They run in either
// frame.
constexpr char MarkVerb[] = "mark";

struct Step {
    std::string verb;
    Runner runner = Runner::Engine;
    // Steps that inject no input finish in the frame they start, so the next step may start in the same frame.
    bool instant = false;
    std::function<StepResult(int frame)> tick;
    // Calls of tick so far.
    int frame = 0;
};

// Whether a console command is a vgui_* or auto_* one, which enters the queue only when the console runs it. A step
// that runs such a command cannot report its result: that comes after the step's own.
bool WaitsInQueue(const std::string& command);

// How long a game has had nothing to do, for -automation-idle.
class IdleTimer {
public:
    // Something arrived: counting starts over.
    void Restart(double now) {
        m_since = now;
    }

    // True when the queue has been empty, and nothing has arrived, for "limit" seconds. Call it once a frame.
    bool Expired(double now, bool queueEmpty, double limit) {
        if (!m_since || !queueEmpty) {
            m_since = now;
        }
        return now - *m_since >= limit;
    }

private:
    std::optional<double> m_since;
};

// Runs automation steps in order, whichever frame each of them needs.
class StepQueue {
public:
    // "report" prints the queue's own lines and those given to Fail.
    explicit StepQueue(std::function<void(const std::string&)> report);

    // Called after Cancel dropped steps, which may have been holding input.
    void SetCancelHandler(std::function<void()> handler);

    // Once per outer engine frame. Every line of one inbox batch or console input is queued within one frame.
    void BeginFrame();

    void Enqueue(Step step);

    // Reports a failure and skips the commands queued after it, which were written expecting it to succeed. Behind
    // queued steps, the failure waits for its turn.
    void Fail(const std::string& line);
    void Fail(std::function<void()> print);

    // Runs steps until the frame has done its work or a step needs the other runner.
    void Run(Runner runner);

    void Cancel(const std::string& reason);
    bool Empty() const;

private:
    void SkipAfterFailure();
    void DropQueuedSteps();

    std::function<void(const std::string&)> m_report;
    std::function<void()> m_cancelHandler;
    std::deque<Step> m_steps;
    int m_frame = 0;
    // The frame in which a command failed to parse; the rest of that batch is skipped.
    int m_failedFrame = -1;
    // A step that is not instant finished; the next one starts in the next frame.
    bool m_frameEnded = false;
    bool m_running = false;
    // A running step failed; the steps queued after it are dropped once it finishes.
    bool m_failedWhileRunning = false;
};

} // namespace cse::automation
