#include "nade_places.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include "botbrain/botbrain.h"
#include "little_endian.h"

namespace cse::botbrain {

namespace {

constexpr char NadePlacesMagic[8] = { 'B', 'B', 'N', 'P', 'L', 'A', 'C', 'E' };
// Header field offsets.
constexpr std::size_t VersionOffset = 8;
constexpr std::size_t MapCrcOffset = 12;
constexpr std::size_t ThrowCountOffset = 16;
constexpr std::size_t RecordingsOffset = 20;
// Field offsets of a throw.
constexpr std::size_t OriginOffset = 0;
constexpr std::size_t BurstOffset = 6;
constexpr std::size_t PitchOffset = 12;
constexpr std::size_t YawOffset = 14;
constexpr std::size_t SecondsOffset = 16;
constexpr std::size_t FlagsOffset = 17;
constexpr std::size_t RecordingOffset = 18;
constexpr std::size_t AxisBytes = 2;
constexpr float ViewScale = 100.0f;
constexpr float MostSeconds = 255.0f;
constexpr float SteepestPitch = 90.0f;
constexpr float HalfTurn = 180.0f;
constexpr float FullTurn = 360.0f;
// The flags: the kind's index, the team, whether the bomb was down and whether
// it was on a public server.
constexpr unsigned KindMask = 0x3u;
constexpr unsigned CounterTerroristFlag = 0x4u;
constexpr unsigned PlantedFlag = 0x8u;
constexpr unsigned PublicFlag = 0x10u;
constexpr unsigned KnownFlags = KindMask | CounterTerroristFlag | PlantedFlag | PublicFlag;
// Counter-Strike weapon ids of an explosive, a flash and a smoke.
constexpr std::array<int, 3> KindIds = { 4, 25, 9 };

// People within this distance of each other, on the same floor, stand at the
// same place; throws this near in time belong to the same part of the round.
constexpr float OriginReach = 250.0f;
constexpr float OriginHeight = 100.0f;
constexpr float TimeReach = 10.0f;
// Bursts this near each other were thrown at the same place, as the sharing of
// targets among teammates has it.
constexpr float PlaceReach = 300.0f;
// A place needs this many throws, of this many recordings: one person's habit
// is not where people throw.
constexpr int LeastThrows = 3;
constexpr int LeastRecordings = 2;
// Comparing every pair of more throws than this takes too long for a frame; the
// nearest ones to the asker count.
constexpr std::size_t MostThrows = 256;

void PutU16(std::vector<std::uint8_t> &bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFu);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

std::uint16_t ReadU16(const std::uint8_t *data) {
    return static_cast<std::uint16_t>(data[0] | (data[1] << 8));
}

float ReadS16(const std::uint8_t *data) {
    return static_cast<float>(static_cast<std::int16_t>(ReadU16(data)));
}

bool Fits(float value) {
    return std::isfinite(value) && std::fabs(value) < static_cast<float>(std::numeric_limits<std::int16_t>::max());
}

bool Fits(const Vec3 &value) {
    return Fits(value.x) && Fits(value.y) && Fits(value.z);
}

void PutS16(std::vector<std::uint8_t> &bytes, std::size_t offset, float value) {
    PutU16(bytes, offset, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(value))));
}

void PutPoint(std::vector<std::uint8_t> &bytes, std::size_t offset, const Vec3 &point) {
    PutS16(bytes, offset, point.x);
    PutS16(bytes, offset + AxisBytes, point.y);
    PutS16(bytes, offset + 2 * AxisBytes, point.z);
}

Vec3 ReadPoint(const std::uint8_t *data) {
    return Vec3(ReadS16(data), ReadS16(data + AxisBytes), ReadS16(data + 2 * AxisBytes));
}

struct Match {
    const PersonThrow *thrown = nullptr;
    float distance = 0.0f;
    // Throws at the same place, itself included, that no place has yet, and what
    // they weigh.
    int around = 0;
    float weight = 0.0f;
    bool placed = false;    // counted for a place already
};

} // namespace

bool NadePlaces::Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::string &error) {
    Clear();
    if (data == nullptr || size < NadePlacesHeaderBytes
        || std::memcmp(data, NadePlacesMagic, sizeof(NadePlacesMagic)) != 0) {
        error = "not a file of people's grenade places";
        return false;
    }

    if (ReadU32(data + VersionOffset) != NadePlacesFileVersion) {
        error = "unsupported version of people's grenade places";
        return false;
    }

    if (ReadU32(data + MapCrcOffset) != mapCrc) {
        error = "people's grenade places were built for a different build of the map";
        return false;
    }

    const std::size_t count = ReadU32(data + ThrowCountOffset);
    const std::size_t bytes = size - NadePlacesHeaderBytes;
    if (count == 0 || bytes % NadeThrowBytes != 0 || bytes / NadeThrowBytes != count) {
        error = "the file of people's grenade places has the wrong size";
        return false;
    }

    std::vector<PersonThrow> throws(count);
    const std::uint8_t *cursor = data + NadePlacesHeaderBytes;
    for (PersonThrow &thrown : throws) {
        const unsigned flags = cursor[FlagsOffset];
        const std::size_t kind = flags & KindMask;
        thrown.origin = ReadPoint(cursor + OriginOffset);
        thrown.burst = ReadPoint(cursor + BurstOffset);
        thrown.pitch = ReadS16(cursor + PitchOffset) / ViewScale;
        thrown.yaw = ReadS16(cursor + YawOffset) / ViewScale;
        thrown.roundSeconds = cursor[SecondsOffset];
        if (kind >= KindIds.size() || (flags & ~KnownFlags) != 0 || std::fabs(thrown.pitch) > SteepestPitch
            || std::fabs(thrown.yaw) > HalfTurn) {
            error = "the file of people's grenade places holds invalid values";
            return false;
        }

        thrown.weaponId = KindIds[kind];
        thrown.team = (flags & CounterTerroristFlag) != 0 ? BB_TEAM_CT : BB_TEAM_TERRORIST;
        thrown.planted = (flags & PlantedFlag) != 0;
        thrown.professional = (flags & PublicFlag) == 0;
        thrown.recording = ReadU16(cursor + RecordingOffset);
        cursor += NadeThrowBytes;
    }

    m_throws = std::move(throws);
    const auto professionals = std::count_if(m_throws.begin(), m_throws.end(),
        [](const PersonThrow &thrown) { return thrown.professional; });
    const auto others = static_cast<std::ptrdiff_t>(m_throws.size()) - professionals;
    if (professionals > 0 && others > 0) {
        m_publicWeight = std::clamp(static_cast<float>(professionals) / static_cast<float>(others),
            1.0f / MostPublicWeight, MostPublicWeight);
    }

    return true;
}

std::vector<std::uint8_t> NadePlaces::Serialize(std::uint32_t mapCrc, std::uint32_t recordings,
    const std::vector<PersonThrow> &throws) {
    std::vector<std::uint8_t> bytes(NadePlacesHeaderBytes, 0);
    std::uint32_t count = 0;
    for (const PersonThrow &thrown : throws) {
        const auto kind = std::find(KindIds.begin(), KindIds.end(), thrown.weaponId);
        const bool fits = Fits(thrown.origin) && Fits(thrown.burst) && std::isfinite(thrown.yaw)
            && std::fabs(thrown.pitch) <= SteepestPitch && thrown.roundSeconds >= 0.0f;
        if (kind == KindIds.end() || !fits || (thrown.team != BB_TEAM_TERRORIST && thrown.team != BB_TEAM_CT)
            || thrown.recording < 0 || thrown.recording > std::numeric_limits<std::uint16_t>::max()) {
            continue;
        }

        const std::size_t offset = bytes.size();
        bytes.resize(offset + NadeThrowBytes, 0);
        PutPoint(bytes, offset + OriginOffset, thrown.origin);
        PutPoint(bytes, offset + BurstOffset, thrown.burst);
        PutS16(bytes, offset + PitchOffset, thrown.pitch * ViewScale);
        PutS16(bytes, offset + YawOffset, std::remainder(thrown.yaw, FullTurn) * ViewScale);
        bytes[offset + SecondsOffset] = static_cast<std::uint8_t>(std::min(thrown.roundSeconds, MostSeconds));
        bytes[offset + FlagsOffset] = static_cast<std::uint8_t>(static_cast<unsigned>(kind - KindIds.begin())
            | (thrown.team == BB_TEAM_CT ? CounterTerroristFlag : 0u) | (thrown.planted ? PlantedFlag : 0u)
            | (thrown.professional ? 0u : PublicFlag));
        PutU16(bytes, offset + RecordingOffset, static_cast<std::uint16_t>(thrown.recording));
        count++;
    }

    std::memcpy(bytes.data(), NadePlacesMagic, sizeof(NadePlacesMagic));
    PutU32(bytes, VersionOffset, NadePlacesFileVersion);
    PutU32(bytes, MapCrcOffset, mapCrc);
    PutU32(bytes, ThrowCountOffset, count);
    PutU32(bytes, RecordingsOffset, recordings);
    return bytes;
}

void NadePlaces::Find(const NadeQuery &query, std::size_t limit, std::vector<NadePlace> &places) const {
    places.clear();
    if (!Fits(query.origin) || !std::isfinite(query.roundSeconds)) {
        return;
    }

    // Beyond what a file holds, late is late.
    const float seconds = std::min(query.roundSeconds, MostSeconds);
    std::vector<Match> matches;
    for (const PersonThrow &thrown : m_throws) {
        const Vec3 gap = thrown.origin - query.origin;
        if (thrown.team != query.team || thrown.planted != query.planted || std::fabs(gap.x) > OriginReach
            || std::fabs(gap.y) > OriginReach || std::fabs(gap.z) > OriginHeight
            || std::fabs(thrown.roundSeconds - seconds) > TimeReach) {
            continue;
        }

        const float distance = Length2D(gap);
        if (distance <= OriginReach) {
            matches.push_back({ &thrown, distance });
        }
    }

    const auto nearer = [](const Match &left, const Match &right) {
        return left.distance < right.distance;
    };
    std::stable_sort(matches.begin(), matches.end(), nearer);
    if (matches.size() > MostThrows) {
        matches.resize(MostThrows);
    }

    const auto together = [](const Match &left, const Match &right) {
        return left.thrown->weaponId == right.thrown->weaponId
            && Length(left.thrown->burst - right.thrown->burst) <= PlaceReach;
    };
    const auto weightOf = [this](const Match &match) {
        return match.thrown->professional ? 1.0f : m_publicWeight;
    };
    for (Match &match : matches) {
        for (const Match &other : matches) {
            if (together(match, other)) {
                match.around++;
                match.weight += weightOf(other);
            }
        }
    }

    while (places.size() < limit) {
        Match *middle = nullptr;
        for (Match &match : matches) {
            if (!match.placed && match.around >= LeastThrows && (middle == nullptr || match.weight > middle->weight)) {
                middle = &match;
            }
        }

        if (middle == nullptr) {
            return;
        }

        NadePlace place;
        place.weaponId = middle->thrown->weaponId;
        place.burst = middle->thrown->burst;
        place.throws = middle->around;
        place.weight = middle->weight;
        std::vector<int> recordings;
        const Match center = *middle;
        for (Match &match : matches) {
            if (match.placed || !together(center, match)) {
                continue;
            }

            match.placed = true;
            for (Match &other : matches) {
                if (together(match, other)) {
                    other.around--;
                    other.weight -= weightOf(match);
                }
            }

            if (std::find(recordings.begin(), recordings.end(), match.thrown->recording) == recordings.end()) {
                recordings.push_back(match.thrown->recording);
            }

            if (place.viewCount < NadePlaceViews) {
                place.views[static_cast<std::size_t>(place.viewCount)] = { match.thrown->pitch, match.thrown->yaw };
                place.viewCount++;
            }
        }

        if (recordings.size() >= static_cast<std::size_t>(LeastRecordings)) {
            places.push_back(place);
        }
    }
}

} // namespace cse::botbrain
