#include "fog_reference.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fog_test {
namespace {

using cse::fog::Fog;
using cse::fog::Kind;

constexpr double Percent = 0.01;
constexpr double White = 255.0;

Color operator+(Color a, Color b) {
    return {a.r + b.r, a.g + b.g, a.b + b.b};
}

Color operator-(Color a, Color b) {
    return {a.r - b.r, a.g - b.g, a.b - b.b};
}

Color operator*(Color a, double scale) {
    return {a.r * scale, a.g * scale, a.b * scale};
}

Color Mix(Color a, Color b, double share) {
    return a * (1.0 - share) + b * share;
}

Color Grey(double value) {
    return {value, value, value};
}

Color ColorOf(const Fog& fog) {
    return {static_cast<double>(fog.color[0]), static_cast<double>(fog.color[1]), static_cast<double>(fog.color[2])};
}

double DensityOf(const Fog& fog) {
    return static_cast<double>(fog.density) / cse::fog::kDensityScale;
}

// Scattering toward the eye, 1 at a right angle to the sun.
double Phase(double toward, double g) {
    return std::pow((1.0 + g * g) / (1.0 + g * g - 2.0 * g * toward), 1.5);
}

// The largest share of a change, at most all of it, that keeps every channel between two limits.
double LargestShare(Color start, Color change, Color low, Color high) {
    double share = 1.0;
    for (const auto channel : {&Color::r, &Color::g, &Color::b}) {
        if (change.*channel > 0.0) {
            share = std::min(share, (high.*channel - start.*channel) / (change.*channel));
        } else if (change.*channel < 0.0) {
            share = std::min(share, (low.*channel - start.*channel) / (change.*channel));
        }
    }
    return std::max(share, 0.0);
}

} // namespace

double Brightness(Color color) {
    return 0.299 * color.r + 0.587 * color.g + 0.114 * color.b;
}

SunColors ColorsOf(Color fog, double warmth) {
    const Color grey = Grey(200.0);
    const Color yellow = {255.0, 214.0, 150.0};
    const Color blue = {150.0, 176.0, 215.0};
    SunColors colors = {Mix(grey, yellow, warmth), Mix(grey, blue, warmth)};
    if (warmth < 0.0) {
        colors = {Mix(grey, blue, -warmth), grey};
    }
    colors.warm = colors.warm * (Brightness(fog) / Brightness(colors.warm));
    colors.cool = colors.cool * (Brightness(fog) / Brightness(colors.cool));
    return colors;
}

double LightRange(const Fog& fog) {
    const double largest = *std::max_element(fog.color.begin(), fog.color.end());
    const double room = largest > 0.0 ? White / largest - 1.0 : White;
    return std::max(0.0, std::min(fog.light * Percent, room));
}

Color MatchedLight(const Fog& fog, double warmth, double sun, double sky, double toward) {
    constexpr double LargestOffset = 48.0;
    const Color base = ColorOf(fog);
    const SunColors colors = ColorsOf(base, warmth);
    const double tint = fog.tint * Percent;
    const double phase = std::clamp(Phase(toward, 0.5), 0.8, 1.5) / 1.5;
    const double range = LightRange(fog);
    const double exposure = 0.7 * sun * phase + 0.3 * sky;
    const double brightness = 1.0 - range + 2.0 * range * exposure;
    const Color offset = ((colors.warm - base) * (tint * sun * phase)
                             + (colors.cool - base) * (tint * sky * (1.0 - sun * phase))) * brightness;
    const Color low = {std::max(base.r - LargestOffset, 0.0), std::max(base.g - LargestOffset, 0.0),
        std::max(base.b - LargestOffset, 0.0)};
    const Color high = {std::min(base.r + LargestOffset, White), std::min(base.g + LargestOffset, White),
        std::min(base.b + LargestOffset, White)};
    const Color lit = base * brightness;
    return lit + offset * LargestShare(lit, offset, low, high);
}

Color FreeLight(const Fog& fog, double warmth, double sun, double sky, double toward) {
    const SunColors colors = ColorsOf(ColorOf(fog), warmth);
    const double phase = std::min(Phase(toward, 0.6), 4.0);
    return colors.cool * (0.05 + 0.3 * sky) + colors.warm * (fog.sun * Percent * sun * phase);
}

double FreeDensity(const Fog& fog, double height) {
    const double above = std::max(height - fog.base, 0.0);
    return fog.falloff > 0 ? DensityOf(fog) * std::exp(-above / fog.falloff) : DensityOf(fog);
}

double SoftLimit(const Fog& fog) {
    return std::clamp(140.0 + (180.0 - 140.0) * (DensityOf(fog) - 0.0004) / (0.0008 - 0.0004), 140.0, 180.0);
}

Color LimitLight(const Fog& fog, Color sum) {
    const double brightness = Brightness(sum);
    const double limit = SoftLimit(fog);
    const Color limited =
        sum * (limit * (1.0 - std::exp(-brightness / limit)) / std::max(brightness, 0.0001));
    return {std::min(limited.r, White), std::min(limited.g, White), std::min(limited.b, White)};
}

double FlatShare(double density, double depth) {
    return std::exp(-std::pow(density * depth, 2.0));
}

double ReadGrid(const cse::volfog::Grid& grid, Vec place) {
    const double position[3] = {place.x, place.y, place.z};
    int first[3] = {};
    int second[3] = {};
    double share[3] = {};
    for (int axis = 0; axis < 3; ++axis) {
        const double cube = (position[axis] - grid.origin[axis]) / grid.cell - 0.5;
        const double inside = std::clamp(cube, 0.0, grid.size[axis] - 1.0);
        first[axis] = static_cast<int>(inside);
        second[axis] = std::min(first[axis] + 1, grid.size[axis] - 1);
        share[axis] = inside - first[axis];
    }
    double value = 0.0;
    for (int corner = 0; corner < 8; ++corner) {
        double weight = 1.0;
        std::size_t index = 0;
        for (int axis = 2; axis >= 0; --axis) {
            const bool far = (corner >> axis & 1) != 0;
            weight *= far ? share[axis] : 1.0 - share[axis];
            index = index * grid.size[axis] + (far ? second[axis] : first[axis]);
        }
        value += weight * grid.values[index];
    }
    return value / White;
}

double SliceDepth(int slice) {
    const double place = static_cast<double>(slice) / (Slices - 1);
    return GridDepth * place * place;
}

int SliceBefore(double depth) {
    int slice = 0;
    while (slice + 1 < Slices && SliceDepth(slice + 1) <= depth) {
        ++slice;
    }
    return slice;
}

FogReference::FogReference(const Fog& fog, const cse::volfog::FogMap& map)
    : FogReference(fog, {map.sun.direction[0], map.sun.direction[1], map.sun.direction[2]}, map.sun.warmth,
        [grid = map.sunGrid](Vec place) { return ReadGrid(grid, place); },
        [grid = map.skyGrid](Vec place) { return ReadGrid(grid, place); }) {
}

FogReference::FogReference(const Fog& serverFog, Vec directionToSun, double sunWarmth, Field sunField, Field skyField)
    : fog(serverFog), toSun(directionToSun), warmth(sunWarmth), sun(std::move(sunField)), sky(std::move(skyField)) {
}

Color FogReference::LightOf(const Ray& ray, double sunShare, double skyShare) const {
    const double toward = Dot(ray.direction, toSun);
    return fog.kind == Kind::Free ? FreeLight(fog, warmth, sunShare, skyShare, toward)
                                  : MatchedLight(fog, warmth, sunShare, skyShare, toward);
}

void FogReference::Step(const Ray& ray, double from, double to, double sunShare, double skyShare, Sum& sum) const {
    double share = FlatShare(DensityOf(fog), to);
    if (fog.kind == Kind::Free) {
        const Vec middle = ray.eye + ray.direction * ((from + to) / 2.0 / ray.depthPerUnit);
        share = sum.share * std::exp(-FreeDensity(fog, middle.z) * (to - from) / ray.depthPerUnit);
    }
    sum.light = sum.light + LightOf(ray, sunShare, skyShare) * (sum.share - share);
    sum.share = share;
}

void FogReference::Step(const Ray& ray, double from, double to, Sum& sum) const {
    const Vec middle = ray.eye + ray.direction * ((from + to) / 2.0 / ray.depthPerUnit);
    Step(ray, from, to, sun(middle), sky(middle), sum);
}

Haze FogReference::Finish(const Sum& sum) const {
    if (fog.kind == Kind::Free) {
        return {LimitLight(fog, sum.light), sum.share};
    }
    return {sum.light * (1.0 / std::max(1.0 - sum.share, 0.000001)), sum.share};
}

Haze FogReference::March(const Ray& ray, double depth, int steps) const {
    Sum sum;
    double from = 0.0;
    for (int step = 1; step <= steps; ++step) {
        const double to = depth * std::pow(static_cast<double>(step) / steps, 2.0);
        Step(ray, from, to, sum);
        from = to;
    }
    return Finish(sum);
}

// The air behind the sky surface, all of it in the sun and under the open sky.
void FogReference::AddClosedEnd(const Ray& ray, double surfaceDepth, Sum& sum) const {
    constexpr double LargestThickness = 1.0;
    constexpr double SmallestRise = 0.001;
    if (fog.kind != Kind::Free) {
        return;
    }
    const double height = (ray.eye + ray.direction * (surfaceDepth / ray.depthPerUnit)).z - fog.base;
    double end = LargestThickness;
    if (ray.direction.z >= SmallestRise && fog.falloff > 0) {
        const double column = height > 0.0 ? fog.falloff * std::exp(-height / fog.falloff) : fog.falloff - height;
        end = DensityOf(fog) * column / ray.direction.z;
    }
    const double inFront = -std::log(sum.share);
    const double share = sum.share * std::exp(-std::min(end, std::max(LargestThickness - inFront, 0.0)));
    sum.light = sum.light + LightOf(ray, 1.0, 1.0) * (sum.share - share);
    sum.share = share;
}

Haze FogReference::MarchToSky(const Ray& ray, double surfaceDepth, int steps) const {
    const double depth = std::min(surfaceDepth, GridDepth);
    Sum sum;
    double from = 0.0;
    for (int step = 1; step <= steps; ++step) {
        const double to = depth * std::pow(static_cast<double>(step) / steps, 2.0);
        Step(ray, from, to, sum);
        from = to;
    }
    AddClosedEnd(ray, depth, sum);
    return Finish(sum);
}

// From the end of the slice before to the given depth.
void FogReference::Slice(const Ray& ray, int slice, double end, int steps, Sum& sum) const {
    const double start = slice > 0 ? SliceDepth(slice - 1) : 0.0;
    for (int step = 0; step < steps; ++step) {
        Step(ray, start + (end - start) * step / steps, start + (end - start) * (step + 1) / steps, sum);
    }
}

FogReference::Column FogReference::MakeColumn(const Ray& ray, int stepsPerSlice) const {
    Column column;
    Sum sum;
    for (int slice = 0; slice < Slices; ++slice) {
        Slice(ray, slice, SliceDepth(slice), stepsPerSlice, sum);
        column[static_cast<std::size_t>(slice)] = sum;
    }
    return column;
}

Haze FogReference::MakeSkySlice(const Ray& ray, double surfaceDepth, int stepsPerSlice) const {
    const double depth = std::min(surfaceDepth, GridDepth);
    Sum sum;
    int slice = 0;
    while (slice < Slices && SliceDepth(slice) <= depth) {
        Slice(ray, slice, SliceDepth(slice), stepsPerSlice, sum);
        ++slice;
    }
    if (slice < Slices) {
        Slice(ray, slice, depth, stepsPerSlice, sum);
    }
    AddClosedEnd(ray, depth, sum);
    return Finish(sum);
}

Haze FogReference::AddRest(Sum sum, const Ray& ray, double depth) const {
    const double to = std::clamp(depth, 0.0, GridDepth);
    const double from = SliceDepth(SliceBefore(to));
    const auto place = [&](double share) {
        return ray.eye + ray.direction * ((from + (to - from) * share) / ray.depthPerUnit);
    };
    // The edges of sunlight are sharp, so it is read twice.
    Step(ray, from, to, (sun(place(0.25)) + sun(place(0.75))) / 2.0, sky(place(0.5)), sum);
    return Finish(sum);
}

Haze FogReference::ReadColumn(const Column& column, const Ray& ray, double depth) const {
    return AddRest(column[static_cast<std::size_t>(SliceBefore(depth))], ray, depth);
}

Color FogReference::OverSurface(Color surface, const Haze& haze, double depth) const {
    if (fog.kind == Kind::Free) {
        const Color sum = surface * haze.share + haze.light;
        return {std::min(sum.r, White), std::min(sum.g, White), std::min(sum.b, White)};
    }
    return Mix(haze.light, surface, FlatShare(DensityOf(fog), depth));
}

Color FogReference::OverSky(Color surface, const Haze& haze, double directionZ) const {
    if (fog.kind == Kind::Free) {
        const auto channel = [&haze](double light, double behind) {
            return light + behind * haze.share * (1.0 - light / White);
        };
        return {channel(haze.light.r, surface.r), channel(haze.light.g, surface.g), channel(haze.light.b, surface.b)};
    }
    const double amount = (1.0 - std::exp(-std::pow(3000.0 * DensityOf(fog), 2.0)))
        * std::exp(-std::max(directionZ, 0.0) / 0.22);
    const double before = Brightness(surface);
    const double fogBrightness = Brightness(haze.light);
    const Color grey = Grey(before + fog.skyBrightness * Percent * amount * (fogBrightness - before));
    const double colorShare = fog.skyColor * Percent * amount;
    // Black fog has no color to give.
    const double fogColor = fogBrightness > 0.0 ? std::min(1.0, before / fogBrightness) * colorShare : 0.0;
    const Color offset =
        (surface - Grey(before)) * (1.0 - colorShare) + (haze.light - Grey(fogBrightness)) * fogColor;
    return grey + offset * LargestShare(grey, offset, Grey(0.0), Grey(White));
}

double FreeShareInSteps(const Fog& fog, Vec from, Vec to, int steps) {
    const Vec line = to - from;
    double thickness = 0.0;
    for (int step = 0; step < steps; ++step) {
        thickness += FreeDensity(fog, from.z + line.z * (step + 0.5) / steps) * Length(line) / steps;
    }
    return std::exp(-thickness);
}

} // namespace fog_test
