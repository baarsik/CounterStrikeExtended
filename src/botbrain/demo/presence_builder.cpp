#include "presence_builder.h"

#include <algorithm>
#include <cmath>

#include "features.h"
#include "message_parser.h"
#include "round_clock.h"
#include "world.h"

namespace cse::botbrain::demo {

namespace {

constexpr float SampleSeconds = 0.5f;
// A part of the round sampled less than this (five minutes) takes the shares
// of the part before it.
constexpr std::uint32_t MinBinSamples = 600;
constexpr float ShareScale = 255.0f;

bool Alive(const bb_player_state &player) {
    return (player.flags & BB_PLAYER_ALIVE) != 0 && (player.team == BB_TEAM_TERRORIST || player.team == BB_TEAM_CT)
        && std::isfinite(player.origin.x) && std::isfinite(player.origin.y) && std::isfinite(player.origin.z);
}

} // namespace

PresenceBuilder::PresenceBuilder(const World &world) : m_world(world) {
    const std::size_t areas = world.HasMapData() ? world.Navigation().Areas().size() : 0;
    m_near.resize(areas * PresenceTeams);
}

void PresenceBuilder::Count(const std::vector<bb_player_state> &players, std::size_t bin) {
    const std::vector<NavArea> &areas = m_world.Navigation().Areas();
    m_samples[bin]++;
    m_stats.samples++;
    for (std::size_t block = 0; block < PresenceTeams; block++) {
        const int enemies = block == 0 ? BB_TEAM_CT : BB_TEAM_TERRORIST;
        std::vector<Vec3> feet;
        for (const bb_player_state &player : players) {
            if (Alive(player) && player.team == enemies) {
                feet.push_back(FeetPosition(player));
            }
        }

        for (std::size_t area = 0; area < areas.size(); area++) {
            const Vec3 &center = areas[area].center;
            const bool near = std::any_of(feet.begin(), feet.end(),
                [&center](const Vec3 &enemy) { return Length(enemy - center) <= PresenceReach; });
            m_near[block * areas.size() + area][bin] += near ? 1 : 0;
        }
    }
}

bool PresenceBuilder::Add(SnapshotReader &reader, std::string &error) {
    if (!m_world.HasMapData()) {
        error = "presence needs map data";
        return false;
    }

    if ((reader.Header().flags & SnapshotFromSpectator) == 0) {
        error = "a player's own recording does not show every player";
        return false;
    }

    RoundClock clock;
    float roundStart = 0.0f;
    float nextSample = 0.0f;
    bool live = false;
    // The round is decided, or the next one's freeze time is on, which a spectator's
    // recording does not tell: a team is out, or one of the dead stands again.
    bool over = false;
    std::array<bool, MaxPlayers + 1> dead {};
    SnapshotFrame frame;
    while (reader.Next(frame, error)) {
        const float time = frame.snapshot.time;
        clock.Update(frame.snapshot.round, time);
        if (!clock.Started()) {
            live = false;
            continue;
        }

        if (!live || clock.Start() != roundStart) {
            live = true;
            roundStart = clock.Start();
            nextSample = time;
            over = false;
            dead.fill(false);
            m_stats.rounds++;
        }

        std::array<bool, PresenceTeams> stands {};
        for (const bb_player_state &player : frame.players) {
            if (player.entity_index < 1 || player.entity_index > MaxPlayers) {
                continue;
            }

            bool &died = dead[static_cast<std::size_t>(player.entity_index)];
            const bool alive = Alive(player);
            over = over || (alive && died);
            died = !alive;
            if (alive) {
                stands[player.team == BB_TEAM_TERRORIST ? 0 : 1] = true;
            }
        }

        over = over || !stands[0] || !stands[1];
        if (over || time < nextSample) {
            continue;
        }

        nextSample = std::max(nextSample + SampleSeconds, time);
        const std::size_t bin = static_cast<std::size_t>((time - roundStart) / PresenceBinSeconds);
        Count(frame.players, std::min<std::size_t>(bin, PresenceBins - 1));
    }

    if (!error.empty()) {
        return false;
    }

    m_stats.recordings++;
    return true;
}

std::vector<std::uint8_t> PresenceBuilder::Finish() const {
    std::vector<PresenceCell> cells(m_near.size());
    for (std::size_t cell = 0; cell < cells.size(); cell++) {
        for (std::size_t bin = 0; bin < PresenceBins; bin++) {
            if (m_samples[bin] < MinBinSamples && bin > 0) {
                cells[cell][bin] = cells[cell][bin - 1];
                continue;
            }

            const float share = m_samples[bin] == 0
                ? 0.0f
                : static_cast<float>(m_near[cell][bin]) / static_cast<float>(m_samples[bin]);
            cells[cell][bin] = static_cast<std::uint8_t>(std::lround(share * ShareScale));
        }
    }

    return PresenceMap::Serialize(m_world.MapCrc(), m_stats.recordings, cells);
}

} // namespace cse::botbrain::demo
