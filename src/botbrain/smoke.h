#pragma once

#include <array>
#include <cstdint>

#include "botbrain/botbrain.h"
#include "vec3.h"

namespace cse::botbrain {

// The clouds of burst smoke grenades that hide players now. They are told by
// the host and are the same for every player of the world.
class SmokeClouds {
public:
    // Replaces the clouds. False, with nothing changed, for what
    // bb_world_set_smoke refuses.
    bool Set(const bb_smoke *clouds, std::uint32_t count);
    void Clear();

    // Whether smoke hides to from from. The same both ways.
    bool Blocks(const Vec3 &from, const Vec3 &to) const;

private:
    std::array<bb_smoke, BB_MAX_SMOKES> m_clouds {};
    std::uint32_t m_count = 0;
};

} // namespace cse::botbrain
