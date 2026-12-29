#pragma once

// The formulas of volumetric fog (section 14 of the design) in double precision, written on their own. They share
// nothing with the production code or the shaders, which are compared with them. Colors go from 0 to 255 and are never
// rounded.

#include "cse_fog.h"
#include "volumetric_fog_bake.h"

#include "vectors.h"

#include <array>
#include <functional>

namespace fog_test {

using smoke_test::Vec;

struct Color {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
};

// Y.
double Brightness(Color color);

struct SunColors {
    Color warm; // Of the side in the sun.
    Color cool; // Of the side in the shade.
};
// warmth is w, from -1 to 1.
SunColors ColorsOf(Color fog, double warmth);

// q, the largest change of the brightness in matched fog.
double LightRange(const cse::fog::Fog& fog);
// Light of one place. sun and sky are s and k, toward is the cosine between the view and the direction to the sun.
Color MatchedLight(const cse::fog::Fog& fog, double warmth, double sun, double sky, double toward);
Color FreeLight(const cse::fog::Fog& fog, double warmth, double sun, double sky, double toward);
// Density of free fog at a height of the map.
double FreeDensity(const cse::fog::Fog& fog, double height);
// M, and what it does to the sum of the light.
double SoftLimit(const cse::fog::Fog& fog);
Color LimitLight(const cse::fog::Fog& fog, Color sum);

// T of flat and of matched fog.
double FlatShare(double density, double depth);

// Linear between the middles of the cubes, 0 to 1. Outside, the nearest cube counts.
double ReadGrid(const cse::volfog::Grid& grid, Vec place);

struct Ray {
    Vec eye;
    Vec direction;               // Length 1.
    double depthPerUnit = 1.0;   // dot(direction, forward).
};

// What a ray collects up to a depth: K and T for matched fog, S after the soft limit and T for free fog.
struct Haze {
    Color light;
    double share = 1.0;
};

constexpr int Slices = 64;
constexpr double GridDepth = 4096.0;
double SliceDepth(int slice);

// The fog of one map, seen along single rays.
class FogReference {
public:
    using Field = std::function<double(Vec)>;

    FogReference(const cse::fog::Fog& fog, const cse::volfog::FogMap& map);
    // With any sun and sky, s and k.
    FogReference(const cse::fog::Fog& fog, Vec toSun, double warmth, Field sun, Field sky);

    // In equal steps of the square root of the depth, like the slices.
    Haze March(const Ray& ray, double depth, int steps) const;
    // Up to the sky surface. With the closed end for free fog.
    Haze MarchToSky(const Ray& ray, double surfaceDepth, int steps) const;

    // One column of the view grid: two steps for each slice.
    using Column = std::array<Haze, Slices>;
    Column MakeColumn(const Ray& ray) const;
    // The slice of the sky: the whole slices in front of the surface, then two steps up to it.
    Haze MakeSkySlice(const Ray& ray, double surfaceDepth) const;
    // Linear between two slices.
    static Haze ReadColumn(const Column& column, double depth);

    // A surface or the sky behind the fog. T of matched fog comes from the depth.
    Color OverSurface(Color surface, const Haze& haze, double depth) const;
    Color OverSky(Color sky, const Haze& haze, double directionZ) const;

private:
    struct Sum {
        double thickness = 0.0; // -ln(T).
        double share = 1.0;
        Color light;
    };

    void Step(const Ray& ray, double from, double to, Sum& sum) const;
    void Slice(const Ray& ray, int slice, double end, Sum& sum) const;
    void AddClosedEnd(const Ray& ray, double surfaceDepth, Sum& sum) const;
    Haze Finish(const Sum& sum) const;
    Color LightOf(const Ray& ray, double sunShare, double skyShare) const;

    cse::fog::Fog fog;
    Vec toSun;
    double warmth;
    Field sun;
    Field sky;
};

// T of free fog between two points, added up in many small steps.
double FreeShareInSteps(const cse::fog::Fog& fog, Vec from, Vec to, int steps);

} // namespace fog_test
