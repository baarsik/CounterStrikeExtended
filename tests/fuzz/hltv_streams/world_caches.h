#pragma once

#include "HLTV/Core/World.h"

// The caches of the world remember in static variables which entry comes next. Ends every input at the same entry, so
// that the next input does not depend on it.
inline void AlignCaches(World& world) {
    const int last = world.maxCacheIndex - 1;
    unsigned int unused = 0xF0000000u;
    entity_state_t* entities = nullptr;
    while (entities != world.frameCache[last].entities) {
        world.GetFrameFromCache(unused++, &entities);
    }
    BitBuffer* buffer = nullptr;
    while (buffer != &world.deltaCache[last].buffer) {
        world.GetDeltaFromCache(unused, unused, &buffer);
        ++unused;
    }
}
