#pragma once

#include "frame_stream.h"
#include "gpu_session.h"
#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace cse {
namespace render {

// Passes the storage of rendered frames back to the recording thread. The frames themselves are cleared by the thread
// that rendered them, which also pays for releasing what they hold.
class SnapshotPool {
public:
    // An empty snapshot, with the largest storage available. Sealing gives that storage to the next recording.
    std::shared_ptr<FrameSnapshot> Take() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!snapshots_.empty()) {
                const auto largest = std::max_element(snapshots_.begin(), snapshots_.end(), Smaller);
                auto snapshot = std::move(*largest);
                snapshots_.erase(largest);
                return snapshot;
            }
        }
        return std::make_shared<FrameSnapshot>();
    }

    void Return(std::shared_ptr<FrameSnapshot> snapshot) {
        // Keep only outer storage, so retired images and meshes can be reclaimed.
        snapshot->draws.clear();
        snapshot->events.clear();
        const std::lock_guard<std::mutex> lock(mutex_);
        if (snapshots_.size() < kMaximumSnapshots) {
            snapshots_.push_back(std::move(snapshot));
            return;
        }
        const auto smallest = std::min_element(snapshots_.begin(), snapshots_.end(), Smaller);
        if (Smaller(*smallest, snapshot)) {
            smallest->swap(snapshot);
        }
    }

    void Clear() {
        const std::lock_guard<std::mutex> lock(mutex_);
        snapshots_.clear();
    }

private:
    // A frame has a few large parts, the world and the HUD, and many small ones around the effects.
    static constexpr std::size_t kMaximumSnapshots = 4;

    static bool Smaller(const std::shared_ptr<FrameSnapshot>& left, const std::shared_ptr<FrameSnapshot>& right) {
        return left->draws.capacity() < right->draws.capacity();
    }

    std::mutex mutex_;
    std::vector<std::shared_ptr<FrameSnapshot>> snapshots_;
};

// Hands the results of presented frames to the recording thread, which reports them.
class CompletedPresentations {
public:
    void Add(const PresentationStatus& status) {
        const std::lock_guard<std::mutex> lock(mutex_);
        statuses_.push_back(status);
    }

    std::vector<PresentationStatus> Take() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(statuses_, {});
    }

private:
    std::mutex mutex_;
    std::vector<PresentationStatus> statuses_;
};

}
}
