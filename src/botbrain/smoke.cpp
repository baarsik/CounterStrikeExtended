#include "smoke.h"

#include <algorithm>
#include <cmath>

namespace cse::botbrain {

namespace {

bool IsCloud(const bb_smoke &cloud) {
    return std::isfinite(cloud.center.x) && std::isfinite(cloud.center.y) && std::isfinite(cloud.center.z)
        && std::isfinite(cloud.radius) && cloud.radius > 0.0f;
}

// How much of a cloud lies between two points, as a share of its radius: 2
// right through its middle. An end inside the cloud adds its distance from the
// point of the line nearest the middle, an end outside half the chord there,
// also where the line stops before the cloud's edge.
float ShareInCloud(const bb_smoke &cloud, const Vec3 &from, const Vec3 &to) {
    // The cloud as a sphere of radius 1 around the origin.
    const float scale = 1.0f / cloud.radius;
    const Vec3 start = (from - ToVec3(cloud.center)) * scale;
    const Vec3 end = (to - ToVec3(cloud.center)) * scale;
    const Vec3 line = end - start;
    const float lengthSquared = Dot(line, line);
    if (!(lengthSquared > 0.0f)) {
        return 0.0f;
    }

    const Vec3 nearest = start + line * std::clamp(-Dot(start, line) / lengthSquared, 0.0f, 1.0f);
    const float nearestSquared = Dot(nearest, nearest);
    // Also for positions too far away to square.
    if (!(nearestSquared < 1.0f)) {
        return 0.0f;
    }

    const float halfChord = std::sqrt(1.0f - nearestSquared);
    const auto side = [&](const Vec3 &point) {
        return Dot(point, point) < 1.0f ? Length(nearest - point) : halfChord;
    };
    return side(start) + side(end);
}

} // namespace

bool SmokeClouds::Set(const bb_smoke *clouds, std::uint32_t count) {
    if (count > m_clouds.size() || (clouds == nullptr && count > 0) || !std::all_of(clouds, clouds + count, IsCloud)) {
        return false;
    }

    std::copy_n(clouds, count, m_clouds.begin());
    m_count = count;
    return true;
}

void SmokeClouds::Clear() {
    m_count = 0;
}

bool SmokeClouds::Blocks(const Vec3 &from, const Vec3 &to) const {
    // Players see each other through less smoke than this share of a cloud's
    // radius: at arm's length inside it and past its edge. The game's value.
    constexpr float SeeThroughShare = 0.7f;
    float share = 0.0f;
    for (std::uint32_t index = 0; index < m_count; index++) {
        share += ShareInCloud(m_clouds[index], from, to);
    }

    return share > SeeThroughShare;
}

} // namespace cse::botbrain
