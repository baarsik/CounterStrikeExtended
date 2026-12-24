// The order, failure, mark and cancel rules of the automation queue, and the JSON quoting of its results.
#include "json_text.h"
#include "step_queue.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {
using cse::automation::IdleTimer;
using cse::automation::JsonQuote;
using cse::automation::WaitsInQueue;
using cse::automation::Shortened;
using cse::automation::Runner;
using cse::automation::Step;
using cse::automation::StepQueue;
using cse::automation::StepResult;
using cse::automation::WholeCharacterBytes;

using Lines = std::vector<std::string>;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

// A queue whose steps and reports all write to one list.
struct Recorder {
    Lines lines;
    StepQueue queue{[this](const std::string& line) { lines.push_back(line); }};

    // Adds a step that runs for "frames" calls and then writes its verb.
    void Add(const std::string& verb, Runner runner, bool instant, int frames = 1) {
        queue.Enqueue(Step{verb, runner, instant, [this, verb, frames](int frame) {
            if (frame + 1 < frames) {
                return StepResult::Running;
            }
            lines.push_back(verb);
            return StepResult::Done;
        }});
    }

    void AddFailing(const std::string& verb, Runner runner) {
        queue.Enqueue(Step{verb, runner, false, [this, verb](int) {
            queue.Fail("fail " + verb);
            return StepResult::Done;
        }});
    }

    // One outer engine frame: the engine polls, then VGUI draws.
    void Frame() {
        queue.BeginFrame();
        queue.Run(Runner::Engine);
        queue.Run(Runner::Vgui);
    }
};

void TestOrder() {
    Recorder recorder;
    recorder.Add("a", Runner::Vgui, true);
    recorder.Add("b", Runner::Vgui, false, 2);
    recorder.Add("c", Runner::Vgui, true);
    recorder.Add("d", Runner::Engine, true);
    recorder.Frame();
    Require(recorder.lines == Lines{"a"}, "an instant step lets the next one start; a running step holds the queue");
    recorder.Frame();
    Require(recorder.lines == Lines{"a", "b"}, "a step that is not instant ends the frame");
    recorder.queue.Run(Runner::Vgui);
    Require(recorder.lines == Lines{"a", "b"}, "the frame stays ended until the next one begins");
    recorder.Frame();
    Require(recorder.lines == Lines{"a", "b", "c"}, "the engine part of this frame was over when its step came up");
    recorder.Frame();
    Require(recorder.lines == Lines{"a", "b", "c", "d"} && recorder.queue.Empty(), "every step ran once, in order");
}

void TestRunners() {
    Recorder recorder;
    recorder.Add("menu", Runner::Vgui, true);
    recorder.Add("engine", Runner::Engine, true);
    recorder.queue.BeginFrame();
    recorder.queue.Run(Runner::Engine);
    Require(recorder.lines.empty(), "an engine step does not overtake a VGUI step");
    recorder.queue.Run(Runner::Vgui);
    Require(recorder.lines == Lines{"menu"}, "the VGUI frame does not run an engine step");
    recorder.queue.Run(Runner::Engine);
    Require(recorder.lines == Lines{"menu", "engine"}, "the engine step runs when its turn comes");

    recorder.lines.clear();
    recorder.Add("engine", Runner::Engine, true);
    recorder.Add("menu", Runner::Vgui, true);
    recorder.queue.Run(Runner::Vgui);
    Require(recorder.lines.empty(), "a VGUI step does not overtake an engine step");
    recorder.queue.Run(Runner::Engine);
    recorder.queue.Run(Runner::Vgui);
    Require(recorder.lines == Lines{"engine", "menu"}, "both kinds keep their order");

    for (const Runner runner : {Runner::Engine, Runner::Vgui}) {
        recorder.lines.clear();
        recorder.Add("mark", Runner::Vgui, true);
        recorder.queue.Run(runner);
        Require(recorder.lines == Lines{"mark"}, "a mark runs in either frame");
    }
}

void TestFailingStep() {
    Recorder recorder;
    recorder.AddFailing("a", Runner::Engine);
    recorder.Add("b", Runner::Vgui, true);
    recorder.Add("c", Runner::Engine, true);
    recorder.Add("mark", Runner::Vgui, true);
    recorder.Frame();
    Require(recorder.lines == Lines{"fail a", "skipped 2 queued command(s) after the failure"},
        "a failing step skips the steps after it, whichever frame runs them");
    recorder.Frame();
    Require(recorder.lines.back() == "mark" && recorder.queue.Empty(), "a mark survives the failure");
}

void TestParseFailure() {
    Recorder recorder;
    recorder.queue.BeginFrame();
    recorder.queue.Fail("fail a");
    recorder.Add("b", Runner::Vgui, true);
    recorder.Add("mark", Runner::Vgui, true);
    Require(recorder.lines == Lines{"fail a", "skipped b after the failure"},
        "with nothing queued, a parse failure is reported at once and skips the rest of its frame");
    recorder.Frame();
    recorder.Add("c", Runner::Vgui, true);
    recorder.Frame();
    Require(recorder.lines == Lines{"fail a", "skipped b after the failure", "mark", "c"},
        "commands of the next frame run again");
}

void TestQueuedParseFailure() {
    Recorder recorder;
    recorder.Add("a", Runner::Vgui, false);
    recorder.queue.Fail([&recorder] { recorder.lines.push_back("printed by the caller"); });
    recorder.Add("b", Runner::Engine, true);
    recorder.Add("mark", Runner::Vgui, true);
    Require(recorder.lines.empty(), "a parse failure behind a queued step waits for its turn");
    recorder.Frame();
    recorder.queue.BeginFrame();
    recorder.queue.Run(Runner::Engine);
    Require(recorder.lines ==
            Lines{"a", "printed by the caller", "skipped 1 queued command(s) after the failure", "mark"},
        "it is then reported in either frame and skips what follows");
}

void TestCancel() {
    Recorder recorder;
    int released = 0;
    recorder.queue.SetCancelHandler([&released] { ++released; });
    recorder.queue.Cancel("nothing");
    Require(recorder.lines.empty() && released == 0, "cancelling an empty queue does nothing");
    recorder.Add("a", Runner::Vgui, false, 5);
    recorder.Add("mark", Runner::Vgui, true);
    recorder.Frame();
    recorder.queue.Cancel("a reason");
    Require(recorder.queue.Empty(), "cancel empties the queue, marks included");
    Require(recorder.lines == Lines{"cancelled 2 queued step(s): a reason"}, "cancel says what it dropped");
    Require(released == 1, "cancel lets the owner release held input");
}

void TestQueuedCommandNames() {
    for (const char* command : {"vgui_click Nothing", "  VGUI_Click x", "\t\"vgui_click\" x", "\"Vgui_dump\"",
                                "auto_run echo", " \"AUTO_window\" show", "vgui_click(x)"}) {
        Require(WaitsInQueue(command), command);
    }
    for (const char* command : {"echo vgui_click", "map de_dust2", "", "   ", "\"", "vgui", "vguix_click",
                                "_vgui_then_done 1", "say auto_ping"}) {
        Require(!WaitsInQueue(command), command);
    }
}

void TestIdleTimer() {
    constexpr double Limit = 5.0;
    IdleTimer timer;
    Require(!timer.Expired(100.0, true, Limit), "the time counts from the first check");
    Require(!timer.Expired(104.9, true, Limit), "not before the limit");
    Require(timer.Expired(105.0, true, Limit), "an empty queue for the limit is idle");

    timer.Restart(200.0);
    Require(!timer.Expired(204.0, true, Limit) && timer.Expired(205.0, true, Limit), "a batch restarts the count");

    timer.Restart(300.0);
    Require(!timer.Expired(330.0, false, Limit), "a game with queued work is not idle, however long it takes");
    Require(!timer.Expired(334.9, true, Limit), "the count starts when the work is done");
    Require(timer.Expired(335.0, true, Limit), "and runs for the whole limit");
}

void TestJson() {
    Require(JsonQuote("a\"b\\c\n\x01ż") == "\"a\\\"b\\\\c\\n\\u0001ż\"", "JSON escapes, with UTF-8 kept");
    Require(JsonQuote("\r\t") == "\"\\r\\t\"", "short escapes");
    Require(JsonQuote("abcdef", 3) == "\"abc...\"", "a limit cuts the text");
    Require(JsonQuote("aż", 2) == "\"a...\"", "a limit does not split a character");
    Require(WholeCharacterBytes("aż", 3) == 3 && WholeCharacterBytes("aż", 2) == 1, "a cut is between characters");
}

void TestShortened() {
    Require(Shortened("abcdef", 6) == "abcdef", "text that fits stays as it is");
    Require(Shortened("abcdefg", 6) == "abc...", "longer text ends in dots and keeps to the limit");
    Require(Shortened("abżdefg", 6) == "ab...", "the cut does not split a character");
}

}

int main() {
    TestOrder();
    TestRunners();
    TestFailingStep();
    TestParseFailure();
    TestQueuedParseFailure();
    TestCancel();
    TestQueuedCommandNames();
    TestIdleTimer();
    TestJson();
    TestShortened();
    return EXIT_SUCCESS;
}
