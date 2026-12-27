#pragma once

// Pure policy for cl.time in multiplayer, used by cl_clock.cpp when cl_smoothclock is on.
//
// The clock follows the server time that arrives with each packet. Packets arrive unevenly, so the clock does not
// follow single packets: it runs a little faster or slower until the median difference of the recent packets is gone.
// It therefore never stops or runs backwards, except in a resync after a difference no speed change should bridge.
//
// A dedicated server started with -timescale runs its own clock faster or slower. The clock learns that speed when
// resyncs repeat, and corrects itself around it.
//
// An offset is the clock minus the server time of a packet, taken when the packet is read. A positive offset means that
// the clock is ahead.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace cse {
namespace clientclock {

// Offsets of this many seconds count. A longer window is smoother but follows a change in latency later.
constexpr double kWindowSeconds = 0.15;
// Older offsets stay until this many are left, as a median needs three to reject an outlier.
constexpr std::size_t kFewestSamples = 3;
// After a gap this long the old offsets say nothing about the connection.
constexpr double kOldestSampleSeconds = 0.5;
// The offset shrinks to 1/e in this many seconds.
constexpr double kCorrectionTimeConstant = 0.1;
// The clock runs at most this much faster or slower than the server's speed.
constexpr double kMaximumCorrectionShare = 0.3;
// A larger difference is a new situation, such as a server that stalled, and sets the clock at once.
constexpr double kResyncSeconds = 0.1;
// Resyncs at most this far apart may come from a server that runs at another speed.
constexpr double kResyncSeriesSeconds = 10.0;
// The speed is measured over at least this long, so that one change in latency does not look like another speed.
constexpr double kShortestSpeedSeconds = 0.5;
// The speeds that -timescale accepts.
constexpr double kLowestServerSpeed = 0.1;
constexpr double kHighestServerSpeed = 16.0;
// Lasting corrections change a learned speed in this many seconds, which also undoes a wrong one.
constexpr double kSpeedTimeConstant = 1.0;
// A learned speed this close to real time is real time.
constexpr double kNormalSpeedTolerance = 0.05;
// One sample per frame with a packet. Servers send at most about 100 packets per second.
constexpr std::size_t kSampleCapacity = 64;

class Clock {
public:
    // Forgets everything. The next packet sets the clock.
    void Reset() {
        *this = Clock{};
    }

    // Forgets the samples, for a clock that something else has just set to the server time.
    void DropHistory() {
        m_count = 0;
        m_hasPacket = false;
        m_settingClock = false;
        m_speed = 0.0;
    }

    // The seconds to add to the clock for a frame. Call it before the frame's packets are read.
    double Advance(double frameSeconds) {
        m_hasPacket = false;
        m_settingClock = false;
        m_speed = 0.0;
        if (!(frameSeconds > 0.0) || !std::isfinite(frameSeconds)) {
            return frameSeconds;
        }
        m_now += frameSeconds;
        Expire();
        const double serverSeconds = m_serverSpeed * frameSeconds;
        m_speed = m_serverSpeed - 1.0;
        if (m_count == 0) {
            return serverSeconds;
        }

        // The exponential form gives the same speed at any frame rate and cannot overshoot in a long frame.
        const double limit = kMaximumCorrectionShare * serverSeconds;
        const double wanted = -Offset() * (1.0 - std::exp(-frameSeconds / kCorrectionTimeConstant));
        const double correction = (std::max)(-limit, (std::min)(limit, wanted));
        // The stored offsets were measured against the clock before this correction.
        for (std::size_t index = 0; index < m_count; ++index) {
            At(index).offset += correction;
        }
        m_speed += correction / frameSeconds;
        AdjustServerSpeed(correction);
        return serverSeconds + correction;
    }

    // Records a packet. True when the caller has to set the clock to ServerTime() now, because this is the first frame
    // with packets after a reset or the clock is unusable.
    bool Packet(double clockTime, double serverTime) {
        if (!std::isfinite(serverTime)) {
            return false;
        }
        // Only the newest packet of a frame counts. The others waited longer, for the frame or on the network.
        m_hasPacket = true;
        m_serverTime = serverTime;
        if (!m_synced || m_settingClock || !std::isfinite(clockTime)) {
            m_count = 0;
            m_synced = true;
            m_settingClock = true;
            m_packetOffset = 0.0;
            return true;
        }
        m_packetOffset = clockTime - serverTime;
        return false;
    }

    // Call it after the frame's packets. True when the caller has to set the clock to ServerTime().
    bool Finish() {
        if (!m_hasPacket) {
            return false;
        }
        if (std::fabs(m_packetOffset) > kResyncSeconds) {
            LearnServerSpeed();
            DropHistory();
            return true;
        }
        m_hasPacket = false;
        if (m_count == kSampleCapacity) {
            RemoveOldest();
        }
        At(m_count) = Sample{m_now, m_packetOffset};
        ++m_count;
        return false;
    }

    // The server time of the newest packet with a usable one.
    double ServerTime() const {
        return m_serverTime;
    }

    // The median offset in seconds, or zero without samples.
    double Offset() const {
        if (m_count == 0) {
            return 0.0;
        }
        std::array<double, kSampleCapacity> offsets{};
        for (std::size_t index = 0; index < m_count; ++index) {
            offsets[index] = m_samples[(m_first + index) % kSampleCapacity].offset;
        }
        std::sort(offsets.begin(), offsets.begin() + static_cast<std::ptrdiff_t>(m_count));
        const std::size_t upper = m_count / 2;
        if (m_count % 2 == 1) {
            return offsets[upper];
        }
        return 0.5 * (offsets[upper - 1] + offsets[upper]);
    }

    // How much faster than real time the clock ran in the last frame; 0.01 is 1%.
    double Speed() const {
        return m_speed;
    }

    // The learned speed of the server's clock; 1 is real time.
    double ServerSpeed() const {
        return m_serverSpeed;
    }

    std::size_t SampleCount() const {
        return m_count;
    }

private:
    struct Sample {
        double time = 0.0;
        double offset = 0.0;
    };

    Sample& At(std::size_t index) {
        return m_samples[(m_first + index) % kSampleCapacity];
    }

    void RemoveOldest() {
        m_first = (m_first + 1) % kSampleCapacity;
        --m_count;
    }

    void Expire() {
        while (m_count > 0) {
            const double age = m_now - At(0).time;
            const bool outsideWindow = age > kWindowSeconds && m_count > kFewestSamples;
            if (age <= kOldestSampleSeconds && !outsideWindow) {
                break;
            }
            RemoveOldest();
        }
    }

    // Called for each resync. A single one says nothing about the speed, but a server at another speed causes them
    // again and again.
    void LearnServerSpeed() {
        const bool newSeries = !m_hasResync || m_now - m_lastResync > kResyncSeriesSeconds;
        m_hasResync = true;
        m_lastResync = m_now;
        const double elapsed = m_now - m_seriesStart;
        if (!newSeries && elapsed < kShortestSpeedSeconds) {
            // A speed learned this recently that needs another resync is wrong.
            m_serverSpeed = 1.0;
            return;
        }
        if (!newSeries) {
            const double speed = (m_serverTime - m_seriesServerTime) / elapsed;
            // The corrections alone keep up with a speed this close to real time.
            const bool normal = std::fabs(speed - 1.0) <= kMaximumCorrectionShare;
            const bool possible = speed >= kLowestServerSpeed && speed <= kHighestServerSpeed;
            m_serverSpeed = possible && !normal ? speed : 1.0;
        }
        m_seriesStart = m_now;
        m_seriesServerTime = m_serverTime;
    }

    void AdjustServerSpeed(double correction) {
        if (m_serverSpeed == 1.0) {
            return;
        }
        const double speed = m_serverSpeed + correction / kSpeedTimeConstant;
        m_serverSpeed = (std::max)(kLowestServerSpeed, (std::min)(kHighestServerSpeed, speed));
        if (std::fabs(m_serverSpeed - 1.0) < kNormalSpeedTolerance) {
            m_serverSpeed = 1.0;
        }
    }

    std::array<Sample, kSampleCapacity> m_samples{};
    std::size_t m_first = 0;
    std::size_t m_count = 0;
    // Sum of the frame times since the reset.
    double m_now = 0.0;
    double m_speed = 0.0;
    double m_serverSpeed = 1.0;
    // The resyncs that the server's speed is measured with.
    double m_lastResync = 0.0;
    double m_seriesStart = 0.0;
    double m_seriesServerTime = 0.0;
    bool m_hasResync = false;
    double m_serverTime = 0.0;
    double m_packetOffset = 0.0;
    bool m_hasPacket = false;
    // The clock was set in this frame, so the frame's later packets set it, too.
    bool m_settingClock = false;
    bool m_synced = false;
};

// What cl_clockstats prints. A step is how far the clock moved between two frames beyond the frame time.
class Statistics {
public:
    static constexpr double kLargeStepSeconds = 0.001;

    void Clear() {
        *this = Statistics{};
    }

    // The next frame has no earlier one to compare with, as after a new connection.
    void Restart() {
        m_hasLast = false;
    }

    void AddFrame(double clockTime, double frameSeconds, double serverTime) {
        if (m_hasLast) {
            const double step = clockTime - m_lastTime - frameSeconds;
            ++m_frames;
            m_seconds += frameSeconds;
            m_stepSquares += step * step;
            m_largestStep = (std::max)(m_largestStep, std::fabs(step));
            if (std::fabs(step) > kLargeStepSeconds) {
                ++m_largeSteps;
            }
            if (clockTime < m_lastTime) {
                ++m_backwardFrames;
            }
            const double offset = clockTime - serverTime;
            const double change = offset - m_offsetMean;
            m_offsetMean += change / static_cast<double>(m_frames);
            m_offsetSquares += change * (offset - m_offsetMean);
        }
        m_hasLast = true;
        m_lastTime = clockTime;
    }

    void AddResync() {
        ++m_resyncs;
    }

    std::uint64_t Frames() const {
        return m_frames;
    }

    double Seconds() const {
        return m_seconds;
    }

    double StepRms() const {
        return m_frames == 0 ? 0.0 : std::sqrt(m_stepSquares / static_cast<double>(m_frames));
    }

    double LargestStep() const {
        return m_largestStep;
    }

    std::uint64_t LargeSteps() const {
        return m_largeSteps;
    }

    std::uint64_t BackwardFrames() const {
        return m_backwardFrames;
    }

    std::uint64_t Resyncs() const {
        return m_resyncs;
    }

    double OffsetMean() const {
        return m_offsetMean;
    }

    double OffsetDeviation() const {
        return m_frames == 0 ? 0.0 : std::sqrt(m_offsetSquares / static_cast<double>(m_frames));
    }

private:
    bool m_hasLast = false;
    double m_lastTime = 0.0;
    std::uint64_t m_frames = 0;
    double m_seconds = 0.0;
    double m_stepSquares = 0.0;
    double m_largestStep = 0.0;
    std::uint64_t m_largeSteps = 0;
    std::uint64_t m_backwardFrames = 0;
    std::uint64_t m_resyncs = 0;
    double m_offsetMean = 0.0;
    double m_offsetSquares = 0.0;
};

} // namespace clientclock
} // namespace cse
