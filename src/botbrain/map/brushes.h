#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "vec3.h"

namespace cse::botbrain {

// How a brush entity is now, as the host tells it.
struct NavBrushState {
    // Not solid.
    bool gone = false;
    // A player's weapon can break it.
    bool breakable = false;
    float health = 0.0f;
    Vec3 origin;
    Vec3 velocity;
};

// How the brushes navigation depends on are now, by model number.
class NavBrushes {
public:
    // Keeps the states of these models from now on, and forgets all states.
    void Track(const std::vector<int> &models);

    // Ascending.
    const std::vector<int> &Tracked() const {
        return m_models;
    }

    // Ignored for a model that is not tracked.
    void Set(int model, const NavBrushState &state);

    // Null for a model never told of.
    const NavBrushState *Find(int model) const;

    bool Gone(int model) const {
        const NavBrushState *state = m_goneCount > 0 ? Find(model) : nullptr;
        return state != nullptr && state->gone;
    }

    // Whether any of them is gone.
    bool AnyGone() const {
        return m_goneCount > 0;
    }

    // Changes whenever a brush's gone or breakable does, not with health,
    // origin or velocity.
    std::uint32_t Version() const {
        return m_version;
    }

private:
    struct Entry {
        bool told = false;
        NavBrushState state;
    };

    // Where model is in m_models, or their number.
    std::size_t IndexOf(int model) const;

    std::vector<int> m_models;
    // As m_models.
    std::vector<Entry> m_entries;
    int m_goneCount = 0;
    std::uint32_t m_version = 0;
};

} // namespace cse::botbrain
