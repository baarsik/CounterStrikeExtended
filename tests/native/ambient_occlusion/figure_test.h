#pragma once

// Measures how well a figure stands out in a picture and compares two ways of drawing the same scene. Every effect that
// changes the picture around players is measured with it.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace figure_test {

constexpr int EdgeStep = 2;           // Pixels between a point of the outline and the point compared with it.
constexpr int NarrowestRing = 4;      // Pixels.
constexpr int RingPart = 8;           // The ring is this part of the height of the figure wide.
constexpr int InsideCoverage = 128;   // At least half of the pixel belongs to the figure.
constexpr std::size_t FewestEdgePoints = 20;
constexpr float WeakContrast = 8.0f;  // Levels. Below this a figure is hard to see.
constexpr float Clearly = 0.1f;       // Of that limit, for figures that cross it.
constexpr int Channels = 4;

struct EdgePair {
    int inside;
    int outside;
};

// Pixel numbers of the outline of one figure and of the ring around it.
struct Figure {
    std::vector<EdgePair> pairs;
    std::vector<int> edge;
    std::vector<int> ring;
    int left = 0;
    int top = 0;
    int right = -1;
    int bottom = -1;

    bool Usable() const {
        return pairs.size() >= FewestEdgePoints && ring.size() >= FewestEdgePoints;
    }
};

struct Contrast {
    float edge = 0.0f;       // Mean size of the difference along the outline.
    float ring = 0.0f;       // Size of the difference between the means of the outline and of the ring.
    float ringLight = 0.0f;  // Mean of the ring.
};

// How far the ring reaches from a figure of this height, in pixels.
inline int RingReach(int height) {
    return std::max(NarrowestRing, height / RingPart) + EdgeStep - 1;
}

// coverage holds 0 to 255 for each pixel: how much of it the figure covers.
inline Figure FindFigure(const std::vector<std::uint8_t>& coverage, int width, int height) {
    Figure figure;
    figure.left = width;
    figure.top = height;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (coverage[y * width + x] >= InsideCoverage) {
                figure.left = std::min(figure.left, x);
                figure.right = std::max(figure.right, x);
                figure.top = std::min(figure.top, y);
                figure.bottom = std::max(figure.bottom, y);
            }
        }
    }
    if (figure.right < 0) {
        return figure;
    }

    constexpr int StepX[] = {EdgeStep, -EdgeStep, 0, 0};
    constexpr int StepY[] = {0, 0, EdgeStep, -EdgeStep};
    for (int y = figure.top; y <= figure.bottom; ++y) {
        for (int x = figure.left; x <= figure.right; ++x) {
            const int inside = y * width + x;
            if (coverage[inside] < InsideCoverage) {
                continue;
            }
            bool onEdge = false;
            for (int side = 0; side < 4; ++side) {
                const int besideX = x + StepX[side];
                const int besideY = y + StepY[side];
                if (besideX < 0 || besideY < 0 || besideX >= width || besideY >= height) {
                    continue;
                }
                const int outside = besideY * width + besideX;
                if (coverage[outside] == 0) {
                    figure.pairs.push_back({inside, outside});
                    onEdge = true;
                }
            }
            if (onEdge) {
                figure.edge.push_back(inside);
            }
        }
    }

    // A pixel belongs to the ring if the figure is within reach but not directly beside it.
    const int reach = RingReach(figure.bottom - figure.top + 1);
    const int left = std::max(0, figure.left - reach);
    const int top = std::max(0, figure.top - reach);
    const int right = std::min(width - 1, figure.right + reach);
    const int bottom = std::min(height - 1, figure.bottom + reach);
    const int columns = right - left + 2;
    std::vector<int> sums(static_cast<std::size_t>(columns) * (bottom - top + 2));
    for (int y = top; y <= bottom; ++y) {
        int row = 0;
        for (int x = left; x <= right; ++x) {
            row += coverage[y * width + x] >= InsideCoverage ? 1 : 0;
            const int at = (y - top + 1) * columns + x - left + 1;
            sums[at] = sums[at - columns] + row;
        }
    }
    const auto count = [&](int x, int y, int radius) {
        const int x0 = std::max(x - radius, left) - left;
        const int y0 = std::max(y - radius, top) - top;
        const int x1 = std::min(x + radius, right) - left + 1;
        const int y1 = std::min(y + radius, bottom) - top + 1;
        return sums[y1 * columns + x1] - sums[y0 * columns + x1] - sums[y1 * columns + x0] + sums[y0 * columns + x0];
    };
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            if (coverage[y * width + x] == 0 && count(x, y, EdgeStep - 1) == 0 && count(x, y, reach) > 0) {
                figure.ring.push_back(y * width + x);
            }
        }
    }
    return figure;
}

inline float Brightness(const std::uint8_t* pixel) {
    return 0.299f * pixel[0] + 0.587f * pixel[1] + 0.114f * pixel[2];
}

// rgba is the picture with the figure in it, 8 bits per channel.
inline Contrast Measure(const std::vector<std::uint8_t>& rgba, const Figure& figure) {
    const auto light = [&](int pixel) { return Brightness(&rgba[static_cast<std::size_t>(pixel) * Channels]); };
    double difference = 0.0;
    for (const EdgePair& pair : figure.pairs) {
        difference += std::fabs(light(pair.inside) - light(pair.outside));
    }
    double edge = 0.0;
    for (const int pixel : figure.edge) {
        edge += light(pixel);
    }
    double ring = 0.0;
    for (const int pixel : figure.ring) {
        ring += light(pixel);
    }
    edge /= static_cast<double>(figure.edge.size());
    ring /= static_cast<double>(figure.ring.size());
    return {static_cast<float>(difference / static_cast<double>(figure.pairs.size())),
        static_cast<float>(std::fabs(edge - ring)), static_cast<float>(ring)};
}

// How much an effect may change one of the two numbers of Contrast. Changes are in levels, shares of all figures.
struct Limits {
    double lowestMean = -1.0;
    double highestMean = 1.0;
    double largeChange = 8.0;
    double largeShare = 0.01;
    double largestChange = std::numeric_limits<double>::infinity();
    double moreWeakShare = 0.015;
    double lostShare = 1.0;   // Of figures that go from clear to clearly weak.
    double gainedShare = 1.0; // Of those that go the other way.
};

struct Result {
    std::size_t figures = 0;
    double before = 0.0;
    double after = 0.0;
    double mean = 0.0;       // Change.
    double lowest = 0.0;
    double highest = 0.0;
    double size99 = 0.0;     // 99 % of the changes are at most this large.
    double largeShare = 0.0;
    double weakBefore = 0.0;
    double weakAfter = 0.0;
    double becameWeak = 0.0; // However little they changed. weakAfter - weakBefore also counts those that stopped.
    double lost = 0.0;       // From clear to clearly weak.
    double gained = 0.0;     // From weak to clearly clear.
};

// The same figures, drawn in two ways. largeChange is that of the limits.
inline Result Compare(const std::vector<float>& before, const std::vector<float>& after, double largeChange) {
    Result result;
    result.figures = before.size();
    if (before.empty() || before.size() != after.size()) {
        result.figures = 0;
        return result;
    }
    std::vector<double> sizes;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const double change = static_cast<double>(after[i]) - before[i];
        const auto add = [](double& sum, bool counts) { sum += counts ? 1.0 : 0.0; };
        sizes.push_back(std::fabs(change));
        result.before += before[i];
        result.after += after[i];
        result.mean += change;
        result.lowest = std::min(result.lowest, change);
        result.highest = std::max(result.highest, change);
        add(result.largeShare, std::fabs(change) > largeChange);
        add(result.weakBefore, before[i] < WeakContrast);
        add(result.weakAfter, after[i] < WeakContrast);
        add(result.becameWeak, before[i] >= WeakContrast && after[i] < WeakContrast);
        add(result.lost, before[i] >= WeakContrast && after[i] < WeakContrast * (1.0f - Clearly));
        add(result.gained, before[i] < WeakContrast && after[i] > WeakContrast * (1.0f + Clearly));
    }
    const double count = static_cast<double>(before.size());
    for (double* sum : {&result.before, &result.after, &result.mean, &result.largeShare, &result.weakBefore,
             &result.weakAfter, &result.becameWeak, &result.lost, &result.gained}) {
        *sum /= count;
    }
    std::sort(sizes.begin(), sizes.end());
    result.size99 = sizes[std::min(sizes.size() - 1, static_cast<std::size_t>(0.99 * count))];
    return result;
}

// Written so that a value that is not a number, or no figure at all, does not pass.
inline bool Passes(const Result& result, const Limits& limits) {
    return result.figures > 0 && result.mean >= limits.lowestMean && result.mean <= limits.highestMean &&
        result.largeShare <= limits.largeShare && -result.lowest <= limits.largestChange &&
        result.highest <= limits.largestChange && result.weakAfter - result.weakBefore <= limits.moreWeakShare &&
        result.lost <= limits.lostShare && result.gained <= limits.gainedShare;
}

} // namespace figure_test
