#include "occlusion_reference.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>

namespace occlusion_test {
namespace {

using smoke_test::Cross;
using smoke_test::Dot;
using smoke_test::Length;
using smoke_test::Normalized;
using smoke_test::Pi;

constexpr double White = 255.0;
constexpr int PatternSide = 4;
static_assert(PatternSize == PatternSide * PatternSide);
constexpr int EdgeHigh = 2;
constexpr int EdgeLow = 4;
constexpr int LargestUsualHeight = 1600; // Higher views have texels twice as large.
constexpr int UsualSamples = 4;
constexpr int FilterBefore = 2; // The filter reads the texels from this many before to one after.
constexpr int FilterAfter = 1;

// A pair of numbers as the shaders write it.
struct float2 {
    constexpr float2(float newX, float newY) : x(newX), y(newY) {
    }

    float x;
    float y;
};

constexpr float2 DirectionTable[] = {
#include "occlusion_directions.inc"
};
static_assert(std::size(DirectionTable) == Directions * PatternSize);

double Clamp01(double value) {
    return std::clamp(value, 0.0, 1.0);
}

double Fraction(double value) {
    return value - std::floor(value);
}

double Mix(double from, double to, double share) {
    return from + (to - from) * share;
}

// The fit of the arc cosine that the shaders use.
double FittedAcos(double value) {
    const double x = std::clamp(value, -1.0, 1.0);
    const double size = std::abs(x);
    const double angle = (-0.156583 * size + 1.5707963) * std::sqrt(1.0 - size);
    return x < 0.0 ? Pi - angle : angle;
}

double Round8(double value) {
    return std::floor(value * White + 0.5) / White;
}

int DividedUp(int value, int divisor) {
    return (value + divisor - 1) / divisor;
}

} // namespace

int PatternIndex(int column, int row) {
    return ((column + row) % PatternSide) * PatternSide + column % PatternSide;
}

Direction SearchDirection(int number, int patternIndex) {
    const float2& direction = DirectionTable[number * PatternSize + patternIndex];
    return {direction.x, direction.y};
}

double StepDistance(double reach, int step, int steps, int patternIndex) {
    constexpr int Counts = 65536;
    constexpr int GoldenRatio = 40503;
    constexpr int First = Counts / 32;
    const double start = static_cast<double>((patternIndex * GoldenRatio + First) % Counts) / Counts;
    const double part = (step + start) / steps;
    return std::max(reach * part * part, 1.0 + step);
}

int WholeTexels(double distance) {
    return static_cast<int>(std::floor(distance + 0.5));
}

double ColorNoise(double x, double y) {
    return 2.0 * Fraction(52.9829189 * Fraction(0.06711056 * x + 0.00583715 * y)) - 1.0;
}

void Occlusion::Picture::Reset(Area newArea) {
    area = newArea;
    values.assign(static_cast<std::size_t>(area.right - area.left) * (area.bottom - area.top), 1.0);
}

double& Occlusion::Picture::At(int column, int row) {
    return values.at(static_cast<std::size_t>(row - area.top) * (area.right - area.left) + (column - area.left));
}

double Occlusion::Picture::At(int column, int row) const {
    return values.at(static_cast<std::size_t>(row - area.top) * (area.right - area.left) + (column - area.left));
}

Occlusion::Occlusion(const View& view, Quality quality, const Constants& constants, const SceneDepth& depth, Area area,
    Storage storage)
    : view(view), quality(quality), constants(constants), sceneDepth(depth) {
    edge = quality == Quality::High ? EdgeHigh : EdgeLow;
    if (view.height > LargestUsualHeight) {
        edge *= 2;
    }
    steps = quality == Quality::High ? constants.stepsHigh : constants.stepsLow;
    columns = DividedUp(view.width, edge);
    rows = DividedUp(view.height, edge);
    texelsPerUnit = static_cast<double>(view.height) / edge / (2.0 * view.tanHalfHeight);
    largestRadius = std::min(constants.largestRadiusShare * rows, constants.largestRadius);

    // A pixel reads the texel before its middle and the one after it.
    filtered.Reset(Clamped({area.left / edge - 1, area.top / edge - 1, area.right / edge + 2, area.bottom / edge + 2}));
    visibilities.Reset(Clamped({filtered.area.left - FilterBefore, filtered.area.top - FilterBefore,
        filtered.area.right + FilterAfter, filtered.area.bottom + FilterAfter}));
    const int reach = static_cast<int>(std::ceil(std::max<double>(largestRadius, steps))) + 1;
    depths.Reset(Clamped({visibilities.area.left - reach, visibilities.area.top - reach,
        visibilities.area.right + reach, visibilities.area.bottom + reach}));

    const auto fill = [](Picture& picture, const auto& value) {
        for (int row = picture.area.top; row < picture.area.bottom; ++row) {
            for (int column = picture.area.left; column < picture.area.right; ++column) {
                picture.At(column, row) = value(Texel{column, row});
            }
        }
    };
    const bool isExact = storage == Storage::Exact;
    fill(depths, [&](Texel texel) {
        const double exact = sceneDepth(texel.column * edge, texel.row * edge, 0);
        return isExact ? exact : static_cast<double>(static_cast<float>(exact));
    });
    fill(visibilities, [&](Texel texel) { return isExact ? Search(texel) : Round8(Search(texel)); });
    fill(filtered, [&](Texel texel) { return isExact ? Filter(texel) : Round8(Filter(texel)); });
}

double Occlusion::Depth(int column, int row) const {
    return depths.At(column, row);
}

double Occlusion::Visibility(int column, int row) const {
    return visibilities.At(column, row);
}

double Occlusion::Filtered(int column, int row) const {
    return filtered.At(column, row);
}

Area Occlusion::Clamped(Area texels) const {
    return {std::max(texels.left, 0), std::max(texels.top, 0), std::min(texels.right, columns),
        std::min(texels.bottom, rows)};
}

bool Occlusion::IsInside(Texel texel) const {
    return texel.column >= 0 && texel.column < columns && texel.row >= 0 && texel.row < rows;
}

Vec Occlusion::Position(Texel texel, double depth) const {
    const double across = (texel.column * edge + 0.5) / view.width * 2.0 - 1.0;
    const double down = (texel.row * edge + 0.5) / view.height * 2.0 - 1.0;
    return Vec{across * view.tanHalfWidth, -down * view.tanHalfHeight, 1.0} * depth;
}

Vec Occlusion::Position(Texel texel) const {
    return Position(texel, Depth(texel.column, texel.row));
}

int Occlusion::CloserNeighbor(Texel texel, int stepX, int stepY) const {
    const Texel before = {texel.column - stepX, texel.row - stepY};
    const Texel after = {texel.column + stepX, texel.row + stepY};
    if (!IsInside(before)) {
        return 1;
    }
    if (!IsInside(after)) {
        return -1;
    }
    const double inverse = 1.0 / Depth(texel.column, texel.row);
    const double changeBefore = std::abs(1.0 / Depth(before.column, before.row) - inverse);
    const double changeAfter = std::abs(1.0 / Depth(after.column, after.row) - inverse);
    constexpr double Closer = 1.0 - 1.0 / 1024.0; // Rounded depths must not choose between equal changes.
    return changeAfter < Closer * changeBefore ? 1 : -1;
}

Vec Occlusion::Tangent(Texel texel, int stepX, int stepY) const {
    const int side = CloserNeighbor(texel, stepX, stepY);
    const Texel neighbor = {texel.column + side * stepX, texel.row + side * stepY};
    // A picture of a single column or row has no neighbor and counts as flat on that axis.
    const double depth = IsInside(neighbor) ? Depth(neighbor.column, neighbor.row) : Depth(texel.column, texel.row);
    return (Position(neighbor, depth) - Position(texel)) * side;
}

double Occlusion::Search(Texel texel) const {
    const double depth = Depth(texel.column, texel.row);
    if (depth >= constants.fadeEnd) {
        return 1.0;
    }
    const double reach = std::min(constants.radius * texelsPerUnit / depth, largestRadius);
    if (reach < constants.smallestRadius) {
        return 1.0;
    }
    const double radius = std::min(constants.radius, reach * depth / texelsPerUnit);
    const Vec place = Position(texel);
    const Vec toEye = Normalized(place * -1.0);
    Vec normal = Normalized(Cross(Tangent(texel, 1, 0), Tangent(texel, 0, 1)));
    if (Dot(normal, toEye) < 0.0) {
        normal = normal * -1.0;
    }

    const int index = PatternIndex(texel.column, texel.row);
    double lost = 0.0;
    for (int number = 0; number < Directions; ++number) {
        const Direction direction = SearchDirection(number, index);
        const Vec along = {direction.right, -direction.down, 0.0};
        const Vec across = along - toEye * Dot(along, toEye);
        const Vec axis = Normalized(Cross(across, toEye));
        const Vec inSlice = normal - axis * Dot(normal, axis);
        const double length = std::max(Length(inSlice), 1e-5);
        const double side = Dot(across, inSlice);
        const double sign = side > 0.0 ? 1.0 : side < 0.0 ? -1.0 : 0.0;
        const double tilt = sign * FittedAcos(Clamp01(Dot(inSlice, toEye) / length));

        // The first is the side of the direction, the second the opposite one.
        const std::array<double, 2> lowest = {std::cos(tilt + Pi / 2.0), std::cos(tilt - Pi / 2.0)};
        std::array<double, 2> horizon = lowest;
        for (int step = 0; step < steps; ++step) {
            const double distance = StepDistance(reach, step, steps, index);
            const int columnOffset = WholeTexels(direction.right * distance);
            const int rowOffset = WholeTexels(direction.down * distance);
            for (const int half : {0, 1}) {
                const int way = half == 0 ? 1 : -1;
                const Texel other = {texel.column + way * columnOffset, texel.row + way * rowOffset};
                if (!IsInside(other)) {
                    continue;
                }
                const Vec line = Position(other) - place;
                const double lineLength = Length(line);
                const double weight = Clamp01(2.0 * (1.0 - lineLength / radius));
                // The place of a sample is a whole texel, so it can lie beside the slice. Its height over the surface
                // counts, as an angle from the lowest horizon: a sample on the same flat surface then hides nothing.
                const double rise = Clamp01(Dot(line, normal) / (lineLength * length));
                const double cosine = lowest[half] * std::sqrt(1.0 - rise * rise) + std::cos(tilt) * rise
                    - constants.bias;
                horizon[half] = std::max(horizon[half], Mix(lowest[half], cosine, weight));
            }
        }

        const auto open = [tilt](double x) { return 2.0 * x * std::sin(tilt) - std::cos(2.0 * x - tilt); };
        for (const int half : {0, 1}) {
            if (horizon[half] > lowest[half]) {
                const double way = half == 0 ? 1.0 : -1.0;
                lost += length / 4.0 *
                    std::max(0.0, open(way * FittedAcos(lowest[half])) - open(way * FittedAcos(horizon[half])));
            }
        }
    }
    return Clamp01(1.0 - lost / Directions);
}

Occlusion::Slope Occlusion::SlopeOf(Texel texel) const {
    const auto change = [&](int stepX, int stepY) {
        const int side = CloserNeighbor(texel, stepX, stepY);
        const Texel neighbor = {texel.column + side * stepX, texel.row + side * stepY};
        if (!IsInside(neighbor)) {
            return 0.0;
        }
        return side * (1.0 / Depth(neighbor.column, neighbor.row) - 1.0 / Depth(texel.column, texel.row));
    };
    return {change(1, 0), change(0, 1)};
}

double Occlusion::Filter(Texel texel) const {
    constexpr double SmallestWeight = 1e-4;
    const double depth = Depth(texel.column, texel.row);
    const Slope slope = SlopeOf(texel);
    double sum = 0.0;
    double weights = 0.0;
    for (int y = -FilterBefore; y <= FilterAfter; ++y) {
        for (int x = -FilterBefore; x <= FilterAfter; ++x) {
            const int column = std::clamp(texel.column + x, 0, columns - 1);
            const int row = std::clamp(texel.row + y, 0, rows - 1);
            const double off = std::abs(1.0 / Depth(column, row) - 1.0 / depth - slope.x * x - slope.y * y);
            const double weight = Clamp01(1.0 - off * depth * depth / constants.filterTolerance) + SmallestWeight;
            sum += weight * Visibility(column, row);
            weights += weight;
        }
    }
    return sum / weights;
}

double Occlusion::ShadeAt(int x, int y, double depth) const {
    constexpr double SmallestShare = 0.001;
    constexpr double SmallestGap = 0.05;
    constexpr double GapScale = 8.0;
    const double across = static_cast<double>(x) / edge; // The middle of the pixel less half a pixel.
    const double down = static_cast<double>(y) / edge;
    const int column = static_cast<int>(std::floor(across));
    const int row = static_cast<int>(std::floor(down));
    double sum = 0.0;
    double weights = 0.0;
    for (const int below : {0, 1}) {
        for (const int right : {0, 1}) {
            const double shareX = right == 1 ? across - column : 1.0 - (across - column);
            const double shareY = below == 1 ? down - row : 1.0 - (down - row);
            const int texelColumn = std::min(column + right, columns - 1);
            const int texelRow = std::min(row + below, rows - 1);
            const double gap = std::abs(Depth(texelColumn, texelRow) - depth) * GapScale / depth;
            const double weight = (shareX * shareY + SmallestShare) / (SmallestGap + gap);
            sum += weight * Filtered(texelColumn, texelRow);
            weights += weight;
        }
    }
    const double fade = Clamp01((constants.fadeEnd - depth) / (constants.fadeEnd - constants.fadeStart));
    return 1.0 - std::min(constants.strength * (1.0 - sum / weights), constants.largestShade) * fade;
}

// The depths that the last pass reads, one of them if the samples show one surface.
std::vector<double> Occlusion::DepthsOf(int x, int y) const {
    constexpr double SameSurface = 1.0;      // Units.
    constexpr double SameSurfaceShare = 0.02; // Of the nearest depth.
    if (quality == Quality::Low || view.samples != UsualSamples) {
        return {sceneDepth(x, y, 0)};
    }
    std::vector<double> read;
    for (int sample = 0; sample < UsualSamples; ++sample) {
        read.push_back(sceneDepth(x, y, sample));
    }
    const auto [nearest, farthest] = std::minmax_element(read.begin(), read.end());
    if (*farthest - *nearest <= SameSurface + SameSurfaceShare * *nearest) {
        return {std::accumulate(read.begin(), read.end(), 0.0) / UsualSamples};
    }
    return read;
}

Occlusion::Layer Occlusion::LayerOf(int x, int y, double depth, const FogAt& fog) const {
    Layer layer = {ShadeAt(x, y, depth), {}};
    if (fog) {
        const Haze haze = fog(depth);
        for (std::size_t channel = 0; channel < layer.haze.size(); ++channel) {
            layer.haze[channel] = (1.0 - layer.shade) * haze.color[channel] * (1.0 - haze.share);
        }
    }
    return layer;
}

Occlusion::Layer Occlusion::MeanLayer(int x, int y, const FogAt& fog) const {
    constexpr double Unshaded = 1.0 - 1.0 / 1024.0;
    const std::vector<double> read = DepthsOf(x, y);
    const Layer nothing = {1.0, {}};
    if (*std::min_element(read.begin(), read.end()) >= constants.fadeEnd) {
        return nothing;
    }
    const double share = 1.0 / static_cast<double>(read.size());
    Layer mean = {0.0, {}};
    for (const double depth : read) {
        const Layer layer = LayerOf(x, y, depth, fog);
        mean.shade += layer.shade * share;
        for (std::size_t channel = 0; channel < mean.haze.size(); ++channel) {
            mean.haze[channel] += layer.haze[channel] * share;
        }
    }
    return mean.shade > Unshaded ? nothing : mean;
}

double Occlusion::ShadeOf(int x, int y) const {
    return MeanLayer(x, y, nullptr).shade;
}

Cover Occlusion::Composite(int x, int y, const Color& scene, const FogAt& fog, int sceneX, int sceneY) const {
    Layer layer = MeanLayer(x, y, fog);
    if (layer.shade == 1.0) {
        return {};
    }
    // Never more than the shade takes, or a pixel at an edge could get brighter.
    for (std::size_t channel = 0; channel < layer.haze.size(); ++channel) {
        layer.haze[channel] = std::min(layer.haze[channel], (1.0 - layer.shade) * scene[channel]);
    }
    return {true, layer.haze, NoisyShade(layer.shade, scene, sceneX + x, sceneY + y, constants.noise)};
}

double NoisyShade(double shade, const Color& scene, int x, int y, double noise) {
    const double brightest = std::max(*std::max_element(scene.begin(), scene.end()), 1.0);
    return std::min(1.0, shade + noise * ColorNoise(x + 0.5, y + 0.5) / brightest);
}

double Blend(double scene, const Cover& cover, int channel) {
    if (!cover.drawn) {
        return scene;
    }
    const double level = cover.haze[static_cast<std::size_t>(channel)] + cover.shade * scene;
    return std::floor(std::clamp(level, 0.0, White) + 0.5);
}

} // namespace occlusion_test
