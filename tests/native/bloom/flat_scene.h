#pragma once

// A wall with lamps, straight before the eye, and things in front of it: pictures of even shapes, the depth of each
// sample and the list of the lamps.

#include "bloom_reference.h"
#include "canvas.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bloom_test {

constexpr float kWallDepth = 512.0f; // Units
constexpr float kThingDepth = 128.0f;

// The eye is at the origin and looks along x. The view has square pixels.
inline EffectView StraightView(int width, int height) {
    EffectView view;
    view.forward[0] = 1.0f;
    view.right[1] = -1.0f;
    view.up[2] = 1.0f;
    view.tanHalfWidth = 0.75f * static_cast<float>(width) / static_cast<float>(height);
    view.tanHalfHeight = 0.75f;
    view.farPlane = 4096.0f;
    view.viewport = {0, 0, width, height};
    return view;
}

class FlatScene {
public:
    FlatScene(int width, int height, const Color& background) : canvas_(width, height, background),
        view_(StraightView(width, height)) {
        depths_.width = width;
        depths_.samples = kSamples;
        depths_.values.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kSamples,
            kWallDepth);
    }

    Canvas& Colors() {
        return canvas_;
    }
    const EffectView& View() const {
        return view_;
    }
    const BloomLamps& Lamps() const {
        return lamps_;
    }

    void AddLampRectangle(double left, double top, double width, double height, const Color& color) {
        canvas_.FillRectangle(left, top, width, height, color);
        MarkRectangle(left, top, width, height);
    }
    void AddLampCircle(double x, double y, double radius, const Color& color) {
        canvas_.FillCircle(x, y, radius, color);
        MarkCircle(x, y, radius);
    }
    // The shape is a lamp, whatever its pixels show.
    void MarkRectangle(double left, double top, double width, double height) {
        Mark({{left, top}, {left + width, top}, {left + width, top + height}, {left, top + height}});
    }
    void MarkCircle(double x, double y, double radius) {
        constexpr int kCorners = 16;
        constexpr double kPi = 3.14159265358979323846;
        // As large as the circle.
        const double reach = radius * std::sqrt(2 * kPi / (kCorners * std::sin(2 * kPi / kCorners)));
        std::vector<Point> corners;
        for (int corner = 0; corner < kCorners; ++corner) {
            const double angle = 2 * kPi * corner / kCorners;
            corners.push_back({x + reach * std::cos(angle), y + reach * std::sin(angle)});
        }
        Mark(corners);
    }

    // Something before the wall.
    void CoverRectangle(double left, double top, double width, double height, const Color& color,
        std::vector<std::uint8_t>* coverage = nullptr) {
        canvas_.FillRectangle(left, top, width, height, color, coverage);
        Cover(left, top, left + width, top + height, [](double, double) { return true; });
    }
    void CoverCircle(double x, double y, double radius, const Color& color) {
        canvas_.FillCircle(x, y, radius, color);
        Cover(x - radius, y - radius, x + radius, y + radius, [=](double sampleX, double sampleY) {
            return std::hypot(sampleX - x, sampleY - y) < radius;
        });
    }

    Scene Shown() const {
        return {canvas_.Shown(), depths_};
    }

private:
    struct Point {
        double x;
        double y;
    };
    static constexpr int kSamples = 4;
    // In a pixel, as graphics cards have them.
    static constexpr Point kPlaces[kSamples] = {{0.375, 0.125}, {0.875, 0.375}, {0.125, 0.625}, {0.625, 0.875}};

    void Mark(const std::vector<Point>& corners) {
        std::vector<cse::bloom::Place> places;
        for (const Point& corner : corners) {
            const double right = (2 * corner.x / canvas_.Width() - 1) * view_.tanHalfWidth * kWallDepth;
            const double up = (1 - 2 * corner.y / canvas_.Height()) * view_.tanHalfHeight * kWallDepth;
            places.push_back({kWallDepth, static_cast<float>(-right), static_cast<float>(up)});
        }
        lamps_.AddPolygon(places.data(), places.size());
    }

    template<typename Inside>
    void Cover(double left, double top, double right, double bottom, const Inside& inside) {
        for (int y = std::max(0, static_cast<int>(std::floor(top))); y < std::min<double>(canvas_.Height(), bottom);
            ++y) {
            for (int x = std::max(0, static_cast<int>(std::floor(left))); x < std::min<double>(canvas_.Width(), right);
                ++x) {
                float* depths = depths_.At(x, y);
                for (int sample = 0; sample < kSamples; ++sample) {
                    const double sampleX = x + kPlaces[sample].x;
                    const double sampleY = y + kPlaces[sample].y;
                    if (sampleX >= left && sampleX < right && sampleY >= top && sampleY < bottom &&
                        inside(sampleX, sampleY)) {
                        depths[sample] = kThingDepth;
                    }
                }
            }
        }
    }

    Canvas canvas_;
    EffectView view_;
    Depths depths_;
    BloomLamps lamps_;
};

} // namespace bloom_test
