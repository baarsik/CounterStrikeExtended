// The formulas of the reference against values worked out by hand from section 14 of the design, and the limits that
// matched fog and the share of visible light have to keep.

#include "fog_reference.h"

#include "check.h"
#include "random.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace {

using cse::fog::Fog;
using cse::fog::Kind;
using fog_test::Color;
using fog_test::FogReference;
using fog_test::Haze;
using fog_test::Ray;
using fog_test::Vec;
using smoke_test::Checks;
using smoke_test::Random;

constexpr std::uint64_t Seed = 20261228;
constexpr double Tolerance = 0.001;

void Near(Checks& checks, const std::string& what, double value, double expected, double tolerance = Tolerance) {
    checks.InRange(what, value, expected - tolerance, expected + tolerance);
}

void Near(Checks& checks, const std::string& what, Color value, Color expected, double tolerance = Tolerance) {
    Near(checks, what + ", red", value.r, expected.r, tolerance);
    Near(checks, what + ", green", value.g, expected.g, tolerance);
    Near(checks, what + ", blue", value.b, expected.b, tolerance);
}

Fog MakeFog(Kind kind, int density) {
    Fog fog;
    fog.kind = kind;
    fog.density = density;
    return fog;
}

Fog MakeColored(int red, int green, int blue) {
    Fog fog = MakeFog(Kind::Matched, 500);
    fog.color = {red, green, blue};
    return fog;
}

double Everywhere(Vec) {
    return 1.0;
}

// density is in millionths, 300 to 1000.
std::string DensityName(int density) {
    return density < 1000 ? "density 0.000" + std::to_string(density / 100) : "density 0.001";
}

// Formulas --------------------------------------------------------------------

void MatchedLight(Checks& checks) {
    // Warm (255 214 150) and Cool (150 176 215) with the brightness of 200 190 170, which is 190.71.
    const fog_test::SunColors yellow = fog_test::ColorsOf({200.0, 190.0, 170.0}, 1.0);
    Near(checks, "Warm", yellow.warm, {222.0971, 186.3874, 130.6454});
    Near(checks, "Cool", yellow.cool, {165.6696, 194.3857, 237.4598});
    const fog_test::SunColors blue = fog_test::ColorsOf({200.0, 190.0, 170.0}, -0.5);
    Near(checks, "sun side of a blue sun", blue.warm, {179.1079, 192.4131, 212.3708});
    Near(checks, "shade side of a blue sun", blue.cool, {190.71, 190.71, 190.71});

    // Across the sun HG is 1 and ph 1/1.5. e = 0.7/1.5 + 0.3 = 0.76667, B = 1 - 0.15 + 0.3*e = 1.08, and
    // x = B*(2/3*(Warm - F) + 1/3*(Cool - F)) = (3.5510, -1.0222, -4.0498).
    const Fog usual = MakeColored(200, 190, 170);
    const Color bright = {219.5510, 204.1778, 179.5502};
    Near(checks, "sun and sky", fog_test::MatchedLight(usual, 1.0, 1.0, 1.0, 0.0), bright);
    // e = 0, so B = 0.85 and nothing is tinted.
    Near(checks, "neither", fog_test::MatchedLight(usual, 1.0, 0.0, 0.0, 0.0), {170.0, 161.5, 144.5});
    // Away from the sun HG is (1.25/2.25)^1.5 = 0.414, limited to 0.8. ph = 0.53333, B = 0.962.
    Near(checks, "looking away from the sun", fog_test::MatchedLight(usual, 1.0, 1.0, 0.0, -1.0),
        {203.7373, 180.9265, 143.3484});
    Near(checks, "blue sun, shade", fog_test::MatchedLight(usual, -0.5, 0.0, 1.0, 0.0),
        {179.2674, 179.2674, 179.2674});
    Near(checks, "blue sun", fog_test::MatchedLight(usual, -0.5, 1.0, 0.5, 0.0), {190.9819, 198.4375, 208.7583});
    // Toward the sun HG is 11.2, limited to 1.5, so ph = 1 and B = 1.06. Blue would fall by 109.7 from 212 and may
    // only fall to 200 - 48: m = 0.54687.
    Near(checks, "a change that is limited", fog_test::MatchedLight(MakeColored(120, 140, 200), 1.0, 1.0, 0.0, 1.0),
        {152.7310, 147.0478, 152.0});
    // q = 0, because the largest channel is already 255.
    Near(checks, "a very bright fog", fog_test::MatchedLight(MakeColored(255, 220, 150), 0.4, 1.0, 1.0, 0.0),
        {234.1793, 221.2834, 198.0});

    // A level ray that leaves the sun at 1000 units, with the first two colors from above:
    // K = ((T(0) - T(1000))*lit + (T(1000) - T(1500))*dark)/(1 - T(1500)). The surface has 50 in each channel.
    struct Row {
        int density;
        double share;
        Color light;
        Color picture;
    };
    const Row rows[] = {
        {300, 0.816686, {193.2650, 181.5379, 160.9567}, {76.2624, 74.1127, 70.3399}},
        {400, 0.697676, {194.2337, 182.3722, 161.6418}, {93.6053, 90.0193, 83.7520}},
        {600, 0.444858, {196.9849, 184.7418, 163.5879}, {131.5975, 124.8008, 113.0574}},
        {800, 0.236928, {200.6958, 187.9380, 166.2129}, {164.9918, 155.2567, 138.6788}},
        {1000, 0.105399, {205.0125, 191.6559, 169.2663}, {188.6743, 176.7255, 156.6957}},
    };
    const auto lit = [](Vec place) { return place.x < 1000.0 ? 1.0 : 0.0; };
    for (const Row& row : rows) {
        constexpr int Steps = 20000;
        constexpr double Depth = 1500.0;
        const std::string name = DensityName(row.density);
        const FogReference reference(MakeFog(Kind::Matched, row.density), {0.0, 0.0, 1.0}, 1.0, lit, lit);
        const Haze haze = reference.March({{}, {1.0, 0.0, 0.0}, 1.0}, Depth, Steps);
        Near(checks, name + ", T", haze.share, row.share, 1.0e-6);
        Near(checks, name + ", K", haze.light, row.light, 0.02);
        Near(checks, name + ", picture", reference.OverSurface({50.0, 50.0, 50.0}, haze, Depth), row.picture, 0.02);
    }
}

// Fog 200 190 170 with the default base 0, falloff 500 and sun 300, in the sun and under the sky, across the sun.
void FreeLight(Checks& checks) {
    const Fog usual = MakeFog(Kind::Free, 400);
    // Cool*(0.05 + 0.3) + Warm*3.
    Near(checks, "across the sun", fog_test::FreeLight(usual, 1.0, 1.0, 1.0, 0.0), {724.2757, 627.1971, 475.0470});
    // HG(0.6) toward the sun is (1.36/0.16)^1.5 = 24.8, limited to 4.
    Near(checks, "toward the sun", fog_test::FreeLight(usual, 1.0, 1.0, 1.0, 1.0),
        {2723.1497, 2304.6835, 1650.8552}, 0.01);

    // A level ray 250 units over the base: the density is exp(-0.5) of that at the base. It is 1500 units long, but the
    // surface is only 1200 deep. S = light*(1 - T), then S*M*(1 - exp(-Y(S)/M))/Y(S).
    struct Row {
        int density;
        double limit;
        double share;
        Color sunny;
        Color shady; // Without the sun, half of the sky.
    };
    const Row rows[] = {
        {300, 140.0, 0.761139, {105.3525, 91.2315, 69.0999}, {7.6624, 8.9905, 10.9827}},
        {400, 140.0, 0.694948, {119.2640, 103.2784, 78.2243}, {9.6990, 11.3801, 13.9018}},
        {600, 160.0, 0.579333, {147.5715, 127.7917, 96.7910}, {13.2622, 15.5610, 19.0092}},
        {800, 180.0, 0.482953, {171.4949, 148.5085, 112.4822}, {16.2267, 19.0393, 23.2582}},
        {1000, 180.0, 0.402606, {179.5749, 155.5055, 117.7818}, {18.5924, 21.8151, 26.6491}},
    };
    const Ray ray = {{0.0, 0.0, 250.0}, {1.0, 0.0, 0.0}, 0.8};
    for (const Row& row : rows) {
        constexpr int Steps = 100;
        constexpr double Depth = 1200.0;
        const std::string name = DensityName(row.density);
        const Fog fog = MakeFog(Kind::Free, row.density);
        Near(checks, name + ", M", fog_test::SoftLimit(fog), row.limit, 1.0e-9);
        const FogReference sunny(fog, {0.0, 0.0, 1.0}, 1.0, Everywhere, Everywhere);
        const Haze haze = sunny.March(ray, Depth, Steps);
        Near(checks, name + ", T", haze.share, row.share, 1.0e-6);
        Near(checks, name + ", S", haze.light, row.sunny);
        const FogReference shady(
            fog, {0.0, 0.0, 1.0}, 1.0, [](Vec) { return 0.0; }, [](Vec) { return 0.5; });
        Near(checks, name + ", S in the shade", shady.March(ray, Depth, Steps).light, row.shady);
        Near(checks, name + ", picture, at most 255", sunny.OverSurface({50.0, 0.0, 250.0}, haze, Depth),
            {50.0 * row.share + row.sunny.r, row.sunny.g, std::min(250.0 * row.share + row.sunny.b, 255.0)});
    }
    Fog base = usual;
    base.base = -100;
    Near(checks, "density over another base", fog_test::FreeDensity(base, 400.0), 0.0004 * std::exp(-1.0), 1.0e-9);
    Near(checks, "density below the base", fog_test::FreeDensity(base, -900.0), 0.0004, 1.0e-12);
    base.falloff = 0;
    Near(checks, "density without falloff", fog_test::FreeDensity(base, 4000.0), 0.0004, 1.0e-12);
}

void Sky(Checks& checks) {
    const Color surface = {90.0, 130.0, 180.0}; // Brightness 123.74.
    // Matched: K is (219.551 204.178 179.550) from above, with brightness 205.967. By density: v = 1 - exp(-(3000*d)^2)
    // toward the horizon, and times exp(-0.3/0.22) higher up.
    struct Row {
        int density;
        Color horizon;
        Color higher;
        double share; // Free fog, see below.
        Color light;
        Color picture;
    };
    const Row rows[] = {
        {300, {117.7821, 133.1825, 150.8087}, {97.1047, 130.8138, 172.5349}, 0.829029,
            {85.9736, 74.4501, 56.3895}, {135.4305, 150.7581, 172.6158}},
        {400, {128.1879, 134.3745, 139.8751}, {99.7658, 131.1187, 169.7389}, 0.778801,
            {100.8737, 87.3531, 66.1623}, {143.2385, 153.9149, 169.9743}},
        {600, {138.0850, 135.5082, 129.4760}, {102.2967, 131.4086, 167.0795}, 0.687289,
            {129.3484, 112.0112, 84.8387}, {159.8281, 162.1120, 167.3917}},
        {800, {139.8873, 135.7146, 127.5823}, {102.7576, 131.4614, 166.5953}, 0.606531,
            {153.5656, 132.9824, 100.7225}, {175.2797, 170.7117, 166.7748}},
        {1000, {140.0388, 135.7320, 127.4231}, {102.7964, 131.4658, 166.5545}, 0.535261,
            {164.8511, 142.7552, 108.1246}, {181.8817, 173.3844, 163.6188}},
    };
    const Haze lit = {{219.550974, 204.177750, 179.550169}, 0.5};
    for (const Row& row : rows) {
        const std::string name = DensityName(row.density);
        const FogReference matched(MakeFog(Kind::Matched, row.density), {}, 1.0, Everywhere, Everywhere);
        Near(checks, name + ", matched, horizon", matched.OverSky(surface, lit, 0.0), row.horizon);
        Near(checks, name + ", matched, below the horizon", matched.OverSky(surface, lit, -0.7), row.horizon);
        Near(checks, name + ", matched, higher", matched.OverSky(surface, lit, 0.3), row.higher);

        // Free: 1000 units from the base up to a sky surface at height 800, rising 0.8 for each unit. The way there has
        // the exponent d*500/0.8*(1 - exp(-1.6)), the closed end d*exp(-1.6)*500/0.8; together d*625.
        const FogReference free(MakeFog(Kind::Free, row.density), {-0.8, 0.0, 0.6}, 1.0, Everywhere, Everywhere);
        const Haze haze = free.MarchToSky({{}, {0.6, 0.0, 0.8}, 1.0}, 1000.0, 2000);
        Near(checks, name + ", free, T", haze.share, row.share, 1.0e-5);
        Near(checks, name + ", free, S", haze.light, row.light, 0.002);
        Near(checks, name + ", free, picture", free.OverSky(surface, haze, 0.8), row.picture, 0.002);
    }

    // A strong color offset over a dark sky is scaled so that no channel leaves 0 to 255.
    const FogReference dense(MakeFog(Kind::Matched, 10000), {}, 1.0, Everywhere, Everywhere);
    const Color dark = dense.OverSky({0.0, 0.0, 255.0}, {{0.0, 0.0, 255.0}, 0.0}, 0.0);
    checks.True("limits of the sky", dark.r >= 0.0 && dark.g >= 0.0 && dark.b <= 255.0);
    // v = 1: 85 % of the brightness 18.15 and a tenth of the color offset.
    Near(checks, "black fog over the sky", dense.OverSky({10.0, 20.0, 30.0}, {{}, 0.0}, 0.0),
        {14.6125, 15.6125, 16.6125});

    // The closed end alone. Every ray is 500 units long, so the way to the surface has the exponent 0.2 at density
    // 0.0004 below the base.
    const auto share = [](int density, int falloff, double eyeHeight, Vec direction, double depth) {
        Fog fog = MakeFog(Kind::Free, density);
        fog.falloff = falloff;
        const FogReference reference(fog, {}, 1.0, Everywhere, Everywhere);
        return reference.MarchToSky({{0.0, 0.0, eyeHeight}, direction, 1.0}, depth, 1000).share;
    };
    // The surface is 200 below the base: 0.2 + 0.0004*(500 + 200)/0.8 = 0.55.
    Near(checks, "surface below the base", share(400, 500, -600.0, {0.6, 0.0, 0.8}, 500.0), std::exp(-0.55), 1.0e-6);
    Near(checks, "level ray: the exponent becomes 1", share(400, 500, -600.0, {1.0, 0.0, 0.0}, 500.0),
        std::exp(-1.0), 1.0e-6);
    Near(checks, "ray downward: the same", share(400, 500, 0.0, {0.6, 0.0, -0.8}, 500.0), std::exp(-1.0), 1.0e-6);
    Near(checks, "falloff 0: the same", share(400, 0, 0.0, {0.6, 0.0, 0.8}, 500.0), std::exp(-1.0), 1.0e-6);
    Near(checks, "exponent over 1 before the end: nothing is added", share(1000, 0, 0.0, {0.6, 0.0, 0.8}, 2000.0),
        std::exp(-2.0), 1.0e-6);
    // The march stops at 4096 units: 0.4096 and then up to 1.
    Near(checks, "a surface that is far away", share(100, 0, 0.0, {0.6, 0.0, 0.8}, 8000.0), std::exp(-1.0), 1.0e-6);
}

// View grid -------------------------------------------------------------------

// Cubes with values that have nothing to do with their neighbors. No map is as rough.
cse::volfog::Grid RoughGrid(Random& random, float cell) {
    constexpr int Size = 24;
    cse::volfog::Grid grid;
    std::fill(std::begin(grid.size), std::end(grid.size), Size);
    std::fill(std::begin(grid.origin), std::end(grid.origin), -cell * Size / 2.0f);
    grid.cell = cell;
    for (int index = 0; index < Size * Size * Size; ++index) {
        grid.values.push_back(static_cast<std::uint8_t>(random.Below(2) * 255));
    }
    return grid;
}

Vec RandomDirection(Random& random) {
    const double height = random.Between(-1.0, 1.0);
    const double angle = random.Between(0.0, 2.0 * smoke_test::Pi);
    const double level = std::sqrt(1.0 - height * height);
    return {level * std::cos(angle), level * std::sin(angle), height};
}

Ray RandomRay(Random& random) {
    constexpr double Spread = 1000.0;
    constexpr double CornerOfTheScreen = 0.55;
    return {{random.Between(-Spread, Spread), random.Between(-Spread, Spread), random.Between(-Spread, Spread)},
        RandomDirection(random), random.Between(CornerOfTheScreen, 1.0)};
}

FogReference RoughReference(const Fog& fog, Random& random) {
    cse::volfog::FogMap map;
    const Vec toSun = RandomDirection(random);
    map.sun = {true, {static_cast<float>(toSun.x), static_cast<float>(toSun.y), static_cast<float>(toSun.z)},
        static_cast<float>(random.Between(-1.0, 1.0))};
    map.sunGrid = RoughGrid(random, 128.0f);
    map.skyGrid = RoughGrid(random, 256.0f);
    return FogReference(fog, map);
}

void ViewGrid(Checks& checks) {
    Near(checks, "depth of slice 0", fog_test::SliceDepth(0), 0.0, 0.0);
    Near(checks, "depth of slice 1", fog_test::SliceDepth(1), 4096.0 / 3969.0, 1.0e-12);
    Near(checks, "depth of slice 63", fog_test::SliceDepth(63), 4096.0, 0.0);
    checks.True("slices in front of a depth", fog_test::SliceBefore(0.0) == 0 && fog_test::SliceBefore(1.0) == 0 &&
        fog_test::SliceBefore(fog_test::SliceDepth(9)) == 9 &&
        fog_test::SliceBefore(fog_test::SliceDepth(9) - 0.01) == 8 && fog_test::SliceBefore(9000.0) == 63);

    // Two cubes along x with 0 and 255. Their middles are at 16 and 48.
    cse::volfog::Grid grid;
    grid.size[0] = 2;
    grid.size[1] = 1;
    grid.size[2] = 1;
    grid.cell = 32.0f;
    grid.values = {0, 255};
    Near(checks, "grid, middle of the first cube", fog_test::ReadGrid(grid, {16.0, 0.0, 99.0}), 0.0, 1.0e-12);
    Near(checks, "grid, a quarter of the way", fog_test::ReadGrid(grid, {24.0, 0.0, 0.0}), 0.25, 1.0e-12);
    Near(checks, "grid, outside", fog_test::ReadGrid(grid, {500.0, -500.0, 0.0}), 1.0, 1.0e-12);
    grid.size[0] = 1;
    grid.size[2] = 2;
    Near(checks, "grid, along z", fog_test::ReadGrid(grid, {0.0, 0.0, 40.0}), 0.75, 1.0e-12);

    Random random(Seed);
    for (const Kind kind : {Kind::Matched, Kind::Free}) {
        const std::string name = kind == Kind::Free ? "free: " : "matched: ";
        const FogReference reference = RoughReference(MakeFog(kind, 500), random);
        constexpr double Close = 1.0e-6; // Units from the end of a slice.
        constexpr int ManySteps = 2000;
        double slices = 0.0;
        double between = 0.0;
        double share = 0.0;
        double sky = 0.0;
        for (int index = 0; index < 50; ++index) {
            const Ray ray = RandomRay(random);
            const FogReference::Column column = reference.MakeColumn(ray, fog_test::HighSteps);
            const auto difference = [](const Haze& a, const Haze& b) {
                return std::max({std::fabs(a.light.r - b.light.r), std::fabs(a.light.g - b.light.g),
                    std::fabs(a.light.b - b.light.b), 255.0 * std::fabs(a.share - b.share)});
            };
            const int slice = random.Below(fog_test::Slices - 2) + 1;
            const double depth = fog_test::SliceDepth(slice);
            // Just in front of the end of a slice the rest of the way is all of that slice, and behind it nothing.
            const Haze at = reference.ReadColumn(column, ray, depth);
            const Haze before = reference.ReadColumn(column, ray, depth - Close);
            const double way = depth - fog_test::SliceDepth(slice - 1);
            slices = std::max(slices, difference(at, reference.ReadColumn(column, ray, depth + Close)));
            // Over a short way the few reads of the rest find nearly the same light as the steps of the grid.
            constexpr double ShortWay = 32.0;
            if (way < ShortWay) {
                between = std::max(between, difference(at, before));
            }
            // T does not depend on the light, so there the steps of the grid and the rest have to agree.
            const double halfway = fog_test::SliceDepth(slice) - way / 2.0;
            share = std::max(share, std::fabs(reference.ReadColumn(column, ray, halfway).share -
                reference.March(ray, halfway, ManySteps).share));
            if (kind == Kind::Matched) {
                // Without a closed end the slice of the sky at the depth of a slice is that slice.
                sky = std::max(sky, difference(reference.MakeSkySlice(ray, depth, fog_test::HighSteps), at));
                sky = std::max(sky, difference(reference.MakeSkySlice(ray, 9000.0, fog_test::HighSteps),
                    reference.ReadColumn(column, ray, 9000.0)));
            }
        }
        checks.AtMost(name + "reading around the end of a slice", slices, 1.0e-3);
        checks.AtMost(name + "the rest of the way against a short slice", between, 1.0);
        checks.AtMost(name + "T between two slices", share, 1.0e-4);
        checks.AtMost(name + "slice of the sky", sky, 1.0e-6);
    }

    // In even light the few steps of the grid are as good as many. That includes the closed end.
    const FogReference even(MakeFog(Kind::Free, 400), {-0.8, 0.0, 0.6}, 1.0, Everywhere, Everywhere);
    const Ray up = {{}, {0.6, 0.0, 0.8}, 0.9};
    for (const double depth : {0.2, 700.0, 4095.0, 6000.0}) {
        const Haze few = even.MakeSkySlice(up, depth, fog_test::LowSteps);
        const Haze many = even.MarchToSky(up, depth, 4000);
        Near(checks, "sky surface at " + std::to_string(depth) + ", T", few.share, many.share, 1.0e-4);
        Near(checks, "sky surface at " + std::to_string(depth) + ", S", few.light, many.light, 0.05);
    }
}

// Limits ----------------------------------------------------------------------

constexpr int FogColors[][3] = {{200, 190, 170}, {120, 140, 200}, {60, 60, 75}, {255, 220, 150}};

void MatchedLimits(Checks& checks) {
    constexpr double Rounding = 0.5; // Allowed by the design on top of both limits.
    constexpr double LargestOffset = 48.0;
    constexpr int Rays = 60;
    constexpr int PairsPerRay = 4;
    constexpr int Steps = 512;
    Random random(Seed);
    for (const int (&color)[3] : FogColors) {
        for (const int density : {500, 1000}) {
            for (const int light : {0, 15, 20}) {
                Fog fog = MakeColored(color[0], color[1], color[2]);
                fog.density = density;
                fog.light = light;
                const cse::fog::FlatFog flat = cse::fog::ToFlatFog(fog);
                const Color flatColor = {static_cast<double>(flat.color[0]), static_cast<double>(flat.color[1]),
                    static_cast<double>(flat.color[2])};
                const double range = fog_test::LightRange(fog) * fog_test::Brightness(flatColor);

                double shareError = 0.0;
                double brightnessExcess = -std::numeric_limits<double>::infinity();
                double channelExcess = -std::numeric_limits<double>::infinity();
                double gridBrightnessExcess = -std::numeric_limits<double>::infinity();
                double gridChannelExcess = -std::numeric_limits<double>::infinity();
                const FogReference reference = RoughReference(fog, random);
                for (int index = 0; index < Rays; ++index) {
                    const Ray ray = RandomRay(random);
                    const FogReference::Column column = reference.MakeColumn(ray, fog_test::HighSteps);
                    for (int pair = 0; pair < PairsPerRay; ++pair) {
                        double nearDepth = fog_test::GridDepth * std::pow(random.Between(0.0, 1.0), 2.0);
                        double farDepth = fog_test::GridDepth * std::pow(random.Between(0.0, 1.0), 2.0);
                        if (nearDepth > farDepth) {
                            std::swap(nearDepth, farDepth);
                        }
                        const Haze marched[] = {
                            reference.March(ray, nearDepth, Steps), reference.March(ray, farDepth, Steps)};
                        const Haze read[] = {reference.ReadColumn(column, ray, nearDepth),
                            reference.ReadColumn(column, ray, farDepth)};
                        const double depths[] = {nearDepth, farDepth};
                        const Color surfaces[] = {
                            {random.Between(0.0, 255.0), random.Between(0.0, 255.0), random.Between(0.0, 255.0)},
                            {random.Between(0.0, 255.0), random.Between(0.0, 255.0), random.Between(0.0, 255.0)}};
                        double shares[2] = {};
                        // How far matched fog moves each of the two surfaces away from flat fog.
                        Color marchedMove[2];
                        Color readMove[2];
                        for (int end = 0; end < 2; ++end) {
                            shares[end] = fog_test::FlatShare(flat.density, depths[end]);
                            shareError = std::max(shareError, std::fabs(marched[end].share - shares[end]));
                            const auto move = [&](const Haze& haze) {
                                const Color picture = reference.OverSurface(surfaces[end], haze, depths[end]);
                                const auto channel = [&](double Color::*part) {
                                    return picture.*part - surfaces[end].*part * shares[end]
                                        - flatColor.*part * (1.0 - shares[end]);
                                };
                                return Color{channel(&Color::r), channel(&Color::g), channel(&Color::b)};
                            };
                            marchedMove[end] = move(marched[end]);
                            readMove[end] = move(read[end]);
                        }
                        const double change = shares[0] - shares[1];
                        const auto compare = [&](const Color (&moves)[2], double& brightness, double& channel) {
                            const Color offset = {moves[0].r - moves[1].r, moves[0].g - moves[1].g,
                                moves[0].b - moves[1].b};
                            brightness =
                                std::max(brightness, std::fabs(fog_test::Brightness(offset)) - range * change);
                            channel = std::max(channel,
                                std::max({std::fabs(offset.r), std::fabs(offset.g), std::fabs(offset.b)})
                                    - LargestOffset * change);
                        };
                        compare(marchedMove, brightnessExcess, channelExcess);
                        compare(readMove, gridBrightnessExcess, gridChannelExcess);
                    }
                }

                // Light of single places, at the corners of all inputs and in between.
                double outside = 0.0;
                for (int index = 0; index < 4000; ++index) {
                    const auto share = [&random] {
                        return random.Below(3) == 0 ? random.Between(0.0, 1.0) : random.Below(2);
                    };
                    const double toward =
                        random.Below(3) == 0 ? random.Between(-1.0, 1.0) : 2.0 * random.Below(2) - 1.0;
                    const Color place =
                        fog_test::MatchedLight(fog, random.Between(-1.0, 1.0), share(), share(), toward);
                    for (const auto part : {&Color::r, &Color::g, &Color::b}) {
                        const double low = std::max(flatColor.*part - LargestOffset, 0.0);
                        const double high = std::min(flatColor.*part + LargestOffset, 255.0);
                        outside = std::max({outside, low - place.*part, place.*part - high});
                    }
                }

                const std::string name = std::to_string(color[0]) + " " + std::to_string(color[1]) + " "
                    + std::to_string(color[2]) + ", " + DensityName(density) + ", light " + std::to_string(light);
                checks.AtMost(name + ": T against flat fog", shareError, 1.0e-7);
                checks.AtMost(name + ": brightness over its limit", brightnessExcess, Rounding);
                checks.AtMost(name + ": channel over its limit", channelExcess, Rounding);
                checks.AtMost(name + ": brightness, read from the grid", gridBrightnessExcess, Rounding);
                checks.AtMost(name + ": channel, read from the grid", gridChannelExcess, Rounding);
                checks.AtMost(name + ": channel of a place outside its range", outside, 1.0e-9);
            }
        }
    }
}

// Visible share ---------------------------------------------------------------

static_assert(cse::fog::kFreeFogDepth == fog_test::GridDepth);

float ShareBetween(const Fog& fog, bool drawnAsFree, Vec from, Vec to, Vec forward) {
    const float eye[3] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)};
    const float point[3] = {static_cast<float>(to.x), static_cast<float>(to.y), static_cast<float>(to.z)};
    const float ahead[3] = {
        static_cast<float>(forward.x), static_cast<float>(forward.y), static_cast<float>(forward.z)};
    return cse::fog::VisibleShare(fog, drawnAsFree, eye, ahead, point);
}

void FreeShare(Checks& checks) {
    constexpr double Limit = 0.001;
    constexpr int Steps = 512;
    Random random(Seed);
    for (const int density : {400, 800, 1000}) {
        const FogReference reference = RoughReference(MakeFog(Kind::Free, density), random);
        double error = 0.0;
        double rise = 0.0;
        for (int index = 0; index < 200; ++index) {
            const Ray ray = RandomRay(random);
            const double depth = random.Between(1.0, fog_test::GridDepth);
            const Vec end = ray.eye + ray.direction * (depth / ray.depthPerUnit);
            // Its product with the way to the end is the depth.
            const Vec forward = ray.direction * ray.depthPerUnit;
            const double closed = ShareBetween(MakeFog(Kind::Free, density), true, ray.eye, end, forward);
            error = std::max(error, std::fabs(reference.March(ray, depth, Steps).share - closed));
            double before = 1.0;
            for (const FogReference::Sum& sum : reference.MakeColumn(ray, fog_test::HighSteps)) {
                rise = std::max(rise, sum.share - before);
                before = sum.share;
            }
        }
        checks.AtMost(DensityName(density) + ", march against the closed form", error, Limit);
        checks.AtMost(DensityName(density) + ", T rises along a ray", rise, 0.0);
    }
}

void VisibleShare(Checks& checks) {
    constexpr double Limit = 0.0001;
    Random random(Seed);
    double matchedError = 0.0;
    double replacedError = 0.0;
    double freeError = 0.0;
    double rise = 0.0;
    for (int index = 0; index < 2000; ++index) {
        const Vec eye = {random.Between(-2000.0, 2000.0), random.Between(-2000.0, 2000.0),
            random.Between(-1000.0, 1000.0)};
        const Vec forward = RandomDirection(random);
        Vec toward = RandomDirection(random);
        if (Dot(toward, forward) < 0.0) {
            toward = toward * -1.0;
        }
        const double distance = random.Between(1.0, 2.0 * fog_test::GridDepth);
        const double depth = distance * Dot(toward, forward);
        const Vec point = eye + toward * distance;

        const Fog matched = MakeFog(Kind::Matched, random.Below(10001));
        const double expected = fog_test::FlatShare(matched.density / 1.0e6, depth);
        // Matched fog is matched for everybody.
        for (const bool drawnAsFree : {false, true}) {
            matchedError = std::max(
                matchedError, std::fabs(ShareBetween(matched, drawnAsFree, eye, point, forward) - expected));
        }

        Fog free = MakeFog(Kind::Free, random.Below(1001));
        free.base = random.Below(2001) - 1000;
        free.falloff = random.Below(4) == 0 ? 0 : random.Below(2000) + 1;
        replacedError = std::max(replacedError, std::fabs(ShareBetween(free, false, eye, point, forward)
            - fog_test::FlatShare(1.5 * free.density / 1.0e6, depth)));
        const double share = ShareBetween(free, true, eye, point, forward);
        // Behind the last slice of the grid the picture gets no more fog.
        const Vec last = eye + toward * (distance * std::min(fog_test::GridDepth / depth, 1.0));
        freeError = std::max(freeError, std::fabs(share - fog_test::FreeShareInSteps(free, eye, last, 20000)));
        rise = std::max(rise, share - ShareBetween(free, true, eye, eye + toward * (distance * 0.9), forward));
    }
    checks.AtMost("matched", matchedError, Limit);
    checks.AtMost("flat replacement of free fog", replacedError, Limit);
    checks.AtMost("free", freeError, Limit);
    checks.AtMost("rises with the distance", rise, 1.0e-6);

    // By hand. Depth 1200 at density 0.0005: exp(-0.36). Free, level, 250 over the base: see free-light.
    const Vec forward = {0.8, 0.6, 0.0};
    Near(checks, "matched by hand", ShareBetween(MakeFog(Kind::Matched, 500), false, {}, {1500.0, 0.0, 0.0}, forward),
        std::exp(-0.36), 1.0e-6);
    Near(checks, "replacement by hand", ShareBetween(MakeFog(Kind::Free, 400), false, {}, {1500.0, 0.0, 0.0}, forward),
        std::exp(-0.72 * 0.72), 1.0e-6);
    Near(checks, "free by hand",
        ShareBetween(MakeFog(Kind::Free, 400), true, {0.0, 0.0, 250.0}, {1500.0, 0.0, 250.0}, forward), 0.694948,
        1.0e-6);
    // Drawn, 8000 units straight ahead have the fog of 4096: exp(-1.6384). To the side it is the depth that counts.
    Near(checks, "free far away", ShareBetween(MakeFog(Kind::Free, 400), true, {}, {8000.0, 0.0, 0.0}, {1.0, 0.0, 0.0}),
        std::exp(-1.6384), 1.0e-6);
    Near(checks, "free far away to the side",
        ShareBetween(MakeFog(Kind::Free, 400), true, {}, {8000.0, 0.0, 0.0}, forward), std::exp(-0.4 * 5.12), 1.0e-6);
    checks.True("a point behind the eye",
        ShareBetween(MakeFog(Kind::Matched, 10000), false, {}, {-900.0, 0.0, 0.0}, forward) == 1.0f);
    checks.True("the eye itself", ShareBetween(MakeFog(Kind::Free, 1000), true, {}, {}, forward) == 1.0f
        && ShareBetween(MakeFog(Kind::Matched, 10000), true, {}, {}, forward) == 1.0f);

    // Every end of every range, with rays that are level, nearly level, steep, long and of no length.
    int wrong = 0;
    int count = 0;
    constexpr double Far = 32768.0;
    for (const Kind kind : {Kind::Matched, Kind::Free}) {
        for (const int density : {0, 1, cse::fog::DensityRange(kind).highest}) {
            for (const int base : {cse::fog::kBaseRange.lowest, 0, cse::fog::kBaseRange.highest}) {
                for (const int falloff : {0, 1, 500, cse::fog::kFalloffRange.highest}) {
                    for (const double eyeHeight : {-Far, -4096.0, 0.0, 0.001, 4096.0, Far}) {
                        for (const double climb : {-Far, -1.0, -1.0e-4, 0.0, 1.0e-30, 1.0e-4, 1.0, Far}) {
                            for (const double level : {0.0, 1.0e-3, 100.0, Far}) {
                                Fog fog = MakeFog(kind, density);
                                fog.base = base;
                                fog.falloff = falloff;
                                for (const bool drawnAsFree : {false, true}) {
                                    const double share = ShareBetween(fog, drawnAsFree, {0.0, 0.0, eyeHeight},
                                        {level, 0.0, eyeHeight + climb}, {1.0, 0.0, 0.0});
                                    wrong += std::isfinite(share) && share >= 0.0 && share <= 1.0 ? 0 : 1;
                                    ++count;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    checks.AtMost(std::to_string(count) + " rays at the limits, values that are no share", wrong, 0);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments,
        {{"matched-light", MatchedLight}, {"free-light", FreeLight}, {"sky", Sky}, {"view-grid", ViewGrid},
            {"matched-limits", MatchedLimits}, {"free-share", FreeShare}, {"visible-share", VisibleShare}});
}
