#include "client_clock_policy.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

namespace {
namespace cc = cse::clientclock;

constexpr double Tolerance = 1.0e-9;
constexpr double FrameSeconds = 1.0 / 144.0;
// Host_FilterTime never passes a longer frame on.
constexpr double LongestFrame = 0.25;
// An offset that has to be corrected, well below the resync threshold.
constexpr double SmallOffset = 0.03;

void Require(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "FAILED line %d: %s\n", line, expression);
        std::exit(1);
    }
}

#define REQUIRE(expression) Require(static_cast<bool>(expression), #expression, __LINE__)

bool Near(double actual, double expected, double tolerance = Tolerance) {
    return std::fabs(actual - expected) <= tolerance;
}

// The clock as the engine drives it: advance, read packets, finish.
struct Client {
    cc::Clock policy;
    double time = 0.0;
    int resyncs = 0;

    void Frame(double frameSeconds, const std::vector<double>& serverTimes) {
        time += policy.Advance(frameSeconds);
        for (const double serverTime : serverTimes) {
            if (policy.Packet(time, serverTime)) {
                time = policy.ServerTime();
            }
        }
        if (policy.Finish()) {
            time = policy.ServerTime();
            ++resyncs;
        }
    }
};

// A synchronized client that received one packet with the given offset in each of a number of frames.
Client WithSamples(const std::vector<double>& offsets) {
    Client client;
    client.Frame(FrameSeconds, {0.0});
    client.policy.DropHistory();
    for (const double offset : offsets) {
        client.policy.Packet(client.time, client.time - offset);
        REQUIRE(!client.policy.Finish());
    }
    return client;
}

void TestFirstPacket() {
    Client client;
    client.time = 5.0;
    client.Frame(FrameSeconds, {});
    REQUIRE(Near(client.time, 5.0 + FrameSeconds));
    client.Frame(FrameSeconds, {100.0});
    REQUIRE(client.time == 100.0);
    REQUIRE(client.resyncs == 0);
    client.Frame(FrameSeconds, {});
    REQUIRE(Near(client.time, 100.0 + FrameSeconds));

    // Of several packets in the first frame the newest sets the clock, and later frames only record.
    Client burst;
    burst.Frame(FrameSeconds, {100.0, 100.05, 100.09});
    REQUIRE(burst.time == 100.09);
    burst.Frame(FrameSeconds, {100.05});
    REQUIRE(Near(burst.time, 100.09 + FrameSeconds));
}

void TestReset() {
    Client client = WithSamples({SmallOffset, SmallOffset, SmallOffset});
    REQUIRE(Near(client.policy.Offset(), SmallOffset));
    client.policy.Reset();
    REQUIRE(client.policy.SampleCount() == 0);
    // Even a difference that would only be corrected slowly sets the clock now.
    const double serverTime = client.time - SmallOffset;
    client.Frame(FrameSeconds, {serverTime});
    REQUIRE(client.time == serverTime);
}

void TestConstant() {
    Client client;
    for (int frame = 0; frame < 1000; ++frame) {
        const double before = client.time;
        const double serverTime = frame * FrameSeconds;
        client.Frame(FrameSeconds, {serverTime});
        if (frame > 0) {
            REQUIRE(Near(client.time - before, FrameSeconds));
            REQUIRE(Near(client.time, serverTime));
        }
    }
}

void TestConverge() {
    for (const double start : {SmallOffset, -SmallOffset}) {
        Client client;
        client.Frame(FrameSeconds, {10.0});
        client.policy.DropHistory();
        double serverTime = client.time;
        client.time += start;
        double previous = std::fabs(start);
        for (int frame = 0; frame < 144; ++frame) {
            serverTime += FrameSeconds;
            client.Frame(FrameSeconds, {serverTime});
            const double offset = client.time - serverTime;
            // Always closer, never past the target.
            REQUIRE(std::fabs(offset) <= previous + Tolerance);
            REQUIRE(offset * start >= -Tolerance);
            previous = std::fabs(offset);
        }
        REQUIRE(previous < 0.0001);
        REQUIRE(client.resyncs == 0);
    }
}

void TestOutlier() {
    for (const std::vector<double>& offsets : {std::vector<double>{0.0, 0.0, -0.09}, {0.0, 0.09, 0.0, 0.0},
             {-0.09, 0.0, 0.0, 0.0, 0.09}}) {
        Client client = WithSamples(offsets);
        REQUIRE(Near(client.policy.Offset(), 0.0));
        REQUIRE(Near(client.policy.Advance(FrameSeconds), FrameSeconds));
    }
}

void TestNewestOnly() {
    Client client;
    client.Frame(FrameSeconds, {10.0});
    client.policy.DropHistory();
    const double now = client.time + FrameSeconds;
    client.Frame(FrameSeconds, {now - 0.05, now - 0.03, now - 0.01});
    REQUIRE(client.policy.SampleCount() == 1);
    REQUIRE(Near(client.policy.Offset(), 0.01));
}

void TestHold() {
    // 0.15 s of packets arrive at once. The first is far older than the resync threshold, the newest is in time.
    Client client;
    double serverTime = 10.0;
    for (int frame = 0; frame < 100; ++frame) {
        serverTime += FrameSeconds;
        client.Frame(FrameSeconds, {serverTime});
    }
    const double before = client.time;
    constexpr int HeldFrames = 21;
    std::vector<double> held;
    for (int frame = 0; frame < HeldFrames; ++frame) {
        serverTime += FrameSeconds;
        held.push_back(serverTime);
        client.Frame(FrameSeconds, frame + 1 < HeldFrames ? std::vector<double>{} : held);
    }
    REQUIRE(held.back() - held.front() > cc::kResyncSeconds);
    REQUIRE(client.resyncs == 0);
    REQUIRE(Near(client.time - before, HeldFrames * FrameSeconds));
}

void TestResync() {
    for (const double jump : {0.11, -0.11, 5.0, -5.0}) {
        Client client;
        client.Frame(FrameSeconds, {10.0});
        const double serverTime = client.time + FrameSeconds + jump;
        client.Frame(FrameSeconds, {serverTime});
        REQUIRE(client.resyncs == 1);
        REQUIRE(client.time == serverTime);
        // Nothing of the old situation is left.
        client.Frame(FrameSeconds, {});
        REQUIRE(Near(client.time, serverTime + FrameSeconds));
    }
}

void TestLimits() {
    for (const double framesPerSecond : {4.0, 20.0, 60.0, 144.0, 400.0, 1000.0}) {
        const double frameSeconds = 1.0 / framesPerSecond;
        REQUIRE(frameSeconds <= LongestFrame);
        for (const double offset : {0.099, -0.099, 0.02, -0.02}) {
            Client client = WithSamples({offset, offset, offset});
            const double step = client.policy.Advance(frameSeconds);
            const double correction = step - frameSeconds;
            REQUIRE(step >= (1.0 - cc::kMaximumCorrectionShare) * frameSeconds - Tolerance);
            REQUIRE(step <= (1.0 + cc::kMaximumCorrectionShare) * frameSeconds + Tolerance);
            REQUIRE(correction * offset < 0.0);
            REQUIRE(std::fabs(correction) <= std::fabs(offset));
            REQUIRE(Near(client.policy.Speed(), correction / frameSeconds));
        }
    }
}

double SecondsToHalve(double framesPerSecond) {
    const double frameSeconds = 1.0 / framesPerSecond;
    Client client;
    client.Frame(frameSeconds, {10.0});
    client.policy.DropHistory();
    double serverTime = client.time;
    client.time += SmallOffset;
    double elapsed = 0.0;
    while (client.time - serverTime > SmallOffset / 2.0) {
        serverTime += frameSeconds;
        elapsed += frameSeconds;
        client.Frame(frameSeconds, {serverTime});
        REQUIRE(elapsed < 1.0);
    }
    return elapsed;
}

void TestFrameRate() {
    // A correction starts in the frame after its packet, and only a whole frame can end the wait.
    constexpr double LowRate = 60.0;
    constexpr double HighRate = 1000.0;
    REQUIRE(Near(SecondsToHalve(LowRate), SecondsToHalve(HighRate), 2.0 / LowRate));
}

void TestExpiry() {
    Client client = WithSamples({SmallOffset, SmallOffset, SmallOffset, SmallOffset, SmallOffset});
    REQUIRE(client.policy.SampleCount() == 5);
    double elapsed = 0.0;
    while (elapsed + FrameSeconds < cc::kWindowSeconds) {
        client.policy.Advance(FrameSeconds);
        elapsed += FrameSeconds;
    }
    REQUIRE(client.policy.SampleCount() == 5);
    client.policy.Advance(2.0 * FrameSeconds);
    elapsed += 2.0 * FrameSeconds;
    REQUIRE(client.policy.SampleCount() == cc::kFewestSamples);
    while (elapsed + FrameSeconds < cc::kOldestSampleSeconds) {
        client.policy.Advance(FrameSeconds);
        elapsed += FrameSeconds;
    }
    REQUIRE(client.policy.SampleCount() == cc::kFewestSamples);
    client.policy.Advance(2.0 * FrameSeconds);
    REQUIRE(client.policy.SampleCount() == 0);
    REQUIRE(client.policy.Advance(FrameSeconds) == FrameSeconds);
}

void TestFullRing() {
    std::vector<double> offsets(cc::kSampleCapacity, SmallOffset);
    offsets.insert(offsets.end(), cc::kSampleCapacity / 2 + 1, -SmallOffset);
    Client client = WithSamples(offsets);
    REQUIRE(client.policy.SampleCount() == cc::kSampleCapacity);
    // The newest half and one more replaced the oldest samples.
    REQUIRE(Near(client.policy.Offset(), -SmallOffset));
}

void TestDropHistory() {
    Client client = WithSamples({SmallOffset, SmallOffset, SmallOffset});
    client.policy.DropHistory();
    REQUIRE(client.policy.Advance(FrameSeconds) == FrameSeconds);
    // Still in sync: the next packet is a sample and does not set the clock.
    const double before = client.time;
    client.policy.Packet(client.time, client.time - SmallOffset);
    REQUIRE(!client.policy.Finish());
    REQUIRE(client.time == before);
    REQUIRE(Near(client.policy.Offset(), SmallOffset));
}

void TestBadInput() {
    const double notANumber = std::numeric_limits<double>::quiet_NaN();
    const double infinite = std::numeric_limits<double>::infinity();
    Client client = WithSamples({SmallOffset, SmallOffset, SmallOffset});
    REQUIRE(client.policy.Advance(0.0) == 0.0);
    for (const double serverTime : {notANumber, infinite, -infinite}) {
        REQUIRE(!client.policy.Packet(client.time, serverTime));
        REQUIRE(!client.policy.Finish());
    }
    REQUIRE(client.policy.SampleCount() == 3);
    // A bad time after a distant one in the same frame does not replace it in the resync.
    Client distant = WithSamples({0.0});
    distant.Frame(FrameSeconds, {500.0, notANumber});
    REQUIRE(distant.resyncs == 1);
    REQUIRE(distant.time == 500.0);
    // A bad time does not count as the first packet either.
    client.policy.Reset();
    REQUIRE(!client.policy.Packet(client.time, notANumber));
    REQUIRE(client.policy.Packet(client.time, 7.0));
    // A clock that is unusable is set again.
    REQUIRE(client.policy.Packet(notANumber, 8.0));
    REQUIRE(client.policy.ServerTime() == 8.0);
    REQUIRE(!client.policy.Finish());
}

void TestStatistics() {
    cc::Statistics statistics;
    REQUIRE(statistics.StepRms() == 0.0);
    REQUIRE(statistics.OffsetDeviation() == 0.0);
    statistics.AddFrame(1.0, 0.01, 0.9);
    REQUIRE(statistics.Frames() == 0);
    statistics.AddFrame(1.01, 0.01, 0.91);
    statistics.AddFrame(1.024, 0.01, 0.924);
    statistics.AddFrame(1.02, 0.01, 0.94);
    REQUIRE(statistics.Frames() == 3);
    REQUIRE(Near(statistics.Seconds(), 0.03));
    REQUIRE(Near(statistics.StepRms(), std::sqrt((0.004 * 0.004 + 0.014 * 0.014) / 3.0)));
    REQUIRE(Near(statistics.LargestStep(), 0.014));
    REQUIRE(statistics.LargeSteps() == 2);
    REQUIRE(statistics.BackwardFrames() == 1);
    const double mean = (0.1 + 0.1 + 0.08) / 3.0;
    REQUIRE(Near(statistics.OffsetMean(), mean));
    REQUIRE(Near(statistics.OffsetDeviation(),
        std::sqrt((2.0 * (0.1 - mean) * (0.1 - mean) + (0.08 - mean) * (0.08 - mean)) / 3.0)));
    // A new connection is not a step.
    statistics.Restart();
    statistics.AddFrame(500.0, 0.01, 500.0);
    REQUIRE(statistics.Frames() == 3);
    statistics.AddResync();
    REQUIRE(statistics.Resyncs() == 1);
    statistics.Clear();
    REQUIRE(statistics.Frames() == 0);
    REQUIRE(statistics.Resyncs() == 0);
}

// CL_Parse_Time and CL_AdjustClock with the default cl_clockreset and cl_fixtimerate, for comparison.
class ClassicClock {
public:
    void Packet(double serverTime) {
        const double difference = time - serverTime;
        if (std::fabs(difference) > ClockReset) {
            time = serverTime;
            m_delta = 0.0;
        } else if (difference != 0.0) {
            m_delta = difference;
        }
    }

    void AfterDrawing() {
        if (std::fabs(m_delta) < 0.001) {
            return;
        }
        const double milliseconds = static_cast<int>(m_delta * 1000.0);
        const double sign = milliseconds < 0.0 ? 1.0 : -1.0;
        const double adjustment = sign * std::min(FixTimeRate, std::fabs(milliseconds)) / 1000.0;
        if (std::fabs(m_delta) > std::fabs(adjustment)) {
            m_delta += adjustment;
            time += adjustment;
        }
    }

    double time = 0.0;

private:
    static constexpr double ClockReset = 0.1;
    static constexpr double FixTimeRate = 7.5;
    double m_delta = 0.0;
};

struct Network {
    double framesPerSecond;
    double updatesPerSecond;
    double jitterSeconds;
    double lossShare;
};

// The same value on every platform, which the standard distributions do not promise.
double Random(std::mt19937& generator) {
    return static_cast<double>(generator()) / (static_cast<double>(std::mt19937::max()) + 1.0);
}

void Simulate(const Network& network, cc::Statistics& classicResult, cc::Statistics& smoothResult) {
    constexpr double Seconds = 60.0;
    constexpr double WarmUpSeconds = 5.0;
    constexpr double Latency = 0.03;
    constexpr double FrameVariation = 0.1;
    std::mt19937 generator(1);

    struct Arrival {
        double time;
        double serverTime;
    };
    std::vector<Arrival> arrivals;
    double lastArrival = 0.0;
    for (int update = 0; update < static_cast<int>(Seconds * network.updatesPerSecond); ++update) {
        const double serverTime = update / network.updatesPerSecond;
        const double delay = Latency - network.jitterSeconds * std::log(1.0 - Random(generator));
        const bool lost = Random(generator) < network.lossShare;
        if (!lost) {
            lastArrival = std::max(lastArrival, serverTime + delay);
            arrivals.push_back({lastArrival, serverTime});
        }
    }

    ClassicClock classic;
    Client smooth;
    std::size_t next = 0;
    double now = 0.0;
    while (now < Seconds - 1.0) {
        const double variation = FrameVariation * (2.0 * Random(generator) - 1.0);
        const double frameSeconds = (1.0 + variation) / network.framesPerSecond;
        now += frameSeconds;
        classic.time += frameSeconds;
        std::vector<double> packets;
        while (next < arrivals.size() && arrivals[next].time <= now) {
            packets.push_back(arrivals[next].serverTime);
            classic.Packet(arrivals[next].serverTime);
            ++next;
        }
        smooth.Frame(frameSeconds, packets);
        if (now > WarmUpSeconds) {
            const double serverTime = arrivals[next - 1].serverTime;
            classicResult.AddFrame(classic.time, frameSeconds, serverTime);
            smoothResult.AddFrame(smooth.time, frameSeconds, serverTime);
        }
        classic.AfterDrawing();
    }
    REQUIRE(smooth.resyncs == 0);
}

void TestNetworkSimulation() {
    constexpr double MillisecondsPerSecond = 1000.0;
    constexpr double OffsetTolerance = 0.001;
    constexpr Network Networks[] = {
        {60.0, 100.0, 0.003, 0.0}, {144.0, 100.0, 0.0, 0.0}, {144.0, 100.0, 0.003, 0.0}, {144.0, 100.0, 0.003, 0.1},
        {144.0, 20.0, 0.003, 0.0}, {400.0, 100.0, 0.003, 0.0}, {1000.0, 100.0, 0.003, 0.0},
    };
    for (const Network& network : Networks) {
        cc::Statistics classic;
        cc::Statistics smooth;
        Simulate(network, classic, smooth);
        const auto perSecond = [](std::uint64_t count, const cc::Statistics& statistics) {
            return static_cast<double>(count) / statistics.Seconds();
        };
        std::printf("%4.0f fps, %3.0f updates, %.0f ms jitter, %2.0f%% loss: RMS step %.2f -> %.2f ms, steps over 1 ms "
            "%.1f -> %.1f per second, backward %.1f -> %.1f per second, offset %.1f -> %.1f ms\n",
            network.framesPerSecond, network.updatesPerSecond, network.jitterSeconds * MillisecondsPerSecond,
            network.lossShare * 100.0, classic.StepRms() * MillisecondsPerSecond,
            smooth.StepRms() * MillisecondsPerSecond, perSecond(classic.LargeSteps(), classic),
            perSecond(smooth.LargeSteps(), smooth), perSecond(classic.BackwardFrames(), classic),
            perSecond(smooth.BackwardFrames(), smooth), classic.OffsetMean() * MillisecondsPerSecond,
            smooth.OffsetMean() * MillisecondsPerSecond);
        REQUIRE(smooth.LargeSteps() == 0);
        REQUIRE(smooth.BackwardFrames() == 0);
        REQUIRE(smooth.StepRms() < classic.StepRms());
        REQUIRE(Near(smooth.OffsetMean(), classic.OffsetMean(), OffsetTolerance));
    }
}

// A server started with -timescale: its clock runs at another speed than the client's.
void TestServerSpeed() {
    constexpr double PacketSeconds = 0.01;
    constexpr double JitterSeconds = 0.003;
    constexpr double LearningSeconds = 15.0;
    constexpr double LargestOffset = 0.05;
    constexpr double MillisecondsPerSecond = 1000.0;
    constexpr double Seconds = 40.0;
    for (const double speed : {0.25, 0.5, 0.69, 0.8, 1.25, 1.31, 2.0, 4.0}) {
        std::mt19937 generator(1);
        Client client;
        double now = 0.0;
        double nextArrival = 0.0;
        int packet = 0;
        int learningResyncs = 0;
        double offsets = 0.0;
        int frames = 0;
        while (now < Seconds) {
            now += FrameSeconds;
            std::vector<double> packets;
            while (nextArrival <= now) {
                packets.push_back(packet * PacketSeconds * speed);
                ++packet;
                nextArrival = std::max(nextArrival, packet * PacketSeconds + JitterSeconds * Random(generator));
            }
            const double before = client.time;
            client.Frame(FrameSeconds, packets);
            if (now < LearningSeconds) {
                learningResyncs = client.resyncs;
                continue;
            }
            // Even at the server's speed, and close to its time.
            REQUIRE(client.resyncs == learningResyncs);
            REQUIRE(Near(client.time - before, speed * FrameSeconds, 0.1 * speed * FrameSeconds));
            offsets += client.time - now * speed;
            ++frames;
        }
        std::printf("server speed %.2f: %d resyncs while learning, then %.1f ms ahead of the server\n", speed,
            learningResyncs, MillisecondsPerSecond * offsets / frames);
        // Speeds near real time are not learned, and the correction alone trails them a little.
        REQUIRE(std::fabs(offsets / frames) < LargestOffset);
    }
}

// Two jumps of the latency or two server stalls also cause resyncs. They must not leave the clock at a wrong speed.
void TestNormalSpeed() {
    constexpr double SettleSeconds = 5.0;
    for (const double jump : {0.15, 0.4}) {
        for (const double pause : {0.2, 0.6, 2.0, 6.0}) {
            for (const double second : {jump, -jump}) {
                Client client;
                double now = 0.0;
                while (now < 1.0 + pause + SettleSeconds) {
                    now += FrameSeconds;
                    const double shift = (now > 1.0 ? jump : 0.0) + (now > 1.0 + pause ? second : 0.0);
                    client.Frame(FrameSeconds, {now - shift});
                }
                REQUIRE(client.policy.ServerSpeed() == 1.0);
                REQUIRE(client.resyncs <= 3);
                REQUIRE(Near(client.time, now - jump - second, 0.001));
            }
        }
    }
}

struct Case {
    const char* name;
    void (*run)();
};

constexpr Case Cases[] = {
    {"first-packet", TestFirstPacket}, {"reset", TestReset}, {"constant", TestConstant}, {"converge", TestConverge},
    {"outlier", TestOutlier}, {"newest-only", TestNewestOnly}, {"hold", TestHold}, {"resync", TestResync},
    {"limits", TestLimits}, {"frame-rate", TestFrameRate}, {"expiry", TestExpiry}, {"full-ring", TestFullRing},
    {"drop-history", TestDropHistory}, {"bad-input", TestBadInput}, {"statistics", TestStatistics},
    {"network-simulation", TestNetworkSimulation}, {"server-speed", TestServerSpeed}, {"normal-speed", TestNormalSpeed},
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
