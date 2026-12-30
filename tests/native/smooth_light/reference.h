#pragma once

// Light pages and how a picture reads them, in double precision and written apart from the game and the shaders.

#include "smooth_light_page.h"

#include <cstdint>
#include <vector>

namespace light_test {

// One color of a light page or of the light of a surface, from 0 to 1.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<double> values;

    double At(int x, int y) const {
        return values[static_cast<std::size_t>(y) * width + x];
    }
};

// Takes one color of a block out of a page.
Image ReadPage(const std::uint32_t* texels, int stride, int width, int height, cse::smoothlight::PageFormat format,
    int channel);

// A table value from 0 to 1023 as light from 0 to 1.
double Light(int tableValue);

// The luxels as the page writer takes them, with one more on each side that nobody knows.
std::vector<cse::smoothlight::Luxel> WithoutNeighbors(const std::vector<cse::smoothlight::Luxel>& luxels, int width,
    int height);

// The block that the page writer should produce, before it is rounded to the page's format. Around the light can be
// known too: it has one more luxel on each side, those of the light itself do not count, and one that nobody knows is
// not a number.
Image ReferenceBlock(const Image& light, const Image* around = nullptr);

// How exactly a graphics card weighs neighboring values. Direct3D asks for no more than 8 bits, and WARP cuts off the
// rest.
enum class Weights { Exact, EightBits };

// Reads between the four nearest values, as a graphics card does. Whole numbers are the middles of the values.
double ReadStraight(const Image& image, double x, double y, Weights weights = Weights::Exact);

// A place on a surface, in luxels from its first luxel, on a page with four texels for each luxel. ReadLow reads once
// and ReadHigh four times.
double ReadLow(const Image& block, double s, double t, Weights weights = Weights::Exact);
double ReadHigh(const Image& block, double s, double t, Weights weights = Weights::Exact);

// What ReadHigh should give: a quadratic B-spline through the light, which continues in a straight line at the edges
// where nothing is known around it.
double Spline(const Image& light, double s, double t, const Image* around = nullptr);

} // namespace light_test
