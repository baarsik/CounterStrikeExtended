#pragma once

#include <cstdint>
#include <string>

#include "botbrain/botbrain.h"

namespace cse::botbrain::demo {

// What servers give their learned bots, the defaults of bot_brain_temperature,
// bot_brain_onset, bot_brain_odds_off, bot_brain_looks, bot_brain_stops and
// bot_brain_wall_looks (src/cstrike/regamedll/bot_brain_adapter.cpp). Keep them alike.
constexpr float ServerTemperature = 1.0f;
constexpr float ServerOnset = 1.0f;
constexpr std::uint32_t ServerOddsOff =
    BB_ODDS_WALL | BB_ODDS_LOOSE_FIRE | BB_ODDS_TRAVEL | BB_ODDS_QUIET_PITCH;
constexpr bb_looks_mode ServerLooks = BB_LOOKS_STEER;
constexpr std::uint32_t ServerStops = 1;
constexpr std::uint32_t ServerWallLooks = 1;

struct ReplayInput {
    // A policy; the coordinator model "coordinator.bbteam" and the held looks
    // "looks.bbintent" beside it are used when they are there, as servers use them, and so is
    // "stops.bbstops", which tells where bots stop.
    std::string modelPath;
    std::string snapshotPath;
    // Holds <map>.bsp, <map>.nav and optionally <map>.bbthreat, <map>.bbopen (how open its places are) and
    // <map>.bbplaces, the table of places, which is read only for a model that is told of them.
    std::string mapsDirectory;
    // The bot's; the coordinators keep their own.
    std::uint32_t seed = 1;
    // Where to write a rollout file (rollout.h), or empty for none. It holds what
    // the bot saw at each decision and how its rules shifted the odds, which
    // shows a change also where the same action was drawn. A model of version 2 is refused with it.
    std::string rolloutPath;
};

// What happened in a replay. A rule that never applied is not tested by
// comparing two of them.
struct ReplayStats {
    bool hasThreats = false;
    bool hasCoordinatorModel = false;
    bool hasLooks = false;
    // Whether the policy is told of places, and whether by the map's table rather than by the shape of each.
    bool knowsPlaces = false;
    bool hasPlaces = false;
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
    // Decisions while the coordinator sent the bot to back up a teammate, and
    // to a bomb site the enemy hit.
    std::uint64_t supports = 0;
    std::uint64_t rotations = 0;
    // Decisions where the bot stopped more or less often than it learned, for how open the place is.
    std::uint64_t stops = 0;
};

// Puts a learned bot in the recorder's place in every frame of a recording,
// through the interface servers use, and writes a line for each: the bits of
// its command and of its lookout point. The bot's commands lead nowhere: the
// next frame shows it where the recorder was and looked. The same input gives
// the same file, so that two builds of the library whose files are equal play
// alike. Without success there is no output file and no rollout, not even an
// earlier replay's; but outputs that are one of the files read, or one file, are
// refused with everything left as it was.
bool ReplayRecording(const ReplayInput &input, const std::string &outputPath, ReplayStats &stats, std::string &error);

} // namespace cse::botbrain::demo
