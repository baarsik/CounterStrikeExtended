#include "reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <optional>
#include <utility>

namespace smoke_test {
namespace {

constexpr double ByteMaximum = 255.0;
constexpr double NearPlane = 4.0;
constexpr double LeastTransmission = 1.0 / 1024.0;

double Clamp(double value, double low, double high) {
    return std::min(std::max(value, low), high);
}

double DensityOf(double opacity) {
    return -std::log(std::max(1.0 - opacity, LeastTransmission));
}

// C and Phi of the design.
double LensShare(double t) {
    t = Clamp(t, -1.0, 1.0);
    return 0.5 + t * (3.0 - t * t) / 4.0;
}

double BallShare(double x) {
    x = Clamp(x, -1.0, 1.0);
    return 0.5 + (x * std::sqrt(1.0 - x * x) + std::asin(x)) / Pi;
}

// How far the front of a round puff lies before its middle, in half sides.
double FrontShare(double k2) {
    return 0.6 * std::sqrt(std::max(k2, 0.0));
}

double FrontDensity(const Sprite& sprite, int frame, int alpha) {
    double sum = 0.0;
    for (const auto& row : sprite.pixels[frame]) {
        for (const std::uint8_t pixel : row) {
            sum += DensityOf(alpha / ByteMaximum * (pixel / ByteMaximum));
        }
    }
    return 8.0 / Pi * sum / (Sprite::Size * Sprite::Size);
}

// Noise -----------------------------------------------------------------------

constexpr int Size = ReferenceNoise::Size;
constexpr double LightLowest = -3.5;
constexpr double LightRange = 7.0;

std::size_t TexelIndex(int x, int y, int z) {
    const auto wrap = [](int value) { return static_cast<std::size_t>(((value % Size) + Size) % Size); };
    return (wrap(z) * Size + wrap(y)) * Size + wrap(x);
}

std::uint32_t Hash(int x, int y, int z, int seed) {
    const std::uint64_t mixed = std::uint64_t(x) * 374761393u + std::uint64_t(y) * 668265263u
        + std::uint64_t(z) * 2147483647u + std::uint64_t(seed) * 1274126177u;
    std::uint32_t hash = static_cast<std::uint32_t>(mixed);
    hash = (hash ^ (hash >> 13)) * 1274126177u;
    hash = (hash ^ (hash >> 16)) * 2654435761u;
    return hash ^ (hash >> 15);
}

Vec PointInCell(int x, int y, int z, int cells, int seed) {
    const int wrappedX = (x + cells) % cells;
    const int wrappedY = (y + cells) % cells;
    const int wrappedZ = (z + cells) % cells;
    const std::uint32_t first = Hash(wrappedX, wrappedY, wrappedZ, seed);
    const std::uint32_t second = Hash(wrappedX, wrappedY, wrappedZ, seed + 77);
    return {x + (first % 65536) / 65536.0, y + (first / 65536) / 65536.0, z + (second % 65536) / 65536.0};
}

double SquaredDistanceToPoint(Vec place, int cells, int seed) {
    double nearest = 9.0;
    const int cellX = static_cast<int>(place.x);
    const int cellY = static_cast<int>(place.y);
    const int cellZ = static_cast<int>(place.z);
    for (int z = cellZ - 1; z <= cellZ + 1; ++z) {
        for (int y = cellY - 1; y <= cellY + 1; ++y) {
            for (int x = cellX - 1; x <= cellX + 1; ++x) {
                const Vec offset = PointInCell(x, y, z, cells, seed) - place;
                nearest = std::min(nearest, Dot(offset, offset));
            }
        }
    }
    return nearest;
}

// Linear between the texels of one layer. A function of its own, because Apple clang 21 with -O3 calculated wrong
// values at the seam of the tile when this stood inside the loop.
double DensityBetween(const std::vector<double>& density, double x, double y, int z) {
    const int column = static_cast<int>(std::floor(x));
    const int row = static_cast<int>(std::floor(y));
    const double partX = x - column;
    const double partY = y - row;
    const double here = density[TexelIndex(column, row, z)] * (1.0 - partX)
        + density[TexelIndex(column + 1, row, z)] * partX;
    const double next = density[TexelIndex(column, row + 1, z)] * (1.0 - partX)
        + density[TexelIndex(column + 1, row + 1, z)] * partX;
    return here * (1.0 - partY) + next * partY;
}

std::pair<double, double> MeanAndDeviation(const std::vector<double>& values) {
    double sum = 0.0;
    double squares = 0.0;
    for (const double value : values) {
        sum += value;
        squares += value * value;
    }
    const double mean = sum / values.size();
    return {mean, std::sqrt(squares / values.size() - mean * mean)};
}

std::uint8_t Stored(double share) {
    return static_cast<std::uint8_t>(std::lround(ByteMaximum * Clamp(share, 0.0, 1.0)));
}

} // namespace

ReferenceNoise::ReferenceNoise(std::vector<std::uint8_t> stored) : bytes(std::move(stored)) {
}

ReferenceNoise ReferenceNoise::Make() {
    constexpr std::array<double, 3> Weights{1.0, 0.6, 0.36};
    constexpr std::array<int, 3> Cells{8, 16, 32};
    constexpr int FirstSeed = 140;
    constexpr double WeightSum = Weights[0] + Weights[1] + Weights[2];
    std::vector<double> density(static_cast<std::size_t>(Size) * Size * Size);
    for (int z = 0; z < Size; ++z) {
        for (int y = 0; y < Size; ++y) {
            for (int x = 0; x < Size; ++x) {
                double sum = 0.0;
                for (std::size_t octave = 0; octave < Weights.size(); ++octave) {
                    const Vec place = Vec{x + 0.5, y + 0.5, z + 0.5} * (static_cast<double>(Cells[octave]) / Size);
                    const double squared =
                        SquaredDistanceToPoint(place, Cells[octave], FirstSeed + static_cast<int>(octave));
                    sum += Weights[octave] * std::max(0.0, 1.0 - 1.25 * squared);
                }
                density[TexelIndex(x, y, z)] = sum / WeightSum;
            }
        }
    }
    const auto [densityMean, densityDeviation] = MeanAndDeviation(density);
    for (double& value : density) {
        value = Clamp(0.5 + 0.35 * (value - densityMean) / densityDeviation, 0.0, 1.0);
    }

    std::vector<double> light(density.size());
    for (int z = 0; z < Size; ++z) {
        for (int y = 0; y < Size; ++y) {
            for (int x = 0; x < Size; ++x) {
                double above = 0.0;
                for (int i = 1; i <= 8; ++i) {
                    above += DensityBetween(density, x + 0.6 * i, y + 0.2 * i, z + i) * (1.0 - (i - 1) / 8.0);
                }
                light[TexelIndex(x, y, z)] = density[TexelIndex(x, y, z)] - 0.15 * above;
            }
        }
    }
    const auto [lightMean, lightDeviation] = MeanAndDeviation(light);

    std::vector<std::uint8_t> bytes(2 * density.size());
    for (std::size_t i = 0; i < density.size(); ++i) {
        bytes[2 * i] = Stored(density[i]);
        bytes[2 * i + 1] = Stored(((light[i] - lightMean) / lightDeviation - LightLowest) / LightRange);
    }
    return ReferenceNoise(std::move(bytes));
}

ReferenceNoise::Value ReferenceNoise::Sample(Vec place) const {
    const Vec texel = place * Size - Vec{0.5, 0.5, 0.5};
    const Vec corner{std::floor(texel.x), std::floor(texel.y), std::floor(texel.z)};
    const Vec part = texel - corner;
    double density = 0.0;
    double light = 0.0;
    for (int i = 0; i < 8; ++i) {
        const int x = i & 1;
        const int y = (i >> 1) & 1;
        const int z = i >> 2;
        const double weight = (x ? part.x : 1.0 - part.x) * (y ? part.y : 1.0 - part.y) * (z ? part.z : 1.0 - part.z);
        const std::size_t index = 2 * TexelIndex(static_cast<int>(corner.x) + x, static_cast<int>(corner.y) + y,
            static_cast<int>(corner.z) + z);
        density += weight * bytes[index];
        light += weight * bytes[index + 1];
    }
    return {density / ByteMaximum, light / ByteMaximum * LightRange + LightLowest};
}

ReferenceSmoke::ReferenceSmoke(const std::vector<Puff>& puffs, const Sprite& picture, Vec from)
    : sprite(picture), eye(from) {
    // Few different values of alpha occur at the same time, and the mean over the sprite takes long.
    std::array<std::array<std::optional<double>, 256>, Sprite::Frames> known;
    lenses.reserve(puffs.size());
    for (const Puff& puff : puffs) {
        std::optional<double>& density = known[puff.frame][puff.alpha];
        if (!density) {
            density = FrontDensity(sprite, puff.frame, puff.alpha);
        }
        Lens lens;
        lens.centre = puff.centre - eye;
        const bool vertical = std::hypot(lens.centre.x, lens.centre.y) < 0.001;
        lens.across = vertical ? Vec{1.0, 0.0, 0.0} : Normalized(Cross(lens.centre, {0.0, 0.0, 1.0}));
        lens.upward = Cross(lens.across, lens.centre);
        lens.distance = Length(lens.centre);
        lens.side = puff.side;
        lens.cosRoll = std::cos(puff.rollDegrees * DegreesToRadians);
        lens.sinRoll = std::sin(puff.rollDegrees * DegreesToRadians);
        lens.alpha = puff.alpha / ByteMaximum;
        lens.grey = puff.grey;
        lens.frontDensity = *density;
        lens.frame = puff.frame;
        lenses.push_back(lens);
    }
    fromNearest.resize(lenses.size());
    std::iota(fromNearest.begin(), fromNearest.end(), std::size_t{0});
    std::stable_sort(fromNearest.begin(), fromNearest.end(), [this](std::size_t first, std::size_t second) {
        return lenses[first].distance < lenses[second].distance;
    });
}

double ReferenceSmoke::OpticalDepth(const Lens& lens, Vec direction, double distance) const {
    const double a = Dot(lens.centre, direction);
    const double x = lens.distance * Dot(direction, lens.across) / lens.side;
    const double y = Dot(direction, lens.upward) / lens.side;
    const double u = 0.5 + x * lens.cosRoll - y * lens.sinRoll;
    const double v = 0.5 - x * lens.sinRoll - y * lens.cosRoll;
    if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) {
        return 0.0;
    }
    const double thickness = Clamp(0.16 * a, 16.0, 48.0);
    const double share = LensShare((distance - a) / thickness + 0.3) - LensShare((NearPlane - a) / thickness - 0.3);
    return share > 0.0 ? DensityOf(lens.alpha * sprite.Sample(lens.frame, u, v)) * share : 0.0;
}

double ReferenceSmoke::OpticalDepth(Vec direction, double distance) const {
    double tau = 0.0;
    for (const Lens& lens : lenses) {
        tau += OpticalDepth(lens, direction, distance);
    }
    return tau;
}

double ReferenceSmoke::VisibleFront(Vec direction, double distance) const {
    double visible = 1.0;
    double sum = 0.0;
    for (const std::size_t index : fromNearest) {
        const Lens& lens = lenses[index];
        const double through = std::exp(-OpticalDepth(lens, direction, distance));
        if (through >= 1.0) {
            continue;
        }
        const double radius = lens.side / 2.0;
        const double a = Dot(lens.centre, direction);
        const double k2 = 1.02 - 0.5 * (lens.distance * lens.distance - a * a) / (radius * radius);
        sum += visible * (1.0 - through) * std::max(0.0, a - FrontShare(k2) * radius);
        visible *= through;
    }
    return visible < 1.0 ? sum / (1.0 - visible) : 0.0;
}

Shade ReferenceSmoke::ShadeOf(Vec direction, double time, const ReferenceNoise& noise) const {
    double total = 0.0;
    double greySum = 0.0;
    double weight = 0.0;
    double weightedFront = 0.0;
    std::optional<double> nearest;
    for (const Lens& lens : lenses) {
        const double radius = lens.side / 2.0;
        const double a = Dot(lens.centre, direction);
        const double squaredMiss = lens.distance * lens.distance - a * a;
        const double k2 = 1.02 - 0.5 * squaredMiss / (radius * radius);
        if (k2 <= 0.0) {
            continue;
        }
        const double k = std::sqrt(k2);
        const double amount = lens.frontDensity * k2 * (1.0 - BallShare((NearPlane - a) / (radius * k)));
        if (amount <= 0.0) {
            continue;
        }
        const double front = std::max(0.0, a - FrontShare(k2) * radius);
        if (!nearest) {
            nearest = front;
        } else if (front < *nearest) {
            const double fade = std::exp(-(*nearest - front) / 100.0);
            weight *= fade;
            weightedFront *= fade;
            nearest = front;
        }
        const double share = amount * std::exp(-(front - *nearest) / 100.0);
        total += amount;
        greySum += amount * lens.grey;
        weight += share;
        weightedFront += share * front;
    }
    Shade shade;
    if (weight <= 0.0) {
        return shade;
    }
    shade.grey = greySum / total;
    shade.front = weightedFront / weight;

    constexpr int Steps = 8;
    const double rise = std::fmod(time * 6.0 / 201.6, 1.0);
    double lightSum = 0.0;
    double lightWeight = 0.0;
    double visible = 1.0;
    for (int i = 0; i < Steps; ++i) {
        const Vec point = eye + direction * (std::max(24.0, shade.front) + (i + 0.5) * 8.0);
        const ReferenceNoise::Value value = noise.Sample({point.x / 288.0, point.y / 288.0, point.z / 201.6 - rise});
        const double opacity = i < Steps - 1 ? 1.0 - std::exp(-1.2 * value.density * value.density) : 1.0;
        lightSum += visible * opacity * value.light;
        lightWeight += visible * opacity;
        visible *= 1.0 - opacity;
    }
    const double x = 0.7 * lightSum / lightWeight;
    shade.folds = (0.5 - 0.5 * x / std::sqrt(1.0 + x * x)) * (1.0 - std::exp(-1.5 * total))
        * Clamp(shade.front / 128.0, 0.3, 1.0);
    return shade;
}

double BrightnessOf(const std::array<double, 3>& color) {
    return 0.299 * color[0] + 0.587 * color[1] + 0.114 * color[2];
}

std::array<double, 3> LightInFog(const Shade& shade, const FrontFog& fog, bool foldsFade) {
    constexpr double LargestOffset = 48.0;
    const double light = shade.grey * (1.0 - FoldStrength * shade.folds * (foldsFade ? fog.share : 1.0));
    const double brightness = BrightnessOf(fog.color);
    std::array<double, 3> offsets{};
    // One factor for all channels, so that the hue stays that of the fog and the brightness that of the smoke.
    double factor = 1.0;
    for (std::size_t channel = 0; channel < offsets.size(); ++channel) {
        offsets[channel] = (1.0 - fog.share) * (fog.color[channel] - brightness);
        const double room = std::min(LargestOffset, offsets[channel] > 0.0 ? ByteMaximum - light : light);
        if (std::fabs(offsets[channel]) > room) {
            factor = std::min(factor, room / std::fabs(offsets[channel]));
        }
    }
    std::array<double, 3> result{};
    for (std::size_t channel = 0; channel < result.size(); ++channel) {
        result[channel] = light + factor * offsets[channel];
    }
    return result;
}

double ReferenceSmoke::Darkening(const Shade& shade) {
    return 1.0 - FoldStrength * shade.folds;
}

double ReferenceSmoke::Transmission(double opticalDepth, const Shade& shade) {
    constexpr double LargestExponent = 700.0; // exp() of more than 709 is not finite.
    return 1.0 / (1.0 + std::expm1(std::min(opticalDepth, LargestExponent)) / Darkening(shade));
}

} // namespace smoke_test
