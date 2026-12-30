// How much ambient occlusion changes how well a player stands out in generated rooms, and how much darker it makes them
// for night vision. The limits come from the design; do not widen them to make a change pass.

#include "check.h"
#include "figure_test.h"
#include "gamma.h"
#include "night_vision_policy.h"
#include "occlusion_reference.h"
#include "rooms.h"
#include "scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace occlusion_test;
using figure_test::Compare;
using figure_test::Contrast;
using figure_test::Limits;
using figure_test::Passes;
using figure_test::Result;
using smoke_test::Checks;
using smoke_test::Dot;
using smoke_test::Random;

constexpr int Width = 1920;
constexpr int Height = 1080;
constexpr int Samples = 4;
constexpr double White = 255.0;

constexpr int Maps = 8;
constexpr int RoomsPerMap = 5;
constexpr int PlacesPerRoom = 10; // 400 views for each sighting.
constexpr double WallTextures[] = {0.25, 0.45, 0.7};
constexpr double FigureTextures[] = {0.25, 0.45, 0.75};
constexpr std::array<Quality, 2> Qualities = {Quality::High, Quality::Low};
constexpr const char* QualityNames[] = {"High", "Low"};

constexpr double Crouching = 0.65;
constexpr double MiddleOfPlayer = 36.0; // Units above the feet of a standing one.
constexpr double UsualField = 90.0;
constexpr Sighting Anywhere = {200.0, 2500.0, false, 1.0, UsualField};
constexpr Sighting Corner = {200.0, 2500.0, true, 1.0, UsualField};
constexpr Sighting CrouchingInCorner = {200.0, 2500.0, true, Crouching, UsualField};
constexpr Sighting Zoomed = {600.0, 2500.0, true, 1.0, 40.0};

// At which moment the shade is calculated and applied.
enum class Order { BeforePlayers, AfterPlayers };

struct Setup {
    Sighting sighting = Anywhere;
    Constants constants;
    Order order = Order::BeforePlayers;
    int maps = Maps;
};

// The contrasts of all figures, one number of Contrast, without and with the shade.
struct Series {
    std::vector<float> before;
    std::vector<float> after;
};

struct Measured {
    std::array<Series, Maps> edge;
    std::array<Series, Maps> ring;
    double mostLost = 0.0;       // Levels of a pixel below the darkest that the limit on the shade allows.
    double mostGained = 0.0;     // Levels.
    long changedByFigure = 0;    // Pixels beside a figure that differ from the picture without it.
};

struct Study {
    std::array<Measured, Qualities.size()> qualities;
    int views = 0;
    // Means over the samples around the figures, to compare the rooms with real maps.
    double light = 0.0;
    double level = 0.0;
    double samples = 0.0;
};

// A box figure as tall and as wide as a player. Its own coordinates have the feet at 0 and look along x.
class FigureShape {
public:
    FigureShape(Vec feet, double yaw, double height) : feet(feet), cosYaw(std::cos(yaw)), sinYaw(std::sin(yaw)),
        height(height) {
        solids.Add(MakeBox({-5.0, -9.0, 0.0}, {4.0, -2.0, 32.0}));
        solids.Add(MakeBox({-5.0, 2.0, 0.0}, {4.0, 9.0, 32.0}));
        solids.Add(MakeBox({-6.0, -10.0, 32.0}, {6.0, 10.0, 58.0}));
        solids.Add(MakeBox({-4.0, -15.0, 34.0}, {5.0, -10.0, 57.0}));
        solids.Add(MakeBox({-4.0, 10.0, 34.0}, {5.0, 15.0, 57.0}));
        solids.Add(MakeBox({-5.0, -5.0, 59.0}, {5.0, 5.0, 71.0}));
    }

    Hit Trace(Vec eye, Vec direction) const {
        return solids.Trace(ToShape(eye - feet), ToShape(direction));
    }

    // How much of its light a side shows.
    static double Shading(Vec normal) {
        return 0.72 + 0.28 * normal.z + 0.1 * normal.x;
    }

    // The part of the screen that can show the figure.
    Area Bounds(const Camera& camera) const {
        constexpr double Side = 16.0;
        constexpr double Top = 71.0;
        double left = Width;
        double top = Height;
        double right = 0.0;
        double bottom = 0.0;
        for (int corner = 0; corner < 8; ++corner) {
            const Vec place = feet + Vec{(corner & 1) != 0 ? Side : -Side, (corner & 2) != 0 ? Side : -Side,
                (corner & 4) != 0 ? Top * height : 0.0};
            const Vec line = place - camera.eye;
            const double depth = std::max(Dot(line, camera.axes.forward), 1.0);
            const double x = (Dot(line, camera.axes.right) / depth / camera.view.tanHalfWidth + 1.0) / 2.0 * Width;
            const double y = (1.0 - Dot(line, camera.axes.up) / depth / camera.view.tanHalfHeight) / 2.0 * Height;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
        return {static_cast<int>(left), static_cast<int>(top), static_cast<int>(right) + 1,
            static_cast<int>(bottom) + 1};
    }

private:
    Vec ToShape(Vec line) const {
        return {line.x * cosYaw + line.y * sinYaw, line.y * cosYaw - line.x * sinYaw, line.z / height};
    }

    Vec feet;
    double cosYaw;
    double sinYaw;
    double height;
    Solids solids;
};

struct SceneSample {
    double depth = FarPlane;
    Color texture{};
    double light = 0.0;
    bool isFigure = false;
    double figureDepth = FarPlane;
    double figureShading = 0.0;
};

// The part of one view around the figure.
class Window {
public:
    Window(const Room& room, const Place& place, const Sighting& sighting)
        : room(room), camera(Look(place.eye, place.feet + Vec{0.0, 0.0, MiddleOfPlayer * sighting.height}, Width,
              Height, sighting.fieldOfView, Samples)),
          shape(place.feet, std::atan2(camera.axes.forward.y, camera.axes.forward.x) + SidewaysTurn, sighting.height) {
        const Area bounds = shape.Bounds(camera);
        const int margin = figure_test::RingReach(bounds.bottom - bounds.top) + figure_test::EdgeStep;
        area = {std::max(bounds.left - margin, 0), std::max(bounds.top - margin, 0),
            std::min(bounds.right + margin, Width), std::min(bounds.bottom + margin, Height)};
        columns = area.right - area.left;
        rows = area.bottom - area.top;
        ReadSamples();
        floorLight = LightLevel(room.Light(place.feet, {0.0, 0.0, 1.0}));
    }

    const figure_test::Figure& Figure() const {
        return figure;
    }

    int Pixels() const {
        return columns * rows;
    }

    // Without textures, in levels.
    double SumOfLight() const {
        double sum = 0.0;
        for (const SceneSample& sample : samples) {
            sum += sample.light * White;
        }
        return sum;
    }

    // Pixels without any part of the figure that differ between two pictures.
    long CountChangesOutside(const std::vector<std::uint8_t>& one, const std::vector<std::uint8_t>& other) const {
        long changes = 0;
        for (std::size_t pixel = 0; pixel < coverage.size(); ++pixel) {
            const auto first = one.begin() + static_cast<std::ptrdiff_t>(pixel * figure_test::Channels);
            const auto second = other.begin() + static_cast<std::ptrdiff_t>(pixel * figure_test::Channels);
            const bool isSame = std::equal(first, first + figure_test::Channels, second);
            changes += coverage[pixel] == 0 && !isSame ? 1 : 0;
        }
        return changes;
    }

    // The levels of the samples before the shade, with the noise that the walls have.
    std::vector<Color> Walls(double brightness) const {
        constexpr double Noise = 0.48;
        std::vector<Color> levels(samples.size());
        for (std::size_t index = 0; index < samples.size(); ++index) {
            const double noise = Noise * PixelNoise(static_cast<int>(index / Samples));
            for (std::size_t channel = 0; channel < levels[index].size(); ++channel) {
                const double texture = TextureLevel(std::min(samples[index].texture[channel] * brightness, 1.0));
                levels[index][channel] = Round(texture * samples[index].light * White + noise);
            }
        }
        return levels;
    }

    // Players take their light from the floor below them.
    void AddFigure(std::vector<Color>& levels, double texture) const {
        for (std::size_t index = 0; index < samples.size(); ++index) {
            if (samples[index].isFigure) {
                for (double& channel : levels[index]) {
                    channel = Round(floorLight * TextureLevel(texture) * samples[index].figureShading * White);
                }
            }
        }
    }

    Occlusion MakeShade(Quality quality, const Constants& constants, Order order) const {
        const auto depth = [this, order](int x, int y, int sample) {
            const bool isInside = x >= area.left && x < area.right && y >= area.top && y < area.bottom;
            if (isInside) {
                const SceneSample& read = samples[static_cast<std::size_t>(PixelOf(x, y)) * Samples + sample];
                return order == Order::AfterPlayers ? std::min(read.depth, read.figureDepth) : read.depth;
            }
            // The window holds the whole figure.
            const SamplePlace place = PlaceOf(sample, Samples);
            return StoredDepth(room.solids.Trace(camera.eye, camera.Direction(x + place.x, y + place.y)).distance);
        };
        return Occlusion(camera.view, quality, constants, depth, area);
    }

    // Shades all samples as the last pass does.
    void Shade(const Occlusion& occlusion, std::vector<Color>& levels, Measured& measured, bool isWithoutFigure) const {
        for (int pixel = 0; pixel < Pixels(); ++pixel) {
            Color mean{};
            Color* values = &levels[static_cast<std::size_t>(pixel) * Samples];
            for (std::size_t channel = 0; channel < mean.size(); ++channel) {
                double sum = 0.0;
                for (int sample = 0; sample < Samples; ++sample) {
                    sum += values[sample][channel];
                }
                mean[channel] = Round(sum / Samples);
            }
            const Cover cover = occlusion.Composite(area.left + pixel % columns, area.top + pixel / columns, mean);
            for (int sample = 0; sample < Samples; ++sample) {
                for (std::size_t channel = 0; channel < mean.size(); ++channel) {
                    const double before = values[sample][channel];
                    const double after = Blend(before, cover, static_cast<int>(channel));
                    values[sample][channel] = after;
                    if (isWithoutFigure) {
                        constexpr double DarkestShare = 0.65;
                        measured.mostLost = std::max(measured.mostLost, before * DarkestShare - after);
                        measured.mostGained = std::max(measured.mostGained, after - before);
                    }
                }
            }
        }
    }

    std::vector<std::uint8_t> Resolve(const std::vector<Color>& levels) const {
        std::vector<std::uint8_t> picture(static_cast<std::size_t>(Pixels()) * figure_test::Channels, 255);
        for (int pixel = 0; pixel < Pixels(); ++pixel) {
            for (std::size_t channel = 0; channel < Color().size(); ++channel) {
                double sum = 0.0;
                for (int sample = 0; sample < Samples; ++sample) {
                    sum += levels[static_cast<std::size_t>(pixel) * Samples + sample][channel];
                }
                picture[static_cast<std::size_t>(pixel) * figure_test::Channels + channel] =
                    static_cast<std::uint8_t>(Round(sum / Samples));
            }
        }
        return picture;
    }

private:
    static constexpr double SidewaysTurn = 0.7; // The figure shows its front and one side.

    static double Round(double level) {
        return std::floor(std::clamp(level, 0.0, White) + 0.5);
    }

    int PixelOf(int x, int y) const {
        return (y - area.top) * columns + x - area.left;
    }

    double PixelNoise(int pixel) const {
        return ColorNoise(area.left + pixel % columns + 0.5, area.top + pixel / columns + 0.5);
    }

    void ReadSamples() {
        samples.resize(static_cast<std::size_t>(Pixels()) * Samples);
        coverage.resize(static_cast<std::size_t>(Pixels()));
        for (int pixel = 0; pixel < Pixels(); ++pixel) {
            int covered = 0;
            Hit first;
            double firstLight = 0.0;
            for (int sample = 0; sample < Samples; ++sample) {
                const SamplePlace place = PlaceOf(sample, Samples);
                const Vec direction = camera.Direction(area.left + pixel % columns + place.x,
                    area.top + pixel / columns + place.y);
                SceneSample& read = samples[static_cast<std::size_t>(pixel) * Samples + sample];
                const Hit hit = room.solids.Trace(camera.eye, direction);
                if (hit.brush != NoBrush) {
                    const Vec surface = camera.eye + direction * hit.distance;
                    read.texture = room.Texture(hit.brush, surface);
                    // The light of a map changes slowly, so the samples of a pixel on one surface share it.
                    const bool isSameSurface = sample > 0 && hit.brush == first.brush &&
                        Dot(hit.normal, first.normal) > 0.5;
                    if (isSameSurface) {
                        read.light = firstLight;
                    } else {
                        read.light = LightLevel(room.Light(surface, hit.normal));
                    }
                    if (sample == 0) {
                        first = hit;
                        firstLight = read.light;
                    }
                }
                read.depth = StoredDepth(hit.distance);
                const Hit figureHit = shape.Trace(camera.eye, direction);
                if (figureHit.brush != NoBrush && figureHit.distance < hit.distance) {
                    read.isFigure = true;
                    read.figureDepth = StoredDepth(figureHit.distance);
                    read.figureShading = FigureShape::Shading(figureHit.normal);
                    ++covered;
                }
            }
            coverage[static_cast<std::size_t>(pixel)] = static_cast<std::uint8_t>(covered * 255 / Samples);
        }
        figure = figure_test::FindFigure(coverage, columns, rows);
    }

    const Room& room;
    Camera camera;
    FigureShape shape;
    Area area;
    int columns = 0;
    int rows = 0;
    std::vector<SceneSample> samples;
    std::vector<std::uint8_t> coverage;
    figure_test::Figure figure;
    double floorLight = 0.0;
};

// Three walls, three figures and both qualities in one view.
void MeasureView(const Window& window, const Setup& setup, int map, Study& study) {
    std::vector<Occlusion> shades;
    std::vector<Occlusion> shadesWithoutFigure;
    for (const Quality quality : Qualities) {
        shades.push_back(window.MakeShade(quality, setup.constants, setup.order));
        shadesWithoutFigure.push_back(window.MakeShade(quality, setup.constants, Order::BeforePlayers));
    }
    for (const double wallTexture : WallTextures) {
        const std::vector<Color> walls = window.Walls(wallTexture);
        for (const Color& level : walls) {
            study.level += (level[0] + level[1] + level[2]) / 3.0;
        }
        study.light += window.SumOfLight();
        study.samples += static_cast<double>(walls.size());
        for (std::size_t quality = 0; quality < Qualities.size(); ++quality) {
            Measured& measured = study.qualities[quality];
            std::vector<Color> alone = walls;
            window.Shade(shadesWithoutFigure[quality], alone, measured, true);
            const std::vector<std::uint8_t> withoutFigure = window.Resolve(alone);
            for (const double figureTexture : FigureTextures) {
                std::vector<Color> plain = walls;
                window.AddFigure(plain, figureTexture);
                std::vector<Color> shaded = setup.order == Order::BeforePlayers ? alone : plain;
                if (setup.order == Order::BeforePlayers) {
                    window.AddFigure(shaded, figureTexture);
                } else {
                    window.Shade(shades[quality], shaded, measured, false);
                }
                const std::vector<std::uint8_t> picture = window.Resolve(shaded);
                measured.changedByFigure += window.CountChangesOutside(picture, withoutFigure);
                const Contrast before = figure_test::Measure(window.Resolve(plain), window.Figure());
                const Contrast after = figure_test::Measure(picture, window.Figure());
                const auto index = static_cast<std::size_t>(map);
                measured.edge[index].before.push_back(before.edge);
                measured.edge[index].after.push_back(after.edge);
                measured.ring[index].before.push_back(before.ring);
                measured.ring[index].after.push_back(after.ring);
            }
        }
    }
    ++study.views;
}

void Append(Series& all, const Series& more) {
    all.before.insert(all.before.end(), more.before.begin(), more.before.end());
    all.after.insert(all.after.end(), more.after.begin(), more.after.end());
}

void Merge(Study& all, const Study& more) {
    for (std::size_t quality = 0; quality < Qualities.size(); ++quality) {
        Measured& into = all.qualities[quality];
        const Measured& from = more.qualities[quality];
        for (std::size_t map = 0; map < from.edge.size(); ++map) {
            Append(into.edge[map], from.edge[map]);
            Append(into.ring[map], from.ring[map]);
        }
        into.mostLost = std::max(into.mostLost, from.mostLost);
        into.mostGained = std::max(into.mostGained, from.mostGained);
        into.changedByFigure += from.changedByFigure;
    }
    all.views += more.views;
    all.light += more.light;
    all.level += more.level;
    all.samples += more.samples;
}

Study Run(const Setup& setup) {
    const int rooms = setup.maps * RoomsPerMap;
    std::vector<Study> parts(static_cast<std::size_t>(rooms));
    const auto measureRoom = [&](int number) {
        constexpr std::uint64_t Seed = 20261230;
        const int map = number / RoomsPerMap;
        const Room room = MakeRoom(map, number % RoomsPerMap);
        Random random(Seed + static_cast<std::uint64_t>(number));
        for (const Place& place : FindPlaces(room, setup.sighting, PlacesPerRoom, random)) {
            const Window window(room, place, setup.sighting);
            if (window.Figure().Usable()) {
                MeasureView(window, setup, map, parts[static_cast<std::size_t>(number)]);
            }
        }
    };
    // Other suites run at the same time, so this one leaves some processors free.
    constexpr int Workers = 6;
    smoke_test::InParallel(Workers, [&](int worker) {
        for (int number = worker; number < rooms; number += Workers) {
            measureRoom(number);
        }
    });
    Study study;
    for (const Study& part : parts) {
        Merge(study, part);
    }
    return study;
}

// Limits ----------------------------------------------------------------------

struct FairLimits {
    Limits edge;
    Limits ring;
    // Of the mean change on one map.
    double lowestMap = -2.5;
    double highestMap = 0.5;
};

FairLimits UsualLimits() {
    Limits both;
    both.lowestMean = -1.2;
    both.highestMean = 0.3;
    both.largestChange = 16.0;
    both.lostShare = 0.005;
    both.gainedShare = 0.005;
    FairLimits limits;
    limits.edge = both;
    limits.ring = both;
    // By this number, more figures may go from clear to weak than along the outline.
    limits.ring.lostShare = 0.01;
    return limits;
}

void Print(const std::string& name, const Result& result, double lowestMap, double highestMap) {
    std::printf("     %s: %zu figures, contrast %.2f to %.2f, mean %+.3f, by map %+.2f to %+.2f, 99 %% within %.2f, "
                "%.2f %% beyond the limit, extremes %+.1f / %+.1f, weak %.2f to %.2f %%, became weak %.2f %%, "
                "lost %.2f %%, gained %.2f %%\n",
        name.c_str(), result.figures, result.before, result.after, result.mean, lowestMap, highestMap, result.size99,
        100.0 * result.largeShare, result.lowest, result.highest, 100.0 * result.weakBefore, 100.0 * result.weakAfter,
        100.0 * result.becameWeak, 100.0 * result.lost, 100.0 * result.gained);
}

// limits holds those of one number of Contrast.
bool IsFair(const std::string& name, const std::array<Series, Maps>& maps, const Limits& limits, double lowestMap,
    double highestMap) {
    Series all;
    double lowest = std::numeric_limits<double>::infinity();
    double highest = -lowest;
    for (const Series& map : maps) {
        // A study can leave maps out.
        if (map.before.empty()) {
            continue;
        }
        Append(all, map);
        const Result result = Compare(map.before, map.after, limits.largeChange);
        lowest = std::min(lowest, result.mean);
        highest = std::max(highest, result.mean);
    }
    const Result result = Compare(all.before, all.after, limits.largeChange);
    Print(name, result, lowest, highest);
    return Passes(result, limits) && lowest >= lowestMap && highest <= highestMap;
}

bool IsEdgeFair(const Measured& measured, const FairLimits& limits) {
    return IsFair("edge", measured.edge, limits.edge, limits.lowestMap, limits.highestMap);
}

bool IsRingFair(const Measured& measured, const FairLimits& limits) {
    return IsFair("ring", measured.ring, limits.ring, limits.lowestMap, limits.highestMap);
}

void CheckStudy(Checks& checks, const Study& study, const FairLimits& limits) {
    constexpr int FewestViews = 360;
    checks.AtLeast("views", study.views, FewestViews);
    std::printf("     mean light on the walls %.1f levels, with textures %.1f\n", study.light / study.samples,
        study.level / study.samples);
    for (std::size_t quality = 0; quality < Qualities.size(); ++quality) {
        const std::string name = QualityNames[quality];
        const Measured& measured = study.qualities[quality];
        checks.True(name + ", contrast along the edge", IsEdgeFair(measured, limits));
        checks.True(name + ", contrast with the ring", IsRingFair(measured, limits));
        checks.AtMost(name + ", pixels beside a figure that it changes",
            static_cast<double>(measured.changedByFigure), 0.0);
        checks.AtMost(name + ", levels below 65 % of the pixel", measured.mostLost, 1.0);
        checks.AtMost(name + ", levels that a pixel gains", measured.mostGained, 0.0);
    }
}

void TestSighting(Checks& checks, const Sighting& sighting) {
    SetGamma(2.2f, 0.0f);
    Setup setup;
    setup.sighting = sighting;
    CheckStudy(checks, Run(setup), UsualLimits());
}

void TestBrightest(Checks& checks) {
    SetGamma(3.0f, 2.0f);
    Setup setup;
    setup.sighting = CrouchingInCorner;
    FairLimits limits = UsualLimits();
    for (Limits* number : {&limits.edge, &limits.ring}) {
        number->lowestMean = -2.0;
        number->largeShare = 0.03;
        // The design has no other limits for this setting.
        number->largestChange = White;
        number->moreWeakShare = 1.0;
        number->lostShare = 1.0;
        number->gainedShare = 1.0;
    }
    limits.lowestMap = -White;
    limits.highestMap = White;
    CheckStudy(checks, Run(setup), limits);
}

// The mean brightness of a whole view as night vision weighs it, in levels.
struct ViewBrightness {
    double usual = 0.0;
    std::array<double, Qualities.size()> shaded{};
};
// One for each brightness of the walls.
using WholeView = std::array<ViewBrightness, std::size(WallTextures)>;

double BrightnessOf(const Color& color) {
    const auto channel = [&color](std::size_t index) { return static_cast<float>(color[index]); };
    return cse::nightvision::Luminance({channel(0), channel(1), channel(2)});
}

// Without the other player. Reads only some pixels, evenly spread, which is enough for a mean.
WholeView MeasureWholeView(const Room& room, const Place& place, const Constants& constants) {
    constexpr int Step = 8;
    constexpr double Middle = 0.5;
    const Camera camera = Look(place.eye, place.feet + Vec{0.0, 0.0, MiddleOfPlayer}, Width, Height, UsualField,
        Samples);
    const auto depth = [&](int x, int y, int sample) {
        const SamplePlace at = PlaceOf(sample, Samples);
        return StoredDepth(room.solids.Trace(camera.eye, camera.Direction(x + at.x, y + at.y)).distance);
    };
    std::vector<Occlusion> shades;
    for (const Quality quality : Qualities) {
        shades.emplace_back(camera.view, quality, constants, depth, Area{0, 0, Width, Height});
    }
    WholeView views{};
    int pixels = 0;
    for (int y = Step / 2; y < Height; y += Step) {
        for (int x = Step / 2; x < Width; x += Step) {
            ++pixels;
            const Vec direction = camera.Direction(x + Middle, y + Middle);
            const Hit hit = room.solids.Trace(camera.eye, direction);
            if (hit.brush == NoBrush) {
                continue;
            }
            const Vec surface = camera.eye + direction * hit.distance;
            const Color texture = room.Texture(hit.brush, surface);
            const double light = LightLevel(room.Light(surface, hit.normal));
            for (std::size_t wall = 0; wall < views.size(); ++wall) {
                Color scene;
                for (std::size_t channel = 0; channel < scene.size(); ++channel) {
                    const double level = TextureLevel(std::min(texture[channel] * WallTextures[wall], 1.0)) * light;
                    scene[channel] = std::round(level * White);
                }
                views[wall].usual += BrightnessOf(scene);
                for (std::size_t quality = 0; quality < shades.size(); ++quality) {
                    const Cover cover = shades[quality].Composite(x, y, scene);
                    Color shaded;
                    for (std::size_t channel = 0; channel < shaded.size(); ++channel) {
                        shaded[channel] = Blend(scene[channel], cover, static_cast<int>(channel));
                    }
                    views[wall].shaded[quality] += BrightnessOf(shaded);
                }
            }
        }
    }
    for (ViewBrightness& view : views) {
        view.usual /= pixels;
        for (double& shaded : view.shaded) {
            shaded /= pixels;
        }
    }
    return views;
}

// One view in each room.
std::vector<WholeView> MeasureWholeViews(const Sighting& sighting, const Constants& constants) {
    constexpr int Rooms = Maps * RoomsPerMap;
    std::vector<WholeView> views(Rooms);
    std::vector<char> found(Rooms);
    smoke_test::InParallel(Rooms, [&](int number) {
        constexpr std::uint64_t Seed = 20261230;
        const auto index = static_cast<std::size_t>(number);
        const Room room = MakeRoom(number / RoomsPerMap, number % RoomsPerMap);
        Random random(Seed + static_cast<std::uint64_t>(number));
        const std::vector<Place> places = FindPlaces(room, sighting, 1, random);
        if (!places.empty()) {
            views[index] = MeasureWholeView(room, places[0], constants);
            found[index] = 1;
        }
    });
    std::vector<WholeView> result;
    for (std::size_t index = 0; index < views.size(); ++index) {
        if (found[index] != 0) {
            result.push_back(views[index]);
        }
    }
    return result;
}

// How much darker the shade makes whole views.
struct Fall {
    double usual = 0.0;        // Mean brightness without the shade, in levels.
    double mean = 0.0;         // Levels.
    double largest = 0.0;      // Levels, of one view.
    double largestShare = 0.0; // Of the brightness of that view.
};

Fall FallOf(const std::vector<WholeView>& views, std::size_t wall, std::size_t quality) {
    Fall fall;
    for (const WholeView& view : views) {
        const double change = view[wall].usual - view[wall].shaded[quality];
        fall.usual += view[wall].usual;
        fall.mean += change;
        fall.largest = std::max(fall.largest, change);
        fall.largestShare = std::max(fall.largestShare, change / view[wall].usual);
    }
    fall.usual /= static_cast<double>(views.size());
    fall.mean /= static_cast<double>(views.size());
    return fall;
}

// Night vision amplifies by a number divided by the brightness that it measures, so it undoes a part of the shade.
void TestNightVision(Checks& checks) {
    SetGamma(2.2f, 0.0f);
    constexpr int FewestViews = 36;
    constexpr double LeastFall = 0.1; // Levels. Shows that the views have shade.
    bool hasShade = true;
    double mean = 0.0;
    double largest = 0.0;
    double largestShare = 0.0;
    for (const auto& [place, sighting] : {std::pair{"anywhere", Anywhere}, {"at a corner", Corner}}) {
        const std::vector<WholeView> views = MeasureWholeViews(sighting, {});
        checks.AtLeast(std::string("views of a player ") + place, static_cast<double>(views.size()), FewestViews);
        for (std::size_t quality = 0; quality < Qualities.size(); ++quality) {
            for (std::size_t wall = 0; wall < std::size(WallTextures); ++wall) {
                const Fall fall = FallOf(views, wall, quality);
                std::printf("     %s, %s, walls %.2f: %.2f levels, %.3f less with shade, at most %.3f or %.2f %%\n",
                    place, QualityNames[quality], WallTextures[wall], fall.usual, fall.mean, fall.largest,
                    100.0 * fall.largestShare);
                hasShade = hasShade && fall.mean > LeastFall;
                mean = std::max(mean, fall.mean);
                largest = std::max(largest, fall.largest);
                largestShare = std::max(largestShare, fall.largestShare);
            }
        }
    }
    checks.True("the shade makes every kind of view darker", hasShade);
    checks.AtMost("levels that the brightness falls on average", mean, 1.0);
    checks.AtMost("levels that it falls in one view", largest, 2.0);
    checks.AtMost("the same as a share of the brightness", largestShare, 0.0125);
}

// The checks have to notice the mistakes that would make the effect unfair.
void TestMistakes(Checks& checks) {
    SetGamma(2.2f, 0.0f);
    Setup setup;
    setup.sighting = CrouchingInCorner;
    setup.maps = 2;
    setup.constants.strength = 1.0;
    setup.constants.largestShade = 1.0;
    const Study unlimited = Run(setup);
    setup.constants = {};
    setup.order = Order::AfterPlayers;
    const Study late = Run(setup);
    for (std::size_t quality = 0; quality < Qualities.size(); ++quality) {
        const std::string name = QualityNames[quality];
        const Measured& deep = unlimited.qualities[quality];
        checks.AtLeast(name + ", levels below 65 % of the pixel without a limit on the shade", deep.mostLost, 2.0);
        checks.True(name + ", the contrast along the edge is unfair then", !IsEdgeFair(deep, UsualLimits()));
        checks.True(name + ", the contrast with the ring too", !IsRingFair(deep, UsualLimits()));
        checks.AtLeast(name + ", pixels beside a figure that it changes when players shade",
            static_cast<double>(late.qualities[quality].changedByFigure), 1000.0);
    }
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"standing", [](Checks& checks) { TestSighting(checks, Anywhere); }},
        {"standing-in-corner", [](Checks& checks) { TestSighting(checks, Corner); }},
        {"crouching-in-corner", [](Checks& checks) { TestSighting(checks, CrouchingInCorner); }},
        {"zoomed", [](Checks& checks) { TestSighting(checks, Zoomed); }},
        {"brightest", TestBrightest},
        {"mistakes", TestMistakes},
        {"night-vision", TestNightVision},
    });
}
