#include "client_command_history.h"
#include "command_send_schedule.h"
#include "crosshair_recovery.h"
#include "fixed_movement_commands.h"
#include "frame_limiter.h"
#include "goldsrc_frame_timing.h"
#include "regamedll_movement.h"
#include "trigger_camera_timing.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <vector>

namespace {
void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

void TestPredictionHistory() {
    constexpr int acknowledged = 100;
    constexpr int highFpsCommandsInFlight = 240;
    Require(CL_CanReplayCommands(acknowledged + highFpsCommandsInFlight, acknowledged),
        "240 commands in flight should fit");
    Require(CL_CommandHistoryIndex(acknowledged) != CL_CommandHistoryIndex(acknowledged + 64),
        "command history must not alias after 64 commands");
    Require(CL_CommandHistoryIndex(acknowledged) ==
            CL_CommandHistoryIndex(acknowledged + CL_COMMAND_HISTORY_SIZE),
        "the command history should wrap at its capacity");
    Require(!CL_CanReplayCommands(acknowledged + CL_COMMAND_HISTORY_SIZE - 2, acknowledged),
        "replay must stop before commands overwrite history it still needs");
}

void TestCrosshairRecovery() {
    constexpr double referenceStep = 0.01;
    float baselineDistance = 15.0f;
    double baselineAlpha = 120.0;
    RecoverCrosshair(baselineDistance, baselineAlpha, referenceStep);
    Require(std::abs(baselineDistance - (15.0 - (0.013 * 15.0 + 0.1))) < 0.000001,
        "100 FPS crosshair distance must match the legacy step");
    Require(baselineAlpha == 122.0, "100 FPS alpha must match the legacy step");

    for (int steps : {1, 2, 10}) {
        float distance = 15.0f;
        double alpha = 120.0;
        for (int i = 0; i < steps; ++i) {
            RecoverCrosshair(distance, alpha, referenceStep / steps);
        }
        Require(std::abs(distance - baselineDistance) < 0.00001, "gap should recover by elapsed time");
        Require(std::abs(alpha - baselineAlpha) < 0.00001, "alpha should retain fractional recovery");
    }
    RecoverCrosshair(baselineDistance, baselineAlpha, 0.0);
    Require(baselineAlpha == 122.0, "zero-time redraw should not advance recovery");
}

void TestStaminaAndCamera() {
    constexpr double staminaRetention = 0.85;
    Require(CseFrameRetention(staminaRetention, 0.01) == staminaRetention,
        "a 10 ms command must keep the original stamina multiplier");
    Require(CseFrameRetention(staminaRetention, 0.0) == 1.0, "zero time must not apply stamina loss");
    double retention = 1.0;
    for (int i = 0; i < 10; ++i) {
        retention *= CseFrameRetention(staminaRetention, 0.001);
    }
    Require(std::abs(retention - staminaRetention) < 0.000001,
        "splitting a 10 ms step must preserve the amount of damping");

    for (int steps : {1, 2, 10}) {
        const float step = 0.01f / steps;
        float error = 90.0f;
        for (int i = 0; i < steps; ++i) {
            error -= error * TriggerCameraTurnRate(step) * step;
        }
        Require(std::abs(error - (90.0f - 90.0f * 0.4f * 0.01f)) < 0.00003f,
            "camera turning must agree with the 100 FPS step");
    }
}

void TestReGameDLLMovementNegotiation() {
    cse::ReGameDLLMovement movement;
    std::vector<std::string_view> commands;
    const auto sendCommand = [&](const char* command) {
        commands.emplace_back(command);
    };

    Require(movement.ConsumeReply("cl_pmove_version 1.0\n") && !movement.PredictionEnabled(),
        "an unsolicited movement version cannot activate prediction");
    for (const char* unsupported : {"", "0.9", "1", "1.0.1.1", "1.0;echo extra", "1.0\n", "256.0"}) {
        movement.Request(unsupported, sendCommand);
        Require(commands.empty(), "a server without a compatible pmove advertisement must receive no commands");
    }
    Require(movement.ConsumeReply("cl_pmove_version 1.0\n") && !movement.PredictionEnabled(),
        "an unsupported advertisement must not start waiting for a reply");

    movement.Request("1.0", sendCommand);
    Require(commands == std::vector<std::string_view>{"cl_pmove_version 255.255.255", "cl_pmove_version 1.0"},
        "request a clamped reply and select 1.0 in order");
    Require(!movement.PredictionEnabled(), "a server without a reply must use legacy prediction");
    for (const char* malformed : {"cl_pmove_version 1.0;echo extra\n", "cl_pmove_version 1.0\nextra\n",
                                 "cl_pmove_version 256.0\n", "cl_pmove_version 1.\n"}) {
        Require(!movement.ConsumeReply(malformed) && !movement.PredictionEnabled(),
            "malformed replies must go through the regular stufftext filter");
    }
    Require(movement.ConsumeReply("cl_pmove_version 1.0\n") && movement.PredictionEnabled(),
        "a supported reply enables ReGameDLL prediction");

    movement.Reset();
    Require(!movement.PredictionEnabled(), "reset must drop the active version");
    movement.Request("1.0", sendCommand);
    Require(movement.ConsumeReply("cl_pmove_version 0.9\n") && !movement.PredictionEnabled(),
        "an older server must use legacy prediction");

    movement.Request("2.0.1", sendCommand);
    Require(movement.ConsumeReply("cl_pmove_version 2.0.1\n") && movement.PredictionEnabled(),
        "a newer server can still predict the selected 1.0");

    movement.Request("1.0", sendCommand);
    movement.Reset();
    Require(movement.ConsumeReply("cl_pmove_version 1.0\n") && !movement.PredictionEnabled(),
        "reset must discard an outstanding request");
}

int CountFixedCommands(double framesPerSecond, double seconds, int* busiestFrame, int* idleFrames) {
    cse::FixedMovementClock clock;
    const double frameSeconds = 1.0 / framesPerSecond;
    const int frames = static_cast<int>(seconds * framesPerSecond + 0.5);
    int total = 0;
    *busiestFrame = 0;
    *idleFrames = 0;
    for (int frame = 0; frame < frames; ++frame) {
        const int due = clock.Advance(frameSeconds);
        Require(clock.Remainder() >= 0.0 && clock.Remainder() < cse::FixedMovementCommandSeconds,
            "the fixed movement remainder should stay below one command");
        total += due;
        *busiestFrame = std::max(*busiestFrame, due);
        if (due == 0) {
            ++*idleFrames;
        }
    }
    return total;
}

void TestFixedMovementClock() {
    constexpr double seconds = 10.0;
    constexpr int expectedCommands = 1000;
    constexpr int roundingAllowance = 1;
    struct RateCase {
        double framesPerSecond;
        int busiestFrame;
        int idleFrames;
    };
    // Frames shorter than a command leave idle frames; longer frames send up to two commands.
    const RateCase cases[] = {
        {60.0, 2, 0},
        {144.0, 1, 440},
        {300.0, 1, 2000},
        {1000.0, 1, 9000},
    };
    for (const RateCase& rate : cases) {
        int busiestFrame = 0;
        int idleFrames = 0;
        const int commands = CountFixedCommands(rate.framesPerSecond, seconds, &busiestFrame, &idleFrames);
        Require(std::abs(commands - expectedCommands) <= roundingAllowance,
            "every frame rate should send 100 movement commands per second");
        Require(busiestFrame == rate.busiestFrame, "unexpected number of commands in one frame");
        Require(std::abs(idleFrames - rate.idleFrames) <= roundingAllowance, "unexpected number of idle frames");
    }

    int busiestFrame = 0;
    int idleFrames = 0;
    const int hundredFps = CountFixedCommands(100.0, seconds, &busiestFrame, &idleFrames);
    Require(std::abs(hundredFps - expectedCommands) <= roundingAllowance && busiestFrame <= 2,
        "100 FPS should send about one command per frame");

    cse::FixedMovementClock hitch;
    constexpr double longHitchSeconds = 1.0;
    Require(hitch.Advance(longHitchSeconds) == cse::FixedMovementClock::MaximumCommandsPerFrame,
        "a long hitch should send at most one frame-time clamp of commands");
    Require(hitch.Remainder() == 0.0, "a long hitch should not leave a backlog");
}

usercmd_t FrameInput(unsigned short buttons, float yaw) {
    usercmd_t frame{};
    frame.buttons = buttons;
    frame.viewangles[1] = yaw;
    frame.forwardmove = 250.0f;
    return frame;
}

void TestFixedMovementInput() {
    cse::FixedMovementInput input;
    constexpr double sampleSeconds = 0.001;

    // A scroll-wheel jump lasts one frame; the command sent later must still carry it.
    input.Sample(FrameInput(IN_JUMP, 0.0f), sampleSeconds);
    input.Sample(FrameInput(0, 10.0f), sampleSeconds);
    usercmd_t command = input.TakeCommand();
    Require(command.msec == cse::FixedMovementCommandMilliseconds, "fixed commands should last 10 ms");
    Require((command.buttons & IN_JUMP) != 0, "a jump between two commands should not be lost");
    Require(command.viewangles[1] == 10.0f, "movement should use the newest view angles");

    // A second command due in the same frame repeats only what is still held.
    command = input.TakeCommand();
    Require((command.buttons & IN_JUMP) == 0, "a released jump should not repeat");

    // A click fires at the angles of the frame where it went down.
    constexpr unsigned char weaponSlot = 3;
    usercmd_t click = FrameInput(IN_ATTACK, 20.0f);
    click.weaponselect = weaponSlot;
    input.Sample(click, sampleSeconds);
    input.Sample(FrameInput(IN_ATTACK, 35.0f), sampleSeconds);
    command = input.TakeCommand();
    Require((command.buttons & IN_ATTACK) != 0 && command.viewangles[1] == 20.0f,
        "a new click should use the angles where it was pressed");
    Require(command.weaponselect == weaponSlot, "a weapon selection should reach the next command");

    input.Sample(FrameInput(IN_ATTACK, 40.0f), sampleSeconds);
    command = input.TakeCommand();
    Require(command.viewangles[1] == 40.0f, "held fire should follow the view");
    Require(command.weaponselect == 0 && command.impulse == 0, "one-shot selections should be sent once");

    // Releasing and pressing again between two commands is a new click at the new angles.
    input.Sample(FrameInput(0, 50.0f), sampleSeconds);
    input.Sample(FrameInput(IN_ATTACK, 60.0f), sampleSeconds);
    input.Sample(FrameInput(IN_ATTACK, 70.0f), sampleSeconds);
    command = input.TakeCommand();
    Require(command.viewangles[1] == 60.0f, "a click after a release should use its own angles");

    usercmd_t impulseFrame = FrameInput(IN_JUMP, 80.0f);
    constexpr unsigned char sprayImpulse = 201;
    impulseFrame.impulse = sprayImpulse;
    input.Sample(impulseFrame, sampleSeconds);
    input.Reset();
    command = input.TakeCommand();
    Require(command.buttons == 0 && command.impulse == 0 && command.forwardmove == 0.0f,
        "reset should drop pending input");

    // A movement key tapped between two commands still moves the player for the time it was held.
    constexpr float fullSpeed = 250.0f;
    constexpr double tapSeconds = 0.004;
    constexpr double releasedSeconds = 0.006;
    usercmd_t released = FrameInput(0, 90.0f);
    released.forwardmove = 0.0f;
    input.Sample(FrameInput(0, 90.0f), tapSeconds);
    input.Sample(released, releasedSeconds);
    command = input.TakeCommand();
    constexpr float tapMovement = static_cast<float>(fullSpeed * tapSeconds / (tapSeconds + releasedSeconds));
    constexpr float movementTolerance = 0.001f;
    Require(std::abs(command.forwardmove - tapMovement) < movementTolerance,
        "a movement tap between two commands should not be lost");

    // A later command due in the same frame keeps the newest movement.
    command = input.TakeCommand();
    Require(command.forwardmove == 0.0f, "a released movement key should not repeat");
}

void TestFixedMovementWait() {
    cse::FixedMovementWait wait;
    constexpr unsigned int sentBeforeWait = 7;

    wait.Begin(false, sentBeforeWait);
    Require(!wait.Holds(false, sentBeforeWait), "a wait without fixed-rate movement should last one frame");

    wait.Begin(true, sentBeforeWait);
    Require(wait.Holds(true, sentBeforeWait), "a wait should hold until a command is sent");
    Require(wait.Holds(true, sentBeforeWait), "frames without a command should keep holding");
    Require(!wait.Holds(true, sentBeforeWait + 1), "a sent command should end the wait");
    Require(!wait.Holds(true, sentBeforeWait), "an ended wait should not hold again");

    wait.Begin(true, sentBeforeWait);
    Require(!wait.Holds(false, sentBeforeWait), "stopping fixed-rate movement should end the wait");

    wait.Begin(true, sentBeforeWait);
    wait.Reset();
    Require(!wait.Holds(true, sentBeforeWait), "reset should end the wait");
}

// Replays a "+jump; wait" scroll-wheel bind in the engine's frame order: the command buffer runs, then the frame's
// input is sampled and any due fixed-rate commands are sent. Returns the jump bit of each command sent.
std::vector<bool> ScrollJumpCommands(double framesPerSecond, int wheelTicks, bool commandLongWait) {
    constexpr int framesToRun = 200;
    const double frameSeconds = 1.0 / framesPerSecond;
    cse::FixedMovementClock clock;
    cse::FixedMovementInput input;
    cse::FixedMovementWait wait;
    unsigned int commandsSent = 0;
    // Each wheel tick queues "+jump; wait" for the press and "-jump; wait" for the release.
    int pendingActions = wheelTicks * 2;
    bool jumpHeld = false;
    std::vector<bool> jumps;
    for (int frame = 0; frame < framesToRun; ++frame) {
        if (pendingActions > 0 && !(commandLongWait && wait.Holds(true, commandsSent))) {
            jumpHeld = !jumpHeld;
            --pendingActions;
            wait.Begin(commandLongWait, commandsSent);
        }
        input.Sample(FrameInput(jumpHeld ? IN_JUMP : 0, 0.0f), frameSeconds);
        const int due = clock.Advance(frameSeconds);
        for (int command = 0; command < due; ++command) {
            jumps.push_back((input.TakeCommand().buttons & IN_JUMP) != 0);
            ++commandsSent;
        }
    }
    return jumps;
}

int CountJumpPresses(const std::vector<bool>& jumps) {
    int presses = 0;
    bool previous = false;
    for (const bool jump : jumps) {
        if (jump && !previous) {
            ++presses;
        }
        previous = jump;
    }
    return presses;
}

void TestScrollJumpWait() {
    constexpr int wheelTicks = 3;
    const std::vector<bool> stock = ScrollJumpCommands(100.0, wheelTicks, false);
    const std::vector<bool> alternating = {true, false, true, false, true, false};
    Require(std::equal(alternating.begin(), alternating.end(), stock.begin()),
        "at 100 FPS each wheel tick should press in one command and release in the next");

    const double highFrameRates[] = {144.0, 300.0, 1000.0};
    for (const double framesPerSecond : highFrameRates) {
        const std::vector<bool> merged = ScrollJumpCommands(framesPerSecond, wheelTicks, false);
        Require(CountJumpPresses(merged) < wheelTicks, "a frame-long wait should merge quick wheel ticks");

        const std::vector<bool> fixed = ScrollJumpCommands(framesPerSecond, wheelTicks, true);
        Require(std::equal(alternating.begin(), alternating.end(), fixed.begin()),
            "a command-long wait should send wheel ticks as they are sent at 100 FPS");
    }
}

struct CommandTraffic {
    int commands = 0;
    int packets = 0;
};

// Runs the client's frame loop: commands fall due every 10 ms, the last one due in a frame may leave in a packet, and
// a command that has to wait shares the next packet. Every other frame is longer and the ones between are shorter.
CommandTraffic SimulateCommandTraffic(double framesPerSecond, double frameJitter, double uptime,
    float packetsPerSecond) {
    constexpr double simulatedSeconds = 60.0;
    cse::FixedMovementClock clock;
    CommandTraffic traffic;
    double now = uptime;
    double nextPacket = now;
    bool longFrame = true;
    while (now < uptime + simulatedSeconds) {
        const double frame = (1.0 + (longFrame ? frameJitter : -frameJitter)) / framesPerSecond;
        longFrame = !longFrame;
        now += frame;
        const int due = clock.Advance(frame);
        traffic.commands += due;
        if (due > 0 && now >= nextPacket) {
            nextPacket = cse::NextCommandSendTime(nextPacket, now, packetsPerSecond);
            ++traffic.packets;
        }
    }
    return traffic;
}

void TestCommandsLeaveOnTime() {
    constexpr float defaultCommandRate = 101.0f;
    constexpr double frameJitter = 0.02;
    // The schedule may need a few packets to settle after connecting.
    constexpr int settlingCommands = 5;
    for (double framesPerSecond : {100.0, 144.0, 165.0, 240.0, 360.0, 500.0, 1000.0}) {
        for (double uptime : {60.0, 3600.0, 14400.0, 86400.0}) {
            const CommandTraffic traffic =
                SimulateCommandTraffic(framesPerSecond, frameJitter, uptime, defaultCommandRate);
            if (traffic.commands - traffic.packets > settlingCommands) {
                std::fprintf(stderr, "%.0f FPS, %.0f s uptime: %d of %d commands waited for a later packet\n",
                    framesPerSecond, uptime, traffic.commands - traffic.packets, traffic.commands);
                Require(false, "cl_cmdrate 101 should send every 100 Hz command in its own packet");
            }
        }
    }
}

void TestLowCommandRateIsKept() {
    constexpr double simulatedSeconds = 60.0;
    constexpr double tolerance = 0.02;
    for (double framesPerSecond : {100.0, 144.0, 360.0}) {
        for (float commandRate : {30.0f, 60.0f}) {
            const CommandTraffic traffic = SimulateCommandTraffic(framesPerSecond, 0.0, 60.0, commandRate);
            const double sent = traffic.packets / simulatedSeconds;
            Require(sent <= commandRate * (1.0 + tolerance), "packets must not exceed cl_cmdrate");
            Require(sent >= commandRate * (1.0 - tolerance), "packets should reach cl_cmdrate on average");
        }
    }
}

void TestStallDoesNotBurst() {
    constexpr float commandRate = 50.0f;
    constexpr double interval = 1.0 / commandRate;
    constexpr double scheduled = 100.0;
    constexpr double stalledUntil = 105.0;
    const double first = cse::NextCommandSendTime(scheduled, stalledUntil, commandRate);
    const double second = cse::NextCommandSendTime(first, first, commandRate);
    Require(first >= stalledUntil, "a stall should not leave packets due in the past");
    Require(second >= stalledUntil + interval * 0.999, "a stall should allow at most one early packet");
    Require(cse::NextCommandSendTime(scheduled, stalledUntil, 0.0f) == stalledUntil, "no rate should mean no wait");
}

void TestUnthrottledSendsDoNotRunAhead() {
    // A local game sends every command, whatever the schedule says.
    constexpr float commandRate = 30.0f;
    constexpr double interval = 1.0 / commandRate;
    constexpr int commands = 1000;
    double now = 100.0;
    double nextPacket = now;
    for (int command = 0; command < commands; ++command) {
        now += cse::FixedMovementCommandSeconds;
        nextPacket = cse::NextCommandSendTime(nextPacket, now, commandRate);
    }
    Require(nextPacket <= now + interval * 1.001, "the next packet should be due within one interval");
}

void TestFixedMovementView() {
    constexpr double previous = 1.00;
    constexpr double newest = 1.01;
    constexpr float tolerance = 0.0001f;
    Require(std::abs(cse::FixedMovementViewFraction(previous, newest, newest) - 1.0f) < tolerance,
        "the view should sit on the newest command when it is sent");
    Require(std::abs(cse::FixedMovementViewFraction(previous, newest, 1.015) - 1.5f) < tolerance,
        "the view should extrapolate halfway to the next command");
    Require(cse::FixedMovementViewFraction(previous, newest, 2.0) == 2.0f,
        "a long stall should not fling the view");
    Require(cse::FixedMovementViewFraction(newest, newest, 2.0) == 1.0f,
        "commands at the same time should show the newest one");
    Require(cse::FixedMovementViewFraction(previous - 1.0, newest, 1.015) == 1.0f,
        "commands that are not consecutive fixed steps should not extrapolate");
}

void TestFrameLimiter() {
    namespace limiter = cse::frame_limiter;
    constexpr double tolerance = 1e-12;
    constexpr double interval = 1.0 / 100.5;
    constexpr double lateness = 0.001;
    constexpr double partialElapsed = 0.004;
    constexpr double halfSpeed = 0.5;
    constexpr double waitAboveMargin = 0.005;
    Require(limiter::RemainingSeconds(interval, interval, 1.0) == 0.0, "a due frame should not wait");
    Require(limiter::RemainingSeconds(interval, interval + lateness, 1.0) == 0.0, "a late frame should not wait");
    Require(std::fabs(limiter::RemainingSeconds(interval, partialElapsed, 1.0) - (interval - partialElapsed))
            < tolerance,
        "the wait should be the rest of the frame interval");
    Require(std::fabs(limiter::RemainingSeconds(halfSpeed * interval, 0.0, halfSpeed) - interval) < tolerance,
        "scaled game time should convert back to real seconds");
    Require(limiter::RemainingSeconds(interval, 0.0, 0.0) == 0.0, "a zero time scale should not wait");
    Require(limiter::RemainingSeconds(interval, 0.0, -1.0) == 0.0, "a negative time scale should not wait");
    Require(limiter::RemainingSeconds(std::nan(""), 0.0, 1.0) == 0.0, "an invalid interval should not wait");

    Require(limiter::SleepSeconds(0.0) == 0.0, "no wait should not sleep");
    Require(limiter::SleepSeconds(limiter::SpinMarginSeconds) == 0.0, "the spin margin alone should not sleep");
    Require(std::fabs(limiter::SleepSeconds(waitAboveMargin) - (waitAboveMargin - limiter::SpinMarginSeconds))
            < tolerance,
        "the sleep should stop the spin margin before the frame is due");
    Require(limiter::SleepSeconds(1.0) == limiter::MaximumSleepSeconds, "one sleep should be bounded");
    Require(limiter::SleepSeconds(std::nan("")) == 0.0, "an invalid wait should not sleep");
}

} // namespace

int main() {
    TestPredictionHistory();
    TestFixedMovementClock();
    TestCommandsLeaveOnTime();
    TestLowCommandRateIsKept();
    TestStallDoesNotBurst();
    TestUnthrottledSendsDoNotRunAhead();
    TestFrameLimiter();
    TestFixedMovementInput();
    TestFixedMovementView();
    TestFixedMovementWait();
    TestScrollJumpWait();
    TestCrosshairRecovery();
    TestStaminaAndCamera();
    TestReGameDLLMovementNegotiation();
}
