// How much bloom changes how well a player stands out near lamps. The limits come from the design; when one fails,
// lower the largest glow (kBloomMost), not the limit.

#include "../ambient_occlusion/figure_test.h"
#include "bloom_reference.h"
#include "canvas.h"
#include "check.h"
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
constexpr double kInGlow = 2.0; // Levels on a figure or beside it. Only such figures count.

double Strongest(const Color& color) {
    return std::max({color[0], color[1], color[2]});
}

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
void PaintFigure(Canvas& canvas, double x, double feet, double height, double light, Random& random,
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
        canvas.FillRectangle(x + box.left * height, feet - height + box.top * height, box.width * height,
            box.height * height, color, &coverage);
    }
}

struct Lamp {
    double x;
    double y;
    double width;
    double height;
};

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
    // Instead of a wall, a large bright opening behind the figure.
    bool hasDoor = false;
    Constants constants;
};

// The most that a glow added around the figure, in the picture and before rounding.
void MeasureGlow(const Bloom& bloom, const Picture& before, const Picture& after, const Figure& figure,
    Sighting& sighting) {
    const auto look = [&](int pixel) {
        const std::size_t offset = static_cast<std::size_t>(pixel) * Picture::kChannels;
        sighting.glow = std::max(sighting.glow,
            Strongest(bloom.GlowAt(pixel % before.width, pixel / before.width)) * kLevels);
        for (std::size_t channel = 0; channel < Color{}.size(); ++channel) {
            sighting.mostAdded = std::max<double>(sighting.mostAdded, after.bytes[offset + channel] -
                before.bytes[offset + channel]);
        }
    };
    for (const std::vector<int>* pixels : {&figure.edge, &figure.ring}) {
        for (const int pixel : *pixels) {
            look(pixel);
        }
    }
}

Sighting Look(const Setup& setup, int height, std::uint64_t seed) {
    Random random(seed);
    const double unit = height / kRowsOfUnits;
    Canvas canvas(height, height, Color{});
    const double wall = random.Between(setup.darkestWall, setup.brightestWall);
    PaintWall(canvas, wall, random);
    if (setup.hasDoor) {
        const double width = random.Between(80, 500) * unit;
        const double top = random.Between(0.1, 0.4) * height;
        canvas.FillRectangle((height - width) / 2, top, width, random.Between(200, 500) * unit,
            Tinted(random.Between(0.9, 1), random));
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
            canvas.FillCircle(left + width / 2, top + width / 2, width / 2, color);
        } else {
            canvas.FillRectangle(left, top, width, depth, color);
        }
    }
    const Picture world = canvas.Shown();
    std::vector<std::uint8_t> coverage(static_cast<std::size_t>(height) * height);
    PaintFigure(canvas, x, feet, tall, random.Between(setup.darkestFigure, setup.brightestFigure), random, coverage);
    const Picture finished = canvas.Shown();
    const Bloom bloom(world, finished, {0, 0, height, height}, setup.constants);
    const Picture shown = bloom.Draw();

    Sighting sighting;
    const Figure figure = figure_test::FindFigure(coverage, height, height);
    sighting.usable = figure.Usable();
    if (sighting.usable) {
        MeasureGlow(bloom, finished, shown, figure, sighting);
        sighting.before = figure_test::Measure(finished.bytes, figure);
        sighting.after = figure_test::Measure(shown.bytes, figure);
    }
    return sighting;
}

std::vector<Sighting> Run(const Setup& setup, int height) {
    std::vector<Sighting> sightings(static_cast<std::size_t>(setup.figures));
    smoke_test::InParallel(setup.figures, [&](int index) {
        sightings[static_cast<std::size_t>(index)] =
            Look(setup, height, setup.seed * 1000003 + static_cast<std::uint64_t>(index));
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

// What a glow may cost the figures inside it.
struct Loss {
    std::size_t figures = 0;
    double kept99 = 0; // 99 of 100 figures keep at least this share of their contrast.
    double kept95 = 0;
    double most = 0;   // Levels.
    double lost = 0;   // Share of figures that go from clear to clearly weak.
    double gained = 0; // Largest contrast that a figure wins, as a share.
};

Loss MeasureLoss(const std::vector<Sighting>& sightings, const Number& number) {
    constexpr float kFewest = 4; // Levels. Rounding alone changes the shares of weaker ones.
    std::vector<float> before;
    std::vector<float> after;
    std::vector<double> kept;
    Loss loss;
    for (const Sighting& sighting : sightings) {
        if (sighting.glow < kInGlow) {
            continue;
        }
        before.push_back(sighting.before.*number.value);
        after.push_back(sighting.after.*number.value);
        loss.most = std::max<double>(loss.most, before.back() - after.back());
        if (before.back() >= kFewest) {
            kept.push_back(after.back() / before.back());
            loss.gained = std::max(loss.gained, kept.back() - 1);
        }
    }
    if (kept.empty()) {
        return loss;
    }
    std::sort(kept.begin(), kept.end());
    loss.figures = before.size();
    loss.kept99 = kept[kept.size() / 100];
    loss.kept95 = kept[kept.size() / 20];
    loss.lost = figure_test::Compare(before, after, figure_test::Limits{}.largeChange).lost;
    return loss;
}

bool IsFair(const Loss& loss) {
    constexpr double kKept99 = 0.75;
    constexpr double kKept95 = 0.90;
    constexpr double kMostLost = 15;
    constexpr double kBecameWeak = 0.015;
    return loss.kept99 >= kKept99 && loss.kept95 >= kKept95 && loss.most <= kMostLost && loss.lost <= kBecameWeak;
}

// Returns whether both numbers keep the limits.
bool CheckLoss(Checks& checks, const Setup& setup, bool isFairExpected) {
    constexpr std::size_t kFewestFigures = 200;
    bool isFair = true;
    for (const int height : kHeights) {
        const std::vector<Sighting> sightings = Run(setup, height);
        for (const Number& number : kNumbers) {
            const Loss loss = MeasureLoss(sightings, number);
            const std::string name = std::to_string(height) + " rows, " + number.name;
            std::printf("     %s: %zu figures, kept 99 %.3f, kept 95 %.3f, lost at most %.1f levels, became weak "
                "%.2f %%, won at most %.2f\n", name.c_str(), loss.figures, loss.kept99, loss.kept95, loss.most,
                loss.lost * 100, loss.gained);
            checks.AtLeast(name + ", figures in a glow", static_cast<double>(loss.figures), kFewestFigures);
            const bool keeps = IsFair(loss);
            isFair &= keeps;
            if (isFairExpected) {
                checks.True(name + ", keeps the limits", keeps);
            }
        }
    }
    return isFair;
}

void TestNearLamps(Checks& checks) {
    Setup setup;
    setup.figures = 480;
    setup.seed = 1;
    CheckLoss(checks, setup, true);
}

// Dark figures before dark walls alone. They have little contrast to lose, so they decide how strong the glow may be:
// the contrast with the ring around them drops when the glow makes one side of the ring brighter.
void TestDark(Checks& checks) {
    constexpr double kMostLost = 3;
    Setup setup;
    setup.figures = 480;
    setup.seed = 2;
    setup.brightestFigure = 0.2;
    setup.brightestWall = 0.2;
    CheckLoss(checks, setup, true);
    for (const int height : kHeights) {
        for (const Number& number : kNumbers) {
            checks.AtMost(std::to_string(height) + " rows, " + number.name + ", levels lost",
                MeasureLoss(Run(setup, height), number).most, kMostLost);
        }
    }
}

void TestDoors(Checks& checks) {
    Setup setup;
    setup.figures = 600;
    setup.seed = 3;
    setup.hasDoor = true;
    CheckLoss(checks, setup, true);
}

// Bright players away from lamps get no halo.
void TestBrightFigures(Checks& checks) {
    constexpr float kFewest = 4; // Levels.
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
            for (const Number& number : kNumbers) {
                if (sighting.before.*number.value >= kFewest) {
                    mostContrast = std::max<double>(mostContrast,
                        sighting.after.*number.value / (sighting.before.*number.value));
                }
            }
        }
        const std::string name = std::to_string(height) + " rows, ";
        checks.AtLeast(name + "figures", static_cast<double>(sightings.size()), 200);
        checks.AtMost(name + "levels added around one", mostAdded, 3);
        checks.AtMost(name + "contrast / that without the glow", mostContrast, 1.1);
    }
}

// Figures that hardly differ from the lamp or the opening behind them stay as hidden as they are.
void TestHiddenFigures(Checks& checks) {
    constexpr int kFigures = 280;
    constexpr double kHidden = 4;  // Levels.
    constexpr double kAllowed = 6;
    for (const int height : kHeights) {
        std::vector<double> contrasts(kFigures);
        smoke_test::InParallel(kFigures, [&](int index) {
            Random random(static_cast<std::uint64_t>(index) + 5000);
            const double unit = height / kRowsOfUnits;
            Canvas canvas(height, height, Color{});
            PaintWall(canvas, random.Between(0.05, 0.5), random);
            const double tall = random.Between(20, 150) * unit;
            const double patch = tall * random.Between(1.4, 2.8);
            const double light = random.Between(0.8, 1);
            const double middle = height * random.Between(0.45, 0.55);
            canvas.FillRectangle(middle - patch / 2, middle - patch / 2, patch, patch, {{light, light, light}});
            const Picture world = canvas.Shown();
            std::vector<std::uint8_t> coverage(static_cast<std::size_t>(height) * height);
            const double difference = random.Between(-kHidden, kHidden) / kLevels;
            const double figureLight = std::clamp(light + difference, 0.0, 1.0);
            canvas.FillRectangle(middle - tall / 6, middle - tall / 2, tall / 3, tall,
                {{figureLight, figureLight, figureLight}}, &coverage);
            const Picture finished = canvas.Shown();
            const Picture shown = Bloom(world, finished, {0, 0, height, height}).Draw();
            const Figure figure = figure_test::FindFigure(coverage, height, height);
            const Contrast contrast = figure_test::Measure(shown.bytes, figure);
            contrasts[static_cast<std::size_t>(index)] = std::max(contrast.edge, contrast.ring);
        });
        checks.AtMost(std::to_string(height) + " rows, contrast of a hidden figure",
            *std::max_element(contrasts.begin(), contrasts.end()), kAllowed);
    }
}

// The checks have to notice a glow that is unfair.
void TestMistakes(Checks& checks) {
    Setup setup;
    setup.figures = 480;
    setup.seed = 2;
    setup.brightestFigure = 0.2;
    setup.brightestWall = 0.2;
    setup.constants.most = 0.3;
    checks.True("a glow of up to 30 % is unfair", !CheckLoss(checks, setup, false));
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"near-lamps", TestNearLamps},
        {"dark", TestDark},
        {"doors", TestDoors},
        {"bright-figures", TestBrightFigures},
        {"hidden-figures", TestHiddenFigures},
        {"mistakes", TestMistakes},
    });
}
