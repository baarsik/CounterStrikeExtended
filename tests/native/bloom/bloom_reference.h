#pragma once

// Bloom in double precision, for the tests of the graphics card and of what the glow does to a picture. It is written
// from the design and not from the shaders. The lamps and the view are described as for the renderer.
//
// The scene is needed twice: when it shows nothing but walls, floors and solid brush models, whose lamps glow, and when
// the view is finished, which says how much of the lamps is still in sight.

#include "bloom_lamps.h"
#include "gpu_effect_view.h"

#include <array>
#include <cstddef>
#include <functional>
#include <vector>

namespace bloom_test {

using cse::bloom::BloomLamp;
using cse::bloom::BloomLamps;
using cse::render::EffectView;

using Color = std::array<double, 3>; // Shares of white, as displayed.

// 8 bits for red, green, blue and the share of the light that smoke lets through. The first row is the upper one.
struct Picture {
    int width = 0;
    int height = 0;
    std::vector<unsigned char> bytes;

    static constexpr int kChannels = 4;

    std::size_t At(int x, int y) const {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) *
            kChannels;
    }
};

// Of every sample of a picture, along the view direction in units.
struct Depths {
    int width = 0;
    int samples = 1;
    std::vector<float> values;

    const float* At(int x, int y) const {
        return &values[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) *
            static_cast<std::size_t>(samples)];
    }
    float* At(int x, int y) {
        return const_cast<float*>(static_cast<const Depths&>(*this).At(x, y));
    }
};

struct Scene {
    Picture picture;
    Depths depths;
};

// The fog in front of a place: its light and the share of the light behind it that gets through.
struct Haze {
    Color light{};
    double share = 1.0;
};
// x and y are a place in the scene in pixels.
using HazeAt = std::function<Haze(double x, double y, double depth)>;

struct Constants {
    int rows = 680; // Of the picture of the lamps.
    int mostColumns = 4096;
    double lampStart = 0.55; // Brightness.
    double lampRange = 0.25;
    double hiddenShare = 0.70; // Of the brightness of a lamp that something see-through covers.
    double clearRange = 0.27;
    double smokedShare = 0.90; // Smoke that lets no more light through leaves no glow.
    double thickHaze = 0.02;
    double tolerance = 1.0; // Units
    double deep = 4.0; // Texels from the edge of a lamp to where each read looks at the depth of one sample.
    double border = 4.0; // Texels, in which lamps fade before the edge of the view.
    double narrowest = 0.9; // Pixels of half the width.
    double narrowRange = 0.5;
    double spread = 0.85; // Texels
    std::array<double, 4> shares{{0.22, 0.29, 0.27, 0.22}}; // Of the levels 1 to 4.
    double gain = 5.0;
    double most = 0.80;
    double least = 0.25 / 255.0;
    double noise = 0.48 / 255.0;
    double strength = 1.0;
};

double Brightness(const Color& color);
double Strongest(const Color& color);
double ColorNoise(double x, double y);

// A small picture. Places are counted in texels from its upper left corner, and around it is black.
class Light {
public:
    Light() = default;
    Light(int columns, int rows);

    int Columns() const {
        return columns_;
    }
    int Rows() const {
        return rows_;
    }
    Color& At(int column, int row);
    const Color& At(int column, int row) const;
    // The mean of the four texels around the place.
    Color Read(double x, double y) const;
    // A cubic B-spline over the 16 texels around it.
    Color Smooth(double x, double y) const;

private:
    int columns_ = 0;
    int rows_ = 0;
    std::vector<Color> colors_;
};

class Bloom {
public:
    static constexpr int kLevels = 5;

    Bloom(const Scene& world, const Scene& finished, const BloomLamps& lamps, const EffectView& view,
        const HazeAt& haze = {}, const Constants& constants = {});

    // The light of the lamps that are still in sight.
    const Light& Lamps() const {
        return lamps_;
    }
    // The same smaller and smaller.
    const Light& Level(int level) const {
        return levels_[static_cast<std::size_t>(level)];
    }
    // At a pixel of the view.
    Color GlowAt(int column, int row) const;
    // The finished picture with the glow over it, as an 8-bit target holds it.
    Picture Draw() const;

private:
    struct Shape;
    struct Sight;

    std::vector<Shape> ShapesOf(const BloomLamps& lamps) const;
    Sight Look(const Scene& scene, const Shape& shape, int column, int row) const;
    void AddLamp(const Scene& world, const Scene& finished, const std::vector<Shape>& shapes, const HazeAt& haze);

    const Scene& finished_;
    EffectView view_;
    Constants constants_;
    double pixels_ = 1.0; // Of the view, along the edge of a texel.
    Light lamps_;
    std::array<Light, kLevels> levels_;
    Light mixed_;
};

} // namespace bloom_test
