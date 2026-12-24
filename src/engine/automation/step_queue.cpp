#include "step_queue.h"

#include <cstddef>
#include <string_view>
#include <utility>

namespace cse::automation {
namespace {

// A failure to parse that waits for its turn.
constexpr char FailVerb[] = "fail";

bool RunsInEitherFrame(const Step& step) {
    return step.verb == MarkVerb || step.verb == FailVerb;
}

// Command names are ASCII and the console ignores their case.
bool StartsWithName(const std::string& text, std::size_t position, std::string_view prefix) {
    if (text.size() - position < prefix.size()) {
        return false;
    }
    for (const char expected : prefix) {
        char character = text[position++];
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
        if (character != expected) {
            return false;
        }
    }
    return true;
}

} // namespace

bool WaitsInQueue(const std::string& command) {
    // The name as the console reads it: without the spaces before it, and without quotes around it.
    std::size_t start = 0;
    while (start < command.size() && static_cast<unsigned char>(command[start]) <= ' ') {
        ++start;
    }
    if (start < command.size() && command[start] == '"') {
        ++start;
    }
    return StartsWithName(command, start, "vgui_") || StartsWithName(command, start, "auto_");
}

StepQueue::StepQueue(std::function<void(const std::string&)> report) : m_report(std::move(report)) {
}

void StepQueue::SetCancelHandler(std::function<void()> handler) {
    m_cancelHandler = std::move(handler);
}

void StepQueue::BeginFrame() {
    ++m_frame;
    m_frameEnded = false;
}

void StepQueue::Enqueue(Step step) {
    if (m_failedFrame == m_frame && step.verb != MarkVerb) {
        m_report("skipped " + step.verb + " after the failure");
        return;
    }
    m_steps.push_back(std::move(step));
}

void StepQueue::Fail(const std::string& line) {
    Fail([this, line] { m_report(line); });
}

void StepQueue::Fail(std::function<void()> print) {
    if (m_running || m_steps.empty()) {
        print();
        SkipAfterFailure();
        return;
    }
    // Earlier commands are still queued, so the failure is reported in its turn, after their results.
    Enqueue(Step{FailVerb, Runner::Engine, true, [this, print = std::move(print)](int) {
        print();
        SkipAfterFailure();
        return StepResult::Done;
    }});
}

void StepQueue::Run(Runner runner) {
    while (!m_steps.empty() && !m_frameEnded) {
        Step& step = m_steps.front();
        if (step.runner != runner && !RunsInEitherFrame(step)) {
            return;
        }
        const bool instant = step.instant;
        m_running = true;
        const StepResult result = step.tick(step.frame++);
        m_running = false;
        if (result == StepResult::Running) {
            return;
        }
        m_steps.pop_front();
        if (m_failedWhileRunning) {
            m_failedWhileRunning = false;
            DropQueuedSteps();
        }
        m_frameEnded = !instant;
    }
}

void StepQueue::Cancel(const std::string& reason) {
    if (m_steps.empty()) {
        return;
    }
    m_report("cancelled " + std::to_string(m_steps.size()) + " queued step(s): " + reason);
    m_steps.clear();
    if (m_cancelHandler) {
        m_cancelHandler();
    }
}

bool StepQueue::Empty() const {
    return m_steps.empty();
}

void StepQueue::SkipAfterFailure() {
    if (m_running) {
        // The failing step is at the front of the queue and still running; drop the rest when it ends.
        m_failedWhileRunning = true;
        return;
    }
    // A command that failed to parse skips the lines after it; the lines before it do not depend on it.
    m_failedFrame = m_frame;
}

void StepQueue::DropQueuedSteps() {
    std::size_t skipped = 0;
    for (auto step = m_steps.begin(); step != m_steps.end();) {
        if (step->verb == MarkVerb) {
            ++step;
            continue;
        }
        step = m_steps.erase(step);
        ++skipped;
    }
    if (skipped > 0) {
        m_report("skipped " + std::to_string(skipped) + " queued command(s) after the failure");
    }
}

} // namespace cse::automation
