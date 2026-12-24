#pragma once

#include <string>
#include <vector>

#include "nav_log.h"

namespace cse::botbrain::navtool {

// What learned bots did in games, as a table for each map: how often and why they
// stood, how their moves ended, who moved them; then the worst moves and places and
// warnings of what makes the numbers doubtful. With against, compares them with that
// second set of games.
struct SummaryOptions {
    std::vector<std::string> logs;
    std::vector<std::string> against;
    // Only this map; empty for all.
    std::string map;
    // Leaves out the games whose bots decided too rarely.
    bool noSlow = false;
};

std::string SummaryText(const std::vector<NavGame> &games, const std::vector<NavGame> &against,
    const SummaryOptions &options);

// Does "navtool summary" with the arguments after that word; false when it could not.
bool RunSummary(int argc, char **argv);

} // namespace cse::botbrain::navtool
