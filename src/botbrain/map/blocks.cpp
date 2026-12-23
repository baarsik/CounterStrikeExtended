#include "map/blocks.h"

#include <algorithm>
#include <cstddef>

namespace cse::botbrain {

namespace {

// How long the first confirmed report closes a way, as long as a route plans
// around a move that failed. Each further one doubles it, up to the first
// doubling that outlasts a round.
constexpr float BlockSeconds = 20.0f;
constexpr float MaxBlockSeconds = 160.0f;
// Two obstacles for each of the 32 players a server can have, both ways.
constexpr std::size_t MaxBlocks = 128;

float SecondsClosed(int strikes) {
    float seconds = BlockSeconds;
    for (int strike = 1; strike < strikes && seconds < MaxBlockSeconds; strike++) {
        seconds *= 2.0f;
    }

    return std::min(seconds, MaxBlockSeconds);
}

// Whether a block counts for nothing any more. It is remembered after it
// opened for as long as it lasted, so one that is still there lasts longer the
// next time. A report from later than time is from before the clock went back.
bool Forgotten(const NavBlock &block, float time) {
    const float until =
        block.strikes > 0 ? block.opensAt + SecondsClosed(block.strikes) : block.reportedAt + MaxBlockSeconds;
    return block.reportedAt > time || time > until;
}

bool Closed(const NavBlock &block, float time) {
    return block.reportedAt <= time && time < block.opensAt;
}

// Where key is among blocks, or belongs.
template <typename Blocks>
auto PlaceOf(Blocks &blocks, const NavKey &key) {
    return std::lower_bound(blocks.begin(), blocks.end(), key,
        [](const NavBlock &block, const NavKey &value) { return block.key < value; });
}

} // namespace

const NavBlock *NavBlocks::Report(const NavKey &key, int entity, float time) {
    if (key.link < 0) {
        return nullptr;
    }

    m_blocks.erase(std::remove_if(m_blocks.begin(), m_blocks.end(),
                       [time](const NavBlock &block) { return Forgotten(block, time); }),
        m_blocks.end());
    auto place = PlaceOf(m_blocks, key);
    if (place == m_blocks.end() || !(place->key == key)) {
        if (m_blocks.size() >= MaxBlocks) {
            // The one that opens first makes room, of equals the lowest key.
            m_blocks.erase(std::min_element(m_blocks.begin(), m_blocks.end(),
                [](const NavBlock &left, const NavBlock &right) { return left.opensAt < right.opensAt; }));
            place = PlaceOf(m_blocks, key);
        }

        m_blocks.insert(place, { key, 0, entity, time, time });
        return nullptr;
    }

    if (Closed(*place, time)) {
        return nullptr;
    }

    // Nobody confirms himself.
    const bool confirmed = place->strikes > 0 || place->entity != entity;
    place->reportedAt = time;
    if (!confirmed) {
        return nullptr;
    }

    place->strikes++;
    place->entity = entity;
    place->opensAt = time + SecondsClosed(place->strikes);
    return &*place;
}

void NavBlocks::Pass(const NavKey &key) {
    const auto place = PlaceOf(m_blocks, key);
    if (place != m_blocks.end() && place->key == key) {
        m_blocks.erase(place);
    }
}

const NavBlock *NavBlocks::Find(const NavKey &key, float time) const {
    const auto place = PlaceOf(m_blocks, key);
    return place != m_blocks.end() && place->key == key && Closed(*place, time) ? &*place : nullptr;
}

void NavBlocks::Delays(float time, std::vector<NavDelay> &delays) const {
    for (const NavBlock &block : m_blocks) {
        if (Closed(block, time)) {
            AddDelay(delays, block.key, block.opensAt - time);
        }
    }
}

} // namespace cse::botbrain
