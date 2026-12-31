// Smoke in fog, in double precision. It keeps its brightness and only takes the hue of the fog, because a haze over the
// smoke would show what it hides. The limits are those of section 15 of the design. The case against-today is the
// measurement with which the rule was chosen, over an invented street instead of a map of the game.

#include "check.h"
#include "fog_reference.h"
#include "random.h"
#include "reference.h"
#include "soft_smoke_shape.h"
#include "sprite.h"
#include "todays_smoke.h"
#include "views.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace {
using namespace smoke_test;

using Rgb = std::array<double, 3>;

constexpr double White = 255.0;

const Sprite& TestSprite() {
    static const Sprite sprite = MakeSprite();
    return sprite;
}

const ReferenceNoise& TestNoise() {
    static const ReferenceNoise noise(cse::softsmoke::BuildNoiseTile());
    return noise;
}

Rgb ToRgb(const fog_test::Color& color) {
    return {color.r, color.g, color.b};
}

fog_test::Color ToColor(const Rgb& color) {
    return {color[0], color[1], color[2]};
}

// The rule ------------------------------------------------------------------------------------------------------------

struct Mixture {
    Shade shade;
    FrontFog fog;
};

// Any smoke in any fog. Every fourth has only the least and the most of everything, where the limits meet.
Mixture AnyMixture(Random& random, int number) {
    constexpr int Extreme = 4;
    const auto value = [&](double most) {
        return number % Extreme == 0 ? most * random.Below(2) : random.Between(0.0, most);
    };
    Mixture mixture;
    mixture.shade.grey = value(White);
    mixture.shade.folds = value(1.0);
    mixture.fog.share = value(1.0);
    for (double& channel : mixture.fog.color) {
        channel = value(White);
    }
    return mixture;
}

constexpr int Mixtures = 200000;
constexpr std::uint64_t MixtureSeed = 20261229;

// Without the fading of the folds the brightness is exactly that of the smoke without fog.
void TestBrightness(Checks& checks) {
    constexpr double Limit = 0.001;
    double largest = 0.0;
    double largestWithoutFog = 0.0;
    double lowestGain = White;
    double highestGain = 0.0;
    Random random(MixtureSeed);
    for (int number = 0; number < Mixtures; ++number) {
        Mixture mixture = AnyMixture(random, number);
        const double before = mixture.shade.grey * ReferenceSmoke::Darkening(mixture.shade);
        largest = std::max(largest,
            std::fabs(BrightnessOf(LightInFog(mixture.shade, mixture.fog, false)) - before));
        const double gain = BrightnessOf(LightInFog(mixture.shade, mixture.fog)) - before;
        lowestGain = std::min(lowestGain, gain);
        highestGain = std::max(highestGain, gain);
        mixture.fog.share = 1.0;
        for (const double channel : LightInFog(mixture.shade, mixture.fog)) {
            largestWithoutFog = std::max(largestWithoutFog, std::fabs(channel - before));
        }
    }
    checks.AtMost("folds not faded, largest change of the brightness", largest, Limit);
    // Fading only takes away what the folds darken.
    checks.InRange("folds faded, smallest change of the brightness", lowestGain, -Limit, Limit);
    checks.InRange("folds faded, largest change of the brightness", highestGain, 0.9 * FoldStrength * White,
        FoldStrength * White + Limit);
    checks.AtMost("without fog before the smoke, largest change of a channel", largestWithoutFog, Limit);
}

void TestOffset(Checks& checks) {
    constexpr double LargestOffset = 48.0;
    constexpr double Rounding = 1.0e-9;
    double largest = 0.0;
    double lowest = White;
    double highest = 0.0;
    double turned = 0.0;
    int limited = 0;
    Random random(MixtureSeed);
    for (int number = 0; number < Mixtures; ++number) {
        const Mixture mixture = AnyMixture(random, number);
        const Rgb light = LightInFog(mixture.shade, mixture.fog);
        const double grey = BrightnessOf(light);
        const double fogBrightness = BrightnessOf(mixture.fog.color);
        Vec offset{light[0] - grey, light[1] - grey, light[2] - grey};
        const Vec hue{mixture.fog.color[0] - fogBrightness, mixture.fog.color[1] - fogBrightness,
            mixture.fog.color[2] - fogBrightness};
        for (std::size_t channel = 0; channel < light.size(); ++channel) {
            largest = std::max(largest, std::fabs(light[channel] - grey));
            lowest = std::min(lowest, light[channel]);
            highest = std::max(highest, light[channel]);
        }
        // The same hue: no part of the offset lies beside that of the fog.
        turned = std::max(turned, Length(Cross(offset, hue)) / std::max(Length(hue), 1.0));
        limited += Length(offset) < (1.0 - mixture.fog.share) * Length(hue) - Rounding;
    }
    checks.AtMost("largest offset of a channel", largest, LargestOffset + Rounding);
    checks.AtLeast("lowest channel", lowest, -Rounding);
    checks.AtMost("highest channel", highest, White + Rounding);
    checks.AtMost("offset beside the hue of the fog", turned, 1.0e-6);
    checks.AtLeast("mixtures that a limit changes", limited, Mixtures / 20);
}

// Two clouds ----------------------------------------------------------------------------------------------------------

std::vector<Puff> CloudAt(Vec grenade, std::uint64_t seed) {
    constexpr double FramesPerSecond = 100.0;
    constexpr double Seconds = 7.5;
    const World world{{{MakePlane({0, 0, 1}, 0)}}};
    Cloud cloud(world, seed, FramesPerSecond);
    cloud.AddSmoke(grenade);
    for (int frame = 0; frame < static_cast<int>(Seconds * FramesPerSecond); ++frame) {
        cloud.Step();
    }
    return cloud.Puffs();
}

// The rim of a near cloud over a far one. Its outermost puffs hide nothing yet, so the light of the far cloud may only
// turn into that of the near one as fast as the near one hides it. A surface between the two leaves only the near one.
void TestTwoClouds(Checks& checks) {
    constexpr Vec From{-1900.0, 0.0, 53.0};
    constexpr Vec Far{0.0, 0.0, 0.03125};
    constexpr double Between = 1200.0;
    constexpr double Behind = 3000.0;
    constexpr double Density = 0.001;
    constexpr double Background = 128.0;
    constexpr double Time = 12.75;
    constexpr double TanHalfWidth = 0.25;
    constexpr int Columns = 1280;
    constexpr int Rows = 9;
    constexpr double RowSpacing = 40.0; // Pixels
    constexpr double LargestStep = 1.0;
    constexpr double Rounding = 1.0e-9;
    constexpr Rgb Sand{200.0, 190.0, 170.0};
    const Axes axes = AxesOf(AnglesTo(From, {0.0, 0.0, 60.0}));
    const std::vector<Puff> farPuffs = CloudAt(Far, 7100);
    for (const double side : {250.0, 300.0, 350.0}) {
        const std::vector<Puff> nearPuffs = CloudAt({-1400.0, side, 0.03125}, 7100);
        std::vector<Puff> puffs = farPuffs;
        puffs.insert(puffs.end(), nearPuffs.begin(), nearPuffs.end());
        const ReferenceSmoke both(puffs, TestSprite(), From);
        const ReferenceSmoke nearCloud(nearPuffs, TestSprite(), From);
        std::array<double, Rows> steps{};
        std::array<double, Rows> strays{};
        std::array<double, Rows> spans{};
        InParallel(Rows, [&](int row) {
            const std::size_t line = static_cast<std::size_t>(row);
            const double upward = (row - Rows / 2) * RowSpacing * 2.0 * TanHalfWidth / Columns;
            Rgb last{};
            Rgb lastPlain{};
            double nearest = Behind;
            double farthest = 0.0;
            for (int column = 0; column < Columns; ++column) {
                const double across = ((column + 0.5) / Columns * 2.0 - 1.0) * TanHalfWidth;
                const Vec ray = axes.forward + axes.right * across + axes.up * upward;
                const double rayLength = Length(ray);
                const Vec direction = ray * (1.0 / rayLength);
                strays[line] = std::max(strays[line], std::fabs(both.VisibleFront(direction, Between) -
                    nearCloud.VisibleFront(direction, Between)));

                const Shade shade = both.ShadeOf(direction, Time, TestNoise());
                const double share = ReferenceSmoke::Transmission(both.OpticalDepth(direction, Behind), shade);
                const double front = both.VisibleFront(direction, Behind) / rayLength;
                if (front > 0.0) {
                    nearest = std::min(nearest, front);
                    farthest = std::max(farthest, front);
                }
                const Rgb light = LightInFog(shade, {fog_test::FlatShare(Density, front), Sand});
                const Rgb plainLight = LightInFog(shade, {});
                Rgb pixel{};
                Rgb plain{};
                for (std::size_t channel = 0; channel < pixel.size(); ++channel) {
                    pixel[channel] = Background * share + light[channel] * (1.0 - share);
                    plain[channel] = Background * share + plainLight[channel] * (1.0 - share);
                    if (column > 0) {
                        steps[line] = std::max(steps[line], std::fabs(pixel[channel] - last[channel]) -
                            std::fabs(plain[channel] - lastPlain[channel]));
                    }
                }
                last = pixel;
                lastPlain = plain;
            }
            spans[line] = farthest - nearest;
        });
        const std::string name = "near cloud " + std::to_string(static_cast<int>(side)) + " to the side";
        checks.AtLeast(name + ", between the nearest and the farthest smoke",
            *std::max_element(spans.begin(), spans.end()), 1000.0);
        checks.AtMost(name + ", what fog adds to a step between two pixels",
            *std::max_element(steps.begin(), steps.end()), LargestStep);
        checks.AtMost(name + ", what a cloud behind a wall changes",
            *std::max_element(strays.begin(), strays.end()), Rounding);
    }
}

// Against today's smoke -----------------------------------------------------------------------------------------------

constexpr Vec Eye{0.0, 0.0, 60.0};
constexpr double FarthestDepth = 4096.0;
constexpr double GrenadeHeight = 0.03125;
constexpr Rgb SkyColor{120.0, 160.0, 215.0};

// A street with houses, a gate and crates.
World Street() {
    World world{{{MakePlane({0, 0, 1}, 0)}}};
    const std::array<std::array<Vec, 2>, 12> boxes{{
        {{{-300, 420, 0}, {1100, 700, 380}}},
        {{{1300, 380, 0}, {2500, 700, 300}}},
        {{{-300, -760, 0}, {700, -400, 260}}},
        {{{900, -760, 0}, {2100, -440, 420}}},
        {{{2500, -760, 0}, {2560, 700, 340}}},
        {{{1200, 180, 0}, {1240, 380, 260}}},
        {{{1200, -440, 0}, {1240, -180, 260}}},
        {{{1200, -180, 180}, {1240, 180, 260}}},
        {{{640, 160, 0}, {720, 240, 80}}},
        {{{1040, -260, 0}, {1120, -180, 80}}},
        {{{1800, 120, 0}, {1880, 200, 80}}},
        {{{2100, -160, 0}, {2140, -20, 128}}},
    }};
    for (const auto& [low, high] : boxes) {
        world.brushes.push_back(MakeBox(low, high));
    }
    return world;
}

// How much of the sun and of the sky each place of the street has, in cubes as the fog reads them.
struct StreetLight {
    cse::volfog::Grid sun;
    cse::volfog::Grid sky;
    Vec toSun = Normalized({-0.45, -0.5, 0.74});
};

StreetLight LightOf(const World& world) {
    constexpr double Cell = 32.0;
    constexpr Vec Corner{-320.0, -800.0, 0.0};
    constexpr std::array<int, 3> Cubes{92, 50, 26};
    constexpr double Far = 6000.0;
    constexpr double Inside = 8.0;
    StreetLight light;
    for (cse::volfog::Grid* grid : {&light.sun, &light.sky}) {
        std::copy(Cubes.begin(), Cubes.end(), grid->size);
        grid->origin[0] = static_cast<float>(Corner.x);
        grid->origin[1] = static_cast<float>(Corner.y);
        grid->origin[2] = static_cast<float>(Corner.z);
        grid->cell = static_cast<float>(Cell);
        grid->values.resize(static_cast<std::size_t>(Cubes[0]) * Cubes[1] * Cubes[2]);
    }
    std::vector<Vec> skyward{{0, 0, 1}};
    for (int turn = 0; turn < 8; ++turn) {
        const Axes axes = AxesOf({turn % 2 == 0 ? -25.0 : -55.0, turn * 45.0});
        skyward.push_back(axes.forward);
    }
    InParallel(Cubes[2], [&](int z) {
        const auto open = [&](Vec from, Vec direction) {
            return !world.Trace(from, from + direction * Far).hit;
        };
        std::size_t cube = static_cast<std::size_t>(z) * Cubes[0] * Cubes[1];
        for (int y = 0; y < Cubes[1]; ++y) {
            for (int x = 0; x < Cubes[0]; ++x, ++cube) {
                const Vec middle = Corner + Vec{x + 0.5, y + 0.5, z + 0.5} * Cell;
                int sunny = 0;
                for (int corner = 0; corner < 8; ++corner) {
                    const Vec place = middle + Vec{corner & 1 ? Inside : -Inside, corner & 2 ? Inside : -Inside,
                        corner & 4 ? Inside : -Inside};
                    sunny += open(place, light.toSun);
                }
                int seen = 0;
                for (const Vec& direction : skyward) {
                    seen += open(middle, direction);
                }
                light.sun.values[cube] = static_cast<std::uint8_t>(std::lround(White * sunny / 8.0));
                light.sky.values[cube] = static_cast<std::uint8_t>(
                    std::lround(White * seen / static_cast<double>(skyward.size())));
            }
        }
    });
    return light;
}

// The walls have patches of different brightness, as a texture would.
Rgb SurfaceColor(Vec place, Vec normal) {
    static constexpr double Patch = 24.0;
    const auto cell = [](double value) {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(value / Patch)) + 4096);
    };
    Random random(cell(place.x + 0.01) * 8191 + cell(place.y + 0.01) * 131 + cell(place.z + 0.01));
    const double light = random.Between(0.55, 1.0) * (0.75 + 0.25 * normal.z + 0.1 * normal.y);
    return {205.0 * light, 180.0 * light, 135.0 * light};
}

double OnScreen(const Rgb& color) {
    Rgb shown = color;
    for (double& channel : shown) {
        channel = std::clamp(channel, 0.0, White);
    }
    return BrightnessOf(shown);
}

constexpr std::array<std::array<int, 3>, 4> Colors{{{200, 190, 170}, {120, 140, 200}, {60, 60, 75}, {255, 220, 150}}};

struct Tally {
    std::int64_t pixels = 0;
    std::int64_t revealed = 0;
    std::int64_t revealedWithoutFading = 0;
};

// One look at one cloud, with one depth for the figures that may stand there.
struct Look {
    std::size_t view;
    double time;
    std::uint64_t seed;
    double targetDepth;
};

// Figures that today's smoke hides in flat fog may not appear with the new smoke and fog. A figure is there or not
// there; hidden means that this changes a pixel by less than 4 levels, clear that it does by more than 8.
void TestAgainstToday(Checks& checks) {
    constexpr int Clouds = 4;
    constexpr int DepthsPerCloud = 3;
    constexpr std::uint64_t FirstSeed = 700000;
    constexpr std::uint64_t LookSeed = 550001;
    constexpr double FramesPerSecond = 100.0;
    constexpr std::array<double, 3> Times{3.0, 6.0, 14.0};
    constexpr double Hidden = 4.0;
    constexpr double Clear = 8.0;
    constexpr double Covered = 0.97;
    constexpr double BeforeSurface = 4.0;
    constexpr int Columns = 96;
    constexpr int Rows = 64;
    constexpr double MostRevealed = 0.3; // Percent.
    struct View {
        Vec smoke;
        double tanHalfWidth;
    };
    constexpr std::array<View, 2> Views{{{{1600, 60, GrenadeHeight}, 0.2}, {{900, 0, GrenadeHeight}, 0.35}}};
    constexpr std::array<double, 4> Figures{15.0, 40.0, 80.0, 130.0};

    const World world = Street();
    const StreetLight light = LightOf(world);
    std::vector<Look> looks;
    Random random(LookSeed);
    for (std::size_t view = 0; view < Views.size(); ++view) {
        for (const double time : Times) {
            for (int cloud = 0; cloud < Clouds; ++cloud) {
                const std::uint64_t seed = FirstSeed + static_cast<std::uint64_t>(random.Below(200000));
                for (int depth = 0; depth < DepthsPerCloud; ++depth) {
                    looks.push_back({view, time, seed, Views[view].smoke.x + random.Between(-350.0, 300.0)});
                }
            }
        }
    }
    std::printf("%zu clouds and depths\n", looks.size());

    std::vector<fog_test::FogReference> fogs;
    for (const auto& color : Colors) {
        cse::fog::Fog fog;
        fog.color = color;
        fog.density = 1000;
        fogs.emplace_back(fog, light.toSun, 1.0, [&light](Vec place) { return fog_test::ReadGrid(light.sun, place); },
            [&light](Vec place) { return fog_test::ReadGrid(light.sky, place); });
    }
    constexpr double Density = 0.001;

    std::array<Tally, Colors.size()> matched;
    std::array<Tally, Colors.size()> flat;
    std::mutex mutex;
    InParallel(static_cast<int>(looks.size()), [&](int number) {
        const Look& look = looks[static_cast<std::size_t>(number)];
        const View& view = Views[look.view];
        Cloud cloud(world, look.seed, FramesPerSecond);
        cloud.AddSmoke(view.smoke);
        for (int frame = 0; frame < static_cast<int>(look.time * FramesPerSecond); ++frame) {
            cloud.Step();
        }
        const std::vector<Puff> puffs = cloud.Puffs();
        const Axes axes = AxesOf(AnglesTo(Eye, view.smoke + Vec{0, 0, 70}));
        const TodaysDrawing today(puffs, TestSprite(), Eye, axes);
        const ReferenceSmoke smoke(puffs, TestSprite(), Eye);
        Random figures(LookSeed + static_cast<std::uint64_t>(number));
        std::array<Tally, Colors.size()> ownMatched;
        std::array<Tally, Colors.size()> ownFlat;
        for (int row = 0; row < Rows; ++row) {
            for (int column = 0; column < Columns; ++column) {
                const double figure = Figures[static_cast<std::size_t>(figures.Below(4))];
                const double across = ((column + 0.5) / Columns * 2.0 - 1.0) * view.tanHalfWidth;
                const double upward = (1.0 - (row + 0.5) / Rows * 2.0) * view.tanHalfWidth * Rows / Columns;
                const Vec ray = axes.forward + axes.right * across + axes.up * upward;
                const double rayLength = Length(ray);
                const Vec direction = ray * (1.0 / rayLength);
                const World::Hit hit = world.Trace(Eye, Eye + ray * FarthestDepth);
                const double worldDepth = hit.hit ? hit.fraction * FarthestDepth : FarthestDepth;
                if (worldDepth <= look.targetDepth + BeforeSurface) {
                    continue;
                }
                const Shade shade = smoke.ShadeOf(direction, look.time, TestNoise());
                const double before = ReferenceSmoke::Transmission(
                    smoke.OpticalDepth(direction, worldDepth * rayLength), shade);
                if (before >= Covered) {
                    continue;
                }
                const double after = ReferenceSmoke::Transmission(
                    smoke.OpticalDepth(direction, look.targetDepth * rayLength), shade);
                // Today's smoke has no fog, so one grey stands for all channels.
                const std::array<double, 2> distances{worldDepth * rayLength, look.targetDepth * rayLength};
                std::array<double, 2> todaysShare{};
                std::array<double, 2> todaysLight{};
                for (std::size_t index = 0; index < distances.size(); ++index) {
                    todaysShare[index] = today.Transmission(direction, distances[index]);
                    todaysLight[index] = today.Level(direction, distances[index], 0.0);
                }
                const std::array<double, 2> softShare{before, after};
                const std::array<double, 2> depths{worldDepth, look.targetDepth};
                // Only the smoke before a surface counts, so a figure can change what fog lies before the smoke.
                const std::array<double, 2> frontDepths{smoke.VisibleFront(direction, distances[0]) / rayLength,
                    smoke.VisibleFront(direction, distances[1]) / rayLength};
                const std::array<Rgb, 2> surfaces{hit.hit ? SurfaceColor(hit.end, hit.normal) : SkyColor,
                    Rgb{figure, figure, figure}};
                for (std::size_t color = 0; color < Colors.size(); ++color) {
                    const fog_test::Ray fogRay{Eye, direction, 1.0 / rayLength};
                    const auto column = fogs[color].MakeColumn(fogRay, fog_test::HighSteps);
                    const auto hazeAt = [&](double depth) {
                        return fogs[color].ReadColumn(column, fogRay, depth);
                    };
                    const fog_test::Color plain{static_cast<double>(Colors[color][0]),
                        static_cast<double>(Colors[color][1]), static_cast<double>(Colors[color][2])};
                    const fog_test::Haze plainHaze{plain, 1.0};
                    const fog_test::Haze farthest = hazeAt(FarthestDepth);
                    // The change that the figure makes to a pixel, with today's or with soft smoke.
                    std::array<double, 2> old{};
                    std::array<std::array<double, 2>, 2> inMatched{};
                    std::array<std::array<double, 2>, 2> inFlat{};
                    for (std::size_t index = 0; index < depths.size(); ++index) {
                        FrontFog front;
                        front.share = fog_test::FlatShare(Density, frontDepths[index]);
                        front.color = ToRgb(hazeAt(frontDepths[index]).light);
                        FrontFog flatFront = front;
                        flatFront.color = ToRgb(plain);
                        const bool sky = index == 0 && !hit.hit;
                        const fog_test::Color surface = ToColor(surfaces[index]);
                        const Rgb flatWorld = sky ? surfaces[index] :
                            ToRgb(fogs[color].OverSurface(surface, plainHaze, depths[index]));
                        const Rgb matchedWorld = ToRgb(sky ? fogs[color].OverSky(surface, farthest, direction.z) :
                            fogs[color].OverSurface(surface, hazeAt(depths[index]), depths[index]));
                        const auto over = [&](const Rgb& behind, double share, const Rgb& smokeLight) {
                            Rgb pixel{};
                            for (std::size_t channel = 0; channel < pixel.size(); ++channel) {
                                pixel[channel] = std::clamp(behind[channel], 0.0, White) * share +
                                    smokeLight[channel] * (1.0 - share);
                            }
                            return OnScreen(pixel);
                        };
                        Rgb todaysPixel{};
                        for (std::size_t channel = 0; channel < todaysPixel.size(); ++channel) {
                            todaysPixel[channel] = flatWorld[channel] * todaysShare[index] + todaysLight[index];
                        }
                        old[index] = OnScreen(todaysPixel);
                        for (const bool fades : {false, true}) {
                            inMatched[fades][index] = over(matchedWorld, softShare[index],
                                LightInFog(shade, front, fades));
                            inFlat[fades][index] = over(flatWorld, softShare[index],
                                LightInFog(shade, flatFront, fades));
                        }
                    }
                    const bool wasHidden = std::fabs(old[1] - old[0]) < Hidden;
                    const auto count = [&](Tally& tally, const std::array<std::array<double, 2>, 2>& levels) {
                        ++tally.pixels;
                        tally.revealed += wasHidden && std::fabs(levels[1][1] - levels[1][0]) > Clear;
                        tally.revealedWithoutFading += wasHidden && std::fabs(levels[0][1] - levels[0][0]) > Clear;
                    };
                    count(ownMatched[color], inMatched);
                    count(ownFlat[color], inFlat);
                }
            }
        }
        const std::lock_guard<std::mutex> lock(mutex);
        const auto add = [](std::array<Tally, Colors.size()>& sums, const std::array<Tally, Colors.size()>& own) {
            for (std::size_t color = 0; color < sums.size(); ++color) {
                sums[color].pixels += own[color].pixels;
                sums[color].revealed += own[color].revealed;
                sums[color].revealedWithoutFading += own[color].revealedWithoutFading;
            }
        };
        add(matched, ownMatched);
        add(flat, ownFlat);
    });

    constexpr double EnoughPixels = 50000.0;
    static constexpr double Percent = 100.0;
    for (std::size_t color = 0; color < Colors.size(); ++color) {
        const std::string name = "fog " + std::to_string(Colors[color][0]) + " " + std::to_string(Colors[color][1]) +
            " " + std::to_string(Colors[color][2]);
        checks.AtLeast(name + ", pixels", static_cast<double>(matched[color].pixels), EnoughPixels);
        const auto percent = [](std::int64_t part, std::int64_t all) {
            return Percent * static_cast<double>(part) / static_cast<double>(all);
        };
        checks.AtMost(name + ", percent hidden before and clear now, matched fog",
            percent(matched[color].revealed, matched[color].pixels), MostRevealed);
        checks.AtMost(name + ", percent hidden before and clear now, flat fog",
            percent(flat[color].revealed, flat[color].pixels), MostRevealed);
        std::printf("     folds not faded: %.3f and %.3f\n",
            percent(matched[color].revealedWithoutFading, matched[color].pixels),
            percent(flat[color].revealedWithoutFading, flat[color].pixels));
    }
}

} // namespace

int main(int argumentCount, char** arguments) {
    return RunCase(argumentCount, arguments,
        {{"brightness", TestBrightness}, {"offset", TestOffset}, {"two-clouds", TestTwoClouds},
            {"against-today", TestAgainstToday}});
}
