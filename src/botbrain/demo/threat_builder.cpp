#include "threat_builder.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "features.h"
#include "message_parser.h"
#include "world.h"

namespace cse::botbrain::demo {

namespace {

constexpr float SecondsPerMinute = 60.0f;

bool IsFighter(const bb_player_state &player) {
    return (player.flags & BB_PLAYER_ALIVE) != 0 && (player.team == BB_TEAM_TERRORIST || player.team == BB_TEAM_CT);
}

bool Finite(const bb_vec3 &value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

ThreatBuilder::ThreatBuilder(const World &world, std::uint32_t minSightings)
    : m_world(world), m_minSightings(minSightings) {
    const std::size_t areas = world.HasMapData() ? world.Navigation().Areas().size() : 0;
    m_buckets.resize(areas * ThreatTeams);
}

ThreatBuilder::Bucket &ThreatBuilder::BucketFor(int team, int area) {
    const std::size_t areas = m_buckets.size() / ThreatTeams;
    const std::size_t block = team == BB_TEAM_TERRORIST ? 0 : 1;
    return m_buckets[block * areas + static_cast<std::size_t>(area)];
}

bool ThreatBuilder::Add(SnapshotReader &reader, std::string &error) {
    if (!m_world.HasMapData()) {
        error = "threats need map data";
        return false;
    }

    // When each enemy was last in sight, by entity index; negative when not
    // in this life.
    constexpr float NeverSeen = -1.0f;
    std::array<float, MaxPlayers + 1> lastSeen {};
    lastSeen.fill(NeverSeen);
    bool alive = false;
    float lastTime = 0.0f;
    float nextDecision = 0.0f;
    const std::size_t regionCount = static_cast<std::size_t>(m_world.RegionCount());

    SnapshotFrame frame;
    while (reader.Next(frame, error)) {
        const bb_snapshot &snapshot = frame.snapshot;
        const float time = snapshot.time;
        const bool usable = snapshot.self < frame.players.size() && IsFighter(frame.players[snapshot.self])
            && Finite(frame.players[snapshot.self].origin);
        if (!usable || (alive && (time < lastTime || time - lastTime > MaxObservationGap))) {
            lastSeen.fill(NeverSeen);
            alive = false;
        }

        if (!usable) {
            continue;
        }

        if (!alive) {
            alive = true;
            nextDecision = time;
        }

        lastTime = time;
        if (time < nextDecision) {
            continue;
        }

        nextDecision += DecisionSeconds;
        if (nextDecision <= time) {
            nextDecision = time + DecisionSeconds;
        }

        m_stats.decisions++;
        const bb_player_state &self = frame.players[snapshot.self];
        const int area = m_world.AreaFor(ToVec3(self.origin));
        if (area < 0) {
            continue;
        }

        Bucket &bucket = BucketFor(self.team, area);
        bucket.seconds += DecisionSeconds;
        for (const bb_player_state &player : frame.players) {
            if (&player == &self || !IsFighter(player) || player.team == self.team || !Finite(player.origin)
                || player.entity_index < 1 || player.entity_index > MaxPlayers
                || !SeesPlayer(m_world, snapshot, player.entity_index)) {
                continue;
            }

            float &seen = lastSeen[static_cast<std::size_t>(player.entity_index)];
            const bool first = seen < 0.0f || time - seen >= ThreatReappearSeconds;
            seen = time;
            const int region = m_world.RegionFor(ToVec3(player.origin));
            if (!first || region < 0) {
                continue;
            }

            if (bucket.regions.empty()) {
                bucket.regions.resize(regionCount);
            }

            Tally &tally = bucket.regions[static_cast<std::size_t>(region)];
            tally.count++;
            tally.sum = tally.sum + EyePosition(player);
            bucket.sightings++;
            m_stats.sightings++;
        }
    }

    if (!error.empty()) {
        return false;
    }

    m_stats.recordings++;
    return true;
}

ThreatCell ThreatBuilder::CellOf(const Bucket &bucket) const {
    ThreatCell cell;
    if (bucket.sightings == 0 || bucket.seconds <= 0.0f) {
        return cell;
    }

    cell.rate = static_cast<float>(bucket.sightings) / bucket.seconds * SecondsPerMinute;
    std::vector<int> order(bucket.regions.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&bucket](int left, int right) {
        return bucket.regions[static_cast<std::size_t>(left)].count
            > bucket.regions[static_cast<std::size_t>(right)].count;
    });

    for (int slot = 0; slot < ThreatSlots && slot < static_cast<int>(order.size()); slot++) {
        const Tally &tally = bucket.regions[static_cast<std::size_t>(order[static_cast<std::size_t>(slot)])];
        if (tally.count == 0) {
            break;
        }

        ThreatPlace &place = cell.places[static_cast<std::size_t>(slot)];
        place.share = static_cast<float>(tally.count) / static_cast<float>(bucket.sightings);
        place.point = tally.sum * (1.0f / static_cast<float>(tally.count));
    }

    return cell;
}

std::vector<std::uint8_t> ThreatBuilder::Finish() const {
    const std::size_t areas = m_buckets.size() / ThreatTeams;
    const std::size_t regionCount = static_cast<std::size_t>(m_world.RegionCount());
    std::vector<ThreatCell> cells(m_buckets.size());
    for (std::size_t block = 0; block < ThreatTeams; block++) {
        // Each region's sightings, for areas with too few of their own.
        std::vector<Bucket> regions(regionCount);
        for (std::size_t region = 0; region < regionCount; region++) {
            Bucket &merged = regions[region];
            merged.regions.resize(regionCount);
            for (int area : m_world.RegionAt(static_cast<int>(region)).areas) {
                const Bucket &bucket = m_buckets[block * areas + static_cast<std::size_t>(area)];
                merged.seconds += bucket.seconds;
                merged.sightings += bucket.sightings;
                for (std::size_t index = 0; index < bucket.regions.size(); index++) {
                    merged.regions[index].count += bucket.regions[index].count;
                    merged.regions[index].sum = merged.regions[index].sum + bucket.regions[index].sum;
                }
            }
        }

        for (std::size_t area = 0; area < areas; area++) {
            const Bucket &bucket = m_buckets[block * areas + area];
            if (bucket.sightings >= m_minSightings) {
                cells[block * areas + area] = CellOf(bucket);
                continue;
            }

            const int region = m_world.RegionOfArea(static_cast<int>(area));
            if (region >= 0 && regions[static_cast<std::size_t>(region)].sightings >= m_minSightings) {
                cells[block * areas + area] = CellOf(regions[static_cast<std::size_t>(region)]);
            }
        }
    }

    return ThreatMap::Serialize(m_world.MapCrc(), m_stats.recordings, cells);
}

} // namespace cse::botbrain::demo
