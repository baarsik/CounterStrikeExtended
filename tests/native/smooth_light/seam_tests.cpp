// Pieces of one wall, as the map compiler cuts it. A picture must not show where they meet, not even beside a hard
// shadow.

#include "check.h"
#include "engine_view.h"
#include "reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace view_test;
using cse::smoothlight::ColorChannels;
using cse::smoothlight::Luxel;
using cse::smoothlight::PageFormat;
using cse::smoothlight::TexelsPerLuxel;
using light_test::Image;
using light_test::StoredMap;
using light_test::StoredSurface;
using smoke_test::Checks;

constexpr Settings On;
constexpr Settings Off = {0.0f};
constexpr float WallPlane = 200.0f;
constexpr int LuxelSpacing = 16;
constexpr double Levels = 255.0;
constexpr double Exact = 1e-9;
constexpr int NormalStyle = 264;
constexpr int LampStyle = 5;

// How the texture lies on a piece.
enum class Grid {
    Straight,
    Mirrored,
    Turned,  // By a quarter.
    Shifted, // By half a luxel.
    Larger,
};

struct Piece {
    int left; // In units on the wall.
    int top;
    int right;
    int bottom;
    Grid grid = Grid::Straight;
    std::vector<int> styles = {0};
    bool hasLight = true;
    bool otherSide = false; // Of the wall.
    int model = 0;          // In the order of the pieces.
};

// The stored light of a style at a place on the wall.
using WallLight = std::function<int(int style, double across, double down)>;

// The luxels on the edge and one row before it are dark, so a straight line from the lit side ends far below darkness.
int Shadow(int, double across, double down) {
    constexpr int Dark = 6;
    constexpr int Lit = 220;
    return across + 0.3 * down > 75.0 ? Lit : Dark;
}

int AnyLight(int style, double across, double down) {
    const auto mix = static_cast<std::uint32_t>(std::lround(across * 7919.0 + down * 104729.0 + style * 1299709.0));
    return static_cast<int>((mix * 2654435761u) >> 24);
}

std::array<std::array<float, 3>, 2> RowsOf(Grid grid) {
    // Of the place on the wall: across, down and the shift.
    switch (grid) {
        case Grid::Mirrored:
            return {{{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}}};
        case Grid::Turned:
            return {{{0.0f, 1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}}};
        case Grid::Shifted:
            return {{{1.0f, 0.0f, 8.0f}, {0.0f, 1.0f, 0.0f}}};
        case Grid::Larger:
            return {{{0.5f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.0f}}};
        default:
            return {{{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}}};
    }
}

int CornerAt(StoredMap& map, int across, int down) {
    const light_test::Point point = {WallPlane, static_cast<float>(across), static_cast<float>(down)};
    const auto known = std::find(map.corners.begin(), map.corners.end(), point);
    if (known != map.corners.end()) {
        return static_cast<int>(known - map.corners.begin());
    }
    map.corners.push_back(point);
    return static_cast<int>(map.corners.size()) - 1;
}

StoredMap MakeWall(const std::vector<Piece>& pieces, const WallLight& light) {
    StoredMap map;
    map.planes = {{{1.0f, 0.0f, 0.0f}, WallPlane}};
    for (const Piece& piece : pieces) {
        StoredSurface surface;
        surface.back = !piece.otherSide;
        // Like the map compiler, with the corners of all other pieces that lie on the edges.
        std::vector<int> across = {piece.left, piece.right};
        std::vector<int> down = {piece.top, piece.bottom};
        for (const Piece& other : pieces) {
            across.insert(across.end(), {other.left, other.right});
            down.insert(down.end(), {other.top, other.bottom});
        }
        const auto between = [](std::vector<int> values, int first, int last) {
            std::sort(values.begin(), values.end());
            values.erase(std::unique(values.begin(), values.end()), values.end());
            values.erase(std::remove_if(values.begin(), values.end(),
                             [&](int value) { return value < first || value >= last; }), values.end());
            return values;
        };
        const std::vector<int> columns = between(across, piece.left, piece.right);
        const std::vector<int> rows = between(down, piece.top, piece.bottom);
        const auto add = [&](int column, int row) { surface.corners.push_back(CornerAt(map, column, row)); };
        for (const int column : columns) {
            add(column, piece.top);
        }
        for (const int row : rows) {
            add(piece.right, row);
        }
        // The other two edges go backwards.
        for (auto column = columns.rbegin(); column != columns.rend(); ++column) {
            const int start = column == columns.rbegin() ? piece.right : *std::prev(column);
            add(start, piece.bottom);
        }
        for (auto row = rows.rbegin(); row != rows.rend(); ++row) {
            const int start = row == rows.rbegin() ? piece.bottom : *std::prev(row);
            add(piece.left, start);
        }
        const auto projection = RowsOf(piece.grid);
        for (int axis = 0; axis < light_test::Axes; ++axis) {
            surface.projection[axis][1] = projection[axis][0];
            surface.projection[axis][2] = projection[axis][1];
            surface.projection[axis][3] = projection[axis][2];
        }
        if (piece.hasLight) {
            std::transform(piece.styles.begin(), piece.styles.end(), surface.styles.begin(),
                [](int style) { return static_cast<std::uint8_t>(style); });
            surface.firstLight = static_cast<int>(map.light.size());
            const light_test::LuxelGrid grid = GridOf(map, surface);
            for (const int style : piece.styles) {
                for (int t = grid.first[1]; t < grid.first[1] + grid.size[1]; ++t) {
                    for (int s = grid.first[0]; s < grid.first[0] + grid.size[0]; ++s) {
                        // The rows stand at right angles to each other and are equally long.
                        double place[2] = {};
                        const double units[2] = {static_cast<double>(s * LuxelSpacing),
                            static_cast<double>(t * LuxelSpacing)};
                        for (int axis = 0; axis < 2; ++axis) {
                            const auto& row = projection[axis];
                            const double scale = 1.0 / (row[0] * row[0] + row[1] * row[1]);
                            place[0] += (units[axis] - row[2]) * row[0] * scale;
                            place[1] += (units[axis] - row[2]) * row[1] * scale;
                        }
                        const int value = light(style, place[0], place[1]);
                        for (const int color : {value, value / 2, 255 - value}) {
                            map.light.push_back(static_cast<std::uint8_t>(color));
                        }
                    }
                }
            }
        }
        const int number = static_cast<int>(map.surfaces.size());
        if (piece.model == static_cast<int>(map.models.size())) {
            map.models.push_back({number, 0});
        }
        ++map.models.back().surfaceCount;
        map.surfaces.push_back(surface);
    }
    return map;
}

struct Steps {
    double off = 0.0; // Levels.
    double low = 0.0;
    double high = 0.0;
};

// The largest steps on the edges that pieces share, with the light that lies in the pages now.
Steps StepsBetween(const std::vector<Piece>& pieces, const StoredMap& map, bool hasPages) {
    constexpr double Spacing = 1.0; // Units.
    const auto pagesOf = [&](int number) {
        const light_test::LuxelGrid grid = GridOf(map, map.surfaces[number]);
        const int scale = hasPages ? TexelsPerLuxel : 1;
        const std::vector<std::uint32_t> texels = LightOf(number);
        std::vector<Image> pages;
        for (int channel = 0; channel < ColorChannels; ++channel) {
            pages.push_back(light_test::ReadPage(texels.data(), grid.size[0] * scale, grid.size[0] * scale,
                grid.size[1] * scale, hasPages ? PageFormat::RGB10A2 : PageFormat::RGBA8, channel));
        }
        return pages;
    };
    Steps steps;
    for (std::size_t first = 0; first < pieces.size(); ++first) {
        for (std::size_t second = first + 1; second < pieces.size(); ++second) {
            const double left = std::max(pieces[first].left, pieces[second].left);
            const double right = std::min(pieces[first].right, pieces[second].right);
            const double top = std::max(pieces[first].top, pieces[second].top);
            const double bottom = std::min(pieces[first].bottom, pieces[second].bottom);
            if (left > right || top > bottom) {
                continue;
            }
            const auto firstPages = pagesOf(static_cast<int>(first));
            const auto secondPages = pagesOf(static_cast<int>(second));
            const double length = std::max(right - left, bottom - top);
            for (double along = 0.0; along <= length; along += Spacing) {
                const double across = right > left ? left + along : left;
                const double down = right > left ? top : top + along;
                const auto placeOn = [&](std::size_t number) {
                    const StoredSurface& surface = map.surfaces[number];
                    return PlaceOf(surface, GridOf(map, surface), {WallPlane, across, down});
                };
                const light_test::Place here = placeOn(first);
                const light_test::Place there = placeOn(second);
                for (int channel = 0; channel < ColorChannels; ++channel) {
                    const Image& one = firstPages[channel];
                    const Image& other = secondPages[channel];
                    const auto step = [&](auto read) {
                        return Levels * std::abs(read(one, here.s, here.t) - read(other, there.s, there.t));
                    };
                    if (!hasPages) {
                        steps.off = std::max(steps.off, step([](const Image& image, double s, double t) {
                            return light_test::ReadStraight(image, s, t);
                        }));
                        continue;
                    }
                    steps.low = std::max(steps.low, step([](const Image& image, double s, double t) {
                        return light_test::ReadLow(image, s, t);
                    }));
                    steps.high = std::max(steps.high, step([](const Image& image, double s, double t) {
                        return light_test::ReadHigh(image, s, t);
                    }));
                }
            }
        }
    }
    return steps;
}

// What the page of a piece should hold without moving lights.
std::vector<std::uint32_t> ExpectedPage(int surface) {
    const std::vector<Luxel> light = LightAround(surface);
    const int width = WidthOf(surface);
    const int height = static_cast<int>(light.size()) / (width + 2) - 2;
    std::vector<std::uint32_t> texels(static_cast<std::size_t>(width) * height * TexelsPerLuxel * TexelsPerLuxel);
    WriteBlock(light.data(), width, height, PageFormat::RGB10A2, texels.data(), width * TexelsPerLuxel);
    return texels;
}

int WrongPages(const StoredMap& map) {
    int wrong = 0;
    for (int surface = 0; surface < static_cast<int>(map.surfaces.size()); ++surface) {
        wrong += LightOf(surface) != ExpectedPage(surface);
    }
    return wrong;
}

// The same piece with nothing beside it.
std::vector<std::uint32_t> AlonePage(const Piece& piece, const WallLight& light) {
    Start(true, true, On, MakeWall({piece}, light));
    return LightOf(0);
}

struct Wall {
    std::string name;
    std::vector<Piece> pieces;
};

// Pieces that meet at the shadow, and around one corner.
std::vector<Wall> Walls() {
    std::vector<Wall> walls;
    for (const auto& [name, grid] : {std::pair("straight", Grid::Straight), std::pair("mirrored", Grid::Mirrored),
             std::pair("turned", Grid::Turned)}) {
        const std::string second = std::string(", second texture ") + name;
        walls.push_back({"side by side" + second, {{0, 0, 64, 96}, {64, 0, 128, 96, grid}}});
        walls.push_back({"one above the other" + second, {{0, 0, 128, 48, grid}, {0, 48, 128, 128}}});
        walls.push_back({"four around a corner" + second, {{0, 0, 64, 64}, {64, 0, 160, 64, grid},
                                                              {0, 64, 64, 112, grid}, {64, 64, 160, 112}}});
        walls.push_back({"two beside a long one" + second, {{0, 0, 64, 128}, {64, 0, 128, 48, grid},
                                                               {64, 48, 128, 128, grid}}});
        // The edge lies between two luxels, so both pieces have the luxels on its sides.
        walls.push_back({"edge between luxels" + second, {{0, 0, 72, 96}, {72, 0, 128, 96, grid}}});
    }
    return walls;
}

void ShadowAtTheEdge(Checks& checks) {
    for (const Wall& wall : Walls()) {
        const std::pair<std::string, WallLight> lights[] = {{"shadow", Shadow}, {"any light", AnyLight}};
        for (const auto& [name, light] : lights) {
            const std::string what = wall.name + ", " + name;
            const StoredMap map = MakeWall(wall.pieces, light);
            Start(true, true, Off, map);
            const Steps before = StepsBetween(wall.pieces, map, false);
            Start(true, true, On, map);
            const Steps after = StepsBetween(wall.pieces, map, true);
            checks.AtMost(what + ", step with the setting off", before.off, Exact);
            checks.AtMost(what + ", step with Low", after.low, Exact);
            checks.AtMost(what + ", step with High", after.high, Exact);
            checks.AtMost(what + ", pages that hold something else", WrongPages(map), 0);
        }
    }
}

// Only a surface in the same plane, on the same side and grid, in the same model and with light says what is beside a
// piece. Without one the light continues in a straight line.
void OtherSurfaces(Checks& checks) {
    const Piece piece = {0, 0, 64, 96};
    const std::vector<std::uint32_t> alone = AlonePage(piece, AnyLight);
    const auto pageBeside = [&](Piece other) {
        Start(true, true, On, MakeWall({piece, std::move(other)}, AnyLight));
        return LightOf(0);
    };
    const Piece beside = {64, 0, 128, 96};
    checks.True("a piece that fits", pageBeside(beside) != alone);
    Piece other = beside;
    other.grid = Grid::Shifted;
    checks.True("a shifted texture", pageBeside(other) == alone);
    other.grid = Grid::Larger;
    checks.True("a texture of another size", pageBeside(other) == alone);
    other = beside;
    other.otherSide = true;
    checks.True("the other side of the wall", pageBeside(other) == alone);
    other = beside;
    other.hasLight = false;
    checks.True("a surface without light", pageBeside(other) == alone);
    other = beside;
    other.model = 1;
    checks.True("a brush model", pageBeside(other) == alone);
    other = beside;
    other.left += LuxelSpacing;
    checks.True("a surface with a gap between", pageBeside(other) == alone);

    StoredMap otherPlane = MakeWall({piece, beside}, AnyLight);
    otherPlane.planes.push_back(otherPlane.planes.front());
    otherPlane.surfaces[1].plane = 1;
    Start(true, true, On, otherPlane);
    checks.True("a surface in another plane", LightOf(0) == alone);

    // Light that does not come from the map is the same everywhere.
    Start(true, true, On, MakeWall({piece, beside}, AnyLight));
    SetColorFilter(true);
    Settings bright = On;
    bright.gamma = 3.0f;
    Change(bright);
    const std::vector<std::uint32_t> filtered = LightOf(0);
    checks.True("behind a color filter",
        std::count(filtered.begin(), filtered.end(), filtered.front()) == static_cast<int>(filtered.size()));
    SetColorFilter(false);
}

void MovingLightAtTheEdge(Checks& checks) {
    for (const Wall& wall : Walls()) {
        const StoredMap map = MakeWall(wall.pieces, Shadow);
        Start(true, true, On, map);
        std::vector<std::vector<std::uint32_t>> first;
        for (int surface = 0; surface < static_cast<int>(wall.pieces.size()); ++surface) {
            first.push_back(LightOf(surface));
        }
        double worst = 0.0;
        int changed = 0;
        for (const float across : {40.0f, 60.0f, 64.0f, 70.0f, 100.0f}) {
            for (const float down : {10.0f, 48.0f, 66.0f}) {
                SetMovingLight(true, {WallPlane - 20.0f, across, down});
                DrawView();
                const Steps steps = StepsBetween(wall.pieces, map, true);
                worst = std::max({worst, steps.low, steps.high});
                changed += LightOf(0) != first[0];
            }
        }
        checks.AtMost(wall.name + ", step under a moving light", worst, Exact);
        checks.AtLeast(wall.name + ", places where it reaches the first piece", changed, 1);
        SetMovingLight(false);
        DrawView();
        int left = 0;
        for (std::size_t surface = 0; surface < first.size(); ++surface) {
            left += LightOf(static_cast<int>(surface)) != first[surface];
        }
        checks.AtMost(wall.name + ", pieces that keep some of it", left, 0);
    }

    // A small light can reach one piece and only the border of the other one.
    const Wall wall = Walls().front();
    const StoredMap map = MakeWall(wall.pieces, [](int, double, double) { return 60; });
    double worst = 0.0;
    double worstOff = 0.0;
    for (const Settings& settings : {Off, On}) {
        Start(true, true, settings, map);
        for (float across = 0.0f; across <= 128.0f; across += 4.0f) {
            constexpr float Radius = 40.0f;
            SetMovingLight(true, {WallPlane - 5.0f, across, 48.0f}, Radius);
            DrawView();
            const Steps steps = StepsBetween(wall.pieces, map, settings.smoothLight != 0.0f);
            worstOff = std::max(worstOff, steps.off);
            worst = std::max({worst, steps.low, steps.high});
        }
    }
    checks.AtMost("a small light, step with the setting off", worstOff, Exact);
    constexpr double Faint = 2.5; // Levels. The other piece does not hear of such a light.
    checks.AtMost("a small light, step", worst, Faint);

    // A moved brush model has the light where it stands.
    const std::vector<Piece> box = {{0, 0, 64, 96}, {64, 0, 128, 96}};
    std::vector<Piece> pieces = {{512, 512, 576, 576}};
    for (Piece piece : box) {
        piece.model = 1;
        pieces.push_back(piece);
    }
    const StoredMap withBox = MakeWall(pieces, Shadow);
    Start(true, true, On, withBox);
    const std::vector<std::uint32_t> before = LightOf(1);
    SetBoxes({{0.0f, 300.0f, 100.0f}});
    SetMovingLight(true, {WallPlane - 20.0f, 370.0f, 150.0f});
    DrawView();
    const Steps steps = StepsBetween(pieces, withBox, true);
    checks.True("a brush model is lit", LightOf(1) != before);
    checks.AtMost("a brush model, step under a moving light", std::max(steps.low, steps.high), Exact);
}

// The second piece has a lamp of its own, whose light the first piece knows only from its border.
void LightStyles(Checks& checks) {
    std::vector<Piece> pieces = {{0, 0, 64, 96}, {64, 0, 128, 96}};
    pieces[1].styles = {0, LampStyle};
    // The lamp does not reach the edge, as the map compiler gives the style only to pieces that it reaches.
    const StoredMap map = MakeWall(pieces, [](int style, double across, double) {
        constexpr int Lamp = 90;
        return style == LampStyle ? (across > 64.0 ? Lamp : 0) : 40;
    });
    const auto check = [&](const std::string& what, int uploads) {
        TakeUploads();
        DrawView();
        checks.InRange(what + ": uploads", TakeUploads().parts, uploads, uploads);
        const Steps steps = StepsBetween(pieces, map, true);
        checks.AtMost(what + ": step", std::max(steps.low, steps.high), Exact);
        checks.AtMost(what + ": pages that hold something else", WrongPages(map), 0);
        DrawView();
        checks.AtMost(what + ": uploads after that", TakeUploads().parts, 0);
        TakeSearches();
        DrawView();
        checks.AtMost(what + ": searches after that", TakeSearches(), 0);
    };
    Start(true, true, On, map);
    const std::vector<std::uint32_t> lit = LightOf(0);
    check("lamp on", 0);
    SetOneLightStyle(LampStyle, 0);
    check("lamp off", 1);
    checks.True("the lamp changes the first piece at its edge", LightOf(0) != lit);
    for (const int brightness : {100, 300, 20}) {
        SetOneLightStyle(LampStyle, brightness);
        check("lamp at " + std::to_string(brightness), 1);
    }

    SetOneLightStyle(LampStyle, NormalStyle);
    HideWalls(true);
    DrawView();
    DrawView();
    HideWalls(false);
    check("lamp switched while the wall is hidden", 1);
    checks.True("the first piece has its first light again", LightOf(0) == lit);

    Settings still = On;
    still.dynamicLight = 0.0f;
    Change(still);
    SetOneLightStyle(LampStyle, 0);
    DrawView();
    Change(On);
    check("lamp switched while r_dynamic is off", 1);

    SetOneLightStyle(LampStyle, NormalStyle);
    Settings bright = On;
    bright.gamma = 3.0f;
    Change(bright);
    check("lamp switched together with the gamma", 0);
    Change(On);
    SetOneLightStyle(LampStyle, 0);
    Change(Off);
    DrawView();
    SetOneLightStyle(LampStyle, 150);
    Change(On);
    check("lamp switched while the setting is off", 0);
}

void SettingOff(Checks& checks) {
    const std::vector<Piece> pieces = {{0, 0, 64, 96}, {64, 0, 128, 96}};
    const StoredMap map = MakeWall(pieces, Shadow);
    Start(true, true, Off, map);
    Change(Off);
    DrawView();
    SetMovingLight(true, {WallPlane - 20.0f, 60.0f, 48.0f});
    SetOneLightStyle(0, 100);
    DrawView();
    checks.AtMost("off: searches for surfaces beside each other", TakeBorderSearches(), 0);
    SetMovingLight(false);
    Change(On);
    DrawView();
    checks.InRange("switched on: searches", TakeBorderSearches(), 1, 1);
    SetOneLightStyle(0, 200);
    DrawView();
    checks.AtMost("on: searches after that", TakeBorderSearches(), 0);
    Change(Off);
    DrawView();
    checks.AtMost("switched off: searches", TakeBorderSearches(), 0);
    Start(false, true, On, map);
    ChangeMap(0);
    checks.AtMost("OpenGL: searches", TakeBorderSearches(), 0);
}

// A damaged map can have all its surfaces at one place. That must not take much memory or time.
void CrowdedMap(Checks& checks) {
    constexpr int Pieces = 65535;
    constexpr double MostBytes = 2.0 * 1024 * 1024;
    constexpr double MostMilliseconds = 2000.0;
    // Four around one corner, again and again.
    StoredMap map = MakeWall({{0, 0, 16, 16}, {16, 0, 32, 16}, {0, 16, 16, 32}, {16, 16, 32, 32}}, AnyLight);
    map.light.resize(map.light.size() * light_test::MostStyles);
    const std::vector<StoredSurface> corner = map.surfaces;
    for (int number = 0; number < Pieces; ++number) {
        StoredSurface surface = corner[number % corner.size()];
        surface.firstLight = 0;
        const auto style = static_cast<std::uint8_t>(number % 60 * light_test::MostStyles);
        surface.styles = {style, static_cast<std::uint8_t>(style + 1), static_cast<std::uint8_t>(style + 2),
            static_cast<std::uint8_t>(style + 3)};
        if (number < static_cast<int>(corner.size())) {
            map.surfaces[number] = surface;
        } else {
            map.surfaces.push_back(surface);
        }
    }
    map.models = {{0, Pieces}};
    Start(true, true, Off, map);
    const BorderCost cost = MeasureBorders();
    checks.InRange("parts of borders", cost.sources, 1000, 60000);
    checks.AtMost("bytes", static_cast<double>(cost.bytes), MostBytes);
    checks.AtMost("milliseconds", cost.milliseconds, MostMilliseconds);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"shadow", ShadowAtTheEdge},
        {"other-surfaces", OtherSurfaces},
        {"moving-light", MovingLightAtTheEdge},
        {"light-styles", LightStyles},
        {"setting-off", SettingOff},
        {"crowded-map", CrowdedMap},
    });
}
