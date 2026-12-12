#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "snapshot_file.h"

namespace cse::botbrain {
class World;
}

namespace cse::botbrain::demo {

// Coordinator training data ("BBTEAMS", version 2), from recordings that
// show every player (spectators and HLTV): every TeamDecisionSeconds of a
// live round, one sample per live player of each team, kept at random with
// odds TeamSampleShare and labelled with its next stop (see
// TeamStaySeconds). Each sample shows the coordinator a random part of its
// teammates as already sent to where they went, as the coordinator sees the
// players it sent before.
//
// Little-endian: a 64-byte header (the magic, the version, the header size,
// TeamFeatureVersion, TeamGlobalFeatures, TeamRegionFeatures, the map's
// region count, the map CRC, the sample count), then per sample a u16 label
// region, a u16 round number, a u16 team, two bytes of zero, the global
// features and then each region's features, as f16.
constexpr std::uint32_t TeamSetVersion = 2;
constexpr std::size_t TeamSetHeaderBytes = 64;
// Samples two seconds apart differ little; a share keeps files of every
// region's features small.
constexpr float TeamSampleShare = 0.25f;
constexpr std::size_t TeamSampleHeaderBytes = 8;

struct TeamSetStats {
    std::uint64_t frames = 0;
    std::uint32_t rounds = 0;
    std::uint64_t samples = 0;
};

// Builds the samples of one recording of the world's map.
bool BuildTeamSet(const World &world, SnapshotReader &reader, std::uint64_t seed, std::vector<std::uint8_t> &out,
    TeamSetStats &stats, std::string &error);

} // namespace cse::botbrain::demo
