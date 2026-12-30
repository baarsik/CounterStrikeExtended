#include "reference.h"

#include <algorithm>
#include <cmath>

namespace light_test {
namespace {

// Light at whole luxels, also one luxel outside.
double Continued(const Image& light, const Image* around, int x, int y) {
    const bool isInside = x >= 0 && x < light.width && y >= 0 && y < light.height;
    if (around && !isInside && !std::isnan(around->At(x + 1, y + 1))) {
        return around->At(x + 1, y + 1);
    }
    const bool isInRow = y >= 0 && y < light.height;
    const int edgeColumn = std::clamp(x, 0, light.width - 1);
    const int nextColumn = light.width == 1 ? 0 : x < 0 ? 1 : light.width - 2;
    if (!isInRow && x != edgeColumn && around && !std::isnan(around->At(edgeColumn + 1, y + 1))
        && !std::isnan(around->At(nextColumn + 1, y + 1))) {
        // A corner beside a row that is known.
        return 2.0 * around->At(edgeColumn + 1, y + 1) - around->At(nextColumn + 1, y + 1);
    }
    if (!isInRow && light.height == 1) {
        return Continued(light, around, x, 0);
    }
    if (!isInRow) {
        const int edge = y < 0 ? 0 : light.height - 1;
        const int next = y < 0 ? 1 : light.height - 2;
        return 2.0 * Continued(light, around, x, edge) - Continued(light, around, x, next);
    }
    return isInside ? light.At(x, y) : 2.0 * light.At(edgeColumn, y) - light.At(nextColumn, y);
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

std::vector<cse::smoothlight::Luxel> WithoutNeighbors(const std::vector<cse::smoothlight::Luxel>& luxels, int width,
    int height) {
    const int stride = width + 2;
    std::vector<cse::smoothlight::Luxel> bordered(static_cast<std::size_t>(stride) * (height + 2),
        cse::smoothlight::UnknownLuxel);
    for (int y = 0; y < height; ++y) {
        std::copy_n(luxels.begin() + static_cast<std::ptrdiff_t>(y) * width, width,
            bordered.begin() + static_cast<std::ptrdiff_t>(y + 1) * stride + 1);
    }
    return bordered;
}

Image ReferenceBlock(const Image& light, const Image* around) {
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
            const double value = (Continued(light, around, column, row) * (1.0 - right)
                                     + Continued(light, around, column + 1, row) * right) * (1.0 - down)
                + (Continued(light, around, column, row + 1) * (1.0 - right)
                      + Continued(light, around, column + 1, row + 1) * right) * down;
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

double Spline(const Image& light, double s, double t, const Image* around) {
    const SplineWeights columns = WeightsAt(s);
    const SplineWeights rows = WeightsAt(t);
    double sum = 0.0;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            sum += columns.weights[column] * rows.weights[row]
                * Continued(light, around, columns.nearest + column - 1, rows.nearest + row - 1);
        }
    }
    return sum;
}

} // namespace light_test
