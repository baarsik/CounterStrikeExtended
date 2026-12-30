// The reference of bloom against values that follow from the picture, and the rules that the glow has to keep.

#include "bloom_reference.h"
#include "canvas.h"
#include "check.h"
#include "random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace {

using namespace bloom_test;
using smoke_test::Checks;
using smoke_test::Random;

constexpr double kLevels = 255.0;
const double kMost = Constants{}.most * kLevels; // Of a glow.
constexpr Color kWhite{{1, 1, 1}};
constexpr Color kBlack{};

Color Grey(double light) {
    return {{light, light, light}};
}

View Whole(const Picture& picture) {
    return {0, 0, picture.width, picture.height};
}

double Strongest(const Color& color) {
    return std::max({color[0], color[1], color[2]});
}

// Of all pixels, in levels.
double StrongestGlow(const Bloom& bloom, const Picture& picture) {
    double strongest = 0;
    for (int row = 0; row < picture.height; ++row) {
        for (int column = 0; column < picture.width; ++column) {
            strongest = std::max(strongest, Strongest(bloom.GlowAt(column, row)));
        }
    }
    return strongest * kLevels;
}

// Pictures that must not change at all.
void TestUnchanged(Checks& checks) {
    constexpr int kWidth = 960;
    constexpr int kHeight = 540;
    // Sunlit sand and plaster: noise up to the brightness where lamps begin.
    Canvas wall(kWidth, kHeight, kBlack);
    Random random(1);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const double light = random.Between(0.6, 0.93);
            wall.At(x, y) = {{light, light * 0.94, light * 0.7}};
        }
    }
    Canvas room(kWidth, kHeight, Grey(0.2));
    Canvas lamps = room;
    lamps.FillRectangle(200, 100, 80, 10, kWhite);
    lamps.FillCircle(600, 300, 8, kWhite);
    // The same lamps behind something dark.
    Canvas hidden = lamps;
    hidden.FillRectangle(180, 80, 120, 50, Grey(0.4));
    hidden.FillCircle(600, 300, 12, Grey(0.1));
    // Sky, players in the light, flashes and the weapon come after the world.
    Canvas later = room;
    later.FillRectangle(0, 0, 960, 200, kWhite);
    later.FillRectangle(300, 250, 20, 60, kWhite);
    later.FillCircle(700, 400, 5, kWhite);
    const auto stays = [&](const std::string& name, const Picture& world, const Picture& finished,
        const Constants& constants) {
        checks.True(name + " stays as it is",
            Bloom(world, finished, Whole(world), constants).Draw().bytes == finished.bytes);
    };
    Constants off;
    off.strength = 0;
    stays("a room with lamps at strength 0", lamps.Shown(), lamps.Shown(), off);
    for (const double light : {0.0, 0.2, 0.8, 1.0}) {
        const Picture even = Canvas(kWidth, kHeight, Grey(light)).Shown();
        stays("a grey of " + std::to_string(light), even, even, {});
    }
    stays("a bright wall", wall.Shown(), wall.Shown(), {});
    stays("a room with hidden lamps", lamps.Shown(), hidden.Shown(), {});
    stays("a room with a sky, bright players and flashes", room.Shown(), later.Shown(), {});
    checks.True("the same lamps glow when nothing hides them", Bloom(lamps.Shown(), lamps.Shown(),
        Whole(lamps.Shown())).Draw().bytes != lamps.Shown().bytes);
}

// Every smaller level holds the same light.
void TestEnergy(Checks& checks) {
    for (const int height : {768, 1080, 2160}) {
        Canvas canvas(height * 16 / 9, height, kBlack);
        const double unit = height / 1080.0;
        canvas.FillCircle(canvas.Width() * 0.4, height * 0.45, 12 * unit, kWhite);
        canvas.FillRectangle(canvas.Width() * 0.6, height * 0.6, 90 * unit, 9 * unit, kWhite);
        const Picture picture = canvas.Shown();
        const Bloom bloom(picture, picture, Whole(picture));
        double first = 0;
        for (int level = 0; level < Bloom::kLevels; ++level) {
            const Light& light = bloom.Level(level);
            double mean = 0;
            for (int row = 0; row < light.Rows(); ++row) {
                for (int column = 0; column < light.Columns(); ++column) {
                    mean += light.At(column, row)[0];
                }
            }
            mean /= static_cast<double>(light.Columns()) * light.Rows();
            if (level == 0) {
                // The area of both lamps, which are smaller by the soft edge of the threshold.
                constexpr double kPi = 3.14159265358979;
                first = mean;
                const double area = (kPi * 12 * 12 + 90 * 9) / (1920.0 * 1080);
                checks.InRange(std::to_string(height) + " rows, light found / area of the lamps", mean / area, 0.85,
                    1.0);
            } else {
                checks.InRange(std::to_string(height) + " rows, light of level " + std::to_string(level) +
                    " / that of the first", mean / first, 0.985, 1.015);
            }
        }
    }
}

// How far the glow of a lamp reaches, as a share of the height, and how strong it is.
void TestSize(Checks& checks) {
    constexpr double kSeen = 2; // Levels.
    for (const int height : {768, 1080, 1440, 2160}) {
        const double unit = height / 1080.0;
        Canvas canvas(height, height, kBlack);
        const double middle = height / 2.0;
        const double radius = 12 * unit;
        canvas.FillCircle(middle, middle, radius, kWhite);
        const Picture picture = canvas.Shown();
        const Bloom bloom(picture, picture, Whole(picture));
        const auto glowBeside = [&](double distance) { // In pixels of 1080 rows, from the edge of the lamp.
            return Strongest(bloom.GlowAt(static_cast<int>(middle + radius + distance * unit), height / 2)) *
                kLevels;
        };
        const std::string name = std::to_string(height) + " rows, ";
        checks.InRange(name + "levels at 5 pixels", glowBeside(5), 12, kMost);
        checks.InRange(name + "levels at 20 pixels", glowBeside(20), 8, kMost);
        checks.InRange(name + "levels at 60 pixels", glowBeside(60), 1, 10);
        double reach = 0;
        while (glowBeside(reach) >= kSeen) {
            ++reach;
        }
        checks.InRange(name + "pixels with 2 levels beside the lamp", reach, 50, 120);
        checks.AtMost(name + "levels at 200 pixels", glowBeside(200), 0.25);
    }
}

// The glow of a lamp must not pulse while the view turns.
void TestMovingLamps(Checks& checks) {
    constexpr double kLimit = 2.5; // Levels from the mean.
    constexpr int kPlaces = 48;
    for (const int height : {720, 768, 900, 960, 1050, 1080, 1200, 1440, 1600, 2160}) {
        for (const double radius : {1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 10.0}) {
            std::vector<double> glows(kPlaces);
            smoke_test::InParallel(kPlaces, [&](int place) {
                Random random(static_cast<std::uint64_t>(place) + 1);
                // A part of the view with the lamp. Its rows count as those of the whole one.
                constexpr int kWidth = 512;
                Canvas canvas(kWidth, height, Grey(0.1));
                const double x = kWidth / 2.0 + random.Between(-32, 32);
                const double y = height / 2.0 + random.Between(-32, 32);
                canvas.FillCircle(x, y, radius, kWhite);
                const Picture picture = canvas.Shown();
                glows[static_cast<std::size_t>(place)] =
                    StrongestGlow(Bloom(picture, picture, Whole(picture)), picture);
            });
            double mean = 0;
            for (const double glow : glows) {
                mean += glow / kPlaces;
            }
            double farthest = 0;
            for (const double glow : glows) {
                farthest = std::max(farthest, std::fabs(glow - mean));
            }
            checks.AtMost(std::to_string(height) + " rows, radius " + std::to_string(radius) + ", mean " +
                std::to_string(mean) + ", levels from it", farthest, kLimit);
        }
    }
}

// Every shape of a view has usable pictures.
void TestSizes(Checks& checks) {
    struct Shape {
        int width;
        int height;
    };
    for (const Shape shape : {Shape{64, 64}, Shape{64, 4320}, Shape{7680, 64}, Shape{641, 479}, Shape{7680, 4320}}) {
        Canvas canvas(shape.width, shape.height, Grey(0.2));
        const double radius = shape.height / 100.0 + 1;
        canvas.FillCircle(shape.width / 2.0, shape.height / 2.0, radius, kWhite);
        const Picture picture = canvas.Shown();
        const Bloom bloom(picture, picture, Whole(picture));
        bool usable = true;
        for (int level = 0; level < Bloom::kLevels; ++level) {
            usable &= bloom.Level(level).Columns() >= 1 && bloom.Level(level).Rows() >= 1;
        }
        const std::string name = std::to_string(shape.width) + "x" + std::to_string(shape.height);
        checks.True(name + ", every level has a texel", usable);
        checks.InRange(name + ", glow in the middle of the lamp",
            Strongest(bloom.GlowAt(shape.width / 2, shape.height / 2)) * kLevels, 0.0, kMost);
    }
}

// Nothing gets darker, and no pixel takes more than the allowed share of the way to white.
void TestLimits(Checks& checks) {
    constexpr int kPictures = 24;
    constexpr int kWidth = 800;
    constexpr int kHeight = 600;
    std::vector<double> mostAdded(kPictures);
    std::vector<int> darker(kPictures);
    smoke_test::InParallel(kPictures, [&](int index) {
        Random random(static_cast<std::uint64_t>(index) + 100);
        Canvas canvas(kWidth, kHeight, Grey(random.Between(0, 0.5)));
        for (int shape = 0; shape < 40; ++shape) {
            const double light = random.Below(2) ? random.Between(0.85, 1) : random.Between(0, 0.8);
            const Color color{{light, light * random.Between(0.8, 1), light * random.Between(0.5, 1)}};
            const double size = random.Below(4) ? random.Between(1, 30) : random.Between(30, 250);
            canvas.FillRectangle(random.Between(0, kWidth), random.Between(0, kHeight), size,
                size * random.Between(0.1, 2), color);
        }
        const Picture before = canvas.Shown();
        const Picture after = Bloom(before, before, Whole(before)).Draw();
        for (std::size_t offset = 0; offset < before.bytes.size(); ++offset) {
            const double share = kMost * (1 - before.bytes[offset] / kLevels);
            const std::size_t picture = static_cast<std::size_t>(index);
            mostAdded[picture] = std::max(mostAdded[picture], after.bytes[offset] - before.bytes[offset] - share);
            darker[picture] += after.bytes[offset] < before.bytes[offset];
        }
    });
    checks.AtMost("levels above the allowed share of the way to white",
        *std::max_element(mostAdded.begin(), mostAdded.end()), 1);
    checks.AtMost("darker values", *std::max_element(darker.begin(), darker.end()), 0);
}

// Where much of the neighborhood is bright, nothing glows. This is how a snow field differs from a lamp.
void TestCrowd(Checks& checks) {
    constexpr int kSize = 1080;
    double before = kLevels;
    for (const double edge : {60.0, 250.0, 500.0, 900.0}) {
        Canvas canvas(kSize, kSize, Grey(0.2));
        canvas.FillRectangle((kSize - edge) / 2, (kSize - edge) / 2, edge, edge, kWhite);
        const Picture picture = canvas.Shown();
        const Bloom bloom(picture, picture, Whole(picture));
        const int beside = static_cast<int>((kSize + edge) / 2) + 5;
        const double glow = Strongest(bloom.GlowAt(beside, kSize / 2)) * kLevels;
        checks.AtMost("levels beside a patch of " + std::to_string(edge) + " pixels", glow,
            edge < 100 ? kMost : before);
        before = glow;
        if (edge > 200) {
            checks.AtMost("levels in the middle of it",
                Strongest(bloom.GlowAt(kSize / 2, kSize / 2)) * kLevels, 0.0);
        }
    }
    checks.AtMost("levels beside the largest one", before, 3);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"unchanged", TestUnchanged},
        {"energy", TestEnergy},
        {"size", TestSize},
        {"moving-lamps", TestMovingLamps},
        {"sizes", TestSizes},
        {"limits", TestLimits},
        {"crowd", TestCrowd},
    });
}
