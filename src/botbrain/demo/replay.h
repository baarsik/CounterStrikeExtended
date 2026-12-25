#pragma once

#include <cstdint>
#include <string>

namespace cse::botbrain::demo {

struct ReplayInput {
    // A policy; the coordinator model "coordinator.bbteam" beside it is used
    // when it is there, as servers use it.
    std::string modelPath;
    std::string snapshotPath;
    // Holds <map>.bsp, <map>.nav and optionally <map>.bbthreat.
    std::string mapsDirectory;
    // The bot's; the coordinators keep their own.
    std::uint32_t seed = 1;
};

// What happened in a replay. A rule that never applied is not tested by
// comparing two of them.
struct ReplayStats {
    bool hasThreats = false;
    bool hasCoordinatorModel = false;
    std::uint64_t frames = 0;
    std::uint64_t decisions = 0;
    // Decisions for which the bot had a threat place to watch, saw an enemy,
    // turned to where one it lost should be, and to where one it knows of
    // would come into sight.
    std::uint64_t threatPlaces = 0;
    std::uint64_t enemiesInSight = 0;
    std::uint64_t enemiesLost = 0;
    std::uint64_t enemiesKnown = 0;
    // Decisions with a lookout point, and with a way to where the coordinator
    // sends the bot.
    std::uint64_t lookouts = 0;
    std::uint64_t led = 0;
};

// Puts a learned bot in the recorder's place in every frame of a recording,
// through the interface servers use, and writes a line for each: the bits of
// its command and of its lookout point. The bot's commands lead nowhere: the
// next frame shows it where the recorder was and looked. The same input gives
// the same file, so that two builds of the library whose files are equal play
// alike. Without success there is no output file.
bool ReplayRecording(const ReplayInput &input, const std::string &outputPath, ReplayStats &stats, std::string &error);

} // namespace cse::botbrain::demo
