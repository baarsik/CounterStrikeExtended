// How much bloom changes how well a player stands out near lamps. The chosen glow keeps no limits for that, which is
// why a server has to allow it. The numbers are printed, and must stay near those that the choice was made with.

#include "../ambient_occlusion/figure_test.h"
#include "bloom_reference.h"
#include "check.h"
#include "flat_scene.h"
#include "random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace bloom_test;
using figure_test::Contrast;
using figure_test::Figure;
using smoke_test::Checks;
using smoke_test::Random;

constexpr double kLevels = 255.0;
constexpr double kRowsOfUnits = 1080.0; // Sizes below are pixels of a view with so many rows.
constexpr std::array<int, 2> kHeights{{1080, 1440}};
constexpr double kInGlow = 2.0;        // Levels on a figure or beside it. Only such figures count.
constexpr float kFewestContrast = 4;   // Levels. Rounding alone changes the shares of weaker ones.

Color Tinted(double light, Random& random) {
    return {{light, light * random.Between(0.9, 1), light * random.Between(0.8, 1)}};
}

// A wall with a slow change of light and some texture.
void PaintWall(Canvas& canvas, double light, Random& random) {
    const double across = random.Between(-0.3, 0.3);
    const double along = random.Between(-0.3, 0.3);
    const double texture = random.Between(0, 0.15);
    const Color tint = Tinted(1, random);
    for (int y = 0; y < canvas.Height(); ++y) {
        for (int x = 0; x < canvas.Width(); ++x) {
            const double here = light * (1 + across * (2.0 * x / canvas.Width() - 1) +
                along * (2.0 * y / canvas.Height() - 1) + texture * random.Between(-1, 1));
            for (std::size_t channel = 0; channel < tint.size(); ++channel) {
                canvas.At(x, y)[channel] = here * tint[channel];
            }
        }
    }
}

// A person of boxes. Stores the pixels it covers.
void PaintFigure(FlatScene& scene, double x, double feet, double height, double light, Random& random,
    std::vector<std::uint8_t>& coverage) {
    struct Box {
        double left;
        double top;
        double width;
        double height;
    };
    // Shares of the height.
    constexpr std::array<Box, 6> kBoxes{{{-0.13, 0.55, 0.11, 0.45}, {0.02, 0.55, 0.11, 0.45}, {-0.14, 0.18, 0.28, 0.38},
        {-0.21, 0.2, 0.07, 0.32}, {0.14, 0.2, 0.07, 0.32}, {-0.07, 0, 0.14, 0.17}}};
    for (const Box& box : kBoxes) {
        const Color color = Tinted(std::min(1.0, light * random.Between(0.85, 1.15)), random);
        scene.CoverRectangle(x + box.left * height, feet - height + box.top * height, box.width * height,
            box.height * height, color, &coverage);
    }
}

// How well one figure stands out without and with the glow.
struct Sighting {
    bool usable = false;
    double glow = 0;      // The most levels on the figure or beside it.
    double mostAdded = 0; // The same in the picture.
    Contrast before;
    Contrast after;
};

struct Setup {
    int figures = 0;
    std::uint64_t seed = 0;
    // From the edge of the nearest lamp to the figure.
    double nearest = 0;
    double farthest = 60;
    double darkestFigure = 0.03;
    double brightestFigure = 0.9;
    double darkestWall = 0.03;
    double brightestWall = 0.5;
    // Instead of a wall, a large bright opening behind the figure. It is no lamp.
    bool hasDoor = false;
};

// The most that a glow added around the figure, in the picture and before rounding.
void MeasureGlow(const Bloom& bloom, const Picture& before, const Picture& after, const Figure& figure,
    Sighting& sighting) {
    for (const std::vector<int>* pixels : {&figure.edge, &figure.ring}) {
        for (const int pixel : *pixels) {
            const std::size_t offset = static_cast<std::size_t>(pixel) * Picture::kChannels;
            sighting.glow = std::max(sighting.glow,
                Strongest(bloom.GlowAt(pixel % before.width, pixel / before.width)) * kLevels);
            for (std::size_t channel = 0; channel < Color{}.size(); ++channel) {
                sighting.mostAdded = std::max<double>(sighting.mostAdded, after.bytes[offset + channel] -
                    before.bytes[offset + channel]);
            }
        }
    }
}

Sighting Look(const Setup& setup, int height, std::uint64_t seed) {
    Random random(seed);
    const double unit = height / kRowsOfUnits;
    FlatScene scene(height, height, Color{});
    const double wall = random.Between(setup.darkestWall, setup.brightestWall);
    PaintWall(scene.Colors(), wall, random);
    if (setup.hasDoor) {
        const double width = random.Between(80, 500) * unit;
        const double top = random.Between(0.1, 0.4) * height;
        const double tall = random.Between(200, 500) * unit;
        scene.Colors().FillRectangle((height - width) / 2, top, width, tall, Tinted(random.Between(0.9, 1), random));
    }

    const double tall = random.Between(25, random.Below(2) ? 120 : 400) * unit;
    const double x = height * random.Between(0.4, 0.6);
    const double feet = height * random.Between(0.45, 0.55) + tall / 2;
    const double half = 0.21 * tall;
    const int lamps = 1 + random.Below(3);
    for (int index = 0; index < lamps; ++index) {
        // Round lamps, panels and tubes in all directions around the figure, also partly behind it.
        const bool isRound = random.Below(2) != 0;
        const double width = (isRound ? random.Between(3, 30) : random.Between(4, 140)) * unit;
        const double depth = isRound ? width : random.Between(3, 40) * unit;
        const double away = random.Between(setup.nearest, setup.farthest) * unit;
        const double place = random.Between(-1, 1);
        double left = 0;
        double top = 0;
        if (random.Below(2)) {
            left = random.Below(2) ? x + half + away : x - half - away - width;
            top = feet - tall / 2 + place * tall / 2 - depth / 2;
        } else {
            left = x + place * half - width / 2;
            top = random.Below(3) ? feet - tall - away - depth : feet + away;
        }
        const Color color = Tinted(random.Between(0.94, 1), random);
        if (isRound) {
            scene.AddLampCircle(left + width / 2, top + width / 2, width / 2, color);
        } else {
            scene.AddLampRectangle(left, top, width, depth, color);
        }
    }
    const Scene world = scene.Shown();
    std::vector<std::uint8_t> coverage(static_cast<std::size_t>(height) * height);
    PaintFigure(scene, x, feet, tall, random.Between(setup.darkestFigure, setup.brightestFigure), random, coverage);
    const Scene finished = scene.Shown();
    const Bloom bloom(world, finished, scene.Lamps(), scene.View());
    const Picture shown = bloom.Draw();

    Sighting sighting;
    const Figure figure = figure_test::FindFigure(coverage, height, height);
    sighting.usable = figure.Usable();
    if (sighting.usable) {
        MeasureGlow(bloom, finished.picture, shown, figure, sighting);
        sighting.before = figure_test::Measure(finished.picture.bytes, figure);
        sighting.after = figure_test::Measure(shown.bytes, figure);
    }
    return sighting;
}

std::vector<Sighting> Run(const Setup& setup, int height) {
    constexpr std::uint64_t kSeeds = 1000003;
    std::vector<Sighting> sightings(static_cast<std::size_t>(setup.figures));
    smoke_test::InParallel(setup.figures, [&](int index) {
        sightings[static_cast<std::size_t>(index)] =
            Look(setup, height, setup.seed * kSeeds + static_cast<std::uint64_t>(index));
    });
    sightings.erase(std::remove_if(sightings.begin(), sightings.end(), [](const Sighting& sighting) {
        return !sighting.usable;
    }), sightings.end());
    return sightings;
}

// One of the two numbers of Contrast.
struct Number {
    const char* name;
    float Contrast::*value;
};
constexpr std::array<Number, 2> kNumbers{{{"edge", &Contrast::edge}, {"ring", &Contrast::ring}}};

// How the glow changes one number of the figures, for the worse and for the better.
struct Change {
    std::size_t figures = 0;
    double kept99 = 1;     // 99 of 100 figures in a glow keep at least this share of their contrast.
    double kept95 = 1;
    double mostLost = 0;   // Levels
    double becameWeak = 0; // Share of the figures that go from clear to clearly weak.
    std::size_t easier = 0;
    double mostTimes = 0;  // Contrast / that without the glow.
    double mostWon = 0;    // Levels
};

Change MeasureChange(const std::vector<Sighting>& sightings, const Number& number) {
    constexpr double kEasierTimes = 1.1;
    constexpr double kEasierLevels = 3;
    std::vector<float> before;
    std::vector<float> after;
    std::vector<double> kept;
    Change change;
    change.figures = sightings.size();
    for (const Sighting& sighting : sightings) {
        const float was = sighting.before.*number.value;
        const float is = sighting.after.*number.value;
        change.easier += (was >= kFewestContrast && is > was * kEasierTimes) || is > was + kEasierLevels;
        change.mostWon = std::max<double>(change.mostWon, is - was);
        if (sighting.glow < kInGlow) {
            continue;
        }
        before.push_back(was);
        after.push_back(is);
        change.mostLost = std::max<double>(change.mostLost, was - is);
        if (was >= kFewestContrast) {
            kept.push_back(is / was);
            change.mostTimes = std::max(change.mostTimes, kept.back());
        }
    }
    if (!kept.empty()) {
        std::sort(kept.begin(), kept.end());
        change.kept99 = kept[kept.size() / 100];
        change.kept95 = kept[kept.size() / 20];
        change.becameWeak = figure_test::Compare(before, after, figure_test::Limits{}.largeChange).lost;
    }
    return change;
}

// What the choice of the glow was made with, from the same scenes. "easier" counts figures.
struct Known {
    std::size_t easier;
    double mostTimes;
    double mostWon;
    double kept95;
    double kept99;
    double mostLost;
};

// Prints the numbers for several seeds and compares all of them with the known ones, in the order of kNumbers.
void CheckChange(Checks& checks, Setup setup, const std::array<Known, kNumbers.size()>& known) {
    constexpr std::array<std::uint64_t, 2> kSeeds{{0, 100}};
    std::array<Change, kNumbers.size()> all;
    for (const std::uint64_t seed : kSeeds) {
        Setup seeded = setup;
        seeded.seed += seed;
        for (const int height : kHeights) {
            const std::vector<Sighting> sightings = Run(seeded, height);
            for (std::size_t number = 0; number < kNumbers.size(); ++number) {
                const Change change = MeasureChange(sightings, kNumbers[number]);
                std::printf("     seed %d, %d rows, %s: %zu of %zu figures easier to see, at most %.2f times and "
                    "%.1f levels; kept 95 %.3f, kept 99 %.3f, lost at most %.1f levels, became weak %.2f %%\n",
                    static_cast<int>(seeded.seed), height, kNumbers[number].name, change.easier, change.figures,
                    change.mostTimes, change.mostWon, change.kept95, change.kept99, change.mostLost,
                    change.becameWeak * 100);
                Change& sum = all[number];
                sum.figures += change.figures;
                sum.easier += change.easier;
                sum.mostTimes = std::max(sum.mostTimes, change.mostTimes);
                sum.mostWon = std::max(sum.mostWon, change.mostWon);
                sum.kept95 = std::min(sum.kept95, change.kept95);
                sum.kept99 = std::min(sum.kept99, change.kept99);
                sum.mostLost = std::max(sum.mostLost, change.mostLost);
            }
        }
    }
    for (std::size_t number = 0; number < kNumbers.size(); ++number) {
        constexpr double kEasierPart = 0.02; // Of all figures.
        constexpr double kTimes = 0.4;
        constexpr double kWon = 2;    // Levels
        constexpr double kKept = 0.08;
        constexpr double kLost = 8;   // Levels
        const Change& change = all[number];
        const Known& before = known[number];
        const std::string name = std::string(kNumbers[number].name) + ", ";
        const double figures = static_cast<double>(change.figures);
        checks.AtMost(name + "share of figures that are easier to see", static_cast<double>(change.easier) / figures,
            static_cast<double>(before.easier) / figures + kEasierPart);
        checks.AtMost(name + "most times the contrast", change.mostTimes, before.mostTimes + kTimes);
        checks.AtMost(name + "most levels won", change.mostWon, before.mostWon + kWon);
        checks.AtLeast(name + "contrast that 95 of 100 keep", change.kept95, before.kept95 - kKept);
        checks.AtLeast(name + "contrast that 99 of 100 keep", change.kept99, before.kept99 - kKept);
        checks.AtMost(name + "most levels lost", change.mostLost, before.mostLost + kLost);
    }
}

void TestNearLamps(Checks& checks) {
    Setup setup;
    setup.figures = 480;
    setup.seed = 1;
    CheckChange(checks, setup, {{{0, 1.08, 2.3, 0.836, 0.738, 37.7}, {96, 1.81, 6.8, 0.756, 0.400, 37.3}}});
}

// Dark figures before dark walls alone. They have little contrast, so a glow on one side changes it the most.
void TestDark(Checks& checks) {
    Setup setup;
    setup.figures = 480;
    setup.seed = 2;
    setup.brightestFigure = 0.2;
    setup.brightestWall = 0.2;
    CheckChange(checks, setup, {{{2, 1.22, 2.4, 0.809, 0.651, 9.6}, {471, 2.89, 11.3, 0.429, 0.090, 28.9}}});
}

void TestDoors(Checks& checks) {
    Setup setup;
    setup.figures = 600;
    setup.seed = 3;
    setup.hasDoor = true;
    CheckChange(checks, setup, {{{0, 1.01, 0.9, 0.839, 0.719, 53.5}, {68, 1.57, 6.7, 0.801, 0.647, 56.0}}});
}

// Bright players away from lamps get no halo.
void TestBrightFigures(Checks& checks) {
    Setup setup;
    setup.figures = 240;
    setup.seed = 4;
    setup.nearest = 120;
    setup.farthest = 300;
    setup.darkestFigure = 0.8;
    setup.brightestFigure = 1;
    setup.brightestWall = 0.7;
    for (const int height : kHeights) {
        double mostAdded = 0;
        double mostContrast = 0;
        const std::vector<Sighting> sightings = Run(setup, height);
        for (const Sighting& sighting : sightings) {
            mostAdded = std::max(mostAdded, sighting.mostAdded);
        }
        for (const Number& number : kNumbers) {
            for (const Sighting& sighting : sightings) {
                if (sighting.before.*number.value >= kFewestContrast) {
                    mostContrast = std::max<double>(mostContrast,
                        sighting.after.*number.value / (sighting.before.*number.value));
                }
            }
        }
        const std::string name = std::to_string(height) + " rows, ";
        checks.AtLeast(name + "figures", static_cast<double>(sightings.size()), 200);
        checks.AtMost(name + "levels added around one", mostAdded, 5);
        checks.AtMost(name + "contrast / that without the glow", mostContrast, 1.1);
    }
}

// Figures that hardly differ from the lamp behind them stay as hidden as they are.
void TestHiddenFigures(Checks& checks) {
    constexpr int kFigures = 280;
    constexpr double kHidden = 4;  // Levels.
    constexpr double kAllowed = 6;
    for (const int height : kHeights) {
        std::vector<double> contrasts(kFigures);
        smoke_test::InParallel(kFigures, [&](int index) {
            Random random(static_cast<std::uint64_t>(index) + 5000);
            const double unit = height / kRowsOfUnits;
            FlatScene scene(height, height, Color{});
            PaintWall(scene.Colors(), random.Between(0.05, 0.5), random);
            const double tall = random.Between(20, 150) * unit;
            const double patch = tall * random.Between(1.4, 2.8);
            const double light = random.Between(0.8, 1);
            const double middle = height * random.Between(0.45, 0.55);
            scene.AddLampRectangle(middle - patch / 2, middle - patch / 2, patch, patch, {{light, light, light}});
            const Scene world = scene.Shown();
            std::vector<std::uint8_t> coverage(static_cast<std::size_t>(height) * height);
            const double difference = random.Between(-kHidden, kHidden) / kLevels;
            const double figureLight = std::clamp(light + difference, 0.0, 1.0);
            scene.CoverRectangle(middle - tall / 6, middle - tall / 2, tall / 3, tall,
                {{figureLight, figureLight, figureLight}}, &coverage);
            const Scene finished = scene.Shown();
            const Picture shown = Bloom(world, finished, scene.Lamps(), scene.View()).Draw();
            const Figure figure = figure_test::FindFigure(coverage, height, height);
            const Contrast contrast = figure_test::Measure(shown.bytes, figure);
            contrasts[static_cast<std::size_t>(index)] = std::max(contrast.edge, contrast.ring);
        });
        checks.AtMost(std::to_string(height) + " rows, contrast of a hidden figure",
            *std::max_element(contrasts.begin(), contrasts.end()), kAllowed);
    }
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"near-lamps", TestNearLamps},
        {"dark", TestDark},
        {"doors", TestDoors},
        {"bright-figures", TestBrightFigures},
        {"hidden-figures", TestHiddenFigures},
    });
}
