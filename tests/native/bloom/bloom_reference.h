#pragma once

// Bloom in double precision, for the tests of the graphics card and for the rules that the glow has to keep. It is
// written from the design and not from the shaders.
//
// The scene is needed twice: when it shows nothing but walls, floors and solid brush models, whose lamps glow, and when
// the view is finished, which says how much of the lamps is still in sight.

#include <array>
#include <cstddef>
#include <vector>

namespace bloom_test {

using Color = std::array<double, 3>; // Shares of white, as displayed.

// 8 bits for red, green, blue and alpha. The first row is the upper one.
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

// Pixels of the picture, from its upper left corner.
struct View {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
};

struct Constants {
    int rows = 270; // About those of the first level.
    double lampStart = 0.90; // Brightness.
    double lampRange = 0.08;
    double visibleStart = 0.60;
    double visibleRange = 0.20;
    std::array<double, 4> shares{{0.05, 0.20, 0.30, 0.45}}; // Of the levels 1 to 4.
    double gain = 8.0;
    double most = 0.06;
    double crowd = 3.0;
    double least = 0.25 / 255.0;
    double noise = 0.48 / 255.0;
    double strength = 1.0;
};

double Brightness(const Color& color);
double ColorNoise(double x, double y);

// A small picture that is read between its texels.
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
    // x and y are shares of the size.
    Color Read(double x, double y) const;
    // The mean of four reads half a texel away in both directions.
    Color Tent(double x, double y) const;
    // A cubic B-spline over the 16 texels around the place.
    Color Smooth(double x, double y) const;

private:
    int columns_ = 0;
    int rows_ = 0;
    std::vector<Color> colors_;
};

class Bloom {
public:
    static constexpr int kLevels = 5;

    Bloom(const Picture& world, const Picture& finished, const View& view,
        const Constants& constants = {});

    // The lamps of the world that are still in sight, and the same smaller and smaller.
    const Light& Level(int level) const {
        return levels_[static_cast<std::size_t>(level)];
    }
    // At a pixel of the view.
    Color GlowAt(int column, int row) const;
    // The finished picture with the glow over it, as an 8-bit target holds it.
    Picture Draw() const;

private:
    // One read of a picture for each part of a texel.
    template<typename Select>
    Color ReadScene(const Picture& scene, int column, int row, const Select& select) const;

    const Picture& finished_;
    View view_;
    Constants constants_;
    int reads_ = 1;
    std::array<Light, kLevels> levels_;
    Light glow_;
};

} // namespace bloom_test
