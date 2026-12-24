#pragma once

#include <vector>

#include "map/navgraph.h"

namespace cse::botbrain {

// A way, or a brush in one, that somebody found blocked.
struct NavBlock {
    NavKey key;
    // How often it was found blocked since the first report, which alone
    // closes nothing: 0 until somebody else confirms it.
    int strikes = 0;
    // Who reported it last.
    int entity = 0;
    float reportedAt = 0.0f;
    float opensAt = 0.0f;
};

// Ways the bots of a world could not take, and until when they are planned
// around. One bot may fail for reasons of its own, so a block is believed only
// once a second one reports it.
class NavBlocks {
public:
    // The player entity could not take a way at time. Returns the block when
    // that began or prolonged one, else null. While a way is closed further
    // reports count for nothing: many bots at one door find it blocked once.
    // The pointer holds until the next change.
    const NavBlock *Report(const NavKey &key, int entity, float time);

    // Somebody got through: the way is not blocked.
    void Pass(const NavKey &key);

    // The block that closes a way at time, or null.
    const NavBlock *Find(const NavKey &key, float time) const;

    // Adds what is closed at time, as seconds from then on.
    void Delays(float time, std::vector<NavDelay> &delays) const;

    void Clear() {
        m_blocks.clear();
    }

    // Everything remembered, closed or not, ascending by key.
    const std::vector<NavBlock> &All() const {
        return m_blocks;
    }

private:
    std::vector<NavBlock> m_blocks;
};

} // namespace cse::botbrain
