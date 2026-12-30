#include "reference.h"

#include <algorithm>
#include <cmath>

namespace light_test {
namespace {

// Light at whole luxels, also one luxel outside.
double Continued(const Image& light, int x, int y) {
    const auto alongRow = [&](int row) {
        if (light.width == 1) {
            return light.At(0, row);
        }
        const int inside = std::clamp(x, 0, light.width - 1);
        const int next = x < 0 ? 1 : light.width - 2;
        return inside == x ? light.At(x, row) : 2.0 * light.At(inside, row) - light.At(next, row);
    };
    if (light.height == 1) {
        return alongRow(0);
    }
    const int inside = std::clamp(y, 0, light.height - 1);
    const int next = y < 0 ? 1 : light.height - 2;
    return inside == y ? alongRow(y) : 2.0 * alongRow(inside) - alongRow(next);
}

double TexelPosition(double luxels) {
    return luxels * cse::smoothlight::TexelsPerLuxel + 0.5;
}

double Fraction(double value) {
    return value - std::floor(value);
}

// The weights of the value before the nearest one, of the nearest one and of the value after it.
struct SplineWeights {
    int nearest;
    double weights[3];
};

SplineWeights WeightsAt(double position) {
    const int nearest = static_cast<int>(std::floor(position + 0.5));
    const double offset = position - nearest;
    return {nearest, {(0.5 - offset) * (0.5 - offset) / 2.0, 0.75 - offset * offset,
                         (0.5 + offset) * (0.5 + offset) / 2.0}};
}

} // namespace

Image ReadPage(const std::uint32_t* texels, int stride, int width, int height, cse::smoothlight::PageFormat format,
    int channel) {
    const int bits = format == cse::smoothlight::PageFormat::RGB10A2 ? 10 : 8;
    const std::uint32_t full = (1u << bits) - 1;
    Image image = {width, height, {}};
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::uint32_t texel = texels[y * stride + x] >> (channel * bits) & full;
            image.values.push_back(static_cast<double>(texel) / full);
        }
    }
    return image;
}

double Light(int tableValue) {
    // A byte of a lightmap holds four table steps and loses one and a half of them on average.
    return std::clamp((tableValue - 1.5) / (255.0 * 4.0), 0.0, 1.0);
}

Image ReferenceBlock(const Image& light) {
    using cse::smoothlight::TexelsPerLuxel;
    Image block = {light.width * TexelsPerLuxel, light.height * TexelsPerLuxel, {}};
    for (int y = 0; y < block.height; ++y) {
        for (int x = 0; x < block.width; ++x) {
            // The middle of the texel, in luxels.
            const double s = (x - 0.5) / TexelsPerLuxel;
            const double t = (y - 0.5) / TexelsPerLuxel;
            const int column = static_cast<int>(std::floor(s));
            const int row = static_cast<int>(std::floor(t));
            const double right = s - column;
            const double down = t - row;
            const double value = (Continued(light, column, row) * (1.0 - right)
                                     + Continued(light, column + 1, row) * right) * (1.0 - down)
                + (Continued(light, column, row + 1) * (1.0 - right)
                      + Continued(light, column + 1, row + 1) * right) * down;
            block.values.push_back(std::clamp(value, 0.0, 1.0));
        }
    }
    return block;
}

double ReadStraight(const Image& image, double x, double y, Weights weights) {
    const auto weight = [weights](double fraction) {
        constexpr double kEightBitSteps = 256.0;
        return weights == Weights::Exact ? fraction : std::floor(fraction * kEightBitSteps) / kEightBitSteps;
    };
    const int column = static_cast<int>(std::floor(x));
    const int row = static_cast<int>(std::floor(y));
    const double right = weight(x - column);
    const double down = weight(y - row);
    const int left = std::clamp(column, 0, image.width - 1);
    const int next = std::clamp(column + 1, 0, image.width - 1);
    const int top = std::clamp(row, 0, image.height - 1);
    const int below = std::clamp(row + 1, 0, image.height - 1);
    return (image.At(left, top) * (1.0 - right) + image.At(next, top) * right) * (1.0 - down)
        + (image.At(left, below) * (1.0 - right) + image.At(next, below) * right) * down;
}

double ReadLow(const Image& block, double s, double t, Weights weights) {
    return ReadStraight(block, TexelPosition(s), TexelPosition(t), weights);
}

double ReadHigh(const Image& block, double s, double t, Weights weights) {
    const auto offset = [](double texel) {
        const double place = Fraction(texel + 0.5);
        return place * (place - 1.0) + 0.5;
    };
    const double x = TexelPosition(s);
    const double y = TexelPosition(t);
    const double right = offset(x);
    const double down = offset(y);
    return (ReadStraight(block, x - right, y - down, weights) + ReadStraight(block, x + right, y - down, weights)
               + ReadStraight(block, x - right, y + down, weights)
               + ReadStraight(block, x + right, y + down, weights)) / 4.0;
}

double Spline(const Image& light, double s, double t) {
    const SplineWeights columns = WeightsAt(s);
    const SplineWeights rows = WeightsAt(t);
    double sum = 0.0;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            sum += columns.weights[column] * rows.weights[row]
                * Continued(light, columns.nearest + column - 1, rows.nearest + row - 1);
        }
    }
    return sum;
}

} // namespace light_test
