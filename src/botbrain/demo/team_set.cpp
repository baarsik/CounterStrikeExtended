#include "team_set.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "features.h"
#include "half.h"
#include "model.h"
#include "team.h"
#include "world.h"

namespace cse::botbrain::demo {

namespace {

constexpr char TeamSetMagic[8] = { 'B', 'B', 'T', 'E', 'A', 'M', 'S', '\0' };
// Where the header keeps the sample count.
constexpr std::size_t SampleCountOffset = 36;

struct Frame {
    float time = 0.0f;
    bb_round_state round {};
    std::vector<bb_player_state> players;
};

void PutU16(std::vector<std::uint8_t> &out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void PutU32(std::vector<std::uint8_t> &out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
    }
}

void SetU32(std::vector<std::uint8_t> &out, std::size_t offset, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out[offset++] = static_cast<std::uint8_t>((value >> shift) & 0xFFu);
    }
}

bool Alive(const bb_player_state &player) {
    return (player.flags & BB_PLAYER_ALIVE) != 0
        && (player.team == BB_TEAM_TERRORIST || player.team == BB_TEAM_CT);
}

} // namespace

bool BuildTeamSet(const World &world, SnapshotReader &reader, std::uint64_t seed, std::vector<std::uint8_t> &out,
    TeamSetStats &stats, std::string &error) {
    const int regions = world.RegionCount();
    if (!world.HasMapData() || regions <= 0 || regions > MaxTeamRegions) {
        error = "the map has no regions for a coordinator";
        return false;
    }

    std::vector<Frame> frames;
    SnapshotFrame decoded;
    while (reader.Next(decoded, error)) {
        frames.push_back({ decoded.snapshot.time, decoded.snapshot.round, decoded.players });
    }

    if (!error.empty()) {
        return false;
    }

    stats.frames += frames.size();

    // The round each frame is a live part of, or -1.
    std::vector<int> roundOf(frames.size(), -1);
    {
        TeamMemory marker(BB_TEAM_TERRORIST);
        int round = -1;
        float start = 0.0f;
        for (std::size_t index = 0; index < frames.size(); index++) {
            const Frame &frame = frames[index];
            marker.Update(world, frame.players.data(), static_cast<std::uint32_t>(frame.players.size()), frame.round,
                frame.time);
            if (!marker.RoundLive()) {
                continue;
            }

            if (round < 0 || marker.RoundStart() != start) {
                round++;
                start = marker.RoundStart();
            }

            roundOf[index] = round;
        }

        stats.rounds += static_cast<std::uint32_t>(round + 1);
    }

    // Every live player's region, by frame and entity index; -1 otherwise.
    std::vector<std::array<int, TeamEntityCount>> regionsOf(frames.size());
    for (std::size_t index = 0; index < frames.size(); index++) {
        regionsOf[index].fill(-1);
        for (const bb_player_state &player : frames[index].players) {
            if (Alive(player) && player.entity_index > 0 && player.entity_index < TeamEntityCount) {
                regionsOf[index][static_cast<std::size_t>(player.entity_index)] = world.RegionFor(FeetPosition(player));
            }
        }
    }

    // The next stop of a player at frame index: the first region it then
    // stays in for TeamStaySeconds, or where it is when its life, the round
    // or the horizon ends.
    auto labelFor = [&](std::size_t index, const bb_player_state &player) {
        const std::size_t entity = static_cast<std::size_t>(player.entity_index);
        int region = regionsOf[index][entity];
        float since = frames[index].time;
        const float until = frames[index].time + TeamHorizonSeconds;
        for (std::size_t later = index + 1; later < frames.size() && frames[later].time <= until; later++) {
            const int then = regionsOf[later][entity];
            if (roundOf[later] != roundOf[index] || then < 0) {
                break;
            }

            if (then != region) {
                region = then;
                since = frames[later].time;
            } else if (frames[later].time - since >= TeamStaySeconds) {
                break;
            }
        }

        return region;
    };

    out.clear();
    out.insert(out.end(), TeamSetMagic, TeamSetMagic + sizeof(TeamSetMagic));
    PutU32(out, TeamSetVersion);
    PutU32(out, static_cast<std::uint32_t>(TeamSetHeaderBytes));
    PutU32(out, TeamFeatureVersion);
    PutU32(out, static_cast<std::uint32_t>(TeamGlobalFeatures));
    PutU32(out, static_cast<std::uint32_t>(TeamRegionFeatures));
    PutU32(out, static_cast<std::uint32_t>(regions));
    PutU32(out, world.MapCrc());
    PutU32(out, 0);
    out.resize(TeamSetHeaderBytes, 0);

    Random random(seed);
    std::vector<float> global(TeamGlobalFeatures);
    std::vector<float> regionFeatures(static_cast<std::size_t>(regions) * TeamRegionFeatures);
    std::uint32_t samples = 0;
    for (const int team : { static_cast<int>(BB_TEAM_TERRORIST), static_cast<int>(BB_TEAM_CT) }) {
        TeamMemory memory(team);
        int lastRound = -1;
        float nextSample = 0.0f;
        for (std::size_t index = 0; index < frames.size(); index++) {
            const Frame &frame = frames[index];
            const std::uint32_t count = static_cast<std::uint32_t>(frame.players.size());
            memory.Update(world, frame.players.data(), count, frame.round, frame.time);
            if (roundOf[index] < 0 || !memory.RoundLive()) {
                continue;
            }

            if (roundOf[index] != lastRound) {
                lastRound = roundOf[index];
                nextSample = frame.time;
            }

            if (frame.time < nextSample) {
                continue;
            }

            nextSample += TeamDecisionSeconds;
            std::vector<std::uint32_t> teamPlayers;
            for (std::uint32_t player = 0; player < count; player++) {
                if (Alive(frame.players[player]) && frame.players[player].team == team) {
                    teamPlayers.push_back(player);
                }
            }

            for (const std::uint32_t self : teamPlayers) {
                if (random.Uniform() >= TeamSampleShare) {
                    continue;
                }

                const int label = labelFor(index, frame.players[self]);
                if (label < 0) {
                    continue;
                }

                // A random part of the teammates, already sent where they went.
                std::vector<std::uint32_t> others;
                for (const std::uint32_t player : teamPlayers) {
                    if (player != self) {
                        others.push_back(player);
                    }
                }

                for (std::size_t slot = others.size(); slot > 1; slot--) {
                    std::swap(others[slot - 1], others[static_cast<std::size_t>(random.Next() % slot)]);
                }

                const std::size_t sent = static_cast<std::size_t>(random.Next() % (others.size() + 1));
                std::vector<int> assigned(count, -1);
                for (std::size_t slot = 0; slot < sent; slot++) {
                    assigned[others[slot]] = labelFor(index, frame.players[others[slot]]);
                }

                memory.Describe(world, frame.players.data(), count, self, assigned.data(), frame.time, global.data(),
                    regionFeatures.data());
                PutU16(out, static_cast<std::uint16_t>(label));
                PutU16(out, static_cast<std::uint16_t>(roundOf[index]));
                PutU16(out, static_cast<std::uint16_t>(team));
                PutU16(out, 0);
                for (const float value : global) {
                    PutU16(out, FloatToHalf(value));
                }

                for (const float value : regionFeatures) {
                    PutU16(out, FloatToHalf(value));
                }

                samples++;
            }
        }
    }

    SetU32(out, SampleCountOffset, samples);
    stats.samples += samples;
    return true;
}

} // namespace cse::botbrain::demo
