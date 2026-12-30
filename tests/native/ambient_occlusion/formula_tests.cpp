// The reference of ambient occlusion against values that follow from the shape of a scene, and the rules that the last
// pass has to keep.

#include "check.h"
#include "fog_reference.h"
#include "occlusion_reference.h"
#include "random.h"
#include "scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace occlusion_test;
using smoke_test::Checks;
using smoke_test::Dot;
using smoke_test::Random;

constexpr double White = 255.0;
constexpr double DarkestShade = 0.65;
constexpr Quality Qualities[] = {Quality::High, Quality::Low};
constexpr double UsualField = 90.0;
constexpr double Large = 8192.0; // Farther than any view reaches.

std::string NameOf(Quality quality) {
    return quality == Quality::High ? "High" : "Low";
}

Area Whole(const View& view) {
    return {0, 0, view.width, view.height};
}

Vec PlaceOfTexel(const Camera& camera, const Occlusion& occlusion, int column, int row) {
    const SamplePlace place = PlaceOf(0, camera.view.samples);
    const Vec direction = camera.Direction(column * occlusion.Edge() + place.x, row * occlusion.Edge() + place.y);
    return camera.eye + direction * occlusion.Depth(column, row);
}

// Three surfaces that meet at 0: the floor, and walls behind x = 0 and y = 0.
Solids Walls(bool hasSecondWall) {
    Solids solids;
    solids.Add(MakeBox({-Large, -Large, -16.0}, {Large, Large, 0.0}));
    solids.Add(MakeBox({-16.0, -Large, -16.0}, {0.0, Large, Large}));
    if (hasSecondWall) {
        solids.Add(MakeBox({-Large, -16.0, -16.0}, {Large, 0.0, Large}));
    }
    return solids;
}

// Calls job(column, row) for each texel of the small pictures.
template <typename Job>
void ForEachTexel(const Occlusion& occlusion, const Job& job) {
    for (int row = 0; row < occlusion.Rows(); ++row) {
        for (int column = 0; column < occlusion.Columns(); ++column) {
            job(column, row);
        }
    }
}

// Cases ----------------------------------------------------------------------

void TestPattern(Checks& checks) {
    constexpr int Side = 4;
    constexpr int Places = 64;
    bool isComplete = true;
    for (int top = 0; top < Places; ++top) {
        for (int left = 0; left < Places; ++left) {
            std::set<int> found;
            for (int texel = 0; texel < Side * Side; ++texel) {
                found.insert(PatternIndex(left + texel % Side, top + texel / Side));
            }
            isComplete &= found.size() == Side * Side && *found.begin() == 0 && *found.rbegin() == Side * Side - 1;
        }
    }
    checks.True("every 4x4 texels hold each of the 16 values once", isComplete);
}

// The table in the shaders holds the floats that are closest to the exact values.
void TestDirections(Checks& checks) {
    constexpr double FloatError = 1.0 / (1 << 25); // Of a float below 1.
    double worst = 0.0;
    for (int number = 0; number < Directions; ++number) {
        for (int index = 0; index < PatternSize; ++index) {
            const double angle = (number + static_cast<double>(index) / PatternSize) * smoke_test::Pi / Directions;
            const Direction direction = SearchDirection(number, index);
            worst = std::max({worst, std::abs(direction.right - std::cos(angle)),
                std::abs(direction.down - std::sin(angle))});
        }
    }
    checks.AtMost("difference of the table from cosine and sine", worst, FloatError);
    const Direction right = SearchDirection(0, 0);
    const Direction down = SearchDirection(1, 0);
    checks.True("the first directions lie exactly on the axes",
        right.right == 1.0 && right.down == 0.0 && down.right == 0.0 && down.down == 1.0);
}

// How close the steps come to half a texel, where rounding decides which texel they read.
void TestSteps(Checks& checks) {
    constexpr int Heights[] = {480, 600, 720, 768, 800, 864, 900, 960, 1024, 1050, 1080, 1117, 1200, 1440, 1600, 1692,
        1800, 1964, 2160};
    constexpr double RoundingError = 1.5e-5; // Of the largest step in single precision, as far as Vulkan allows.
    const auto toHalf = [](double distance) {
        const double shifted = distance + 0.5;
        return std::abs(shifted - std::round(shifted));
    };
    // The smallest distance of all steps with this reach. Steps along an axis stay at exactly 0 on the other one.
    const auto closest = [&toHalf](double reach, int steps) {
        double least = 1.0;
        for (int number = 0; number < Directions; ++number) {
            for (int index = 0; index < PatternSize; ++index) {
                const Direction direction = SearchDirection(number, index);
                for (int step = 0; step < steps; ++step) {
                    const double distance = StepDistance(reach, step, steps, index);
                    least = std::min({least, toHalf(direction.right * distance), toHalf(direction.down * distance)});
                }
            }
        }
        return least;
    };
    const Constants constants;
    const auto wall = [](int, int, int) { return 100.0; };
    for (const Quality quality : Qualities) {
        const int steps = quality == Quality::High ? constants.stepsHigh : constants.stepsLow;
        double least = 1.0;
        for (const int height : Heights) {
            View view;
            view.width = 1;
            view.height = height;
            const int rows = Occlusion(view, quality, constants, wall, {0, 0, 1, 1}).Rows();
            const double reach = std::min(constants.largestRadiusShare * rows, constants.largestRadius);
            least = std::min(least, closest(reach, steps));
        }
        checks.AtLeast(NameOf(quality) + ", texels from a half, close to the eye", least, 5.0 * RoundingError);
        // With the shortest reach every step is as far as its number.
        checks.AtLeast(NameOf(quality) + ", the same far away", closest(constants.smallestRadius, steps),
            5.0 * RoundingError);
    }
}

// A single plane loses nothing, whatever the depth buffer rounds. Where the plane ends, at the horizon or at the near
// plane, a texel can lack the neighbors that tell its slope.
void TestFlatWall(Checks& checks) {
    constexpr int Width = 256;
    constexpr int Height = 192;
    constexpr double Distances[] = {8.0, 40.0, 150.0, 600.0, 1200.0, 1900.0};
    constexpr double Tilts[] = {0.0, 20.0, 45.0, 60.0, 75.0, 85.0, 89.0};
    constexpr double Turns[] = {0.0, 25.0, 45.0, 90.0, 200.0};
    constexpr double NearPlane = 4.0;
    const Camera camera = Look({}, {1.0, 0.0, 0.0}, Width, Height, UsualField);
    for (const Quality quality : Qualities) {
        for (const bool isExact : {true, false}) {
            double lowest = 1.0;
            double lowestFiltered = 1.0;
            long texels = 0;
            for (const double distance : Distances) {
                for (const double tilt : Tilts) {
                    for (const double turn : Turns) {
                        const double tilted = tilt * smoke_test::DegreesToRadians;
                        const double turned = turn * smoke_test::DegreesToRadians;
                        const Vec normal = {-std::cos(tilted), std::sin(tilted) * std::cos(turned),
                            std::sin(tilted) * std::sin(turned)};
                        const auto depth = [&](int x, int y, int sample) {
                            const SamplePlace place = PlaceOf(sample, camera.view.samples);
                            const double facing = Dot(normal, camera.Direction(x + place.x, y + place.y));
                            const double exact = facing < 0.0 ? normal.x * distance / facing : FarPlane;
                            const double seen = exact < NearPlane || exact > FarPlane ? FarPlane : exact;
                            return isExact ? seen : StoredDepth(seen);
                        };
                        const Occlusion occlusion(camera.view, quality, {}, depth, Whole(camera.view),
                            isExact ? Storage::Exact : Storage::Targets);
                        const auto isPlaneAround = [&occlusion](int column, int row, int reach) {
                            const int bottom = std::min(row + reach, occlusion.Rows() - 1);
                            const int right = std::min(column + reach, occlusion.Columns() - 1);
                            for (int y = std::max(row - reach, 0); y <= bottom; ++y) {
                                for (int x = std::max(column - reach, 0); x <= right; ++x) {
                                    if (occlusion.Depth(x, y) >= FarPlane) {
                                        return false;
                                    }
                                }
                            }
                            return true;
                        };
                        ForEachTexel(occlusion, [&](int column, int row) {
                            constexpr int FilterReach = 3; // The filter and the neighbors of the texels it reads.
                            if (isPlaneAround(column, row, 1)) {
                                lowest = std::min(lowest, occlusion.Visibility(column, row));
                                texels += occlusion.Depth(column, row) < Constants().fadeEnd ? 1 : 0;
                            }
                            if (isPlaneAround(column, row, FilterReach)) {
                                lowestFiltered = std::min(lowestFiltered, occlusion.Filtered(column, row));
                            }
                        });
                    }
                }
            }
            const std::string name = NameOf(quality) + (isExact ? ", exact depth" : ", stored depth");
            constexpr long EnoughTexels = 100000;
            checks.AtLeast(name + ", texels", static_cast<double>(texels), EnoughTexels);
            checks.AtLeast(name + ", lowest visibility", lowest, 1.0);
            // Sums of weights are not exact to the last bit.
            checks.AtLeast(name + ", lowest filtered visibility", lowestFiltered, 1.0 - 1e-12);
        }
    }
}

// Mean visibility by the distance to the edge, in units. The first bin reaches 4 units from the edge, where the exact
// value has risen from 0.5 already.
void TestEdge(Checks& checks) {
    constexpr int Bins = 12;
    constexpr double BinWidth = 4.0;
    const Solids solids = Walls(false);
    const Camera camera = Look({220.0, 30.0, 220.0}, {0.0, 0.0, 0.0}, 1280, 720, UsualField);
    for (const Quality quality : Qualities) {
        for (const bool isWall : {false, true}) {
            const Occlusion occlusion(camera.view, quality, {}, DepthOf(solids, camera, false), Whole(camera.view),
                Storage::Exact);
            std::array<double, Bins> sums{};
            std::array<double, Bins> counts{};
            double lowestBeyond = 1.0;
            ForEachTexel(occlusion, [&](int column, int row) {
                const Vec place = PlaceOfTexel(camera, occlusion, column, row);
                const bool isOnWall = std::abs(place.x) < std::abs(place.z);
                if (isOnWall != isWall) {
                    return;
                }
                const double distance = isWall ? place.z : place.x;
                const auto bin = static_cast<std::size_t>(distance / BinWidth);
                if (bin < sums.size()) {
                    sums[bin] += occlusion.Visibility(column, row);
                    counts[bin] += 1.0;
                }
                if (distance > Constants().radius) {
                    lowestBeyond = std::min(lowestBeyond, occlusion.Visibility(column, row));
                }
            });
            const std::string name = NameOf(quality) + (isWall ? ", wall" : ", floor");
            double smallestRise = 1.0;
            double largestRise = 0.0;
            std::printf("     %s:", name.c_str());
            for (std::size_t bin = 0; bin < sums.size(); ++bin) {
                sums[bin] /= counts[bin];
                std::printf(" %.3f", sums[bin]);
                if (bin > 0) {
                    smallestRise = std::min(smallestRise, sums[bin] - sums[bin - 1]);
                    largestRise = std::max(largestRise, sums[bin] - sums[bin - 1]);
                }
            }
            std::printf("\n");
            checks.InRange(name + ", visibility at the edge", sums.front(), 0.5, 0.68);
            checks.AtLeast(name + ", smallest rise in 4 units", smallestRise, 0.0);
            checks.AtMost(name + ", largest rise in 4 units", largestRise, 0.12);
            checks.AtLeast(name + ", lowest visibility 40 units away", lowestBeyond, 1.0);
        }
    }
}

// 0.25 at the point itself. What is measured lies up to 1.5 units away and loses a little less because of the bias; a
// search with many directions and steps gives 0.32 to 0.37 within one unit too.
void TestCorner(Checks& checks) {
    constexpr double Near = 1.5;
    const Solids solids = Walls(true);
    const Camera camera = Look({110.0, 110.0, 110.0}, {0.0, 0.0, 0.0}, 2560, 1440, UsualField);
    for (const Quality quality : Qualities) {
        const Occlusion occlusion(camera.view, quality, {}, DepthOf(solids, camera, false), Whole(camera.view),
            Storage::Exact);
        double sum = 0.0;
        int count = 0;
        ForEachTexel(occlusion, [&](int column, int row) {
            if (Length(PlaceOfTexel(camera, occlusion, column, row)) < Near) {
                sum += occlusion.Visibility(column, row);
                ++count;
            }
        });
        checks.AtLeast(NameOf(quality) + ", texels in the corner", count, 5);
        checks.InRange(NameOf(quality) + ", visibility in the corner", sum / count, 0.25, 0.4);
    }
}

// A post and a rail in front of a wall that is farther behind them than the radius.
void TestRailing(Checks& checks) {
    constexpr double Gap = 60.0;
    Solids solids;
    solids.Add(MakeBox({-16.0, -Large, -Large}, {0.0, Large, Large}));
    for (const double y : {-60.0, -20.0, 20.0, 60.0}) {
        solids.Add(MakeBox({Gap, y - 2.0, -Large}, {Gap + 4.0, y + 2.0, 0.0}));
    }
    solids.Add(MakeBox({Gap, -Large, 0.0}, {Gap + 6.0, Large, 6.0}));
    for (const double distance : {120.0, 300.0, 900.0}) {
        const Camera camera = Look({distance, 25.0, 20.0}, {0.0, 0.0, 0.0}, 1280, 720, UsualField);
        for (const Quality quality : Qualities) {
            const Occlusion occlusion(camera.view, quality, {}, DepthOf(solids, camera, false), Whole(camera.view),
                Storage::Exact);
            double lowest = 1.0;
            const auto isWall = [&](int column, int row) {
                return column >= 0 && row >= 0 && column < occlusion.Columns() && row < occlusion.Rows() &&
                    PlaceOfTexel(camera, occlusion, column, row).x < Gap / 2.0;
            };
            int alone = 0;
            ForEachTexel(occlusion, [&](int column, int row) {
                if (!isWall(column, row)) {
                    return;
                }
                // Between a post and the rail a texel can show the wall alone, and nothing tells how the wall lies.
                const bool hasNeighbors = (isWall(column - 1, row) || isWall(column + 1, row)) &&
                    (isWall(column, row - 1) || isWall(column, row + 1));
                if (hasNeighbors) {
                    lowest = std::min(lowest, occlusion.Visibility(column, row));
                } else {
                    ++alone;
                }
            });
            constexpr int MostAlone = 12;
            const std::string name =
                NameOf(quality) + ", from " + std::to_string(static_cast<int>(distance)) + " units";
            checks.AtLeast(name + ", lowest visibility of the wall", lowest, 1.0);
            checks.AtMost(name + ", texels that show the wall alone", alone, MostAlone);
        }
    }
}

// Beside a post thinner than a texel, the same row of the floor lies equally far away on both sides. The last bits of
// the depths there must not decide how the post lies and what shade it gets.
void TestThinPosts(Checks& checks) {
    constexpr int Width = 256;
    constexpr int Height = 192;
    constexpr int Apart = 48; // Pixels from one post to the next, a multiple of the texels of both qualities.
    constexpr double EyeHeight = 64.0;
    constexpr double Post = 100.0;
    constexpr double LastBits = 5e-7; // Share of the depth.
    constexpr double MostChange = 1.0 / 255.0;
    View view;
    view.width = Width;
    view.height = Height;
    for (const Quality quality : Qualities) {
        // The floor is farther by the last bits to the right of each post, or nearer.
        const auto shadeWith = [&](double error) {
            const auto depth = [=](int x, int y, int) {
                const double down = ((y + 0.5) / Height * 2.0 - 1.0) * view.tanHalfHeight;
                const double floor = down > EyeHeight / FarPlane ? EyeHeight / down : FarPlane;
                const int place = x % Apart;
                if (place == 0) {
                    return std::min(floor, Post);
                }
                return floor * (place < Apart / 2 ? 1.0 + error : 1.0 - error);
            };
            return Occlusion(view, quality, {}, depth, Whole(view));
        };
        const Occlusion farther = shadeWith(LastBits);
        const Occlusion nearer = shadeWith(-LastBits);
        double lowest = 1.0;
        double largest = 0.0;
        ForEachTexel(farther, [&](int column, int row) {
            const double visibility = farther.Visibility(column, row);
            lowest = std::min(lowest, visibility);
            largest = std::max(largest, std::abs(visibility - nearer.Visibility(column, row)));
        });
        checks.AtMost(NameOf(quality) + ", lowest visibility", lowest, 0.95);
        checks.AtMost(NameOf(quality) + ", change of the visibility with the last bits", largest, MostChange);
    }
}

// Sizes, the fade with the distance, the darkest shade, and pictures that are smaller than the search.
void TestLimits(Checks& checks) {
    const auto flat = [](double depth) { return [depth](int, int, int) { return depth; }; };
    const auto edgeOf = [&flat](int height, Quality quality) {
        View view;
        view.width = 1;
        view.height = height;
        return Occlusion(view, quality, {}, flat(100.0), {0, 0, 1, 1}).Edge();
    };
    checks.True("pixels along a texel up to 1600 rows",
        edgeOf(1600, Quality::High) == 2 && edgeOf(1600, Quality::Low) == 4);
    checks.True("pixels along a texel above 1600 rows",
        edgeOf(1601, Quality::High) == 4 && edgeOf(1601, Quality::Low) == 8);

    const Solids solids = Walls(true);
    constexpr std::pair<int, int> Sizes[] = {{1, 1}, {2, 1}, {1, 9}, {97, 75}, {131, 67}, {641, 360}};
    Constants strongest;
    strongest.strength = 1.0;
    for (const Quality quality : Qualities) {
        const std::string name = NameOf(quality);
        double darkest = 1.0;
        double brightest = 0.0;
        for (const auto& [width, height] : Sizes) {
            for (const int samples : {1, 4}) {
                const Camera camera = Look({30.0, 25.0, 20.0}, {0.0, 0.0, 0.0}, width, height, UsualField, samples);
                const Occlusion occlusion(camera.view, quality, strongest, DepthOf(solids, camera, false),
                    Whole(camera.view));
                const bool hasSize = occlusion.Columns() == (width + occlusion.Edge() - 1) / occlusion.Edge() &&
                    occlusion.Rows() == (height + occlusion.Edge() - 1) / occlusion.Edge();
                checks.True(name + ", size of the small pictures for " + std::to_string(width) + "x"
                    + std::to_string(height), hasSize);
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const double shade = occlusion.ShadeOf(x, y);
                        // A value that is not a number must not get lost here.
                        darkest = shade >= darkest ? darkest : shade;
                        brightest = shade <= brightest ? brightest : shade;
                    }
                }
            }
        }
        checks.InRange(name + ", darkest shade at full strength", darkest, DarkestShade - 1e-12, DarkestShade + 1e-12);
        checks.AtMost(name + ", brightest shade", brightest, 1.0);
    }

    // The same corner of two walls from farther and farther away, at the same size in the picture.
    const auto deepest = [](double distance) {
        const Solids edge = Walls(false);
        const double field = 2.0 * std::atan(60.0 / distance) / smoke_test::DegreesToRadians;
        const Camera camera = Look(Vec{0.8, 0.0, 0.6} * distance, {0.0, 0.0, 0.0}, 320, 240, field);
        const Occlusion occlusion(camera.view, Quality::High, {}, DepthOf(edge, camera, true), Whole(camera.view),
            Storage::Exact);
        double shade = 1.0;
        for (int y = 0; y < camera.view.height; ++y) {
            for (int x = 0; x < camera.view.width; ++x) {
                shade = std::min(shade, occlusion.ShadeOf(x, y));
            }
        }
        return 1.0 - shade;
    };
    const double near = deepest(900.0);
    checks.AtLeast("deepest shade at 900 units", near, 0.08);
    checks.InRange("share of it at 1500 units", deepest(1500.0) / near, 0.45, 0.55);
    checks.AtMost("shade at 2100 units", deepest(2100.0), 0.0);

    // A part of a picture is the same as that part of the whole one, which the fairness tests rely on.
    const Camera camera = Look({90.0, 120.0, 50.0}, {0.0, 0.0, 0.0}, 400, 300, UsualField);
    const Area part = {151, 90, 262, 175};
    for (const Quality quality : Qualities) {
        const SceneDepth depth = DepthOf(solids, camera, false);
        const Occlusion whole(camera.view, quality, {}, depth, Whole(camera.view));
        const Occlusion piece(camera.view, quality, {}, depth, part);
        int different = 0;
        for (int y = part.top; y < part.bottom; ++y) {
            for (int x = part.left; x < part.right; ++x) {
                different += whole.ShadeOf(x, y) != piece.ShadeOf(x, y);
            }
        }
        checks.AtMost(NameOf(quality) + ", pixels of a part that differ from the whole picture", different, 0);
    }
}

// The shaded pixel must look as if the wall had been shaded first and fogged afterwards.
void TestFog(Checks& checks) {
    using cse::fog::Fog;
    using cse::fog::Kind;
    constexpr double SmallestHaze = 0.001;
    constexpr int Walls = 40;
    const Solids solids = ::Walls(true);
    const struct {
        const char* name;
        Kind kind;
        bool isFlat;
    } kinds[] = {{"flat", Kind::Matched, true}, {"matched", Kind::Matched, false}, {"free", Kind::Free, false}};
    for (const auto& kind : kinds) {
        Random random(20261230);
        double worst = 0.0;
        double worstWithNoise = 0.0;
        double worstPlain = 0.0;
        double mostGained = 0.0;
        double mostLostAtWhite = 0.0;
        long pixels = 0;
        for (int wall = 0; wall < Walls; ++wall) {
            Fog fog;
            fog.kind = kind.kind;
            fog.density = 300 + random.Below(701); // Millionths.
            for (int& channel : fog.color) {
                channel = random.Below(256);
            }
            const double sun = random.Between(0.0, 1.0);
            const double sky = random.Between(0.0, 1.0);
            const fog_test::FogReference reference(fog, {0.0, 0.0, 1.0}, random.Between(-1.0, 1.0),
                [sun](Vec) { return sun; }, [sky](Vec) { return sky; });
            const double distance = random.Between(60.0, 900.0);
            const Camera camera = Look(Vec{0.6, 0.55, 0.58} * distance, {0.0, 0.0, 0.0}, 96, 72,
                2.0 * std::atan(40.0 / distance) / smoke_test::DegreesToRadians);

            // All pixels lie at nearly the same depth, so one ray is enough for the light of the fog.
            constexpr int Steps = 200;
            const auto fogAt = [&](double depth) {
                Haze haze;
                if (kind.isFlat) {
                    haze.color = {static_cast<double>(fog.color[0]), static_cast<double>(fog.color[1]),
                        static_cast<double>(fog.color[2])};
                    haze.share = fog_test::FlatShare(fog.density * 1e-6, depth);
                    return haze;
                }
                const fog_test::Haze read = reference.March({camera.eye, camera.axes.forward, 1.0}, depth, Steps);
                const double scale = kind.kind == Kind::Free ? 1.0 / std::max(1.0 - read.share, SmallestHaze) : 1.0;
                haze.color = {read.light.r * scale, read.light.g * scale, read.light.b * scale};
                haze.share = kind.kind == Kind::Free ? read.share : fog_test::FlatShare(fog.density * 1e-6, depth);
                return haze;
            };
            // Full strength reaches the darkest shade that is allowed.
            Constants constants;
            constants.strength = 1.0;
            const Occlusion noisy(camera.view, Quality::High, constants, DepthOf(solids, camera, false),
                Whole(camera.view));
            constants.noise = 0.0;
            const Occlusion plain(camera.view, Quality::High, constants, DepthOf(solids, camera, false),
                Whole(camera.view));
            const SceneDepth depthAt = DepthOf(solids, camera, false);
            for (int y = 0; y < camera.view.height; y += 2) {
                for (int x = 0; x < camera.view.width; x += 2) {
                    const double depth = depthAt(x, y, 0);
                    const Haze haze = fogAt(depth);
                    Color surface;
                    Color scene;
                    bool isWhite = false;
                    for (std::size_t channel = 0; channel < surface.size(); ++channel) {
                        surface[channel] = random.Below(256);
                        const double fogged = surface[channel] * haze.share + haze.color[channel] * (1.0 - haze.share);
                        isWhite |= fogged > White;
                        scene[channel] = std::floor(std::min(fogged, White) + 0.5);
                    }
                    const FogAt fixed = [&haze](double) { return haze; };
                    const Cover cover = plain.Composite(x, y, scene, fixed);
                    const Cover noisyCover = noisy.Composite(x, y, scene, fixed);
                    for (int channel = 0; channel < 3; ++channel) {
                        const auto index = static_cast<std::size_t>(channel);
                        const double got = Blend(scene[index], cover, channel);
                        const double gotNoisy = Blend(scene[index], noisyCover, channel);
                        if (isWhite) {
                            // The pixel was cut at white before the shade, which can stay too dark.
                            mostLostAtWhite = std::max(mostLostAtWhite, scene[index] * DarkestShade - got);
                            continue;
                        }
                        const double shade = plain.ShadeOf(x, y);
                        const double wanted =
                            surface[index] * shade * haze.share + haze.color[index] * (1.0 - haze.share);
                        worst = std::max(worst, std::abs(got - wanted));
                        worstWithNoise = std::max(worstWithNoise, std::abs(gotNoisy - wanted));
                        worstPlain = std::max(worstPlain, std::abs(scene[index] * shade - wanted));
                        mostGained = std::max(mostGained, gotNoisy - scene[index]);
                        ++pixels;
                    }
                }
            }
        }
        const std::string name = kind.name;
        checks.AtLeast(name + ", values", static_cast<double>(pixels), 10000);
        checks.AtMost(name + ", difference from fog over a shaded wall", worst, 1.0);
        checks.AtMost(name + ", the same with noise", worstWithNoise, 1.5);
        checks.AtMost(name + ", levels that a pixel gains", mostGained, 1.0);
        checks.AtMost(name + ", levels below 65 % where the fog is white", mostLostAtWhite, 1.0);
        checks.AtLeast(name + ", difference without the color of the fog", worstPlain, 10.0);
    }
}

// A dark wall whose light changes slowly, under even and under slowly changing shade.
void TestNoise(Checks& checks) {
    constexpr int Side = 160;
    constexpr int BlurRadius = 12;
    constexpr double BlurDeviation = 3.0; // Pixels, about what an eye does.
    constexpr double Texture = 0.45;
    constexpr double Darkest = 10.0;
    constexpr double Brightest = 60.0;
    constexpr double Step = 5.0;
    constexpr double WallNoise = 0.48;
    constexpr double MostError = 0.10;
    constexpr double Changing = 0.0;
    std::array<double, 2 * BlurRadius + 1> weights{};
    double total = 0.0;
    for (int offset = -BlurRadius; offset <= BlurRadius; ++offset) {
        const double weight = std::exp(-offset * offset / (2.0 * BlurDeviation * BlurDeviation));
        weights[static_cast<std::size_t>(offset + BlurRadius)] = weight;
        total += weight;
    }
    const auto indexOf = [&](int x, int y) { return static_cast<std::size_t>(y) * Side + static_cast<std::size_t>(x); };
    // Mean size of the error after the blur.
    const auto seenError = [&](const std::vector<double>& errors) {
        std::vector<double> rows(errors.size());
        for (int y = 0; y < Side; ++y) {
            for (int x = BlurRadius; x < Side - BlurRadius; ++x) {
                for (int offset = -BlurRadius; offset <= BlurRadius; ++offset) {
                    rows[indexOf(x, y)] += weights[static_cast<std::size_t>(offset + BlurRadius)] / total *
                        errors[indexOf(x + offset, y)];
                }
            }
        }
        double sum = 0.0;
        int count = 0;
        for (int y = BlurRadius; y < Side - BlurRadius; ++y) {
            for (int x = BlurRadius; x < Side - BlurRadius; ++x) {
                double seen = 0.0;
                for (int offset = -BlurRadius; offset <= BlurRadius; ++offset) {
                    seen += weights[static_cast<std::size_t>(offset + BlurRadius)] / total *
                        rows[indexOf(x, y + offset)];
                }
                sum += std::abs(seen);
                ++count;
            }
        }
        return sum / count;
    };
    for (const double evenShade : {0.65, 0.7, 0.8, 0.9, 0.95, 0.98, Changing}) {
        double error = 0.0;
        double errorWithoutNoise = 0.0;
        int walls = 0;
        bool isNeverBrighter = true;
        for (double light = Darkest; light < Brightest; light += Step) {
            std::array<std::vector<double>, 2> errors;
            for (int y = 0; y < Side; ++y) {
                for (int x = 0; x < Side; ++x) {
                    const double exact = (light + Step * (x + 0.5) / Side) * Texture;
                    const double shade = evenShade == Changing ? 0.7 + 0.3 * (y + 0.5) / Side : evenShade;
                    const double wall = std::floor(exact + WallNoise * ColorNoise(x + 0.5, y + 0.5) + 0.5);
                    for (std::size_t kind = 0; kind < errors.size(); ++kind) {
                        const double noise = kind == 0 ? Constants().noise : 0.0;
                        const Cover cover = {true, {}, NoisyShade(shade, {wall, wall, wall}, x, y, noise)};
                        const double drawn = Blend(wall, cover, 0);
                        isNeverBrighter &= drawn <= wall;
                        errors[kind].push_back(drawn - exact * shade);
                    }
                }
            }
            error += seenError(errors[0]);
            errorWithoutNoise += seenError(errors[1]);
            ++walls;
        }
        const std::string name =
            evenShade == Changing ? "changing shade" : "shade " + std::to_string(evenShade).substr(0, 4);
        checks.AtMost(name + ", error that an eye sees", error / walls, MostError);
        checks.AtLeast(name + ", the same without noise in the shade", errorWithoutNoise / walls, 1.5 * MostError);
        checks.True(name + ", no pixel gets brighter", isNeverBrighter);
    }

    // The color of a pixel limits the noise for its darker colors too, and black stays black.
    Random random(7);
    double mostGained = 0.0;
    for (int pixel = 0; pixel < 200000; ++pixel) {
        const Color scene = {static_cast<double>(random.Below(256)), static_cast<double>(random.Below(256)),
            static_cast<double>(random.Below(256))};
        const double shade = random.Between(DarkestShade, 1.0);
        const int x = random.Below(4000);
        const int y = random.Below(2000);
        const Cover cover = {true, {}, NoisyShade(shade, scene, x, y, Constants().noise)};
        for (int channel = 0; channel < 3; ++channel) {
            const double level = scene[static_cast<std::size_t>(channel)];
            mostGained = std::max(mostGained, Blend(level, cover, channel) - level);
        }
    }
    checks.AtMost("levels that a random color gains", mostGained, 0.0);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"pattern", TestPattern},
        {"directions", TestDirections},
        {"steps", TestSteps},
        {"flat-wall", TestFlatWall},
        {"edge-of-two-walls", TestEdge},
        {"corner", TestCorner},
        {"railing", TestRailing},
        {"thin-posts", TestThinPosts},
        {"limits", TestLimits},
        {"fog", TestFog},
        {"noise", TestNoise},
    });
}
