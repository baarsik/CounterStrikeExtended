#pragma once

// Pure policy that recovers a join which has stopped, used by cl_main.cpp.
//
// A server can answer every packet of a joining client and still never complete the sign-on, for example when the last
// fragment of a reply counts as delivered but was lost. Such packets keep cl_timeout from ending the connection, so the
// client would stay on the loading screen forever. The watchdog follows what the join has achieved instead. After
// kStallSeconds without any progress it first repeats the request that the server has not answered, once per join. If
// that does not help, it connects anew, and after kMaximumAttempts attempts in all it gives up.
//
// Repeating "new" alone would not do. Current servers ignore it after they have answered it once on a connection, and
// only a new connection makes them send everything again.

#include <algorithm>
#include <array>
#include <cstddef>

namespace cse {
namespace joinwatchdog {

// The join has stalled after this long without progress.
constexpr double kStallSeconds = 30.0;
// Attempts to recover one join, over all the connections that they make.
constexpr int kMaximumAttempts = 3;
// The most that one frame adds to the stall. Loading a map or models blocks the frame loop for much longer.
constexpr double kLongestCountedFrameSeconds = 0.25;
// Without a packet for this long the server is silent, such as while it loads a map. That is a case for cl_timeout.
constexpr double kServerSilenceSeconds = 3.0;
// One stream of the network channel carries messages and one carries files.
constexpr std::size_t kStreams = 2;

enum class Phase {
    // Not joining a remote server: disconnected, in the game, a demo, a local server or a multicast.
    Idle,
    // Asking the server for a connection.
    Connecting,
    // Connected and waiting for the sign-on to complete.
    Joining,
};

// What the server owes the client.
enum class Stage {
    // The reply to "new".
    ServerInfo,
    // The reply to "sendres".
    ResourceList,
    // Missing files and the reply to "spawn".
    Spawn,
    // The first entities, which follow "sendents".
    Entities,
};

enum class Action {
    None,
    RequestServerInfo,
    RequestResourceList,
    RequestEntities,
    Reconnect,
    GiveUp,
};

// Any difference between two of these is progress. The members only have to change, not to grow.
struct Progress {
    Stage stage = Stage::ServerInfo;
    // Server infos and resource lists read so far. A server that starts over sends them again.
    int serverInfos = 0;
    int resourceLists = 0;
    // Resources that are not on hand yet
    int missingResources = 0;
    // Fragmented messages and files received completely
    unsigned int completedTransfers = 0;
    // Fragments of the current incoming transfers
    std::array<int, kStreams> receivedFragments{};
    // The fragments that are being sent, such as those of an uploaded spray or of the consistency reply
    std::array<unsigned int, kStreams> sentFragments{};

    bool operator==(const Progress& other) const {
        return stage == other.stage && serverInfos == other.serverInfos && resourceLists == other.resourceLists
            && missingResources == other.missingResources && completedTransfers == other.completedTransfers
            && receivedFragments == other.receivedFragments && sentFragments == other.sentFragments;
    }
};

struct Sample {
    // Both on the same clock
    double time = 0.0;
    double lastReceivedTime = 0.0;
    Phase phase = Phase::Idle;
    // Whether the server has yet to acknowledge reliable data. Another request would only wait behind it.
    bool requestPending = false;
    Progress progress;
};

class Watchdog {
public:
    // Forgets the join, for one that starts over at the server's request.
    void Reset() {
        *this = Watchdog{};
    }

    // Call it once per frame, after the frame's packets. The caller carries the action out.
    Action Update(const Sample& sample) {
        const Phase previousPhase = m_phase;
        m_phase = sample.phase;
        if (sample.phase == Phase::Idle) {
            Reset();
            return Action::None;
        }
        if (sample.phase == Phase::Connecting) {
            // Only the connection that the watchdog asked for continues the join. The player starts a new one.
            if (previousPhase == Phase::Joining && !m_reconnecting) {
                m_attempts = 0;
            }
            m_reconnecting = false;
            return Action::None;
        }
        if (previousPhase != Phase::Joining) {
            StartWindow(sample);
            return Action::None;
        }

        const double frameSeconds = sample.time - m_time;
        m_time = sample.time;
        if (!(sample.progress == m_progress)) {
            StartWindow(sample);
            return Action::None;
        }
        if (sample.time - sample.lastReceivedTime < kServerSilenceSeconds) {
            m_stalledSeconds += (std::clamp)(frameSeconds, 0.0, kLongestCountedFrameSeconds);
        }
        if (m_stalledSeconds < kStallSeconds) {
            return Action::None;
        }

        StartWindow(sample);
        return Recover(sample);
    }

    int Attempts() const {
        return m_attempts;
    }

private:
    void StartWindow(const Sample& sample) {
        m_time = sample.time;
        m_progress = sample.progress;
        m_stalledSeconds = 0.0;
    }

    Action Recover(const Sample& sample) {
        if (m_attempts >= kMaximumAttempts) {
            return Action::GiveUp;
        }
        ++m_attempts;
        // A repeated request costs nothing, but one that did not help will not help later either.
        if (m_attempts == 1 && !sample.requestPending) {
            switch (sample.progress.stage) {
            case Stage::ServerInfo:
                return Action::RequestServerInfo;
            case Stage::ResourceList:
                return Action::RequestResourceList;
            case Stage::Entities:
                return Action::RequestEntities;
            case Stage::Spawn:
                // A server refuses a second "spawn", and every missing file would need its own request.
                break;
            }
        }
        m_reconnecting = true;
        return Action::Reconnect;
    }

    Phase m_phase = Phase::Idle;
    Progress m_progress;
    double m_time = 0.0;
    double m_stalledSeconds = 0.0;
    int m_attempts = 0;
    // The watchdog asked for the next connection.
    bool m_reconnecting = false;
};

} // namespace joinwatchdog
} // namespace cse
