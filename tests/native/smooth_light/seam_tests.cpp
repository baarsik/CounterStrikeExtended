// Pieces of one wall, as the map compiler cuts it. A picture must not show where they meet, not even beside a hard
// shadow.

#include "check.h"
#include "engine_view.h"
#include "reference.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {

// Of all memory that comes from operator new. The render thread uses it too.
std::atomic<std::size_t> usedBytes{0};
std::atomic<std::size_t> mostUsedBytes{0};
constexpr std::size_t SizeBytes = __STDCPP_DEFAULT_NEW_ALIGNMENT__; // Before each block, for its size.

} // namespace

void* operator new(std::size_t bytes) {
    void* const block = std::malloc(bytes + SizeBytes);
    if (!block) {
        throw std::bad_alloc();
    }
    *static_cast<std::size_t*>(block) = bytes;
    const std::size_t used = usedBytes += bytes;
    std::size_t most = mostUsedBytes;
    while (most < used && !mostUsedBytes.compare_exchange_weak(most, used)) {
    }
    return static_cast<char*>(block) + SizeBytes;
}

void operator delete(void* memory) noexcept {
    if (memory) {
        void* const block = static_cast<char*>(memory) - SizeBytes;
        usedBytes -= *static_cast<std::size_t*>(block);
        std::free(block);
    }
}

void operator delete(void* memory, std::size_t) noexcept {
    operator delete(memory);
}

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
    int extraLight = 0;     // In the last style, as beside a lamp.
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
                        const int extra = style == piece.styles.back() ? piece.extraLight : 0;
                        const int value = light(style, place[0], place[1]) + extra;
                        // A lamp that does not reach a luxel leaves all its colors dark.
                        const int last = style == LampStyle ? value : 255 - value;
                        for (const int color : {value, value / 2, last}) {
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
        // The narrow piece has no luxel beyond those that the pieces beside it have too.
        walls.push_back({"narrow piece between two" + second, {{0, 0, 74, 96}, {74, 0, 78, 96, grid},
                                                                 {78, 0, 128, 96}}});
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

int LightAt(const std::vector<Luxel>& light, int width, int x, int y) {
    return light[static_cast<std::size_t>(y + 1) * (width + 2) + x + 1].color[0];
}

// Adds to the first color of a stored luxel.
void Brighten(StoredMap& map, int surface, int luxel, int steps) {
    std::uint8_t& color = map.light[map.surfaces[surface].firstLight + luxel * ColorChannels];
    color = static_cast<std::uint8_t>(color + steps);
}

// A piece takes light only from a piece that has nearly the same light at their edge.
void OtherLight(Checks& checks) {
    constexpr int LargestDifference = 24; // In steps of the stored light.
    constexpr int Unknown = cse::smoothlight::UnknownLight;
    constexpr int MuchBrighter = 60;
    const auto mildLight = [](int, double across, double down) {
        constexpr int Least = 100;
        return Least + static_cast<int>(across + down) % 64;
    };
    const Piece piece = {0, 0, 64, 96};
    const Piece beside = {64, 0, 128, 96};
    const std::vector<std::uint32_t> alone = AlonePage(piece, mildLight);
    const auto takesLight = [&](Piece other, const WallLight& light) {
        Start(true, true, On, MakeWall({piece, std::move(other)}, light));
        checks.AtMost("pages that hold something else", LightOf(0) != ExpectedPage(0), 0);
        return LightOf(0) != alone;
    };
    Piece other = beside;
    checks.True("the same light", takesLight(other, mildLight));
    for (const int sign : {1, -1}) {
        other.extraLight = sign * LargestDifference;
        checks.True("light that differs a little", takesLight(other, mildLight));
        other.extraLight += sign;
        checks.True("light that differs more", !takesLight(other, mildLight));
    }

    // All styles count together, and one that a piece does not have is dark.
    const auto withLamp = [&](int lamp) {
        return [mildLight, lamp](int style, double across, double down) {
            return style == LampStyle ? lamp : mildLight(style, across, down);
        };
    };
    other = beside;
    other.styles = {0, LampStyle};
    checks.True("a weak lamp in the other piece only", takesLight(other, withLamp(LargestDifference)));
    checks.True("a lamp in the other piece only", !takesLight(other, withLamp(LargestDifference + 1)));

    // The edge lies between two luxels, and both count. Each luxel of the border is decided on its own.
    for (const int column : {0, 1}) {
        const std::vector<Piece> pieces = {{0, 0, 72, 96}, {72, 0, 128, 96}};
        constexpr int Width = 6; // Of the first piece, in luxels.
        constexpr int Row = 3;
        StoredMap map = MakeWall(pieces, mildLight);
        const int otherWidth = GridOf(map, map.surfaces[1]).size[0];
        Brighten(map, 1, Row * otherWidth + column, MuchBrighter);
        Start(true, true, On, map);
        const std::vector<Luxel> light = LightAround(0);
        const std::string what = "one brighter luxel in column " + std::to_string(column);
        checks.InRange(what + ", light beside it", LightAt(light, Width, Width, Row), Unknown, Unknown);
        for (const int row : {Row - 1, Row + 1}) {
            checks.AtMost(what + ", light in the next row", LightAt(light, Width, Width, row), Unknown - 1);
        }
        checks.AtMost(what + ", pages that hold something else", WrongPages(map), 0);
    }

    // Two pieces have the luxels where they meet, and both reach that place on the edge. The one with the better light
    // is taken, wherever it stands in the map and on whichever side it lies.
    constexpr int Width = 5;
    constexpr int MeetingRow = 3;
    constexpr std::pair<bool, bool> Orders[] = {{false, true}, {true, true}, {false, false}, {true, false}};
    for (const auto& [betterFirst, betterAbove] : Orders) {
        const Piece above = {64, 0, 128, 48};
        const Piece below = {64, 48, 128, 96};
        const Piece better = betterAbove ? above : below;
        Piece worse = betterAbove ? below : above;
        worse.extraLight = LargestDifference / 2;
        const auto borderOf = [&](std::vector<Piece> pieces) {
            pieces.insert(pieces.begin(), piece);
            const StoredMap map = MakeWall(pieces, mildLight);
            Start(true, true, On, map);
            checks.AtMost("two pieces beside it, pages that hold something else", WrongPages(map), 0);
            return LightAround(0);
        };
        const std::vector<Piece> others = betterFirst ? std::vector{better, worse} : std::vector{worse, better};
        const std::vector<Luxel> both = borderOf(others);
        const int light = LightAt(borderOf({better}), Width, Width, MeetingRow);
        checks.InRange("two pieces beside it, light where they meet", LightAt(both, Width, Width, MeetingRow), light,
            light);
    }

    // The piece across the edge comes first, also if another one agrees just as well at the edge and lies nearer to the
    // luxel behind it. Otherwise the two pieces at the edge would know different light, and it would show.
    for (const bool acrossFirst : {false, true}) {
        constexpr int OtherWidth = 5; // Of the upper piece, in luxels.
        const Piece upper = {64, 0, 128, 44};
        const Piece across = {64, 44, 74, 96};
        StoredMap map = MakeWall(acrossFirst ? std::vector{piece, across, upper} : std::vector{piece, upper, across},
            mildLight);
        Brighten(map, acrossFirst ? 2 : 1, MeetingRow * OtherWidth + 1, MuchBrighter);
        Start(true, true, On, map);
        const int taken = LightAt(LightAround(0), Width, Width, MeetingRow);
        Start(true, true, On, MakeWall({piece, across}, mildLight));
        const int light = LightAt(LightAround(0), Width, Width, MeetingRow);
        checks.AtMost("the piece across the edge, its light", light, Unknown - 1);
        checks.InRange("light of the piece across the edge", taken, light, light);
    }

    // That also holds if a piece with the same light, which lies farther along the edge, is found before it, and one
    // with other light after it.
    {
        const Piece upper = {64, 0, 128, 40};
        const Piece across = {64, 40, 128, 54};
        const Piece lower = {64, 54, 128, 96};
        const std::vector<Piece> pieces = {piece, upper, across, lower};
        StoredMap map = MakeWall(pieces, mildLight);
        const auto grid = GridOf(map, map.surfaces[3]);
        Brighten(map, 3, (MeetingRow - grid.first[1]) * grid.size[0] + 1, MuchBrighter);
        Start(true, true, On, map);
        const int taken = LightAt(LightAround(0), Width, Width, MeetingRow);
        Start(true, true, On, MakeWall({piece, across}, mildLight));
        const int light = LightAt(LightAround(0), Width, Width, MeetingRow);
        checks.AtMost("the piece across the edge between others, its light", light, Unknown - 1);
        checks.InRange("light of the piece across the edge between others", taken, light, light);
    }

    // A piece can have a luxel outside itself, for which the map compiler took the light of another place. The piece
    // that the luxel lies on knows better, also if it comes later.
    {
        constexpr int OtherWidth = 6; // Of the piece above, in luxels.
        constexpr int LastRow = 3;
        StoredMap map = MakeWall({piece, {0, -48, 72, 0}, beside}, mildLight);
        Brighten(map, 1, LastRow * OtherWidth + OtherWidth - 1, MuchBrighter);
        Start(true, true, On, map);
        const int right = LightAt(LightAround(0), Width, Width, 0);
        Start(true, true, On, MakeWall({piece, beside}, mildLight));
        const int light = LightAt(LightAround(0), Width, Width, 0);
        checks.InRange("light that the map compiler took elsewhere", right, light, light);
    }

    // A lamp in front of the edge between two pieces of a ceiling. The step between the pieces stays as it was.
    std::vector<Piece> ceiling = {{0, 0, 64, 64}, {64, 0, 128, 64}, {16, 64, 80, 112}};
    ceiling[2].extraLight = 150;
    const StoredMap map = MakeWall(ceiling, [](int, double, double) { return 60; });
    Start(true, true, On, map);
    const std::vector<Piece> pieces(ceiling.begin(), ceiling.begin() + 2);
    const Steps steps = StepsBetween(pieces, map, true);
    checks.AtMost("beside a lamp, step in the ceiling", std::max(steps.low, steps.high), Exact);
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

// Finds the surfaces beside each other in a damaged map with the setting off, which needs no page for each surface.
void CheckCost(Checks& checks, const std::string& what, const StoredMap& map, int leastRuns) {
    constexpr double MostBytes = 2.0 * 1024 * 1024;
    constexpr double MostSearchBytes = 16.0 * 1024 * 1024;
    constexpr double MostMilliseconds = 2000.0;
    constexpr int MostRuns = 90000;
    Start(true, true, Off, map);
    const std::size_t before = usedBytes;
    mostUsedBytes = before;
    const BorderCost cost = MeasureBorders();
    checks.InRange(what + ", parts of borders", cost.runs, leastRuns, MostRuns);
    checks.AtMost(what + ", bytes", static_cast<double>(cost.bytes), MostBytes);
    checks.AtMost(what + ", bytes while searching", static_cast<double>(mostUsedBytes - before), MostSearchBytes);
    checks.AtMost(what + ", milliseconds", cost.milliseconds, MostMilliseconds);
}

// A damaged map can have all its surfaces at one place. That must not take much memory or time.
void CrowdedMap(Checks& checks) {
    constexpr int Pieces = 65535;
    // Four around one corner, again and again.
    StoredMap corner = MakeWall({{0, 0, 16, 16}, {16, 0, 32, 16}, {0, 16, 16, 32}, {16, 16, 32, 32}}, AnyLight);
    corner.light.assign(corner.light.size() * light_test::MostStyles, 100);
    const auto crowd = [&](int count, int styleSets, int models) {
        StoredMap map = corner;
        map.surfaces.clear();
        for (int number = 0; number < count; ++number) {
            StoredSurface surface = corner.surfaces[number % corner.surfaces.size()];
            surface.firstLight = 0;
            for (int style = 0; style < light_test::MostStyles; ++style) {
                surface.styles[style] = static_cast<std::uint8_t>(number % styleSets * light_test::MostStyles + style);
            }
            map.surfaces.push_back(surface);
        }
        map.models.assign(models, {0, count});
        return map;
    };
    CheckCost(checks, "all with the same light", crowd(Pieces, 1, 1), 1);
    CheckCost(checks, "with other styles", crowd(Pieces, 60, 1), 0);
    CheckCost(checks, "in many models", crowd(Pieces, 1, 400), 0);

    // Each four with corners of their own, so that every surface has a few neighbors.
    StoredMap spread = corner;
    spread.surfaces.clear();
    spread.corners.clear();
    for (int number = 0; number < Pieces; ++number) {
        StoredSurface surface = corner.surfaces[number % corner.surfaces.size()];
        surface.firstLight = 0;
        surface.styles = {0, 1, 2, 3};
        const int first = static_cast<int>(number / corner.surfaces.size() * corner.corners.size());
        for (int& index : surface.corners) {
            index = (first + index) % Pieces;
        }
        spread.surfaces.push_back(surface);
    }
    while (spread.corners.size() < Pieces) {
        spread.corners.push_back(corner.corners[spread.corners.size() % corner.corners.size()]);
    }
    spread.models = {{0, Pieces}};
    CheckCost(checks, "with neighbors for each", spread, 70000);
}

// Where the list of the light styles around all surfaces is full, a surface gets no light from its neighbors. It would
// not hear of a change of that light.
void ManyStyles(Checks& checks) {
    constexpr int MostStyles = 30000; // In the list.
    constexpr int StylesAround = 9;   // Of each piece, three from each of the others at its corner.
    constexpr int Groups = 900;
    constexpr int FirstWithout = MostStyles / StylesAround;
    constexpr int LuxelBytes = 2 * 2 * ColorChannels; // Of one piece and style.
    constexpr int OwnLamps = 3;
    constexpr int Unknown = cse::smoothlight::UnknownLight;
    const StoredMap corner = MakeWall({{0, 0, 16, 16}, {16, 0, 32, 16}, {0, 16, 16, 32}, {16, 16, 32, 32}}, AnyLight);
    const int pieces = static_cast<int>(corner.surfaces.size());
    StoredMap map = corner;
    map.surfaces.clear();
    map.corners.clear();
    // Weak lamps, so that the pieces agree at their edges.
    map.light.assign(LuxelBytes, 100);
    map.light.resize(LuxelBytes * light_test::MostStyles, 4);
    const auto add = [&](int piece, const std::array<std::uint8_t, light_test::MostStyles>& styles) {
        StoredSurface surface = corner.surfaces[piece];
        for (int& index : surface.corners) {
            index += static_cast<int>(map.corners.size() - corner.corners.size());
        }
        surface.styles = styles;
        surface.firstLight = 0;
        map.surfaces.push_back(surface);
    };
    const auto addCorners = [&] {
        map.corners.insert(map.corners.end(), corner.corners.begin(), corner.corners.end());
    };
    for (int group = 0; group < Groups; ++group) {
        addCorners();
        for (int piece = 0; piece < pieces; ++piece) {
            const int lamp = 1 + OwnLamps * piece;
            add(piece, {0, static_cast<std::uint8_t>(lamp), static_cast<std::uint8_t>(lamp + 1),
                           static_cast<std::uint8_t>(lamp + 2)});
        }
    }
    // One more style still fits.
    const int last = static_cast<int>(map.surfaces.size());
    addCorners();
    add(0, {0, light_test::NoStyle, light_test::NoStyle, light_test::NoStyle});
    add(1, {0, 1, light_test::NoStyle, light_test::NoStyle});
    map.models = {{0, static_cast<int>(map.surfaces.size())}};

    Start(true, true, On, map);
    const auto lightBeside = [](int surface, int column) { return LightAt(LightAround(surface), 2, column, 0); };
    // The second and the first piece of a group have each other on their left and right.
    static_assert(FirstWithout % 4 == 1);
    checks.AtMost("the last piece that fits, light beside it", lightBeside(FirstWithout - 1, 2), Unknown - 1);
    checks.InRange("the next piece, light beside it", lightBeside(FirstWithout, -1), Unknown, Unknown);
    checks.AtMost("a later piece with one style, light beside it", lightBeside(last, 2), Unknown - 1);
    checks.AtMost("pages that hold something else", WrongPages(map), 0);
    const std::vector<std::uint32_t> lit = LightOf(1);
    for (int style = 1; style <= OwnLamps; ++style) {
        SetOneLightStyle(style, 0);
    }
    DrawView();
    checks.True("the lamps of the first piece change the second one", LightOf(1) != lit);
    checks.AtMost("lamps off, pages that hold something else", WrongPages(map), 0);
}

// The other lists of a map cannot count so many surfaces, but its file can have them. The last ones have a page all the
// same.
void ManySurfaces(Checks& checks) {
    constexpr int Pieces = 65535 + 10;
    const std::vector<Piece> pieces = {{0, 0, 16, 16}, {16, 0, 32, 16}};
    StoredMap map = MakeWall(pieces, AnyLight);
    const std::vector<StoredSurface> pair = map.surfaces;
    while (static_cast<int>(map.surfaces.size()) < Pieces) {
        map.surfaces.push_back(pair[map.surfaces.size() % pair.size()]);
    }
    map.models = {{0, Pieces}};
    Start(true, true, On, map);
    const int last = Pieces - 1;
    // Before AlonePage loads another map.
    const std::vector<std::uint32_t> light = LightOf(last);
    checks.True("the last piece takes no light from others", light == AlonePage(pieces[last % 2], AnyLight));
}

// A surface of a damaged map can go around its corners again and again.
void ManyEdges(Checks& checks) {
    constexpr int Usual = 300;
    constexpr int Damaged = 40;
    constexpr int MostEdges = 32767;
    StoredMap map = MakeWall({{0, 0, 16, 16}, {16, 0, 32, 16}}, AnyLight);
    StoredSurface damaged = map.surfaces[0];
    const std::vector<int> corners = damaged.corners;
    damaged.corners.clear();
    for (int edge = 0; edge < MostEdges; ++edge) {
        damaged.corners.push_back(corners[edge % corners.size()]);
    }
    map.surfaces.insert(map.surfaces.end(), Usual, map.surfaces[1]);
    map.surfaces.insert(map.surfaces.end(), Damaged, damaged);
    map.models = {{0, static_cast<int>(map.surfaces.size())}};
    CheckCost(checks, "surfaces with many edges", map, 300);
}

// The two axes of a texture can be the same in a damaged map. Then its luxels fit no other surface, although one axis
// has its like there.
void SkewedTexture(Checks& checks) {
    const auto withRows = [](const std::array<light_test::Point, 2>& rows, std::vector<int> corners, int firstLight) {
        StoredSurface surface;
        for (int axis = 0; axis < light_test::Axes; ++axis) {
            std::copy(rows[axis].begin(), rows[axis].end(), surface.projection[axis]);
        }
        surface.corners = std::move(corners);
        surface.styles[0] = 0;
        surface.firstLight = firstLight;
        return surface;
    };
    constexpr light_test::Point Across = {1.0f, 0.0f, 0.0f};
    constexpr light_test::Point Down = {0.0f, 1.0f, 0.0f};
    constexpr int FirstLight = 4 * 4 * ColorChannels;
    constexpr int SecondLight = 5 * 5 * ColorChannels;
    StoredMap map;
    map.planes = {{{0.0f, 0.0f, 1.0f}, 0.0f}};
    map.corners = {{0, 0, 0}, {48, 0, 0}, {48, 16, 0}, {0, 16, 0}, {64, 32, 0}, {0, 32, 0}};
    map.models = {{0, 2}};
    map.light.assign(FirstLight + SecondLight, 100);
    for (const auto& rows : {std::array{Down, Across}, std::array{Across, Down}, std::array{Across, Across}}) {
        for (const auto& skewed : {std::array{Across, Across}, std::array{Down, Down}}) {
            for (const bool skewedFirst : {true, false}) {
                map.surfaces = {withRows(skewedFirst ? skewed : rows, {0, 1, 2, 3}, 0),
                    withRows(skewedFirst ? rows : skewed, {3, 2, 4, 5}, FirstLight)};
                Start(true, true, On, map);
                if (rows[0] != rows[1]) {
                    checks.AtMost("parts of borders", MeasureBorders().runs, 0);
                }
            }
        }
    }
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"shadow", ShadowAtTheEdge},
        {"other-surfaces", OtherSurfaces},
        {"other-light", OtherLight},
        {"moving-light", MovingLightAtTheEdge},
        {"light-styles", LightStyles},
        {"setting-off", SettingOff},
        {"crowded-map", CrowdedMap},
        {"many-styles", ManyStyles},
        {"many-surfaces", ManySurfaces},
        {"many-edges", ManyEdges},
        {"skewed-texture", SkewedTexture},
    });
}
