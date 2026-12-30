// What the lamps of a view may cost: maps made to do harm get a limit, and lamps fade because of it without a jump.

#include "bloom_lamps.h"
#include "check.h"
#include "flat_scene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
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

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"usual", Usual},
        {"area", Area},
        {"corners", Corners},
        {"order", Order},
        {"moving", Moving},
    });
}
