// The reference of bloom against values that follow from the picture, and the rules that the glow has to keep: only
// lamps glow, whatever covers them takes its share away, and the glow of a moving lamp changes without steps.

#include "bloom_reference.h"
#include "check.h"
#include "flat_scene.h"
#include "random.h"
#include "walk_scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace bloom_test;
using smoke_test::Checks;
using smoke_test::Random;

constexpr double kLevels = 255.0;
constexpr double kDesignRows = 1080.0; // Sizes of the design are pixels of a view with so many rows.
constexpr double kMostStep = 2.5;      // Levels that the glow of a moving lamp may jump or pulse.
const double kMost = Constants{}.most * kLevels; // Of a glow.
constexpr Color kWhite{{1, 1, 1}};
constexpr Color kBlack{};

Color Grey(double light) {
    return {{light, light, light}};
}

double LevelsAt(const Bloom& bloom, int column, int row) {
    return Strongest(bloom.GlowAt(column, row)) * kLevels;
}

// Between the middles of the four pixels around the place, so that a measurement moves as smoothly as its lamp.
double LevelsBetween(const Bloom& bloom, double x, double y) {
    const int column = static_cast<int>(std::floor(x - 0.5));
    const int row = static_cast<int>(std::floor(y - 0.5));
    const double right = x - 0.5 - column;
    const double down = y - 0.5 - row;
    return (LevelsAt(bloom, column, row) * (1 - right) + LevelsAt(bloom, column + 1, row) * right) * (1 - down) +
        (LevelsAt(bloom, column, row + 1) * (1 - right) + LevelsAt(bloom, column + 1, row + 1) * right) * down;
}

double StrongestAround(const Bloom& bloom, const EffectView& view, double x, double y) {
    constexpr int kReach = 16; // Pixels
    double strongest = 0;
    for (int row = std::max(0, static_cast<int>(y) - kReach); row < std::min(view.viewport.height,
        static_cast<int>(y) + kReach); ++row) {
        for (int column = std::max(0, static_cast<int>(x) - kReach); column < std::min(view.viewport.width,
            static_cast<int>(x) + kReach); ++column) {
            strongest = std::max(strongest, LevelsAt(bloom, column, row));
        }
    }
    return strongest;
}

Bloom BloomOf(const FlatScene& scene, const Scene& shown) {
    return Bloom(shown, shown, scene.Lamps(), scene.View());
}

// How far a row of measurements is from a smooth course: from the mean of the neighbors within the reach.
double Roughness(const std::vector<double>& values, std::size_t reach) {
    double most = 0;
    for (std::size_t index = reach; index + reach < values.size(); ++index) {
        double sum = 0;
        for (std::size_t other = index - reach; other <= index + reach; ++other) {
            sum += values[other];
        }
        most = std::max(most, std::fabs(values[index] - sum / static_cast<double>(2 * reach + 1)));
    }
    return most;
}

// How far a change from one value to the next is from the mean of those around it.
double LargestJump(const std::vector<double>& values, std::size_t reach) {
    double most = 0;
    for (std::size_t index = reach + 1; index + reach < values.size(); ++index) {
        const double mean = (values[index + reach] - values[index - reach - 1]) / static_cast<double>(2 * reach + 1);
        most = std::max(most, std::fabs(values[index] - values[index - 1] - mean));
    }
    return most;
}

double LargestStep(const std::vector<double>& values) {
    double most = 0;
    for (std::size_t index = 1; index < values.size(); ++index) {
        most = std::max(most, std::fabs(values[index] - values[index - 1]));
    }
    return most;
}

// Pictures that must not change at all.
void TestUnchanged(Checks& checks) {
    constexpr int kWidth = 960;
    constexpr int kHeight = 540;
    const auto stays = [&](const std::string& name, const Scene& world, const Scene& finished,
        const FlatScene& scene, const Constants& constants = {}) {
        checks.True(name + " stays as it is", Bloom(world, finished, scene.Lamps(), scene.View(), {},
            constants).Draw().bytes == finished.picture.bytes);
    };
    FlatScene lamps(kWidth, kHeight, Grey(0.2));
    lamps.AddLampRectangle(200, 100, 80, 10, kWhite);
    lamps.AddLampCircle(600, 300, 8, kWhite);
    const Scene shown = lamps.Shown();
    Constants off;
    off.strength = 0;
    stays("a room with lamps at strength 0", shown, shown, lamps, off);

    FlatScene bright(kWidth, kHeight, Grey(0.95));
    bright.Colors().FillRectangle(200, 100, 80, 10, kWhite);
    bright.CoverRectangle(300, 250, 20, 60, kWhite);
    const Scene brightShown = bright.Shown();
    stays("a bright room without lamps", brightShown, brightShown, bright);

    FlatScene hidden = lamps;
    hidden.CoverRectangle(180, 80, 120, 50, kWhite);
    hidden.CoverCircle(600, 300, 14, Grey(0.1));
    const Scene hiddenShown = hidden.Shown();
    stays("a room with players before its lamps", shown, hiddenShown, lamps);
    stays("a room with walls before its lamps", hiddenShown, hiddenShown, lamps);

    FlatScene dark(kWidth, kHeight, Grey(0.2));
    dark.AddLampRectangle(200, 100, 80, 10, Grey(0.54));
    const Scene darkShown = dark.Shown();
    stays("a room with lamps that are switched off", darkShown, darkShown, dark);

    // No other bright thing changes what the lamps add.
    FlatScene more = lamps;
    more.Colors().FillRectangle(700, 100, 200, 100, kWhite);
    more.CoverRectangle(650, 280, 30, 60, kWhite);
    const Scene moreShown = more.Shown();
    const Bloom few = BloomOf(lamps, shown);
    const Bloom many(moreShown, moreShown, lamps.Lamps(), lamps.View());
    double farthest = 0;
    for (int row = 0; row < kHeight; ++row) {
        for (int column = 0; column < kWidth; ++column) {
            farthest = std::max(farthest, std::fabs(LevelsAt(few, column, row) - LevelsAt(many, column, row)));
        }
    }
    checks.AtMost("levels that bright walls and players change the glow", farthest, 1e-9);
    checks.True("the lamps glow when nothing hides them", few.Draw().bytes != shown.picture.bytes);
}

double SumOf(const Light& light) {
    double sum = 0;
    for (int row = 0; row < light.Rows(); ++row) {
        for (int column = 0; column < light.Columns(); ++column) {
            sum += light.At(column, row)[0];
        }
    }
    return sum;
}

// The picture of the lamps holds the light of their areas, and every smaller level the same.
void TestEnergy(Checks& checks) {
    constexpr double kPi = 3.14159265358979323846;
    for (const int height : {720, 1080, 2160}) {
        const double unit = height / kDesignRows;
        const int width = height * 16 / 9;
        FlatScene scene(width, height, kBlack);
        scene.AddLampCircle(width * 0.4, height * 0.45, 12 * unit, kWhite);
        scene.AddLampRectangle(width * 0.6, height * 0.6, 90 * unit, 9 * unit, kWhite);
        const Scene shown = scene.Shown();
        const Bloom bloom = BloomOf(scene, shown);
        const std::string name = std::to_string(height) + " rows, ";
        const double texel = static_cast<double>(height) / Constants{}.rows;
        const double first = SumOf(bloom.Lamps());
        checks.InRange(name + "light found / area of the lamps",
            first * texel * texel / ((kPi * 12 * 12 + 90 * 9) * unit * unit), 0.97, 1.03);
        double scale = 1;
        for (int level = 0; level < Bloom::kLevels; ++level) {
            scale *= 4;
            checks.InRange(name + "light of level " + std::to_string(level) + " / that of the lamps",
                SumOf(bloom.Level(level)) * scale / first, 0.98, 1.02);
        }
    }
}

// How strong the glow is beside round lamps: the setting that the blind test chose, alike for every number of rows.
void TestSize(Checks& checks) {
    struct Place {
        double away; // From the edge of the lamp in pixels of the design.
        double small; // Levels of the chosen setting beside a lamp with a radius of 12 pixels,
        double large; // and with one of 30.
    };
    constexpr std::array<Place, 8> kPlaces{{{1, 103, 134}, {5, 77, 117}, {10, 52, 94}, {20, 27, 58}, {30, 16, 35},
        {40, 10, 21}, {60, 3, 7}, {80, 1, 2}}};
    constexpr double kAllowed = 10; // Levels
    constexpr double kFar = 200;
    for (const int height : {720, 768, 900, 960, 1080, 1440, 2160}) {
        for (const bool isLarge : {false, true}) {
            const double unit = height / kDesignRows;
            const double radius = isLarge ? 30 : 12;
            const double middle = height / 2.0;
            FlatScene scene(height, height, kBlack);
            scene.AddLampCircle(middle, middle, radius * unit, kWhite);
            const Scene shown = scene.Shown();
            const Bloom bloom = BloomOf(scene, shown);
            const auto levelsBeside = [&](double away) {
                return LevelsBetween(bloom, middle + (radius + away) * unit, middle);
            };
            double farthest = 0;
            for (const Place& place : kPlaces) {
                farthest = std::max(farthest, std::fabs(levelsBeside(place.away) -
                    (isLarge ? place.large : place.small)));
            }
            const std::string name = std::to_string(height) + " rows, radius " + std::to_string(isLarge ? 30 : 12);
            checks.AtMost(name + ", levels from the chosen setting", farthest, kAllowed);
            checks.AtMost(name + ", levels far away", levelsBeside(kFar), 0.25);
        }
    }
}

// The glow of a small lamp must not pulse when it moves by parts of a pixel.
void TestMovingLamps(Checks& checks) {
    constexpr int kPlaces = 48;
    constexpr int kWidth = 512; // A part of a view. Its rows count as those of the whole one.
    for (const int height : {720, 768, 900, 960, 1050, 1080, 1200, 1440, 1600, 2160}) {
        for (const double radius : {1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 10.0}) {
            std::vector<double> glows(kPlaces);
            smoke_test::InParallel(kPlaces, [&](int place) {
                Random random(static_cast<std::uint64_t>(place) + 1);
                const double x = kWidth / 2.0 + random.Between(-32, 32);
                const double y = height / 2.0 + random.Between(-32, 32);
                FlatScene scene(kWidth, height, Grey(0.1));
                scene.AddLampCircle(x, y, radius, kWhite);
                const Scene shown = scene.Shown();
                glows[static_cast<std::size_t>(place)] = StrongestAround(BloomOf(scene, shown), scene.View(), x, y);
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
                std::to_string(mean) + ", levels from it", farthest, kMostStep);
        }
    }
}

// A room with a panel, a tube that is about a pixel wide, a small square lamp and two lamps at the ceiling.
std::vector<Surface> LampRoom() {
    constexpr float kFar = 600;
    constexpr float kTop = 100;
    constexpr Color kWall{{0.25, 0.24, 0.22}};
    constexpr Color kLamp{{1, 0.97, 0.9}};
    std::vector<Surface> surfaces;
    const auto addWall = [&](float right, float left, float bottom, float top, bool isLamp) {
        surfaces.push_back({{{{kFar, left, top}}, {{kFar, right, top}}, {{kFar, right, bottom}},
            {{kFar, left, bottom}}}, isLamp ? kLamp : kWall, isLamp});
    };
    const auto addCeiling = [&](float nearest, float farthest, float right, float left, bool isLamp) {
        surfaces.push_back({{{{nearest, left, kTop}}, {{nearest, right, kTop}}, {{farthest, right, kTop}},
            {{farthest, left, kTop}}}, isLamp ? kLamp : kWall, isLamp});
    };
    addWall(-900, 900, -300, kTop, false);
    addCeiling(-600, kFar, -900, 900, false);
    addWall(-8, 8, 20, 24, true);
    addWall(60, 62, 0, 30, true);
    addWall(-70, -66, 30, 34, true);
    addCeiling(300, 340, -10, 10, true);
    addCeiling(150, 190, 40, 60, true);
    return surfaces;
}

struct PlaceInView {
    double x;
    double y;
};

// The middle of a lamp in pixels.
PlaceInView MiddleOf(const BloomLamps& lamps, const BloomLamp& lamp, const EffectView& view) {
    double right = 0;
    double up = 0;
    double away = 0;
    for (std::size_t corner = 0; corner < lamp.corners; ++corner) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const double side = double(lamps.corners[lamp.firstCorner + corner][axis]) - view.eye[axis];
            right += side * view.right[axis];
            up += side * view.up[axis];
            away += side * view.forward[axis];
        }
    }
    return {view.viewport.width / 2.0 * (1 + right / away / view.tanHalfWidth),
        view.viewport.height / 2.0 * (1 - up / away / view.tanHalfHeight)};
}

// The view turns, looks up and walks slowly. Beside and on every lamp the glow changes without steps or pulses.
void TestSlowViews(Checks& checks) {
    constexpr int kPictures = 120;
    constexpr std::size_t kReach = 10; // Pictures before and after one
    constexpr std::array<double, 3> kDistances{{12, 24, 40}};
    constexpr std::array<PlaceInView, 4> kSides{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    constexpr std::size_t kPerLamp = kDistances.size() * kSides.size() + 1;
    constexpr double kEdge = 60; // Pixels to the edge of the picture, where TestPictureEdge takes over.
    struct Motion {
        const char* name;
        std::function<EffectView(int picture, int size)> view;
    };
    const std::vector<Motion> motions{
        {"a turn", [](int picture, int size) {
            return LookFrom({{0, 0, 0}}, -3 + picture * 0.05, 2, size, size);
        }},
        {"a look up", [](int picture, int size) {
            return LookFrom({{0, 0, 0}}, 0.3, -3 + picture * 0.05, size, size);
        }},
        {"a walk", [](int picture, int size) {
            return LookFrom({{static_cast<float>(picture), 0, 0}}, 0.4, 2, size, size);
        }}};
    const std::vector<Surface> room = LampRoom();
    const BloomLamps lamps = LampsOf(room);
    for (const Motion& motion : motions) {
        for (const int size : {768, 1080}) {
            constexpr double kUnseen = -1;
            std::vector<std::vector<double>> levels(lamps.lamps.size() * kPerLamp, std::vector<double>(kPictures,
                kUnseen));
            smoke_test::InParallel(kPictures, [&](int picture) {
                const EffectView view = motion.view(picture, size);
                const Scene shown = Render(room, view, kBlack);
                const Bloom bloom(shown, shown, lamps, view);
                for (std::size_t lamp = 0; lamp < lamps.lamps.size(); ++lamp) {
                    const PlaceInView middle = MiddleOf(lamps, lamps.lamps[lamp], view);
                    if (std::min(middle.x, middle.y) < kEdge || std::max(middle.x, middle.y) > size - kEdge) {
                        continue;
                    }
                    std::size_t place = lamp * kPerLamp;
                    for (const double distance : kDistances) {
                        for (const PlaceInView& side : kSides) {
                            levels[place++][static_cast<std::size_t>(picture)] =
                                LevelsBetween(bloom, middle.x + side.x * distance, middle.y + side.y * distance);
                        }
                    }
                    levels[place][static_cast<std::size_t>(picture)] =
                        StrongestAround(bloom, view, middle.x, middle.y);
                }
            });
            for (std::size_t lamp = 0; lamp < lamps.lamps.size(); ++lamp) {
                double step = 0;
                double pulse = 0;
                std::size_t seen = 0;
                for (std::size_t place = 0; place < kPerLamp; ++place) {
                    std::vector<double> values = levels[lamp * kPerLamp + place];
                    values.erase(std::remove(values.begin(), values.end(), kUnseen), values.end());
                    step = std::max(step, LargestJump(values, kReach / 2));
                    pulse = std::max(pulse, Roughness(values, kReach));
                    seen = values.size();
                }
                const std::string name = std::string(motion.name) + ", " + std::to_string(size) + " rows, lamp " +
                    std::to_string(lamp) + " in " + std::to_string(seen) + " pictures, ";
                checks.AtMost(name + "levels that a step differs from those around it", step, kMostStep);
                checks.AtMost(name + "levels from the mean of 21 pictures", pulse, kMostStep);
            }
        }
    }
}

// Something hides a lamp by quarters of a pixel. draw(offset) gives the levels at some places beside it. Once they
// fall, they never rise again, and they do not fall by much at once.
void CheckSlide(Checks& checks, const std::string& name, double pixels, double mostStep,
    const std::function<std::vector<double>(double offset)>& draw) {
    constexpr int kParts = 4; // Of a pixel
    constexpr double kMostReturn = 0.5; // Levels
    const int pictures = static_cast<int>(pixels * kParts) + 1;
    std::vector<std::vector<double>> rows(static_cast<std::size_t>(pictures));
    smoke_test::InParallel(pictures, [&](int picture) {
        rows[static_cast<std::size_t>(picture)] = draw(static_cast<double>(picture) / kParts);
    });
    double step = 0;
    double back = 0;
    double least = kLevels;
    double left = 0;
    for (std::size_t place = 0; place < rows[0].size(); ++place) {
        std::vector<double> values;
        for (const std::vector<double>& row : rows) {
            values.push_back(row[place]);
        }
        step = std::max(step, LargestStep(values));
        const auto top = std::max_element(values.begin(), values.end());
        double lowest = *top;
        for (auto value = top; value != values.end(); ++value) {
            lowest = std::min(lowest, *value);
            back = std::max(back, *value - lowest);
        }
        least = std::min(least, *top);
        left = std::max(left, values.back());
    }
    checks.AtLeast(name + ", levels before", least, 0.25);
    checks.AtMost(name + ", levels in the end", left, 0);
    checks.AtMost(name + ", levels for a quarter of a pixel", step, mostStep);
    checks.AtMost(name + ", levels that come back", back, kMostReturn);
}

// A lamp leaves the view.
void TestPictureEdge(Checks& checks) {
    constexpr double kMostEdgeStep = 6; // Levels
    constexpr int kWidth = 512;
    for (const int height : {768, 900, 960, 1080, 1440}) {
        for (const double size : {3.0, 8.0, 40.0}) {
            CheckSlide(checks, std::to_string(height) + " rows, a lamp of " + std::to_string(size) +
                " pixels leaves the view", size + 6, kMostEdgeStep, [&](double offset) {
                const double left = kWidth - size - 3 + offset;
                const double top = height / 2.0 + 0.3;
                FlatScene scene(kWidth, height, Grey(0.1));
                scene.AddLampRectangle(left, top, size, size, kWhite);
                const Scene shown = scene.Shown();
                const Bloom bloom = BloomOf(scene, shown);
                std::vector<double> levels;
                for (const int inside : {1, 5, 15, 30}) {
                    levels.push_back(LevelsAt(bloom, kWidth - inside, static_cast<int>(top)));
                }
                return levels;
            });
        }
    }
}

// Something passes before a lamp, as a part of the world and as a player. The last pixel of a lamp goes the fastest:
// the glow grows quickly with the first light, and a pixel that the lamp shares with something dark counts less.
void TestHalfCovered(Checks& checks) {
    constexpr double kMostCoverStep = 24; // Levels
    constexpr int kWidth = 512;
    for (const int height : {768, 900, 1080, 1440}) {
        for (const double size : {4.0, 10.0, 40.0}) {
            for (const bool isPlayer : {false, true}) {
                CheckSlide(checks, std::to_string(height) + " rows, " + (isPlayer ? "a player" : "a wall") +
                    " covers a lamp of " + std::to_string(size) + " pixels", size + 6, kMostCoverStep,
                    [&](double offset) {
                    const double left = kWidth / 2.0 + 0.4;
                    const double top = height / 2.0 + 0.3;
                    FlatScene scene(kWidth, height, Grey(0.1));
                    scene.AddLampRectangle(left, top, size, size, kWhite);
                    FlatScene covered = scene;
                    covered.CoverRectangle(left - 60, top - 40, 57 + offset, size + 80, Grey(0.05));
                    const Scene free = scene.Shown();
                    const Scene shown = covered.Shown();
                    const Bloom bloom(isPlayer ? free : shown, shown, scene.Lamps(), scene.View());
                    std::vector<double> levels;
                    for (const int beside : {2, 10, 25}) {
                        levels.push_back(LevelsAt(bloom, static_cast<int>(left + size) + beside,
                            static_cast<int>(top)));
                        levels.push_back(LevelsAt(bloom, static_cast<int>(left), static_cast<int>(top) - beside));
                    }
                    return levels;
                });
            }
        }
    }
}

// Smoke and fog before a lamp take a share of its glow and never feed it.
void TestSmokeAndFog(Checks& checks) {
    constexpr int kSize = 768;
    constexpr double kLamp = 30;
    constexpr double kLeft = (kSize - kLamp) / 2;
    constexpr int kBeside = static_cast<int>(kLeft + kLamp) + 6;
    FlatScene scene(kSize, kSize, Grey(0.1));
    scene.AddLampRectangle(kLeft, kLeft, kLamp, kLamp, kWhite);
    const Scene world = scene.Shown();
    const double free = LevelsAt(BloomOf(scene, world), kBeside, kSize / 2);
    double before = free;
    for (const double amount : {0.05, 0.2, 0.4, 0.6, 0.8, 0.95}) {
        constexpr double kSmokeLight = 0.65;
        FlatScene smoked = scene;
        smoked.Colors().AddSmoke(Grey(kSmokeLight), amount);
        const Scene finished = smoked.Shown();
        const double glow = LevelsAt(Bloom(world, finished, scene.Lamps(), scene.View()), kBeside, kSize / 2);
        const std::string name = "smoke that hides " + std::to_string(amount) + ", ";
        checks.AtMost(name + "levels against less smoke", glow, before);
        // The glow grows more slowly than the light of a lamp.
        checks.AtMost(name + "share of the glow", glow / free, 1.25 * (1 - amount));
        before = glow;
    }
    checks.AtMost("levels through thick smoke", before, 0);
    for (const double light : {0.2, 0.6, 1.0}) {
        for (const double share : {0.9, 0.5, 0.2, 0.01}) {
            const Haze haze{Grey(light * (1 - share)), share};
            FlatScene foggy(kSize, kSize, Grey(0.1 * share + haze.light[0]));
            foggy.AddLampRectangle(kLeft, kLeft, kLamp, kLamp, Grey(share + haze.light[0]));
            const Scene shown = foggy.Shown();
            const double glow = LevelsAt(Bloom(shown, shown, foggy.Lamps(), foggy.View(),
                [&](double, double, double) { return haze; }), kBeside, kSize / 2);
            const std::string name = "fog as bright as " + std::to_string(light) + " that lets " +
                std::to_string(share) + " through, share of the glow";
            checks.InRange(name, glow / free, share < 0.02 ? 0 : 0.9 * share, share < 0.02 ? 0 :
                std::min(1.0, 2 * share));
        }
    }
}

// A lamp behind smoke, alone and half hidden by a dark player.
class LampInSmoke {
public:
    static constexpr int kSize = 512;
    static constexpr double kLeft = kSize / 2.0;
    static constexpr double kWall = 0.1;

    LampInSmoke(const Color& lamp, double size) : free_(kSize, kSize, Grey(kWall)), covered_(free_) {
        free_.AddLampRectangle(kLeft, kLeft, size, size, lamp);
        world_ = free_.Shown();
        covered_ = free_;
        covered_.CoverRectangle(kLeft - kPlayerWidth + size / 2, kLeft - size, kPlayerWidth, 3 * size + kPlayerWidth,
            Grey(kPlayer));
    }

    struct View {
        Picture before;
        Picture after;

        // Levels by which the brightest place at the lamp differs from the smoke around it.
        double StandsOut(bool withGlow) const {
            const Picture& picture = withGlow ? after : before;
            const int around = LightAt(picture, kAround, kAround);
            int most = 0;
            for (int row = 0; row < kSize; ++row) {
                for (int column = 0; column < kSize; ++column) {
                    most = std::max(most, std::abs(LightAt(picture, column, row) - around));
                }
            }
            return most;
        }
    };

    View Show(const Color& smoke, double amount, bool isCovered) const {
        FlatScene scene = isCovered ? covered_ : free_;
        scene.Colors().AddSmoke(smoke, amount);
        const Scene finished = scene.Shown();
        return {finished.picture, Bloom(world_, finished, free_.Lamps(), free_.View()).Draw()};
    }

    // Levels that the player changes more with the glow than without it, at the place where that is the most.
    static double PlayerChanges(const View& free, const View& covered) {
        int most = 0;
        for (int row = 0; row < kSize; ++row) {
            for (int column = 0; column < kSize; ++column) {
                const int with = std::abs(LightAt(free.after, column, row) - LightAt(covered.after, column, row));
                const int without = std::abs(LightAt(free.before, column, row) - LightAt(covered.before, column, row));
                most = std::max(most, with - without);
            }
        }
        return most;
    }

private:
    static constexpr double kPlayerWidth = 60;
    static constexpr double kPlayer = 0.05;
    static constexpr int kAround = 8; // A pixel far from the lamp, in both directions.

    static int LightAt(const Picture& picture, int column, int row) {
        const unsigned char* pixel = &picture.bytes[picture.At(column, row)];
        return std::max({pixel[0], pixel[1], pixel[2]});
    }

    FlatScene free_;
    FlatScene covered_;
    Scene world_;
};

struct SmokedLamp {
    const char* name;
    Color color;
};
constexpr SmokedLamp kSmokedLamps[] = {{"a white lamp", {{1, 1, 1}}}, {"a yellow lamp", {{0.98, 0.86, 0.45}}},
    {"a dim grey lamp", {{0.68, 0.68, 0.66}}}, {"a dark lamp", {{0.62, 0.60, 0.52}}}};

// Smoke must not hide a lamp less than without the glow: who walks in front of it would show.
void TestLampsBehindSmoke(Checks& checks) {
    constexpr double kMostShare = 1.25;
    constexpr double kMostLevels = 2;
    for (const SmokedLamp& lamp : kSmokedLamps) {
        for (const double size : {5.0, 30.0, 120.0}) {
            const LampInSmoke scene(lamp.color, size);
            for (const double light : {0.35, 0.61, 0.69}) {
                for (const double through : {0.9, 0.7, 0.5, 0.3, 0.1, 0.03, 0.01}) {
                    const auto free = scene.Show(Grey(light), 1 - through, false);
                    const auto covered = scene.Show(Grey(light), 1 - through, true);
                    const std::string name = std::string(lamp.name) + " of " + std::to_string(size) +
                        " pixels behind smoke of " + std::to_string(light) + " that lets " + std::to_string(through) +
                        " through, ";
                    const double without = free.StandsOut(false);
                    checks.AtMost(name + "levels from the smoke around it", free.StandsOut(true),
                        std::min(without * kMostShare + 1, without + kMostLevels));
                    checks.AtMost(name + "levels that a player changes more",
                        LampInSmoke::PlayerChanges(free, covered), kMostLevels);
                }
            }
        }
    }
}

// While smoke comes, the glow goes little by little.
void TestThinSmoke(Checks& checks) {
    constexpr double kMostSmokeStep = 14; // Levels for one more level of smoke.
    constexpr int kLastLevel = 30;
    for (const SmokedLamp& lamp : kSmokedLamps) {
        for (const double size : {5.0, 30.0, 120.0}) {
            FlatScene scene(LampInSmoke::kSize, LampInSmoke::kSize, Grey(LampInSmoke::kWall));
            scene.AddLampRectangle(LampInSmoke::kLeft, LampInSmoke::kLeft, size, size, lamp.color);
            const Scene world = scene.Shown();
            double before = 0;
            double largest = 0;
            double rise = 0;
            for (int level = 0; level <= kLastLevel; ++level) {
                FlatScene smoked = scene;
                smoked.Colors().AddSmoke(Grey(0.65), level / kLevels);
                const Scene finished = smoked.Shown();
                const Bloom bloom(world, finished, scene.Lamps(), scene.View());
                const double glow = LevelsAt(bloom, static_cast<int>(LampInSmoke::kLeft + size / 2),
                    static_cast<int>(LampInSmoke::kLeft + size / 2));
                if (level > 0) {
                    largest = std::max(largest, before - glow);
                    rise = std::max(rise, glow - before);
                }
                before = glow;
            }
            const std::string name = std::string(lamp.name) + " of " + std::to_string(size) + " pixels, ";
            checks.AtMost(name + "largest step", largest, kMostSmokeStep);
            checks.AtMost(name + "levels that more smoke adds", rise, 0);
            checks.AtMost(name + "levels at the end", before, 0);
        }
    }
}

// Deep inside a lamp the glow looks at a quarter of the depths. It must look as with all of them, over plain and
// striped lamps and while something passes before them.
void TestLargeLamps(Checks& checks) {
    constexpr int kWidth = 640;
    constexpr int kSteps = 12;
    struct Pattern {
        const char* name;
        double across; // Pixels from one dark line to the next.
        double down;
    };
    const auto draw = [&](int height, const Pattern& pattern, double offset, bool isCovered) {
        constexpr double kLeft = 120.4;
        constexpr double kSize = 400;
        const double top = height / 2.0 - 150.3;
        FlatScene scene(kWidth, height, Grey(0.1));
        scene.AddLampRectangle(kLeft, top, kSize, kSize * 0.75, kWhite);
        for (double x = offset; pattern.across > 0 && x < kSize - pattern.across / 2; x += pattern.across) {
            scene.Colors().FillRectangle(kLeft + x, top, pattern.across / 2, kSize * 0.75, Grey(0.65));
        }
        for (double y = offset; pattern.down > 0 && y < kSize * 0.75 - pattern.down / 2; y += pattern.down) {
            scene.Colors().FillRectangle(kLeft, top + y, kSize, pattern.down / 2, Grey(0.65));
        }
        if (isCovered) {
            scene.CoverRectangle(kLeft + 90 + offset, top - 40, 35, 420, Grey(0.05));
            scene.CoverRectangle(kLeft + 250 + offset, top + 60, 3.3, 420, Grey(0.05));
        }
        return scene;
    };
    for (const int height : {768, 1080, 2160}) {
        const double texel = height / 680.0;
        for (const Pattern& pattern : {Pattern{"even", 0, 0}, Pattern{"lines of a texel", texel, 0},
            Pattern{"lines of two texels", 0, 2 * texel}, Pattern{"lines of three texels", 3 * texel, 0},
            Pattern{"a net of two texels", 2 * texel, 2 * texel}, Pattern{"a net of seven pixels", 7, 7}}) {
            for (const bool isCovered : {false, true}) {
                std::vector<double> differences(kSteps);
                smoke_test::InParallel(kSteps, [&](int step) {
                    const FlatScene scene = draw(height, pattern, step * 0.27, isCovered);
                    const Scene shown = scene.Shown();
                    bloom_test::Constants everyDepth;
                    everyDepth.deep = std::numeric_limits<double>::infinity();
                    const Bloom few(shown, shown, scene.Lamps(), scene.View());
                    const Bloom all(shown, shown, scene.Lamps(), scene.View(), {}, everyDepth);
                    for (int row = 4; row < height; row += 16) {
                        for (int column = 4; column < kWidth; column += 16) {
                            differences[static_cast<std::size_t>(step)] = std::max(
                                differences[static_cast<std::size_t>(step)],
                                std::fabs(LevelsAt(few, column, row) - LevelsAt(all, column, row)));
                        }
                    }
                });
                checks.AtMost(std::to_string(height) + " rows, " + pattern.name + (isCovered ? ", covered" : "") +
                    ", levels", *std::max_element(differences.begin(), differences.end()), kMostStep);
            }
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
        FlatScene scene(shape.width, shape.height, Grey(0.2));
        scene.AddLampCircle(shape.width / 2.0, shape.height / 2.0, shape.height / 100.0 + 3, kWhite);
        const Scene shown = scene.Shown();
        const Bloom bloom = BloomOf(scene, shown);
        bool usable = true;
        for (int level = 0; level < Bloom::kLevels; ++level) {
            usable &= bloom.Level(level).Columns() >= 1 && bloom.Level(level).Rows() >= 1;
        }
        const std::string name = std::to_string(shape.width) + "x" + std::to_string(shape.height);
        checks.True(name + ", every level has a texel", usable);
        checks.InRange(name + ", levels in the middle of the lamp",
            LevelsAt(bloom, shape.width / 2, shape.height / 2), 0.0, kMost);
    }
}

// Nothing gets darker, and no pixel takes more than the allowed share of the way to white.
void TestLimits(Checks& checks) {
    constexpr int kPictures = 24;
    constexpr int kWidth = 800;
    constexpr int kHeight = 600;
    std::vector<double> mostAdded(kPictures);
    std::vector<int> darker(kPictures);
    std::vector<int> brighter(kPictures);
    smoke_test::InParallel(kPictures, [&](int index) {
        Random random(static_cast<std::uint64_t>(index) + 100);
        FlatScene scene(kWidth, kHeight, Grey(random.Between(0, 0.5)));
        for (int shape = 0; shape < 40; ++shape) {
            const bool isLamp = random.Below(2) != 0;
            const double light = isLamp ? random.Between(0.7, 1) : random.Between(0, 1);
            const Color color{{light, light * random.Between(0.8, 1), light * random.Between(0.5, 1)}};
            const double width = random.Below(4) ? random.Between(1, 30) : random.Between(30, 250);
            const double height = width * random.Between(0.1, 2);
            const double left = random.Between(0, kWidth);
            const double top = random.Between(0, kHeight);
            if (isLamp) {
                scene.AddLampRectangle(left, top, width, height, color);
            } else {
                scene.CoverRectangle(left, top, width, height, color);
            }
        }
        const Scene shown = scene.Shown();
        const std::vector<unsigned char>& before = shown.picture.bytes;
        const Picture after = BloomOf(scene, shown).Draw();
        const std::size_t picture = static_cast<std::size_t>(index);
        for (std::size_t offset = 0; offset < before.size(); ++offset) {
            const double share = kMost * (1 - before[offset] / kLevels);
            mostAdded[picture] = std::max(mostAdded[picture], after.bytes[offset] - before[offset] - share);
            darker[picture] += after.bytes[offset] < before[offset];
            brighter[picture] += after.bytes[offset] > before[offset];
        }
    });
    checks.AtMost("levels above the allowed share of the way to white",
        *std::max_element(mostAdded.begin(), mostAdded.end()), 1);
    checks.AtMost("darker values", *std::max_element(darker.begin(), darker.end()), 0);
    checks.AtLeast("brighter values", *std::min_element(brighter.begin(), brighter.end()), 1000);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"unchanged", TestUnchanged},
        {"energy", TestEnergy},
        {"size", TestSize},
        {"moving-lamps", TestMovingLamps},
        {"slow-views", TestSlowViews},
        {"picture-edge", TestPictureEdge},
        {"half-covered", TestHalfCovered},
        {"smoke-and-fog", TestSmokeAndFog},
        {"lamps-behind-smoke", TestLampsBehindSmoke},
        {"thin-smoke", TestThinSmoke},
        {"large-lamps", TestLargeLamps},
        {"sizes", TestSizes},
        {"limits", TestLimits},
    });
}
