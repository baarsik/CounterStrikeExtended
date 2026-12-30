#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "vec3.h"

namespace cse::botbrain {

// How open a place is to where enemies usually are. People begin to stand less often in the open than
// under cover, stand shorter there and go on sooner; the policy stops everywhere alike.
constexpr int StopClasses = 3;
enum StopClass {
    StopUnknown = -1,    // nobody was there in the recordings
    StopCovered = 0,
    StopBetween = 1,
    StopOpen = 2,
};

// For each place of a map how many of the places that enemies usually are at see a man who stands there, learned
// from recordings that show every player. Files of it ("BBOPENPL", version 1) come from tools/botbrain_stops.py;
// docs/bot-brain.md describes the layout.
constexpr std::uint32_t OpenFileVersion = 1;
constexpr std::size_t OpenHeaderBytes = 64;
// Terrorists, then counter-terrorists.
constexpr int OpenTeams = 2;
// A cell of the grid is as wide and long as this, and as tall, in units. Players are in the one of their feet.
constexpr int OpenCellUnits = 100;
constexpr int OpenCellHeight = 90;
// The places of enemies that were looked from.
constexpr int OpenEnemyPlaces = 300;
constexpr int OpenMaxGrid = 1024;
constexpr std::size_t OpenMaxCells = std::size_t { 1 } << 20;

class OpenPlaces {
public:
    // Reads a file from memory for a map with this CRC; on failure there are no places.
    bool Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::string &error);

    bool Loaded() const {
        return !m_seen.empty();
    }

    // How open the place is where a player of this team has its feet.
    StopClass ClassAt(int team, const Vec3 &feet) const;

    void Clear() {
        m_seen.clear();
    }

private:
    std::array<int, 3> m_low {};
    std::array<int, 3> m_size {};
    // Up to the first a place is covered, over the second it is open.
    std::array<int, 2> m_cuts {};
    // Teams first, then the steps up, along y and along x.
    std::vector<std::uint8_t> m_seen;
};

// The factors on the odds that a bot begins to stand and that one that stands goes on.
struct StopFactors {
    float begin = 1.0f;
    float leave = 1.0f;
};

// Those factors for each class of place, by how old the round is. Files of them ("BBSTOPS", version 1) come from the
// same tool.
constexpr std::uint32_t StopFileVersion = 1;
constexpr std::size_t StopHeaderBytes = 32;
// The ages begin so many seconds after the freeze time ended. Before the first of them people begin more stands
// than bots, wherever they are, and a bot stops as it learned.
constexpr int StopAges = 2;
constexpr std::array<float, StopAges> StopAgeStarts = { 10.0f, 30.0f };
// Factors beyond these are refused: they would make another player of the bot.
constexpr float StopLeastFactor = 0.25f;
constexpr float StopMostFactor = 4.0f;

class StopTable {
public:
    // Reads a file from memory; on failure there are no factors.
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);

    bool Loaded() const {
        return m_loaded;
    }

    // The factors at a place of this class so long after the freeze time ended; 1 where nothing is known.
    StopFactors At(StopClass place, float roundSeconds) const;

    void Clear() {
        m_loaded = false;
    }

private:
    bool m_loaded = false;
    // Of beginning, then of leaving, by age.
    std::array<std::array<std::array<float, StopClasses>, StopAges>, 2> m_factors {};
};

} // namespace cse::botbrain
