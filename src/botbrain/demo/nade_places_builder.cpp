#include "nade_places_builder.h"

#include <algorithm>

#include "round_clock.h"
#include "vec3.h"

namespace cse::botbrain::demo {

namespace {

// The server's clock may go back a little and on again: of 200 steps back in 500 recordings
// 194 were shorter than a second and 6 longer than ten, where the clock started anew.
constexpr float ClockSlackSeconds = 1.0f;

// A part of a recording by one clock of the server.
struct ClockPart {
    float first = 0.0f;
    float last = 0.0f;
    std::vector<float> starts;    // of its rounds
};

// The part that a time of a throw is of, or null where that is not known: the file of
// throws does not say which clock they go by, so of several parts just one may have it.
const ClockPart *PartOf(const std::vector<ClockPart> &parts, float time) {
    if (parts.size() == 1) {
        return &parts.front();
    }

    const ClockPart *found = nullptr;
    for (const ClockPart &part : parts) {
        if (time < part.first || time > part.last) {
            continue;
        }

        if (found != nullptr) {
            return nullptr;
        }

        found = &part;
    }

    return found;
}

} // namespace

bool NadePlacesBuilder::Add(SnapshotReader &reader, const GrenadeFile &grenades, bool professional,
    std::string &error) {
    const SnapshotFileHeader &header = reader.Header();
    if (header.mapCrc != grenades.mapCrc || header.mapName != grenades.mapName) {
        error = "the throws are of another demo than the snapshots";
        return false;
    }

    std::vector<ClockPart> parts;
    RoundClock clock;
    SnapshotFrame frame;
    while (reader.Next(frame, error)) {
        const float time = frame.snapshot.time;
        if (parts.empty() || time < parts.back().last - ClockSlackSeconds) {
            parts.push_back({ time, time, {} });
        }

        parts.back().last = std::max(parts.back().last, time);
        clock.Update(frame.snapshot.round, time);
        std::vector<float> &starts = parts.back().starts;
        if (clock.Started() && (starts.empty() || starts.back() != clock.Start())) {
            starts.push_back(clock.Start());
        }
    }

    if (!error.empty()) {
        return false;
    }

    // Longer than any round: the start of the throw's own is missing.
    constexpr float LongestRoundSeconds = 600.0f;
    const bool spectator = (header.flags & SnapshotFromSpectator) != 0;
    const int recording = static_cast<int>(m_stats.recordings);
    std::size_t taken = 0;
    for (const GrenadeThrow &thrown : grenades.throws) {
        const bool seen = (thrown.flags & GrenadeThrowSeen) != 0
            && (thrown.flags & (GrenadeBurstKnown | GrenadeBurstGuessed)) != 0;
        if (!seen || (!spectator && (thrown.flags & GrenadeByRecorder) == 0)) {
            continue;
        }

        const ClockPart *part = PartOf(parts, thrown.thrownAt);
        if (part == nullptr) {
            continue;
        }

        const std::vector<float> &starts = part->starts;
        const auto next = std::upper_bound(starts.begin(), starts.end(), thrown.thrownAt);
        if (next == starts.begin() || thrown.thrownAt - *(next - 1) > LongestRoundSeconds) {
            continue;
        }

        PersonThrow person;
        person.origin = ToVec3(thrown.origin);
        person.burst = ToVec3(thrown.burst);
        person.pitch = thrown.view.x;
        person.yaw = thrown.view.y;
        person.roundSeconds = thrown.thrownAt - *(next - 1);
        person.team = thrown.team;
        person.weaponId = thrown.weaponId;
        person.planted = (thrown.flags & GrenadeBombPlanted) != 0;
        person.professional = professional;
        person.recording = recording;
        m_throws.push_back(person);
        taken++;
    }

    (taken > 0 ? m_stats.recordings : m_stats.empty)++;
    return true;
}

std::vector<std::uint8_t> NadePlacesBuilder::Finish(std::uint32_t mapCrc) const {
    return NadePlaces::Serialize(mapCrc, m_stats.recordings, m_throws);
}

} // namespace cse::botbrain::demo
