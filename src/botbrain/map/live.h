#pragma once

#include <cstdint>

#include "map/blocks.h"
#include "map/brushes.h"
#include "map/ladders.h"
#include "map/movers.h"
#include "map/ways.h"

namespace cse::botbrain {

// What changes about a world's navigation while it runs: the graph says what
// could be a way, this what is true now. Everything in it is reached from the
// thread that owns the world.
struct NavLive {
    // Counts rounds; routes forget what failed when it changes.
    std::uint32_t round = 0;
    // What is broken, what can be, and where the lifts are.
    NavBrushes brushes;
    // What bots found blocked.
    NavBlocks blocks;
    // Whose turn it is on which ladder.
    LadderTurns ladders;
    // Who is about to go which learned way.
    WayTurns ways;
    // Which lifts bots have called, and who is on them.
    MoverUse lifts;

    // Forgets what a new round puts right. Not the brushes, whose state the
    // host tells.
    void NewRound() {
        round++;
        blocks.Clear();
        ladders.Clear();
        ways.Clear();
        lifts.Clear();
    }
};

} // namespace cse::botbrain
