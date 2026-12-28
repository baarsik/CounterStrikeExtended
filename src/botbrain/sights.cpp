#include "sights.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace cse::botbrain {

namespace {

constexpr float RadiansToDegrees = 180.0f / 3.14159265358979f;
constexpr float HalfCircle = 180.0f;

// The cells of the table of directions.
constexpr float CellWidth = 96.0f;
constexpr float CellHeight = 80.0f;
// What can be seen is looked up for eyes this far apart; a player's eye is at least twice as far from any wall.
constexpr float EyeGrid = 16.0f;

// Coordinates of cells and of eyes' grid as a key; no map reaches farther than 2^15 units.
std::uint64_t KeyOf(int x, int y, int z) {
    constexpr int KeyBits = 20;
    static constexpr int KeyMiddle = 1 << (KeyBits - 1);
    static constexpr std::uint64_t KeyMask = (std::uint64_t { 1 } << KeyBits) - 1;
    const auto part = [](int value) {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(value) + KeyMiddle) & KeyMask;
    };
    return (part(x) << (2 * KeyBits)) | (part(y) << KeyBits) | part(z);
}

int CellOf(float value, float size) {
    return static_cast<int>(std::floor(value / size));
}

int BinOf(float degrees) {
    const int bin = static_cast<int>(std::floor((degrees + HalfCircle) / SightBinDegrees));
    return ((bin % SightBinCount) + SightBinCount) % SightBinCount;
}

using Ring = std::array<float, SightBinCount>;

// Each bin with a share of those beside it.
Ring Smoothed(const Ring &ring, float own) {
    const float beside = 0.5f * (1.0f - own);
    Ring smooth;
    for (int bin = 0; bin < SightBinCount; bin++) {
        const auto left = static_cast<std::size_t>((bin + SightBinCount - 1) % SightBinCount);
        const auto right = static_cast<std::size_t>((bin + 1) % SightBinCount);
        smooth[static_cast<std::size_t>(bin)] =
            own * ring[static_cast<std::size_t>(bin)] + beside * (ring[left] + ring[right]);
    }

    return smooth;
}

float SumOf(const Ring &ring) {
    float sum = 0.0f;
    for (const float value : ring) {
        sum += value;
    }

    return sum;
}

float *RingOf(Sights &sights, int ring) {
    return sights.rings.data() + ring * SightRingInputs;
}

} // namespace

void Sights::Turned(float yaw, float *inputs) const {
    const float turn = yaw / SightBinDegrees;
    const float whole = std::floor(turn);
    const float part = turn - whole;
    const int first = ((static_cast<int>(whole) % SightBinCount) + SightBinCount) % SightBinCount;
    for (int ring = 0; ring < SightRingCount; ring++) {
        const float *from = rings.data() + ring * SightRingInputs;
        for (int bin = 0; bin < SightBinCount; bin++) {
            const int here = (first + bin) % SightBinCount;
            const int next = (here + 1) % SightBinCount;
            *inputs++ = from[here] * (1.0f - part) + from[next] * part;
        }

        *inputs++ = from[SightBinCount];
    }
}

bool Sights::PitchAt(float yaw, float &degrees) const {
    const int middle = BinOf(yaw);
    float total = 0.0f;
    float sum = 0.0f;
    for (int aside = -1; aside <= 1; aside++) {
        const auto bin = static_cast<std::size_t>((middle + aside + SightBinCount) % SightBinCount);
        total += weight[bin];
        sum += pitch[bin];
    }

    if (total <= 0.0f) {
        return false;
    }

    degrees = sum / total;
    return true;
}

const char *SightMap::Read(ValueReader &reader) {
    constexpr std::uint32_t MaxCells = 1u << 16;
    constexpr int ValuesPerWord = 4;
    constexpr int ByteBits = 8;
    constexpr std::uint32_t ByteMask = 0xFF;
    m_mapCrc = reader.U32();
    for (Team &team : m_teams) {
        team = Team();
        const std::uint32_t pointCount = reader.U32();
        if (pointCount > static_cast<std::uint32_t>(MaxPoints)) {
            return "too many points where enemies come into sight";
        }

        team.points.resize(pointCount);
        for (Point &point : team.points) {
            std::array<float, 4> values {};
            if (!reader.Floats(values.data(), values.size()) || values[3] < 0.0f) {
                return "truncated or impossible points where enemies come into sight";
            }

            point = { Vec3(values[0], values[1], values[2]), values[3] };
        }

        const std::uint32_t cellCount = reader.U32();
        if (cellCount > MaxCells) {
            return "too many cells from which enemies come into sight";
        }

        for (std::uint32_t index = 0; index < cellCount; index++) {
            std::array<int, 3> place {};
            for (int &coordinate : place) {
                coordinate = static_cast<std::int32_t>(reader.U32());
            }

            Cell cell;
            for (auto &source : cell.counts) {
                for (std::size_t bin = 0; bin < source.size(); bin += ValuesPerWord) {
                    const std::uint32_t word = reader.U32();
                    for (int value = 0; value < ValuesPerWord; value++) {
                        source[bin + static_cast<std::size_t>(value)] =
                            static_cast<std::uint8_t>((word >> (value * ByteBits)) & ByteMask);
                    }
                }
            }

            if (reader.Short()) {
                return "truncated cells from which enemies come into sight";
            }

            team.cells[KeyOf(place[0], place[1], place[2])] = cell;
        }
    }

    return reader.Short() ? "truncated knowledge of a map" : nullptr;
}

Sights SightMap::Look(const Bsp &bsp, int team, const Vec3 &origin, const Vec3 &eye, const Vec3 &velocity) const {
    Sights sights;
    const Team &own = m_teams[static_cast<std::size_t>(team)];
    AddDirections(own, origin, sights);
    AddPoints(bsp, own, eye, velocity, sights);
    return sights;
}

void SightMap::AddDirections(const Team &team, const Vec3 &origin, Sights &sights) {
    // How much the cells around count, by how many steps aside they are, on the same level and one up or down.
    constexpr float LevelWeights[3] = { 1.0f, 0.5f, 0.25f };
    constexpr float OtherWeights[3] = { 0.3f, 0.15f, 0.07f };
    constexpr float OwnBin = 0.5f;
    // With few sights a direction says little: it counts as if there were so many more in none.
    constexpr float Doubt = 3.0f;
    constexpr float RingScale = 4.0f;
    constexpr float CountScale = 0.25f;
    std::array<Ring, SightSources> sums {};
    const int x = CellOf(origin.x, CellWidth);
    const int y = CellOf(origin.y, CellWidth);
    const int z = CellOf(origin.z, CellHeight);
    for (int dx = -1; dx <= 1; dx++) {
        for (int dy = -1; dy <= 1; dy++) {
            for (int dz = -1; dz <= 1; dz++) {
                const auto found = team.cells.find(KeyOf(x + dx, y + dy, z + dz));
                if (found == team.cells.end()) {
                    continue;
                }

                const float weight = (dz == 0 ? LevelWeights : OtherWeights)[std::abs(dx) + std::abs(dy)];
                for (std::size_t source = 0; source < sums.size(); source++) {
                    for (std::size_t bin = 0; bin < SightBinCount; bin++) {
                        sums[source][bin] += weight * static_cast<float>(found->second.counts[source][bin]);
                    }
                }
            }
        }
    }

    for (int source = 0; source < SightSources; source++) {
        const Ring &ring = sums[static_cast<std::size_t>(source)];
        const float total = SumOf(ring);
        const Ring smooth = Smoothed(ring, OwnBin);
        float *out = RingOf(sights, SightPeople + source);
        for (std::size_t bin = 0; bin < smooth.size(); bin++) {
            out[bin] = std::sqrt(smooth[bin] / (total + Doubt) * RingScale);
        }

        out[SightBinCount] = std::log1p(total) * CountScale;
    }
}

const SightMap::Visible &SightMap::VisibleFrom(const Bsp &bsp, const Team &team, const Vec3 &eye) {
    // Bots walk where they walked before. This is more than all the places on a map where they go.
    constexpr std::size_t MostRemembered = 1u << 17;
    const auto nearest = [](float value) {
        return static_cast<int>(std::floor(value / EyeGrid + 0.5f));
    };
    const int x = nearest(eye.x);
    const int y = nearest(eye.y);
    const int z = nearest(eye.z);
    const std::uint64_t key = KeyOf(x, y, z);
    const auto known = team.visible.find(key);
    if (known != team.visible.end()) {
        return known->second;
    }

    if (team.visible.size() >= MostRemembered) {
        team.visible.clear();
    }

    const Vec3 from(static_cast<float>(x) * EyeGrid, static_cast<float>(y) * EyeGrid, static_cast<float>(z) * EyeGrid);
    Visible visible {};
    for (std::size_t index = 0; index < team.points.size(); index++) {
        if (bsp.LineOfSight(from, team.points[index].place)) {
            visible[index / WordBits] |= std::uint64_t { 1 } << (index % WordBits);
        }
    }

    return team.visible.emplace(key, visible).first->second;
}

void SightMap::AddPoints(const Bsp &bsp, const Team &team, const Vec3 &eye, const Vec3 &velocity, Sights &sights) {
    constexpr float LeastSpeed = 20.0f;
    constexpr float NearestPoint = 80.0f;
    constexpr float FarthestPoint = 4000.0f;
    constexpr float OwnBin = 0.6f;
    constexpr float RingScale = 0.5f;
    constexpr float TotalScale = 0.25f;
    // Points are heads; people who wait for an enemy look at its neck and chest.
    constexpr float BelowHead = 10.0f;
    // Where the eye will be if the bot goes on as now, half as far if a wall is in the way, and here if that is no use.
    const auto after = [&](float seconds) {
        for (const float way : { seconds, 0.5f * seconds }) {
            const Vec3 there(eye.x + velocity.x * way, eye.y + velocity.y * way, eye.z);
            if (bsp.LineOfSight(eye, there)) {
                return there;
            }
        }

        return eye;
    };
    const bool moves = std::hypot(velocity.x, velocity.y) > LeastSpeed;
    const std::array<Vec3, 3> eyes = { moves ? after(SightSoonSeconds) : eye, moves ? after(SightLaterSeconds) : eye,
        eye };
    // References to what is remembered would not outlast the next look.
    std::array<Visible, 3> visible;
    for (std::size_t index = 0; index < eyes.size(); index++) {
        visible[index] = VisibleFrom(bsp, team, eyes[index]);
    }

    constexpr std::size_t Now = 2;
    std::array<Ring, 3> rings {};
    for (std::size_t index = 0; index < team.points.size(); index++) {
        const Point &point = team.points[index];
        const float away = std::hypot(point.place.x - eye.x, point.place.y - eye.y);
        if (away < NearestPoint || away > FarthestPoint) {
            continue;
        }

        const auto sees = [&](std::size_t from) {
            return ((visible[from][index / WordBits] >> (index % WordBits)) & 1) != 0;
        };
        const std::size_t from = sees(Now) ? Now : (sees(0) ? 0 : 1);
        if (!sees(from)) {
            continue;
        }

        const Vec3 way = point.place - eyes[from];
        const auto bin = static_cast<std::size_t>(BinOf(std::atan2(way.y, way.x) * RadiansToDegrees));
        rings[from][bin] += point.weight;
        sights.weight[bin] += point.weight;
        sights.pitch[bin] -=
            point.weight * std::atan2(way.z - BelowHead, std::hypot(way.x, way.y)) * RadiansToDegrees;
    }

    for (std::size_t index = 0; index < rings.size(); index++) {
        const Ring smooth = Smoothed(rings[index], OwnBin);
        float *out = RingOf(sights, SightOpensSoon + static_cast<int>(index));
        for (std::size_t bin = 0; bin < smooth.size(); bin++) {
            out[bin] = std::sqrt(smooth[bin]) * RingScale;
        }

        out[SightBinCount] = std::sqrt(SumOf(rings[index])) * TotalScale;
    }
}

} // namespace cse::botbrain
