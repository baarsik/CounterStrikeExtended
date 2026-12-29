#include "sprite.h"

#include "random.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace smoke_test {
namespace {

constexpr double ByteMaximum = 255.0;

// Mean and deviation of alpha in rings around the middle. Ring i covers i/10 to (i + 1)/10 of half the width.
constexpr int Rings = 12;
constexpr double RingsPerHalfWidth = 10.0;
constexpr double RingMeans[Sprite::Frames][Rings] = {
    {55, 54, 53, 50, 47, 44, 38, 32, 23, 10, 2, 0},
    {86, 85, 83, 75, 68, 60, 48, 34, 20, 6, 1, 0},
};
constexpr double RingDeviations[Sprite::Frames][Rings] = {
    {3, 5, 6, 5, 5, 6, 6, 6, 10, 9, 3, 0},
    {4, 8, 9, 11, 12, 12, 14, 16, 15, 10, 2, 0},
};

double InRing(const double (&rings)[Rings], double radius) {
    const double place = std::max(0.0, radius * RingsPerHalfWidth - 0.5);
    const int ring = std::min(static_cast<int>(place), Rings - 1);
    const int next = std::min(ring + 1, Rings - 1);
    return rings[ring] + (rings[next] - rings[ring]) * std::min(place - ring, 1.0);
}

// Smooth random values with one node every `spacing` pixels.
class Pattern {
public:
    Pattern(Random& random, int pixels) : spacing(pixels), nodes(Sprite::Size / pixels + 2) {
        values.reserve(static_cast<std::size_t>(nodes) * nodes);
        for (int i = 0; i < nodes * nodes; ++i) {
            values.push_back(random.Between(-1.0, 1.0));
        }
    }

    double At(int x, int y) const {
        const int column = x / spacing;
        const int row = y / spacing;
        const double partX = Smooth(static_cast<double>(x % spacing) / spacing);
        const double partY = Smooth(static_cast<double>(y % spacing) / spacing);
        const double top = Node(column, row) + (Node(column + 1, row) - Node(column, row)) * partX;
        const double bottom = Node(column, row + 1) + (Node(column + 1, row + 1) - Node(column, row + 1)) * partX;
        return top + (bottom - top) * partY;
    }

private:
    static double Smooth(double t) {
        return t * t * (3.0 - 2.0 * t);
    }

    double Node(int column, int row) const {
        return values[static_cast<std::size_t>(row) * nodes + column];
    }

    int spacing;
    int nodes;
    std::vector<double> values;
};

template <typename Value>
Value Read(const std::vector<char>& data, std::size_t offset) {
    if (offset + sizeof(Value) > data.size()) {
        throw std::runtime_error("the sprite file is too short");
    }
    Value value;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return value;
}

} // namespace

double Sprite::Sample(int frame, double u, double v) const {
    const double x = u * Size - 0.5;
    const double y = v * Size - 0.5;
    const double left = std::floor(x);
    const double top = std::floor(y);
    const double partX = x - left;
    const double partY = y - top;
    const auto pixel = [&](int column, int row) {
        const int insideX = std::min(std::max(static_cast<int>(left) + column, 0), Size - 1);
        const int insideY = std::min(std::max(static_cast<int>(top) + row, 0), Size - 1);
        return static_cast<double>(pixels[frame][insideY][insideX]);
    };
    const double upper = pixel(0, 0) * (1.0 - partX) + pixel(1, 0) * partX;
    const double lower = pixel(0, 1) * (1.0 - partX) + pixel(1, 1) * partX;
    return (upper * (1.0 - partY) + lower * partY) / ByteMaximum;
}

Sprite MakeSprite() {
    constexpr std::uint64_t Seed = 20261228;
    constexpr int CoarseSpacing = 16;
    constexpr int FineSpacing = 8;
    constexpr double FineWeight = 0.5;
    constexpr double MeasuredRadius = 0.8;
    Random random(Seed);
    Sprite sprite{};
    for (int frame = 0; frame < Sprite::Frames; ++frame) {
        const Pattern coarse(random, CoarseSpacing);
        const Pattern fine(random, FineSpacing);
        const auto pattern = [&](int x, int y) { return coarse.At(x, y) + FineWeight * fine.At(x, y); };
        const auto radius = [](int x, int y) {
            const double middle = Sprite::Size / 2.0;
            return std::hypot(x + 0.5 - middle, y + 0.5 - middle) / middle;
        };

        double sum = 0.0;
        double squares = 0.0;
        int count = 0;
        for (int y = 0; y < Sprite::Size; ++y) {
            for (int x = 0; x < Sprite::Size; ++x) {
                if (radius(x, y) < MeasuredRadius) {
                    sum += pattern(x, y);
                    squares += pattern(x, y) * pattern(x, y);
                    ++count;
                }
            }
        }
        const double mean = sum / count;
        const double deviation = std::sqrt(squares / count - mean * mean);
        for (int y = 0; y < Sprite::Size; ++y) {
            for (int x = 0; x < Sprite::Size; ++x) {
                const double lumps = (pattern(x, y) - mean) / deviation;
                const double alpha = InRing(RingMeans[frame], radius(x, y))
                    + InRing(RingDeviations[frame], radius(x, y)) * lumps;
                sprite.pixels[frame][y][x] =
                    static_cast<std::uint8_t>(std::lround(std::min(std::max(alpha, 0.0), ByteMaximum)));
            }
        }
    }
    return sprite;
}

Sprite LoadSprite(const std::string& path) {
    constexpr std::size_t PaletteOffset = 40;
    constexpr std::size_t PaletteEntryBytes = 3;
    constexpr std::size_t FrameHeaderBytes = 20;
    constexpr std::size_t FrameWidthOffset = 12;
    constexpr std::size_t FrameHeightOffset = 16;
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (data.size() < PaletteOffset || std::memcmp(data.data(), "IDSP", 4) != 0) {
        throw std::runtime_error("not a sprite: " + path);
    }
    std::size_t offset = PaletteOffset;
    offset += sizeof(std::uint16_t) + Read<std::uint16_t>(data, offset) * PaletteEntryBytes;
    Sprite sprite{};
    for (auto& frame : sprite.pixels) {
        if (Read<std::int32_t>(data, offset + FrameWidthOffset) != Sprite::Size
            || Read<std::int32_t>(data, offset + FrameHeightOffset) != Sprite::Size) {
            throw std::runtime_error("a frame of the sprite does not have 64x64 pixels");
        }
        offset += FrameHeaderBytes;
        if (offset + sizeof(frame) > data.size()) {
            throw std::runtime_error("the sprite file is too short");
        }
        std::memcpy(frame, data.data() + offset, sizeof(frame));
        offset += sizeof(frame);
    }
    return sprite;
}

} // namespace smoke_test
