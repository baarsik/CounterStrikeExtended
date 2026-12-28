#include "join_watchdog.h"

#include "check.h"

#include <cmath>
#include <vector>

namespace {
namespace jw = cse::joinwatchdog;
using jw::Action;
using jw::Phase;
using jw::Stage;

constexpr double FrameSeconds = 1.0 / 60.0;
// Stalls end on a frame, and adding up frame times rounds.
constexpr double Tolerance = 2.0 * FrameSeconds;

// A joining client whose server answers every packet.
struct Client {
    jw::Watchdog watchdog;
    jw::Sample sample;

    Client() {
        sample.phase = Phase::Joining;
        Frame();
    }

    Action Frame(double seconds = FrameSeconds) {
        sample.time += seconds;
        sample.lastReceivedTime = sample.time;
        return watchdog.Update(sample);
    }

    // Runs until the watchdog acts, and returns the seconds until then, or a negative number if it does not act.
    double Wait(double limit, Action& action) {
        const double start = sample.time;
        while (sample.time - start < limit) {
            action = Frame();
            if (action != Action::None) {
                return sample.time - start;
            }
        }
        action = Action::None;
        return -1.0;
    }

    void ExpectStall(Action expected) {
        Action action = Action::None;
        const double seconds = Wait(2.0 * jw::kStallSeconds, action);
        REQUIRE(action == expected);
        REQUIRE(std::fabs(seconds - jw::kStallSeconds) < Tolerance);
    }

    void ExpectNothing(double seconds) {
        Action action = Action::None;
        REQUIRE(Wait(seconds, action) < 0.0);
    }

    // The connection that follows "retry"
    void ConnectAgain() {
        sample.phase = Phase::Connecting;
        REQUIRE(Frame() == Action::None);
        ExpectNothing(2.0 * jw::kStallSeconds);
        sample.phase = Phase::Joining;
        sample.progress = {};
        REQUIRE(Frame() == Action::None);
    }
};

// Each stage may take almost the whole window.
void TestNormalJoin() {
    constexpr double AlmostStalled = jw::kStallSeconds - 1.0;
    Client client;
    client.ExpectNothing(AlmostStalled);
    client.sample.progress.serverInfos = 1;
    client.sample.progress.stage = Stage::ResourceList;
    client.ExpectNothing(AlmostStalled);
    client.sample.progress.resourceLists = 1;
    client.sample.progress.stage = Stage::Spawn;
    client.ExpectNothing(AlmostStalled);
    client.sample.progress.stage = Stage::Entities;
    client.ExpectNothing(AlmostStalled);
    client.sample.phase = Phase::Idle;
    client.ExpectNothing(10.0 * jw::kStallSeconds);
    REQUIRE(client.watchdog.Attempts() == 0);
}

// Every way in which a transfer shows keeps the join alive for as long as it takes.
void TestSlowDownload() {
    using Step = void (*)(jw::Progress&, int);
    const std::vector<Step> steps = {
        [](jw::Progress& progress, int) { ++progress.receivedFragments[0]; },
        [](jw::Progress& progress, int) { ++progress.receivedFragments[1]; },
        [](jw::Progress& progress, int) { ++progress.sentFragments[0]; },
        [](jw::Progress& progress, int) { ++progress.sentFragments[1]; },
        [](jw::Progress& progress, int) { ++progress.completedTransfers; },
        [](jw::Progress& progress, int count) { progress.missingResources = 100 - count; },
    };
    constexpr double SecondsPerStep = 20.0;
    constexpr int StepCount = 50;
    for (const Step step : steps) {
        Client client;
        client.sample.progress.stage = Stage::Spawn;
        for (int count = 0; count < StepCount; ++count) {
            step(client.sample.progress, count);
            client.ExpectNothing(SecondsPerStep);
        }
        client.Frame();
        REQUIRE(client.watchdog.Attempts() == 0);
        Action action = Action::None;
        REQUIRE(client.Wait(jw::kStallSeconds, action) > 0.0);
        REQUIRE(action == Action::Reconnect);
    }
}

// Loading blocks the frame loop. Neither one long frame nor a series of them is a stall.
void TestSlowFrames() {
    constexpr double LoadSeconds = 300.0;
    Client client;
    REQUIRE(client.Frame(LoadSeconds) == Action::None);
    client.ExpectNothing(jw::kStallSeconds - 1.0);

    Client slow;
    constexpr int LongFrames = 100;
    for (int frame = 0; frame < LongFrames; ++frame) {
        REQUIRE(slow.Frame(5.0) == Action::None);
    }
    // A clock that steps back does not count either.
    REQUIRE(slow.Frame(-LoadSeconds) == Action::None);
    REQUIRE(slow.watchdog.Attempts() == 0);
}

// cl_timeout ends the connection to a server that sends nothing.
void TestSilentServer() {
    Client client;
    for (double silence = 0.0; silence < 4.0 * jw::kStallSeconds; silence += FrameSeconds) {
        client.sample.time += FrameSeconds;
        REQUIRE(client.watchdog.Update(client.sample) == Action::None);
    }
    Action action = Action::None;
    REQUIRE(client.Wait(jw::kStallSeconds, action) > jw::kStallSeconds - jw::kServerSilenceSeconds - Tolerance);
    REQUIRE(action == Action::RequestServerInfo);
}

void TestRepeatedRequest() {
    const struct {
        Stage stage;
        Action action;
    } requests[] = {
        {Stage::ServerInfo, Action::RequestServerInfo},
        {Stage::ResourceList, Action::RequestResourceList},
        {Stage::Spawn, Action::Reconnect},
        {Stage::Entities, Action::RequestEntities},
    };
    for (const auto& request : requests) {
        Client client;
        client.sample.progress.stage = request.stage;
        client.Frame();
        client.ExpectStall(request.action);
        // The request helped.
        ++client.sample.progress.completedTransfers;
        client.ExpectNothing(jw::kStallSeconds - 1.0);
        client.sample.phase = Phase::Idle;
        client.ExpectNothing(2.0 * jw::kStallSeconds);
    }
}

// A request that waits behind unacknowledged data would not reach the server.
void TestPendingRequest() {
    Client client;
    client.sample.requestPending = true;
    client.ExpectStall(Action::Reconnect);
}

// The attempts continue over the connection that the watchdog asked for.
void TestReconnect() {
    Client client;
    client.ExpectStall(Action::RequestServerInfo);
    client.ExpectStall(Action::Reconnect);
    client.ConnectAgain();
    REQUIRE(client.watchdog.Attempts() == 2);
    // Progress restarts the window but does not give attempts back.
    client.sample.progress.stage = Stage::Entities;
    client.Frame();
    REQUIRE(client.watchdog.Attempts() == 2);
    client.sample.phase = Phase::Idle;
    client.Frame();
    REQUIRE(client.watchdog.Attempts() == 0);
}

void TestRetriesExhausted() {
    Client client;
    client.ExpectStall(Action::RequestServerInfo);
    client.ExpectStall(Action::Reconnect);
    client.ConnectAgain();
    client.ExpectStall(Action::Reconnect);
    client.ConnectAgain();
    client.ExpectStall(Action::GiveUp);
}

// The player connects again, to the same or to another server.
void TestNewJoin() {
    Client client;
    client.ExpectStall(Action::RequestServerInfo);
    client.ConnectAgain();
    REQUIRE(client.watchdog.Attempts() == 0);
    client.ExpectStall(Action::RequestServerInfo);

    Client disconnected;
    disconnected.ExpectStall(Action::RequestServerInfo);
    disconnected.ExpectStall(Action::Reconnect);
    disconnected.sample.phase = Phase::Idle;
    disconnected.Frame();
    disconnected.ConnectAgain();
    REQUIRE(disconnected.watchdog.Attempts() == 0);
}

// A server that changes the map makes the client start over.
void TestRestart() {
    Client client;
    client.ExpectStall(Action::RequestServerInfo);
    client.ExpectNothing(jw::kStallSeconds - 1.0);
    client.watchdog.Reset();
    client.Frame();
    client.ExpectStall(Action::RequestServerInfo);
}

void TestIdle() {
    Client client;
    client.sample.phase = Phase::Idle;
    client.ExpectNothing(10.0 * jw::kStallSeconds);
}

constexpr Case Cases[] = {
    {"normal-join", TestNormalJoin}, {"slow-download", TestSlowDownload}, {"slow-frames", TestSlowFrames},
    {"silent-server", TestSilentServer}, {"repeated-request", TestRepeatedRequest},
    {"pending-request", TestPendingRequest}, {"reconnect", TestReconnect},
    {"retries-exhausted", TestRetriesExhausted}, {"new-join", TestNewJoin}, {"restart", TestRestart},
    {"idle", TestIdle},
};
} // namespace

int main(int argc, char** argv) {
    return RunCases(Cases, argc, argv);
}
