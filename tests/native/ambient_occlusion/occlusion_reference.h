#pragma once

// The formulas of ambient occlusion (section 6 of the design) in double precision, written on their own. They share
// only the table of directions with the shaders, which are compared with them. Colors go from 0 to 255.
//
// The horizon of a sample comes from its height over the surface, not from its direction to the eye. The sample is a
// whole texel and can lie beside the slice, where the lowest horizon of the slice is not that of the wall, so its
// direction would darken flat walls.

#include "vectors.h"

#include <array>
#include <functional>
#include <vector>

namespace occlusion_test {

using smoke_test::Vec;

enum class Quality { High, Low };

struct Constants {
    double radius = 40.0;               // Units: the farthest surface that shades.
    double largestRadiusShare = 0.1185; // Of the rows of the small picture.
    double largestRadius = 64.0;        // Texels.
    double smallestRadius = 1.5;        // Texels.
    int stepsHigh = 6;
    int stepsLow = 4;
    double bias = 0.02;                 // Subtracted from each cosine.
    double filterTolerance = 8.0;       // Units of depth across which the filter stops.
    double strength = 0.4;              // With 0.45 the brightest pictures miss a limit of the fairness tests.
    double largestShade = 0.35;         // No pixel loses more, whatever the strength.
    double fadeStart = 1000.0;          // Units.
    double fadeEnd = 2000.0;
    double noise = 0.48;                // Levels.
};

// The viewport of a view. A place in it counts from its upper left corner.
struct View {
    int width = 0;
    int height = 0;
    double tanHalfWidth = 1.0;
    double tanHalfHeight = 0.75;
    int samples = 4;
};

// Whether the small pictures hold every value exactly or as their formats do, R32_FLOAT and R8_UNORM.
enum class Storage { Exact, Targets };

struct Texel {
    int column = 0;
    int row = 0;
};

// Without right and bottom.
struct Area {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

using Color = std::array<double, 3>;

// The fog in front of a surface: its color, and the share of the surface's light that gets through.
struct Haze {
    Color color{};
    double share = 1.0;
};

// What the last pass writes for a pixel. The scene becomes haze + shade * scene.
struct Cover {
    bool drawn = false;
    Color haze{};
    double shade = 1.0;
};

// Distance along the view direction to what a sample of a pixel shows, in units.
using SceneDepth = std::function<double(int x, int y, int sample)>;
using FogAt = std::function<Haze(double depth)>;

// k, the place of a texel in the pattern that repeats every 4x4 texels.
int PatternIndex(int column, int row);

// On the screen, where y points down.
struct Direction {
    double right;
    double down;
};

constexpr int Directions = 2; // Of each texel.
constexpr int PatternSize = 16;

// The direction with a number below Directions for a place in the pattern.
Direction SearchDirection(int number, int patternIndex);
// How far from the texel a step reads, in texels.
double StepDistance(double reach, int step, int steps, int patternIndex);
// The texel for a distance along one axis. A half counts up.
int WholeTexels(double distance);

// From -1 to 1. x and y are the middle of the pixel in the whole scene.
double ColorNoise(double x, double y);

// The shade of a pixel with noise that hides the steps of an 8-bit target. scene is what the pixel holds, x and y count
// in the whole scene.
double NoisyShade(double shade, const Color& scene, int x, int y, double noise);

// The three small pictures of one view and the pass that uses them.
class Occlusion {
public:
    // Only the texels that the pixels in area need are calculated.
    Occlusion(const View& view, Quality quality, const Constants& constants, const SceneDepth& depth, Area area,
        Storage storage = Storage::Targets);

    int Edge() const {
        return edge;
    }

    int Columns() const {
        return columns;
    }

    int Rows() const {
        return rows;
    }

    // Texels that hold a filtered visibility.
    Area FilteredTexels() const {
        return filtered.area;
    }

    double Depth(int column, int row) const;
    double Visibility(int column, int row) const;
    double Filtered(int column, int row) const;

    // What the shade leaves of a pixel, before noise. 1 where the last pass draws nothing.
    double ShadeOf(int x, int y) const;
    // scene is the mean of the samples of the pixel. sceneX and sceneY are the viewport's corner in the scene.
    Cover Composite(int x, int y, const Color& scene, const FogAt& fog = nullptr, int sceneX = 0, int sceneY = 0) const;

private:
    struct Picture {
        Area area;
        std::vector<double> values;

        void Reset(Area newArea);
        double& At(int column, int row);
        double At(int column, int row) const;
    };

    struct Slope {
        double x;
        double y;
    };

    // What one depth of a pixel adds to the mean of its samples.
    struct Layer {
        double shade;
        Color haze;
    };

    Area Clamped(Area texels) const;
    bool IsInside(Texel texel) const;
    // Where the depth of a texel puts its surface, seen from the eye: x to the right, y up, z along the view.
    Vec Position(Texel texel, double depth) const;
    Vec Position(Texel texel) const;
    // The neighbor on one axis that lies more likely on the same surface: 1, or -1 for the one before.
    int CloserNeighbor(Texel texel, int stepX, int stepY) const;
    // Between the texel and the one after it on this axis.
    Vec Tangent(Texel texel, int stepX, int stepY) const;
    Slope SlopeOf(Texel texel) const;
    double Search(Texel texel) const;
    double Filter(Texel texel) const;
    double ShadeAt(int x, int y, double depth) const;
    std::vector<double> DepthsOf(int x, int y) const;
    Layer LayerOf(int x, int y, double depth, const FogAt& fog) const;
    Layer MeanLayer(int x, int y, const FogAt& fog) const;

    View view;
    Quality quality;
    Constants constants;
    SceneDepth sceneDepth;
    int edge;
    int columns;
    int rows;
    int steps;
    double texelsPerUnit; // F, at depth 1.
    double largestRadius;
    Picture depths;
    Picture visibilities;
    Picture filtered;
};

// One color of the scene after the last pass, as an 8-bit target holds it.
double Blend(double scene, const Cover& cover, int channel);

} // namespace occlusion_test
