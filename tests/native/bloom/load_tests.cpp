// What the lamps of a view may cost: maps made to do harm get a limit, and lamps fade because of it without a jump.

#include "bloom_lamps.h"
#include "check.h"
#include "flat_scene.h"
#include "random.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace cse::bloom;
using cse::render::EffectView;
using smoke_test::Checks;

constexpr double kPi = 3.14159265358979323846;
constexpr int kWidth = 1920;
constexpr int kHeight = 1080;
constexpr double kMostPictures = 2.5 * 4 / 3; // What all lamps may cover, times the texels of the small picture.
constexpr double kMostCuts = 12288.0 * 4 / 3; // The squares of the corners of the lamps that are drawn.

// Lamps that carry their number as their color, so that a test finds them among the triangles.
class Lamps {
public:
    // Straight before an eye at the origin that looks along x.
    void AddPolygon(float depth, float right, float up, float radius, std::size_t corners) {
        std::vector<Place> places;
        for (std::size_t corner = 0; corner < corners; ++corner) {
            const double angle = 2 * kPi * (static_cast<double>(corner) + 0.5) / static_cast<double>(corners);
            places.push_back({depth, -right - radius * static_cast<float>(std::sin(angle)),
                up + radius * static_cast<float>(std::cos(angle))});
        }
        all_.AddLatePolygon(places.data(), places.size(), {static_cast<float>(all_.lamps.size()), 0, 0});
    }
    // Covers the whole view.
    void AddWall(float depth) {
        AddPolygon(depth, 0, 0, depth * 4, 4);
    }

    const BloomLamps& All() const {
        return all_;
    }

    // Whether the view shows a lamp if there is no other.
    bool IsSeen(std::size_t index, float forward) const;

private:
    BloomLamps all_;
};

struct Drawn {
    std::vector<double> lights; // Of each lamp, from 0 to 1.
    double pictures = 0;
    LampTriangles triangles;

    std::size_t Lit() const {
        return static_cast<std::size_t>(std::count_if(lights.begin(), lights.end(), [](double light) {
            return light > 0;
        }));
    }
};

EffectView ViewFrom(float forward) {
    EffectView view = bloom_test::StraightView(kWidth, kHeight);
    view.eye[0] = forward;
    return view;
}

bool Lamps::IsSeen(std::size_t index, float forward) const {
    BloomLamps alone;
    const BloomLamp& lamp = all_.lamps[index];
    alone.AddLatePolygon(all_.corners.data() + lamp.firstCorner, lamp.corners, lamp.most);
    const EffectView view = ViewFrom(forward);
    return !MakeLampTriangles(alone, view, GridOf(view.viewport)).vertices.empty();
}

Drawn Draw(const Lamps& lamps, float forward = 0) {
    const EffectView view = ViewFrom(forward);
    Drawn drawn;
    drawn.triangles = MakeLampTriangles(lamps.All(), view, GridOf(view.viewport));
    drawn.lights.resize(lamps.All().lamps.size());
    const std::vector<LampVertex>& vertices = drawn.triangles.vertices;
    for (std::size_t index = 0; index + 2 < vertices.size(); index += 3) {
        const LampVertex& a = vertices[index];
        const LampVertex& b = vertices[index + 1];
        const LampVertex& c = vertices[index + 2];
        constexpr double kClipSpace = 4; // The area of the whole picture there.
        drawn.pictures += std::fabs((static_cast<double>(b.position[0]) - a.position[0]) *
            (static_cast<double>(c.position[1]) - a.position[1]) -
            (static_cast<double>(b.position[1]) - a.position[1]) *
            (static_cast<double>(c.position[0]) - a.position[0])) / 2 / kClipSpace;
        drawn.lights[static_cast<std::size_t>(a.most[0])] = a.plane[3];
    }
    return drawn;
}

// The lamps of a usual view, and two that fill it, keep all of their light.
void Usual(Checks& checks) {
    Lamps lamps;
    lamps.AddWall(100);
    lamps.AddWall(3000);
    for (int index = 0; index < 100; ++index) {
        lamps.AddPolygon(500.0f + 20.0f * static_cast<float>(index), static_cast<float>(index % 10) * 40 - 200,
            static_cast<float>(index / 10) * 30 - 150, 10, 4);
    }
    const Drawn drawn = Draw(lamps);
    checks.True("nothing fades", drawn.triangles.areAllLit);
    checks.True("every lamp has all of its light", std::all_of(drawn.lights.begin(), drawn.lights.end(),
        [](double light) {
            return light == 1;
        }));
}

void Area(Checks& checks) {
    const auto check = [&](const std::string& name, const Lamps& lamps) {
        const Drawn drawn = Draw(lamps);
        checks.True(name + " are too much", !drawn.triangles.areAllLit);
        checks.AtMost(name + ", pictures", drawn.pictures, kMostPictures * 1.001);
        checks.AtMost(name + ", load", drawn.triangles.load, 4.0 / 3 * 1.001);
    };
    for (const int count : {3, 4, 5, 16, 128, 2048}) {
        for (const float distance : {0.0f, 0.1f, 5.0f, 200.0f}) {
            Lamps lamps;
            for (int index = 0; index < count; ++index) {
                lamps.AddWall(100 + distance * static_cast<float>(index));
            }
            check(std::to_string(count) + " walls " + std::to_string(static_cast<int>(distance)) + " apart", lamps);
        }
    }
    Lamps small;
    for (int index = 0; index < 2048; ++index) {
        small.AddPolygon(600.0f + static_cast<float>(index), static_cast<float>(index % 64) * 12 - 380,
            static_cast<float>(index / 64) * 20 - 320, 60, 4);
    }
    check("many small lamps", small);
    Lamps wallAndMany;
    wallAndMany.AddWall(3000);
    for (int index = 0; index < 1000; ++index) {
        wallAndMany.AddPolygon(200, static_cast<float>(index % 40) * 5 - 100, static_cast<float>(index / 40) * 8 - 100,
            20, 4);
    }
    check("lamps before a wall", wallAndMany);
}

void Corners(Checks& checks) {
    for (const std::size_t corners : {8, 16, 64}) {
        Lamps lamps;
        const int count = static_cast<int>(kMostCuts * 4 / static_cast<double>(corners * corners));
        for (int index = 0; index < count; ++index) {
            const float depth = 1000 * std::pow(8.0f, static_cast<float>(index) / static_cast<float>(count));
            lamps.AddPolygon(depth, static_cast<float>(index % 32) * 30 - 480,
                static_cast<float>(index / 32 % 20) * 30 - 300, 24, corners);
        }
        const Drawn drawn = Draw(lamps);
        const std::string name = "lamps with " + std::to_string(corners) + " corners";
        checks.AtLeast(name + " that are drawn", static_cast<double>(drawn.Lit()), 1);
        checks.AtMost(name + ", squares of the corners", static_cast<double>(drawn.Lit() * corners * corners),
            kMostCuts * 1.001);
    }
}

// The nearest lamps hide the others, so they keep their light, also when the next ones are close behind them.
void Order(Checks& checks) {
    for (const int count : {4, 16, 128}) {
        Lamps close;
        for (int index = 0; index < count; ++index) {
            close.AddWall(100 + 5 * static_cast<float>(index));
        }
        checks.AtLeast("the nearest of " + std::to_string(count) + " lamps close to each other", Draw(close).lights[0],
            0.5);
    }
    Lamps lamps;
    for (int index = 0; index < 20; ++index) {
        lamps.AddWall(4000 / std::pow(1.2f, static_cast<float>(index)));
    }
    const Drawn drawn = Draw(lamps);
    checks.AtLeast("the light of the nearest lamp", drawn.lights.back(), 1);
    checks.AtMost("the light of the farthest one", drawn.lights.front(), 0);
    checks.True("no lamp has more light than one before it", std::is_sorted(drawn.lights.begin(), drawn.lights.end()));
}

// A lamp has to fade over many pictures, whether the eye or a lamp moves.
void Moving(Checks& checks) {
    constexpr double kMostChange = 0.05;
    const auto largest = [](const Lamps& lamps, const Drawn& before, const Drawn& now, float forward) {
        double change = 0;
        for (std::size_t index = 0; index < before.lights.size(); ++index) {
            const double own = std::fabs(now.lights[index] - before.lights[index]);
            // A lamp may leave the view with its whole light.
            if (own > change && (now.lights[index] > 0 || lamps.IsSeen(index, forward))) {
                change = own;
            }
        }
        return change;
    };

    Lamps row;
    for (int index = 0; index < 120; ++index) {
        // Each leaves the view at its edge before the eye gets there.
        row.AddPolygon(300 + 20.0f * static_cast<float>(index), index % 2 ? 160.0f : -160.0f, 0, 140, 4);
    }
    double change = 0;
    double most = 0;
    bool isTooMuch = false;
    Drawn before = Draw(row);
    for (float forward = 0.5f; forward < 1500; forward += 0.5f) {
        Drawn now = Draw(row, forward);
        change = std::max(change, largest(row, before, now, forward));
        most = std::max(most, now.pictures);
        isTooMuch = isTooMuch || !now.triangles.areAllLit;
        before = std::move(now);
    }
    checks.True("a row of lamps is too much", isTooMuch);
    checks.AtMost("change of a lamp in a step along the row", change, kMostChange);
    checks.AtMost("pictures along the row", most, kMostPictures * 1.001);

    // One more lamp comes from afar.
    const auto withComing = [](float depth) {
        Lamps lamps;
        for (const float wall : {100.0f, 130.0f, 170.0f}) {
            lamps.AddWall(wall);
        }
        lamps.AddWall(depth);
        return lamps;
    };
    change = 0;
    before = Draw(withComing(4000));
    for (float depth = 4000; depth > 20; depth *= 0.998f) {
        const Lamps lamps = withComing(depth);
        Drawn now = Draw(lamps);
        change = std::max(change, largest(lamps, before, now, 0));
        before = std::move(now);
    }
    checks.AtMost("change of a lamp while another one comes", change, kMostChange);
}

// The parts of the scene with lamps hold every pixel that is read for a lamp, once, and little more.
void Parts(Checks& checks) {
    constexpr int kViews = 60;
    constexpr double kReadTexels = 0.25; // From the middle of a texel to where it reads the scene,
    constexpr double kReadPixels = 1.5;  // and from there to the farthest pixel that the read mixes in.
    constexpr double kMostOfSmallLamp = 0.05;
    smoke_test::Random random(77);
    int missed = 0;
    int twice = 0;
    int read = 0;
    for (int index = 0; index < kViews; ++index) {
        BloomLamps lamps;
        for (int lamp = 0; lamp < 6; ++lamp) {
            // Some reach behind the eye.
            const Place middle{{static_cast<float>(random.Between(-40, 900)), static_cast<float>(
                random.Between(-400, 400)), static_cast<float>(random.Between(-250, 250))}};
            const float wide = static_cast<float>(random.Between(2, 60));
            const float high = static_cast<float>(random.Between(2, 60));
            if (lamp == 0) {
                lamps.AddDisc(middle, wide / 4, {{1, 1, 1}});
            } else if (lamp % 2 == 0) {
                // On a ceiling or a floor.
                const float turn = middle[2] > 0 ? 1.0f : -1.0f;
                const Place corners[] = {{{middle[0] - wide, middle[1] - turn * high, middle[2]}},
                    {{middle[0] - wide, middle[1] + turn * high, middle[2]}},
                    {{middle[0] + wide, middle[1] + turn * high, middle[2]}},
                    {{middle[0] + wide, middle[1] - turn * high, middle[2]}}};
                lamps.AddPolygon(corners, std::size(corners));
            } else {
                const Place corners[] = {{{middle[0], middle[1] + wide, middle[2] + high}},
                    {{middle[0], middle[1] - wide, middle[2] + high}},
                    {{middle[0], middle[1] - wide, middle[2] - high}},
                    {{middle[0], middle[1] + wide, middle[2] - high}}};
                lamps.AddPolygon(corners, std::size(corners));
            }
        }
        EffectView view = ViewFrom(0);
        view.viewport = {index % 7, index % 5, kWidth - 3 * index, kHeight - 7 * index};
        const LampGrid grid = GridOf(view.viewport);
        std::vector<int> held(static_cast<std::size_t>(view.viewport.width) * view.viewport.height);
        for (const cse::render::EffectViewport& part : PartsWithLamps(lamps, view, grid)) {
            for (int y = part.y; y < part.y + part.height; ++y) {
                for (int x = part.x; x < part.x + part.width; ++x) {
                    ++held.at(static_cast<std::size_t>(y - view.viewport.y) * view.viewport.width + x -
                        view.viewport.x);
                }
            }
        }
        twice += static_cast<int>(std::count_if(held.begin(), held.end(), [](int count) {
            return count > 1;
        }));
        const LampTriangles triangles = MakeLampTriangles(lamps, view, grid);
        const auto texelOf = [&](const LampVertex& vertex, int axis) {
            return axis == 0 ? (vertex.position[0] + 1.0) / 2 * grid.columns :
                (1.0 - vertex.position[1]) / 2 * grid.rows;
        };
        for (std::size_t first = 0; first + 2 < triangles.vertices.size(); first += 3) {
            const LampVertex* corners = &triangles.vertices[first];
            const auto side = [&](int from, double x, double y) {
                const LampVertex& a = corners[from];
                const LampVertex& b = corners[(from + 1) % 3];
                return (texelOf(b, 0) - texelOf(a, 0)) * (y - texelOf(a, 1)) -
                    (texelOf(b, 1) - texelOf(a, 1)) * (x - texelOf(a, 0));
            };
            const auto range = [&](int axis) {
                return std::minmax({texelOf(corners[0], axis), texelOf(corners[1], axis), texelOf(corners[2], axis)});
            };
            const auto columns = range(0);
            const auto rows = range(1);
            for (int row = static_cast<int>(rows.first); row < std::min(rows.second, double(grid.rows)); ++row) {
                for (int column = static_cast<int>(columns.first); column < std::min(columns.second,
                    double(grid.columns)); ++column) {
                    const double x = column + 0.5;
                    const double y = row + 0.5;
                    if (side(0, x, y) < 0 || side(1, x, y) < 0 || side(2, x, y) < 0) {
                        continue;
                    }
                    ++read;
                    const double around = kReadTexels * grid.pixels + kReadPixels;
                    for (const double right : {-around, around}) {
                        for (const double down : {-around, around}) {
                            const int pixelX = std::clamp(static_cast<int>(std::floor(x * grid.pixels + right)), 0,
                                view.viewport.width - 1);
                            const int pixelY = std::clamp(static_cast<int>(std::floor(y * grid.pixels + down)), 0,
                                view.viewport.height - 1);
                            missed += held[static_cast<std::size_t>(pixelY) * view.viewport.width + pixelX] == 0;
                        }
                    }
                }
            }
        }
    }
    checks.True("the lamps have texels", read > 10000);
    checks.True("no part misses a pixel", missed == 0);
    checks.True("no two parts share a pixel", twice == 0);

    Lamps small;
    small.AddPolygon(500, 3, 5, 6, 4);
    const EffectView view = ViewFrom(0);
    double area = 0;
    for (const cse::render::EffectViewport& part : PartsWithLamps(small.All(), view, GridOf(view.viewport))) {
        area += double(part.width) * part.height / (double(kWidth) * kHeight);
    }
    checks.True("a small lamp has a part", area > 0);
    checks.AtMost("the part of a small lamp", area, kMostOfSmallLamp);
    small = {};
    small.AddPolygon(500, 3000, 5, 6, 4);
    checks.True("a lamp beside the view has none",
        PartsWithLamps(small.All(), view, GridOf(view.viewport)).empty());
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"usual", Usual},
        {"area", Area},
        {"corners", Corners},
        {"order", Order},
        {"moving", Moving},
        {"parts", Parts},
    });
}
