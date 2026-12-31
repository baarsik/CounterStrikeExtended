// What the lamps of a view may cost: maps made to do harm get a limit, and lamps fade because of it without a jump.

#include "bloom_lamps.h"
#include "check.h"
#include "flat_scene.h"
#include "hostile_maps.h"
#include "random.h"
#include "walk_scene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace {

using namespace bloom_test;
using cse::bloom::LampVertex;
using smoke_test::Checks;

constexpr double kDegree = 3.14159265358979323846 / 180;
constexpr int kWidth = 1920;
constexpr int kHeight = 1080;
constexpr double kMostWork = 10.0 / 3 * 1.001;
constexpr double kMostLevels = 2.5; // That a pixel may change from one picture to the next.
constexpr double kTurn = 0.05;      // Degrees from one picture to the next.
constexpr float kStep = 2.5f;       // Units: 250 in a second with 100 pictures.

void AddWall(LampSet& lamps, float depth) {
    lamps.AddRound({depth, 0, 0}, {-1, 0, 0}, depth * 4, 4);
}

EffectView LookAhead(const Place& eye = {}, double yaw = 0, double pitch = 0) {
    return LookFrom(eye, yaw, pitch, kWidth, kHeight);
}

// As the first picture of a map.
Drawn DrawOnce(const LampSet& lamps, const EffectView& view = LookAhead()) {
    LampLights lights;
    return DrawLamps(lamps, view, lights);
}

std::size_t LampsWithAllLight(const Drawn& drawn) {
    return static_cast<std::size_t>(std::count(drawn.lights.begin(), drawn.lights.end(), 1.0));
}

// The lamps of a usual view, and two that fill it, keep all of their light.
void Usual(Checks& checks) {
    LampSet lamps;
    AddWall(lamps, 100);
    AddWall(lamps, 3000);
    for (int index = 0; index < 100; ++index) {
        lamps.AddRound({500.0f + 20.0f * static_cast<float>(index), static_cast<float>(index % 10) * 40 - 200,
            static_cast<float>(index / 10) * 30 - 150}, {-1, 0, 0}, 10, 4);
    }
    const Drawn drawn = DrawOnce(lamps);
    checks.True("nothing fades", drawn.triangles.areAllLit);
    checks.True("every lamp has all of its light", LampsWithAllLight(drawn) == lamps.Count());
}

void Area(Checks& checks) {
    const auto check = [&](const std::string& name, const LampSet& lamps) {
        const Drawn drawn = DrawOnce(lamps);
        checks.True(name + " are too much", !drawn.triangles.areAllLit);
        checks.InRange(name + ", work", drawn.work, 0.05, kMostWork);
        checks.AtLeast(name + ", work that the renderer counts", drawn.triangles.work, drawn.work * 0.999);
    };
    for (const int count : {4, 5, 16, 128, 1024}) {
        for (const float distance : {0.0f, 0.1f, 5.0f, 200.0f}) {
            LampSet lamps;
            for (int index = 0; index < count; ++index) {
                AddWall(lamps, 100 + distance * static_cast<float>(index));
            }
            check(std::to_string(count) + " walls " + std::to_string(static_cast<int>(distance)) + " apart", lamps);
        }
    }
    LampSet small;
    for (int index = 0; index < 1024; ++index) {
        small.AddRound({600.0f + static_cast<float>(index), static_cast<float>(index % 32) * 24 - 380,
            static_cast<float>(index / 32) * 20 - 320}, {-1, 0, 0}, 60, 4);
    }
    check("many small lamps", small);
    LampSet strips;
    for (int index = 0; index < 1024; ++index) {
        const float height = static_cast<float>(index % 128) * 2 - 128;
        strips.Add({{200, 400, height}, {200, 400, height + 2}, {200, -400, height + 2}, {200, -400, height}});
    }
    check("strips that are all edge", strips);
}

// The nearest lamps hide the others, so they keep their light. Of lamps in one place always the same ones do.
void Order(Checks& checks) {
    LampSet row;
    for (int index = 0; index < 20; ++index) {
        AddWall(row, 4000 / std::pow(1.2f, static_cast<float>(index)));
    }
    const Drawn drawn = DrawOnce(row);
    checks.True("the nearest lamp has all of its light", drawn.lights.back() == 1);
    checks.True("the farthest one has none", drawn.lights.front() == 0);
    checks.True("no lamp has more light than one before it", std::is_sorted(drawn.lights.begin(), drawn.lights.end()));

    for (const int count : {4, 16, 128, 1024}) {
        LampSet close;
        for (int index = 0; index < count; ++index) {
            AddWall(close, 100);
        }
        const Drawn first = DrawOnce(close);
        const std::string name = "of " + std::to_string(count) + " walls at one distance";
        checks.True(name + " the first two have all of their light", first.lights[0] == 1 && first.lights[1] == 1);
        LampLights lights;
        bool isSteady = true;
        for (int picture = 0; picture < 100; ++picture) {
            const EffectView view = LookAhead({0, 0, 0}, 0.1 * picture, 0.05 * picture);
            isSteady = isSteady && DrawLamps(close, view, lights).lights == first.lights;
        }
        checks.True(name + " the same ones have light while the view turns", isSteady);
    }

    // They cover little, so nothing has to fade, however many corners they have.
    struct Case {
        int count;
        std::size_t corners;
    };
    for (const Case test : {Case{8, 48}, Case{24, 32}, Case{8, 64}, Case{256, 64}, Case{1000, 4}}) {
        LampSet round;
        for (int index = 0; index < test.count; ++index) {
            round.AddRound({800.0f + 2.0f * static_cast<float>(index % 8), static_cast<float>(index % 40) * 30 - 600,
                static_cast<float>(index / 40) * 30 - 300}, {-1, 0, 0}, 7, test.corners);
        }
        checks.True(std::to_string(test.count) + " lamps with " + std::to_string(test.corners) +
            " corners at nearly the same distance have all of their light",
            LampsWithAllLight(DrawOnce(round)) == round.Count());
    }
}

void CheckChange(Checks& checks, const std::string& name, const Change& change) {
    checks.AtMost(name + ", levels from picture to picture", change.levels, kMostLevels);
    checks.AtMost(name + ", work", change.mostWork, kMostWork);
}

// A lamp in sight while others behind something come into the view all at once.
void Entering(Checks& checks) {
    constexpr int kPictures = 300;
    struct Case {
        std::size_t corners;
        int there;
        int entering;
        float radius;
    };
    for (const Case test : {Case{4, 740, 100, 2}, Case{16, 47, 8, 2}, Case{32, 11, 4, 2}, Case{64, 2, 2, 2},
            Case{4, 2, 200, 150}, Case{8, 2, 400, 150}, Case{4, 300, 700, 40}}) {
        LampSet lamps;
        lamps.AddRound({2000, 0, 0}, {-1, 0, 0}, 300, 4);
        for (int index = 0; index < test.there; ++index) {
            lamps.AddRound({900 + 0.1f * static_cast<float>(index), static_cast<float>(index % 20) * 20 - 200,
                static_cast<float>(index / 20 % 20) * 20 - 200}, {-1, 0, 0}, test.radius, test.corners);
        }
        for (int index = 0; index < test.entering; ++index) {
            lamps.AddRound({500 + 0.1f * static_cast<float>(index), -690 - test.radius,
                static_cast<float>(index % 40) * 10 - 200}, {-1, 0, 0}, test.radius, test.corners);
        }
        for (const double turn : {-kTurn, -2 * kTurn}) {
            const Change change = LargestChange(lamps, kPictures, [turn](int picture) {
                return LookAhead({0, 0, 0}, turn * picture);
            });
            CheckChange(checks, std::to_string(test.entering) + " lamps of " + std::to_string(test.corners) +
                " corners and " + std::to_string(static_cast<int>(test.radius)) + " units enter", change);
        }
    }

    // Two rows of round lamps along the way, and one at its end.
    for (const std::size_t corners : {16, 24, 32}) {
        LampSet hall;
        hall.AddRound({4000, 0, 0}, {-1, 0, 0}, 300, 4);
        for (int index = 0; index < 80; ++index) {
            hall.AddRound({300 + 70 * static_cast<float>(index / 2), index % 2 ? 300.0f : -300.0f, 150}, {-1, 0, 0},
                16, corners);
        }
        const std::string name = "a hall with lamps of " + std::to_string(corners) + " corners";
        CheckChange(checks, name + ", walking", LargestChange(hall, 1200, [](int picture) {
            return LookAhead({kStep * static_cast<float>(picture), 0, 0});
        }));
        CheckChange(checks, name + ", turning", LargestChange(hall, kPictures, [&](int picture) {
            return LookAhead({}, 0.2 * (picture - kPictures / 2));
        }));
    }

    // The eye rises through the height of a ceiling.
    LampSet ceiling;
    ceiling.AddRound({3000, 0, 0}, {-1, 0, 0}, 300, 4);
    for (int index = 0; index < 900; ++index) {
        ceiling.AddRound({300 + static_cast<float>(index / 30) * 60, static_cast<float>(index % 30) * 20 - 300, 0},
            {0, 0, 1}, 7, 4);
    }
    CheckChange(checks, "a floor of 900 panels", LargestChange(ceiling, 400, [](int picture) {
        return LookAhead({0, 0, 0.5f * static_cast<float>(picture - 200)});
    }));
}

// A lamp has to fade over many pictures in every map, however the eye moves.
void Moving(Checks& checks) {
    constexpr int kMaps = 12; // Of each kind.
    constexpr int kPictures = 300;
    struct Way {
        const char* name;
        std::function<EffectView(int, double, const Place&)> viewOf; // The yaw and the place are those of the map.
    };
    const std::vector<Way> ways{
        {"turning", [](int picture, double yaw, const Place& eye) {
            return LookAhead(eye, yaw + kTurn * picture);
        }},
        {"turning with a zoom", [](int picture, double yaw, const Place& eye) {
            constexpr double kZoom = 0.36;
            EffectView view = LookAhead(eye, yaw * kZoom - kTurn * picture);
            view.tanHalfWidth *= static_cast<float>(kZoom);
            view.tanHalfHeight *= static_cast<float>(kZoom);
            return view;
        }},
        {"walking", [](int picture, double, const Place& eye) {
            return LookAhead({kStep * static_cast<float>(picture), eye[1], eye[2]});
        }},
        {"walking and turning", [](int picture, double yaw, const Place& eye) {
            return LookAhead({kStep * static_cast<float>(picture), eye[1], eye[2]}, yaw - kTurn * picture, 3);
        }},
        {"walking back", [](int picture, double yaw, const Place& eye) {
            constexpr float kBackFrom = 200;
            const float away = kBackFrom - kStep * static_cast<float>(picture);
            return LookAhead({away * static_cast<float>(std::cos(yaw * kDegree)),
                eye[1] + away * static_cast<float>(std::sin(yaw * kDegree)), eye[2]}, yaw);
        }},
    };
    int faded = 0;
    for (std::size_t kind = 0; kind < kHostileKinds.size(); ++kind) {
        std::vector<Change> worst(ways.size());
        std::vector<int> worstMap(ways.size());
        std::mutex guard;
        smoke_test::InParallel(kMaps, [&](int map) {
            const LampSet lamps = MakeHostileMap(static_cast<HostileKind>(kind), static_cast<unsigned>(map));
            const double yaw = (map * 37 % 81) - 40.0;
            const Place eye{0, static_cast<float>(map * 13 % 41) - 20, static_cast<float>(map * 29 % 41) - 20};
            for (std::size_t way = 0; way < ways.size(); ++way) {
                const Change change = LargestChange(lamps, kPictures, [&](int picture) {
                    return ways[way].viewOf(picture, yaw, eye);
                });
                const std::lock_guard<std::mutex> lock(guard);
                faded += change.hasFaded ? 1 : 0;
                const double mostWork = std::max(worst[way].mostWork, change.mostWork);
                if (change.levels > worst[way].levels) {
                    worst[way] = change;
                    worstMap[way] = map;
                }
                worst[way].mostWork = mostWork;
            }
        });
        for (std::size_t way = 0; way < ways.size(); ++way) {
            const Change& change = worst[way];
            if (change.levels > kMostLevels) {
                std::printf("map %d, lamp %zu, picture %d: %.3f to %.3f of its light\n", worstMap[way], change.lamp,
                    change.picture, change.before, change.after);
            }
            CheckChange(checks, std::string(kHostileKinds[kind]) + ", " + ways[way].name, change);
        }
    }
    checks.AtLeast("ways on which lamps fade", faded, 100);
}

// What the parts of the scene with lamps hold of the pixels that are read for the lamps of some views.
struct PartsHeld {
    int read = 0; // Texels
    int missed = 0;
    int twice = 0;
};

// triangles are those that are drawn of the lamps.
void CheckParts(const BloomLamps& lamps, const LampTriangles& triangles, const EffectView& view, PartsHeld& held) {
    constexpr double kReadTexels = 0.25; // From the middle of a texel to where it reads the scene,
    constexpr double kReadPixels = 1.5;  // and from there to the farthest pixel that the read mixes in.
    const cse::bloom::LampGrid grid = cse::bloom::GridOf(view.viewport);
    const int width = view.viewport.width;
    const int height = view.viewport.height;
    std::vector<unsigned char> parts(static_cast<std::size_t>(width) * height);
    for (const cse::render::EffectViewport& part : PartsWithLamps(lamps, view, grid)) {
        for (int y = part.y; y < part.y + part.height; ++y) {
            for (int x = part.x; x < part.x + part.width; ++x) {
                ++parts.at(static_cast<std::size_t>(y - view.viewport.y) * width + x - view.viewport.x);
            }
        }
    }
    held.twice += static_cast<int>(std::count_if(parts.begin(), parts.end(), [](unsigned char count) {
        return count > 1;
    }));
    const auto texelOf = [&](const LampVertex& vertex, int axis) {
        return axis == 0 ? (vertex.position[0] + 1.0) / 2 * grid.columns : (1.0 - vertex.position[1]) / 2 * grid.rows;
    };
    for (std::size_t first = 0; first + 2 < triangles.vertices.size(); first += 3) {
        const LampVertex* corners = &triangles.vertices[first];
        const auto side = [&](int from, double x, double y) {
            const LampVertex& a = corners[from];
            const LampVertex& b = corners[(from + 1) % 3];
            return (texelOf(b, 0) - texelOf(a, 0)) * (y - texelOf(a, 1)) -
                (texelOf(b, 1) - texelOf(a, 1)) * (x - texelOf(a, 0));
        };
        const auto inwardAt = [&](double x, double y) {
            const double across[] = {side(0, x, y), side(1, x, y), side(2, x, y)};
            const double all = across[0] + across[1] + across[2];
            // The share of a corner is that of the side across from it.
            const double edge = all > 0 ? (across[1] * corners[0].edge[0] + across[2] * corners[1].edge[0] +
                across[0] * corners[2].edge[0]) / all : corners[0].edge[0];
            return std::max(corners[0].edge[3] - edge, 0.0);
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
                ++held.read;
                const double around = kReadTexels * grid.pixels + kReadPixels;
                // A texel near the edge of the lamp reads farther inside, see BloomScenePlace.
                const double inward = inwardAt(x, y);
                for (const double moved : {0.0, inward}) {
                    const double middleX = x * grid.pixels + corners[0].edge[1] * moved;
                    const double middleY = y * grid.pixels + corners[0].edge[2] * moved;
                    for (const double right : {-around, around}) {
                        for (const double down : {-around, around}) {
                            const double pixelX = std::clamp(std::floor(middleX + right), 0.0, width - 1.0);
                            const double pixelY = std::clamp(std::floor(middleY + down), 0.0, height - 1.0);
                            held.missed += parts[static_cast<std::size_t>(pixelY * width + pixelX)] == 0;
                        }
                    }
                }
            }
        }
    }
}

// Six lamps on walls, ceilings and floors, one of them a sprite. Some reach behind the eye.
BloomLamps MixedLamps(smoke_test::Random& random) {
    BloomLamps lamps;
    for (int lamp = 0; lamp < 6; ++lamp) {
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
    return lamps;
}

// A lamp on a wall ahead that is as thin as a needle. The texels that its two long edges share reach far beyond its
// tip.
LampSet Needle(smoke_test::Random& random) {
    constexpr float kDistance = 600;
    const double angle = random.Between(0, 360) * kDegree;
    const double length = random.Between(30, 300);
    const double halfWide = length * random.Between(0.01, 0.15);
    const double right = random.Between(-500, 500);
    const double up = random.Between(-250, 250);
    // Along it and across, to the right and up.
    const double along[] = {std::sin(angle), std::cos(angle)};
    const double across[] = {along[1], -along[0]};
    const auto place = [&](double ahead, double aside) {
        return Place{{kDistance, static_cast<float>(-(right + along[0] * ahead + across[0] * aside)),
            static_cast<float>(up + along[1] * ahead + across[1] * aside)}};
    };
    LampSet lamps;
    lamps.Add({place(length, 0), place(0, halfWide), place(0, -halfWide)});
    return lamps;
}

// The parts of the scene with lamps hold every pixel that is read for a lamp, once, and little more. A lamp that fades
// is read as any other.
void Parts(Checks& checks) {
    constexpr int kViews = 60;
    constexpr double kMostOfSmallLamp = 0.05;
    smoke_test::Random random(77);
    PartsHeld usual;
    for (int index = 0; index < kViews; ++index) {
        const BloomLamps lamps = MixedLamps(random);
        EffectView view = LookAhead();
        view.viewport = {index % 7, index % 5, kWidth - 3 * index, kHeight - 7 * index};
        LampLights lights;
        CheckParts(lamps, MakeLampTriangles(lamps, view, cse::bloom::GridOf(view.viewport), lights), view, usual);
    }
    checks.True("the lamps have texels", usual.read > 10000);
    checks.True("no part misses a pixel", usual.missed == 0);
    checks.True("no two parts share a pixel", usual.twice == 0);

    constexpr int kNeedles = 1000;
    PartsHeld sharp;
    for (int index = 0; index < kNeedles; ++index) {
        const LampSet lamps = Needle(random);
        CheckParts(lamps.All(), DrawOnce(lamps).triangles, LookAhead(), sharp);
    }
    checks.True("needles have texels", sharp.read > 10000);
    checks.AtMost("pixels of needles that no part holds", sharp.missed, 0);

    constexpr int kPictures = 120;
    constexpr int kEvery = 12; // It takes a while to look at every texel of a picture.
    PartsHeld fading;
    int faint = 0;
    for (std::size_t kind = 0; kind < kHostileKinds.size(); ++kind) {
        const LampSet lamps = MakeHostileMap(static_cast<HostileKind>(kind), 0);
        LampLights lights;
        for (int picture = 0; picture < kPictures; ++picture) {
            const EffectView view = LookAhead({kStep * static_cast<float>(picture), 0, 0}, kTurn * picture);
            const Drawn drawn = DrawLamps(lamps, view, lights);
            if (picture % kEvery == kEvery - 1) {
                faint += static_cast<int>(std::count_if(lights.lamps.begin(), lights.lamps.end(),
                    [](const LampLights::Lamp& lamp) {
                        return lamp.light > 0 && lamp.light < 1;
                    }));
                CheckParts(lamps.All(), drawn.triangles, view, fading);
            }
        }
    }
    checks.AtLeast("lamps that fade", faint, 100);
    checks.True("no part misses a pixel of a lamp that fades", fading.missed == 0);
    checks.True("no two parts of a map made to do harm share a pixel", fading.twice == 0);

    LampSet small;
    small.AddRound({500, 3, 5}, {-1, 0, 0}, 6, 4);
    const EffectView view = LookAhead();
    double area = 0;
    for (const cse::render::EffectViewport& part : PartsWithLamps(small.All(), view,
        cse::bloom::GridOf(view.viewport))) {
        area += double(part.width) * part.height / (double(kWidth) * kHeight);
    }
    checks.True("a small lamp has a part", area > 0);
    checks.AtMost("the part of a small lamp", area, kMostOfSmallLamp);
    LampSet beside;
    beside.AddRound({500, 3000, 5}, {-1, 0, 0}, 6, 4);
    checks.True("a lamp beside the view has none",
        PartsWithLamps(beside.All(), view, cse::bloom::GridOf(view.viewport)).empty());
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"usual", Usual},
        {"area", Area},
        {"order", Order},
        {"entering", Entering},
        {"moving", Moving},
        {"parts", Parts},
    });
}
