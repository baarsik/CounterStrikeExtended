#pragma once

// A small room with lamps in perspective, for views that turn and walk. Every pixel has four samples, each of which
// looks for the nearest surface.

#include "bloom_reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace bloom_test {

using cse::bloom::Place;

struct Surface {
    std::vector<Place> corners; // Clockwise as seen from the front. Convex. Both sides show.
    Color color{};
    bool isLamp = false;
};

inline EffectView LookFrom(const Place& eye, double yaw, double pitch, int width, int height) {
    constexpr double kDegree = 3.14159265358979323846 / 180;
    const double across = std::cos(pitch * kDegree);
    const double cosine = std::cos(yaw * kDegree);
    const double sine = std::sin(yaw * kDegree);
    const double up = std::sin(pitch * kDegree); // Up is positive.
    EffectView view;
    const auto set = [](float* target, double x, double y, double z) {
        target[0] = static_cast<float>(x);
        target[1] = static_cast<float>(y);
        target[2] = static_cast<float>(z);
    };
    set(view.eye, eye[0], eye[1], eye[2]);
    set(view.forward, across * cosine, across * sine, up);
    set(view.right, sine, -cosine, 0);
    set(view.up, -up * cosine, -up * sine, across);
    view.tanHalfHeight = 0.75f;
    view.tanHalfWidth = 0.75f * static_cast<float>(width) / static_cast<float>(height);
    view.farPlane = 4096.0f;
    view.viewport = {0, 0, width, height};
    return view;
}

inline BloomLamps LampsOf(const std::vector<Surface>& surfaces) {
    BloomLamps lamps;
    for (const Surface& surface : surfaces) {
        if (surface.isLamp) {
            lamps.AddPolygon(surface.corners.data(), surface.corners.size());
        }
    }
    return lamps;
}

// Later surfaces win where two lie on one plane.
inline Scene Render(const std::vector<Surface>& surfaces, const EffectView& view, const Color& background) {
    constexpr int kSamples = 4;
    constexpr std::array<std::array<double, 2>, kSamples> kPlaces{{{0.375, 0.125}, {0.875, 0.375}, {0.125, 0.625},
        {0.625, 0.875}}};
    constexpr double kCloser = 1.0e-3; // Units
    using Direction = std::array<double, 3>;
    const auto dot = [](const Direction& a, const Direction& b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const auto cross = [](const Direction& a, const Direction& b) {
        return Direction{{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}};
    };
    // Rays through the eye: a sample shows a polygon if it lies on the same side of the planes through all its edges.
    struct Seen {
        std::vector<Direction> edges;
        Direction normal{};
        double away = 0;
        const Color* color = nullptr;
    };
    std::vector<Seen> polygons;
    for (const Surface& surface : surfaces) {
        std::vector<Direction> corners;
        for (const Place& corner : surface.corners) {
            corners.push_back({{double(corner[0]) - view.eye[0], double(corner[1]) - view.eye[1],
                double(corner[2]) - view.eye[2]}});
        }
        Seen seen;
        seen.color = &surface.color;
        const auto beside = [&](std::size_t index) {
            Direction side{};
            for (std::size_t axis = 0; axis < side.size(); ++axis) {
                side[axis] = corners[index][axis] - corners[0][axis];
            }
            return side;
        };
        seen.normal = cross(beside(1), beside(2));
        seen.away = dot(seen.normal, corners[0]);
        for (std::size_t index = 0; index < corners.size(); ++index) {
            seen.edges.push_back(cross(corners[index], corners[(index + 1) % corners.size()]));
        }
        polygons.push_back(seen);
    }
    const int width = view.viewport.width;
    const int height = view.viewport.height;
    Scene scene;
    scene.picture = {width, height, {}};
    scene.picture.bytes.resize(static_cast<std::size_t>(width) * height * Picture::kChannels, 255);
    scene.depths = {width, kSamples, {}};
    scene.depths.values.assign(static_cast<std::size_t>(width) * height * kSamples, view.farPlane);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            Color sum{};
            float* depths = scene.depths.At(x, y);
            for (int sample = 0; sample < kSamples; ++sample) {
                const auto& place = kPlaces[static_cast<std::size_t>(sample)];
                const double right = (2 * (x + place[0]) / width - 1) * view.tanHalfWidth;
                const double up = (1 - 2 * (y + place[1]) / height) * view.tanHalfHeight;
                Direction ray{};
                for (std::size_t axis = 0; axis < ray.size(); ++axis) {
                    ray[axis] = view.forward[axis] + right * view.right[axis] + up * view.up[axis];
                }
                double nearest = view.farPlane;
                const Color* color = &background;
                for (const Seen& polygon : polygons) {
                    const double depth = polygon.away / dot(polygon.normal, ray);
                    if (!(depth > view.nearPlane && depth < nearest + kCloser)) {
                        continue;
                    }
                    const bool isRight = dot(polygon.edges[0], ray) > 0;
                    if (std::all_of(polygon.edges.begin(), polygon.edges.end(), [&](const Direction& edge) {
                            return (dot(edge, ray) > 0) == isRight;
                        })) {
                        nearest = depth;
                        color = polygon.color;
                    }
                }
                depths[sample] = static_cast<float>(nearest);
                for (std::size_t channel = 0; channel < sum.size(); ++channel) {
                    sum[channel] += (*color)[channel] / kSamples;
                }
            }
            unsigned char* pixel = &scene.picture.bytes[scene.picture.At(x, y)];
            for (std::size_t channel = 0; channel < sum.size(); ++channel) {
                pixel[channel] = static_cast<unsigned char>(std::lround(std::clamp(sum[channel], 0.0, 1.0) * 255));
            }
        }
    }
    return scene;
}

} // namespace bloom_test
