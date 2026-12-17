#include "entity_interpolation_policy.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
namespace ip = cse::interpolation;

constexpr float Tolerance = 1.0e-4f;
// Positions summed from several float terms, such as a curve sample or a coast over many seconds of target time.
constexpr float PositionTolerance = 1.0e-3f;
// Positions that settle by exponential decay, a few time constants in.
constexpr float SettledTolerance = 0.01f;
// Finite-difference step in seconds for velocities, and the slack those estimates need in units per second.
constexpr float DerivativeStep = 1.0e-4f;
constexpr float DerivativeTolerance = 0.5f;
constexpr int CurveSteps = 64;
constexpr float SnapshotInterval = 0.01f;
constexpr float RunSpeed = 250.0f;
// The engine's position history ring (HISTORY_MAX and HISTORY_MASK in cl_entity.h).
constexpr int HistorySize = 64;
constexpr int HistoryMask = HistorySize - 1;

void Require(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "FAILED line %d: %s\n", line, expression);
        std::exit(1);
    }
}

#define REQUIRE(expression) Require(static_cast<bool>(expression), #expression, __LINE__)

bool Near(float actual, float expected, float tolerance = Tolerance) {
    return std::fabs(actual - expected) <= tolerance;
}

ip::Sample At(float time, float x, float y = 0.0f, float yaw = 0.0f) {
    ip::Sample sample;
    sample.time = time;
    sample.origin = {x, y, 0.0f};
    sample.angles = {0.0f, yaw, 0.0f};
    return sample;
}

ip::Sample Rising(float time, float z) {
    ip::Sample sample;
    sample.time = time;
    sample.origin = {0.0f, 0.0f, z};
    return sample;
}

// The window the engine's history search picks from samples in time order (CL_FindInterpolationUpdates).
ip::Window WindowAt(const std::vector<ip::Sample>& samples, float target) {
    ip::Window window;
    if (samples.empty()) {
        return window;
    }
    std::size_t newer = samples.size() - 1;
    if (samples.back().time >= target) {
        newer = 0;
        while (samples[newer].time < target) {
            ++newer;
        }
    }
    if (newer == 0) {
        window.older = samples.front();
        window.newer = samples.front();
        return window;
    }
    const std::size_t older = newer - 1;
    window.older = samples[older];
    window.newer = samples[newer];
    if (older > 0) {
        window.before = samples[older - 1];
        window.hasBefore = true;
    }
    if (newer + 1 < samples.size()) {
        window.after = samples[newer + 1];
        window.hasAfter = true;
    }
    return window;
}

// The classic CL_PureOrigin path: straight segments, up to 20% of an interval past the newest snapshot, then frozen.
float ClassicX(const std::vector<ip::Sample>& samples, float target) {
    constexpr float ClassicMaximumFraction = 1.2f;
    const ip::Window window = WindowAt(samples, target);
    const float interval = window.newer.time - window.older.time;
    if (!(interval > 0.0f)) {
        return window.newer.origin[0];
    }
    const float fraction = std::fmin(ClassicMaximumFraction, std::fmax(0.0f, (target - window.older.time) / interval));
    return window.older.origin[0] + (window.newer.origin[0] - window.older.origin[0]) * fraction;
}

void TestStraight() {
    // Constant velocity stays a straight line, even with uneven spacing such as a lost snapshot.
    const std::vector<ip::Sample> samples = {At(0.00f, 0.0f), At(0.01f, 2.5f), At(0.03f, 7.5f), At(0.04f, 10.0f)};
    for (int step = 0; step <= CurveSteps; ++step) {
        const float target = 0.01f + 0.02f * static_cast<float>(step) / CurveSteps;
        const ip::Pose pose = ip::Evaluate(WindowAt(samples, target), target);
        REQUIRE(Near(pose.origin[0], RunSpeed * target, PositionTolerance));
    }
}

void TestThroughSnapshots() {
    const std::vector<ip::Sample> samples = {At(0.0f, 0.0f, 3.0f), At(0.01f, 4.0f, -2.0f), At(0.02f, 5.0f, 8.0f),
        At(0.035f, 1.0f, 8.0f), At(0.045f, -6.0f, 0.0f)};
    for (std::size_t index = 1; index + 1 < samples.size(); ++index) {
        const ip::Pose pose = ip::Evaluate(WindowAt(samples, samples[index].time), samples[index].time);
        REQUIRE(Near(pose.origin[0], samples[index].origin[0]));
        REQUIRE(Near(pose.origin[1], samples[index].origin[1]));
    }
}

void TestNoOvershoot() {
    // A stop, a reversal and a sharp acceleration: every axis stays between its segment endpoints.
    const std::vector<ip::Sample> samples = {At(0.0f, 0.0f, 0.0f), At(0.01f, 2.5f, 10.0f), At(0.02f, 5.0f, 0.0f),
        At(0.03f, 5.0f, -1.0f), At(0.05f, 5.0f, 40.0f), At(0.06f, 3.0f, 41.0f), At(0.07f, 0.0f, 41.0f)};
    for (std::size_t newer = 1; newer < samples.size(); ++newer) {
        const ip::Sample& a = samples[newer - 1];
        const ip::Sample& b = samples[newer];
        for (int step = 0; step <= CurveSteps; ++step) {
            const float target = a.time + (b.time - a.time) * static_cast<float>(step) / CurveSteps;
            const ip::Pose pose = ip::Evaluate(WindowAt(samples, target), target);
            for (int axis = 0; axis < 2; ++axis) {
                REQUIRE(pose.origin[axis] >= std::fmin(a.origin[axis], b.origin[axis]) - Tolerance);
                REQUIRE(pose.origin[axis] <= std::fmax(a.origin[axis], b.origin[axis]) + Tolerance);
            }
        }
    }
}

void TestContinuousVelocity() {
    // Accelerating snapshots: the slope on either side of a snapshot matches, unlike straight segments.
    std::vector<ip::Sample> samples;
    for (int index = 0; index < 6; ++index) {
        const float time = SnapshotInterval * static_cast<float>(index);
        samples.push_back(At(time, 1000.0f * time * time));
    }
    constexpr float Step = DerivativeStep;
    const float joint = samples[3].time;
    const float left = (ip::Evaluate(WindowAt(samples, joint), joint).origin[0]
        - ip::Evaluate(WindowAt(samples, joint - Step), joint - Step).origin[0]) / Step;
    const float right = (ip::Evaluate(WindowAt(samples, joint + Step), joint + Step).origin[0]
        - ip::Evaluate(WindowAt(samples, joint), joint).origin[0]) / Step;
    REQUIRE(Near(left, right, DerivativeTolerance));
    // Straight segments change slope by the acceleration times one interval, 20 u/s here: far beyond the slack.
    constexpr float ClassicSlopeChange = 5.0f;
    const float classicLeft = (ClassicX(samples, joint) - ClassicX(samples, joint - Step)) / Step;
    const float classicRight = (ClassicX(samples, joint + Step) - ClassicX(samples, joint)) / Step;
    REQUIRE(std::fabs(classicRight - classicLeft) > ClassicSlopeChange);
}

void TestExtrapolation() {
    const std::vector<ip::Sample> samples = {At(0.0f, 0.0f, 0.0f, 10.0f), At(0.01f, 2.5f, 0.0f, 20.0f)};
    // Leaves the newest snapshot at the segment's velocity.
    constexpr float Step = DerivativeStep;
    // The coast decays from the first instant, so a finite step reads slightly below the segment velocity.
    constexpr float StartSpeedTolerance = 1.0f;
    const float start = ip::Evaluate(WindowAt(samples, 0.01f + Step), 0.01f + Step).origin[0];
    REQUIRE(Near((start - 2.5f) / Step, RunSpeed, StartSpeedTolerance));
    // Coasts no further than velocity times the time constant, and angles hold.
    const ip::Pose late = ip::Evaluate(WindowAt(samples, 10.0f), 10.0f);
    REQUIRE(Near(late.origin[0], 2.5f + RunSpeed * ip::kExtrapolationTimeConstant, PositionTolerance));
    REQUIRE(Near(late.angles[1], 20.0f));
    // Fast motion such as knockback coasts no further than the distance limit, along its own direction.
    const std::vector<ip::Sample> fast = {At(0.0f, 0.0f, 0.0f), At(0.01f, 6.0f, 8.0f)};
    const ip::Pose capped = ip::Evaluate(WindowAt(fast, 10.0f), 10.0f);
    const float coastX = capped.origin[0] - 6.0f;
    const float coastY = capped.origin[1] - 8.0f;
    REQUIRE(Near(std::sqrt(coastX * coastX + coastY * coastY), ip::kMaximumCoastDistance, PositionTolerance));
    REQUIRE(Near(coastX * 8.0f, coastY * 6.0f, PositionTolerance));
}

void TestLanding() {
    // A player falling at 600 u/s whose landing the history has not shown yet: the model moves down as far as the
    // classic path would, then holds instead of coasting into the floor.
    constexpr float FallSpeed = 600.0f;
    const std::vector<ip::Sample> samples = {
        Rising(0.0f, 0.0f), Rising(SnapshotInterval, -FallSpeed * SnapshotInterval)};
    const float newest = samples.back().origin[2];
    const float classicDrop = FallSpeed * ip::kVerticalExtrapolationShare * SnapshotInterval;
    constexpr float LateSeconds = 0.02f;
    const float late = SnapshotInterval + LateSeconds;
    REQUIRE(Near(ip::Evaluate(WindowAt(samples, late), late).origin[2], newest - classicDrop, PositionTolerance));
    // Before that limit it follows the fall at full speed.
    const float early = SnapshotInterval + SnapshotInterval * ip::kVerticalExtrapolationShare / 2.0f;
    REQUIRE(Near(ip::Evaluate(WindowAt(samples, early), early).origin[2], newest - classicDrop / 2.0f,
        PositionTolerance));
}

void TestHistoryRing() {
    // Snapshots 10 ms apart in the engine's ring, wrapped so the newest sits at slot 2 and the oldest kept at 3.
    std::array<ip::Sample, HistorySize> ring{};
    constexpr int Head = 2;
    for (int age = 0; age < HistorySize; ++age) {
        const float time = 1.0f - SnapshotInterval * static_cast<float>(age);
        ring[(Head - age) & HistoryMask] = At(time, time * RunSpeed);
    }
    auto sampleAt = [&ring](int index) { return ring[index]; };

    // Across the wrap: older at slot 0, before at slot 63, after at the head.
    ip::Window window = ip::HistoryWindow(1, 0, Head, HistoryMask, sampleAt);
    REQUIRE(window.hasBefore && Near(window.before.time, ring[HistoryMask].time));
    REQUIRE(window.hasAfter && Near(window.after.time, ring[Head].time));

    // The slot after the head holds the oldest snapshot, never a newer one, even when its time is later, as it is
    // when the server clock restarted below the times still in the ring.
    constexpr float StaleTime = 5.0f;
    ring[(Head + 1) & HistoryMask].time = StaleTime;
    window = ip::HistoryWindow(Head, 1, Head, HistoryMask, sampleAt);
    REQUIRE(window.hasBefore && !window.hasAfter);

    // An empty slot before older, as CL_ResetPositions leaves, is not a neighbour.
    ring[0] = ip::Sample{};
    window = ip::HistoryWindow(Head, 1, Head, HistoryMask, sampleAt);
    REQUIRE(!window.hasBefore);

    // After CL_ResetPositions, slots 0 and 1 hold the same pose: it holds, with no neighbours.
    std::array<ip::Sample, HistorySize> reset{};
    reset[0] = At(2.0f, 7.0f);
    reset[1] = reset[0];
    auto resetAt = [&reset](int index) { return reset[index]; };
    window = ip::HistoryWindow(1, 0, 1, HistoryMask, resetAt);
    REQUIRE(!window.hasBefore && !window.hasAfter);
    REQUIRE(Near(ip::Evaluate(window, 3.0f).origin[0], 7.0f));

    // A single usable pose, or an empty newer slot, holds the older pose.
    window = ip::HistoryWindow(1, 1, 1, HistoryMask, resetAt);
    REQUIRE(Near(window.newer.origin[0], 7.0f) && !window.hasBefore);
    reset[1] = ip::Sample{};
    window = ip::HistoryWindow(1, 0, 1, HistoryMask, resetAt);
    REQUIRE(Near(window.newer.time, 2.0f) && Near(window.newer.origin[0], 7.0f));
}

void TestHold() {
    const std::vector<ip::Sample> single = {At(0.5f, 7.0f, 0.0f, 30.0f)};
    REQUIRE(Near(ip::Evaluate(WindowAt(single, 1.0f), 1.0f).origin[0], 7.0f));
    REQUIRE(Near(ip::Evaluate(WindowAt(single, 0.0f), 0.0f).origin[0], 7.0f));
    ip::Window window;
    window.older = At(0.5f, 1.0f);
    window.newer = At(0.6f, 2.0f);
    REQUIRE(Near(ip::Evaluate(window, 0.4f).origin[0], 1.0f));
}

void TestAngles() {
    // Yaw from 170 to -170 turns through 180, not back through 0.
    const std::vector<ip::Sample> samples = {At(0.0f, 0.0f, 0.0f, 170.0f), At(0.01f, 0.0f, 0.0f, -170.0f)};
    const float yaw = ip::Evaluate(WindowAt(samples, 0.005f), 0.005f).angles[1];
    REQUIRE(Near(ip::WrapDegrees(yaw), 180.0f) || Near(ip::WrapDegrees(yaw), -180.0f));
    REQUIRE(Near(ip::WrapDegrees(370.0f), 10.0f));
    REQUIRE(Near(ip::WrapDegrees(-190.0f), 170.0f));
}

ip::Pose SmoothAt(ip::Correction& correction, const std::vector<ip::Sample>& samples, double now, float target) {
    return ip::Smooth(correction, now, target, samples.back().time,
        [&samples](float time) { return ip::Evaluate(WindowAt(samples, time), time); });
}

void TestLatePacket() {
    // The newest snapshot is late, so the target passes it and the pose coasts. When the snapshot arrives it says
    // the player stopped; the drawn pose must not jump, and must reach the new curve within a few time constants.
    std::vector<ip::Sample> samples = {At(0.0f, 0.0f), At(0.01f, 2.5f), At(0.02f, 5.0f)};
    ip::Correction correction;
    const ip::Pose coasting = SmoothAt(correction, samples, 1.025, 0.025f);
    REQUIRE(coasting.origin[0] > 5.0f);

    samples.push_back(At(0.03f, 5.0f));
    const ip::Pose arrival = SmoothAt(correction, samples, 1.025, 0.025f);
    REQUIRE(Near(arrival.origin[0], coasting.origin[0]));

    float previous = arrival.origin[0];
    constexpr double FrameTime = 1.0 / 240.0;
    constexpr int SettleFrames = 60;
    for (int frame = 1; frame <= SettleFrames; ++frame) {
        const double now = 1.025 + FrameTime * frame;
        const float target = 0.025f + static_cast<float>(FrameTime * frame);
        const ip::Pose pose = SmoothAt(correction, samples, now, target);
        // Less than a unit per frame, far below the coasting distance: no snap.
        constexpr float MaximumFrameStep = 1.0f;
        REQUIRE(std::fabs(pose.origin[0] - previous) < MaximumFrameStep);
        previous = pose.origin[0];
    }
    REQUIRE(Near(previous, 5.0f, SettledTolerance));
}

void TestCorrectionLimits() {
    std::vector<ip::Sample> samples = {At(0.0f, 0.0f), At(0.01f, 2.5f)};
    ip::Correction correction;
    SmoothAt(correction, samples, 1.0, 0.02f);
    // A teleport-sized revision snaps.
    samples.push_back(At(0.02f, 500.0f));
    REQUIRE(Near(SmoothAt(correction, samples, 1.0, 0.02f).origin[0], 500.0f));

    // The same time and history give the same pose, so the prediction and render calls in one frame agree.
    const ip::Pose first = SmoothAt(correction, samples, 1.004, 0.024f);
    const ip::Pose second = SmoothAt(correction, samples, 1.004, 0.024f);
    REQUIRE(Near(first.origin[0], second.origin[0]));

    // A player not drawn for a while, or a clock that jumped back (new connection), starts without a correction.
    samples.push_back(At(0.03f, 400.0f));
    ip::Correction stale = correction;
    REQUIRE(Near(SmoothAt(stale, samples, 1.004 + ip::kStaleSeconds + 0.01, 0.024f).origin[0],
        ip::Evaluate(WindowAt(samples, 0.024f), 0.024f).origin[0]));
    ip::Correction rewound = correction;
    REQUIRE(Near(SmoothAt(rewound, samples, 0.5, 0.024f).origin[0],
        ip::Evaluate(WindowAt(samples, 0.024f), 0.024f).origin[0]));
}

void TestClockStepBack() {
    // The client clock steps back 5 ms. The target follows it, but the drawn pose fades back instead of jumping.
    const std::vector<ip::Sample> samples = {At(0.0f, 0.0f), At(0.01f, 2.5f), At(0.02f, 5.0f), At(0.03f, 7.5f)};
    ip::Correction correction;
    const ip::Pose before = SmoothAt(correction, samples, 1.020, 0.020f);
    const ip::Pose stepped = SmoothAt(correction, samples, 1.015, 0.015f);
    REQUIRE(Near(stepped.origin[0], before.origin[0]));
    constexpr double FadeTime = 0.1;
    const ip::Pose faded = SmoothAt(correction, samples, 1.015 + FadeTime, 0.015f + static_cast<float>(FadeTime));
    REQUIRE(Near(faded.origin[0], ip::Evaluate(WindowAt(samples, 0.115f), 0.115f).origin[0], PositionTolerance));
}

void TestDelay() {
    // The curve is evaluated at the caller's target time, the delay lerp_msec reports; smoothing never shifts it.
    ip::Correction correction;
    float evaluated = -1.0f;
    ip::Smooth(correction, 2.0, 1.9f, 1.95f, [&evaluated](float time) {
        evaluated = time;
        return ip::Pose{};
    });
    REQUIRE(evaluated == 1.9f);
}

// Deterministic stream for the simulation.
std::uint32_t NextRandom(std::uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

struct Network {
    double updateRate;
    double interp;
    std::uint32_t lossPercent;
    double jitterSeconds;
};

// cl_updaterate, ex_interp, lost snapshots and arrival jitter: clean LAN, competitive settings with loss, the
// defaults, a low update rate, and 60 Hz.
constexpr Network Networks[] = {
    {100.0, 0.01, 0, 0.002}, {100.0, 0.01, 10, 0.01}, {100.0, 0.01, 25, 0.01}, {100.0, 0.1, 10, 0.01},
    {20.0, 0.1, 0, 0.005}, {20.0, 0.05, 10, 0.01}, {60.0, 1.0 / 60.0, 5, 0.005},
};

void TestStrafeSimulation() {
    // A player strafing left and right, drawn at 240 fps after 30 ms latency. Over each network the smoothed path
    // must have less frame-to-frame acceleration than the classic path and stay at least as close to the true path.

    // Static: MSVC requires captures for local constexpr values that lambdas use.
    static constexpr double Pi = 3.14159265358979323846;
    static constexpr double StrafeAmplitude = 40.0;
    static constexpr double StrafeHertz = 1.5;
    constexpr double Latency = 0.03;
    constexpr double FrameTime = 1.0 / 240.0;
    constexpr double Duration = 5.0;
    constexpr double Warmup = 0.5;
    constexpr std::uint32_t Percent = 100;
    constexpr std::uint32_t RandomRange = 1u << 24;
    auto truth = [](double time) { return StrafeAmplitude * std::sin(2.0 * Pi * StrafeHertz * time); };
    auto roughness = [](const std::vector<float>& path) {
        double sum = 0.0;
        for (std::size_t index = 2; index < path.size(); ++index) {
            const double acceleration = path[index] - 2.0 * path[index - 1] + path[index - 2];
            sum += acceleration * acceleration;
        }
        return std::sqrt(sum / static_cast<double>(path.size() - 2));
    };

    for (const Network& network : Networks) {
        struct Packet {
            double arrival;
            ip::Sample sample;
        };
        std::vector<Packet> packets;
        std::uint32_t random = 12345u;
        double lastArrival = 0.0;
        for (double sent = 0.0; sent < Duration; sent += 1.0 / network.updateRate) {
            const bool lost = NextRandom(random) % Percent < network.lossPercent;
            const double jitter = network.jitterSeconds * static_cast<double>(NextRandom(random) % RandomRange)
                / RandomRange;
            if (lost) {
                continue;
            }
            // The netchan drops packets that arrive out of order, so arrivals never go back.
            lastArrival = std::fmax(lastArrival, sent + Latency + jitter);
            packets.push_back({lastArrival, At(static_cast<float>(sent), static_cast<float>(truth(sent)))});
        }

        std::vector<ip::Sample> history;
        std::size_t nextPacket = 0;
        ip::Correction correction;
        std::vector<float> classic;
        std::vector<float> smooth;
        double classicError = 0.0;
        double smoothError = 0.0;
        for (double now = Warmup; now < Duration; now += FrameTime) {
            while (nextPacket < packets.size() && packets[nextPacket].arrival <= now) {
                history.push_back(packets[nextPacket].sample);
                ++nextPacket;
            }
            const double clientTime = now - Latency;
            const float target = static_cast<float>(clientTime - network.interp);
            const float classicX = ClassicX(history, target);
            const float smoothX = SmoothAt(correction, history, clientTime, target).origin[0];
            classic.push_back(classicX);
            smooth.push_back(smoothX);
            classicError += std::fabs(classicX - truth(target));
            smoothError += std::fabs(smoothX - truth(target));
        }

        const double classicRoughness = roughness(classic);
        const double smoothRoughness = roughness(smooth);
        const double frames = static_cast<double>(classic.size());
        std::printf("%3.0f Hz, interp %.3f, %2u%% loss, %.3f jitter: roughness classic %.4f smooth %.4f, "
            "mean error classic %.4f smooth %.4f\n", network.updateRate, network.interp, network.lossPercent,
            network.jitterSeconds, classicRoughness, smoothRoughness, classicError / frames, smoothError / frames);
        REQUIRE(smoothRoughness < classicRoughness);
        REQUIRE(smoothError <= classicError);
    }
}

struct Case {
    const char* name;
    void (*run)();
};

constexpr Case Cases[] = {
    {"straight", TestStraight}, {"through-snapshots", TestThroughSnapshots}, {"no-overshoot", TestNoOvershoot},
    {"continuous-velocity", TestContinuousVelocity}, {"extrapolation", TestExtrapolation}, {"landing", TestLanding},
    {"history-ring", TestHistoryRing}, {"hold", TestHold},
    {"angles", TestAngles}, {"late-packet", TestLatePacket}, {"correction-limits", TestCorrectionLimits},
    {"clock-step-back", TestClockStepBack}, {"delay", TestDelay}, {"strafe-simulation", TestStrafeSimulation},
};
} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& testCase : Cases) {
        if (argc > 1 && std::strcmp(argv[1], testCase.name) != 0) {
            continue;
        }
        testCase.run();
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "No such case\n");
        return 1;
    }
    return 0;
}
