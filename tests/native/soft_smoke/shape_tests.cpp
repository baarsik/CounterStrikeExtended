// Tests the code that prepares soft smoke for the shader. ShaderSmoke reads the constants and lists as the shader does,
// in single precision; the results are compared with the reference or with a loop over all puffs.

#include "check.h"
#include "noise_sample.h"
#include "reference.h"
#include "soft_smoke_shape.h"
#include "sprite.h"
#include "todays_smoke.h"
#include "views.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace {
using namespace smoke_test;
namespace softsmoke = cse::softsmoke;

constexpr double FramesPerSecond = 100.0;
constexpr double ByteMaximum = 255.0;

const Sprite& TestSprite() {
    static const Sprite sprite = MakeSprite();
    return sprite;
}

softsmoke::SpriteDensity MakeDensity() {
    softsmoke::SpriteDensity density;
    density.Build(&TestSprite().pixels[0][0][0], Sprite::Size * Sprite::Size, Sprite::Frames);
    return density;
}

std::vector<Puff> OneSmoke(std::uint64_t seed, double time) {
    static const World ground{{{MakePlane({0, 0, 1}, 0)}}};
    Cloud cloud(ground, seed, FramesPerSecond);
    cloud.AddSmoke({0.0, 0.0, 0.03125});
    for (int frame = 0; frame <= time * FramesPerSecond; ++frame) {
        cloud.Step();
    }
    return cloud.Puffs();
}

softsmoke::Puff ToProduction(const Puff& puff) {
    return {{static_cast<float>(puff.centre.x), static_cast<float>(puff.centre.y), static_cast<float>(puff.centre.z)},
        static_cast<float>(puff.side), static_cast<float>(puff.rollDegrees), static_cast<std::uint32_t>(puff.frame),
        static_cast<std::uint8_t>(puff.alpha), static_cast<std::uint8_t>(puff.grey)};
}

std::vector<softsmoke::PuffConstants> Constants(const std::vector<Puff>& puffs, Vec eye) {
    static const softsmoke::SpriteDensity density = MakeDensity();
    const float from[3] = {static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.z)};
    std::vector<softsmoke::PuffConstants> constants;
    for (const Puff& puff : puffs) {
        softsmoke::PuffConstants made;
        if (softsmoke::MakePuffConstants(ToProduction(puff), from, density, made)) {
            constants.push_back(made);
        }
    }
    return constants;
}

// What one ray collects from the puffs before the noise is read.
struct Collected {
    float opticalDepth = 0.0f;
    float amount = 0.0f; // t, Sg, w and wz of the design.
    float greySum = 0.0f;
    float weight = 0.0f;
    float weightedFront = 0.0f;
    float nearestFront = -1.0f;
    int counted = 0; // Puffs that added anything.

    bool operator==(const Collected& other) const {
        return opticalDepth == other.opticalDepth && amount == other.amount && greySum == other.greySum
            && weight == other.weight && weightedFront == other.weightedFront && nearestFront == other.nearestFront
            && counted == other.counted;
    }
};

float LensShare(float t) {
    t = std::min(std::max(t, -1.0f), 1.0f);
    return 0.5f + t * (3.0f - t * t) * 0.25f;
}

float BallShare(float x) {
    x = std::min(std::max(x, -1.0f), 1.0f);
    return 0.5f + (x * std::sqrt(1.0f - x * x) + std::asin(x)) / static_cast<float>(Pi);
}

void Collect(const softsmoke::PuffConstants& puff, const std::array<float, 3>& d, float distance, Collected& sum) {
    const auto dot = [&d](const float (&v)[3]) { return d[0] * v[0] + d[1] * v[1] + d[2] * v[2]; };
    const float a = dot(puff.centre);
    const float u = 0.5f + dot(puff.uAxis);
    const float v = 0.5f + dot(puff.vAxis);
    bool counts = false;
    if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) {
        const float opacity =
            puff.alpha * static_cast<float>(TestSprite().Sample(static_cast<int>(puff.frame), u, v));
        const float thickness = std::min(std::max(0.16f * a, 16.0f), 48.0f);
        const float share = LensShare((distance - a) / thickness + 0.3f)
            - LensShare((softsmoke::NearPlane - a) / thickness - 0.3f);
        const float depth =
            -std::log(std::max(1.0f - opacity, softsmoke::MinimumTransmission)) * std::max(0.0f, share);
        sum.opticalDepth += depth;
        counts = depth > 0.0f;
    }
    const float k2 = 1.02f - 0.5f * (puff.distanceSquared - a * a) / (puff.halfSide * puff.halfSide);
    if (k2 > 0.0f) {
        const float k = std::sqrt(k2);
        const float amount =
            puff.frontDensity * k2 * (1.0f - BallShare((softsmoke::NearPlane - a) / (puff.halfSide * k)));
        if (amount > 0.0f) {
            const float front = std::max(0.0f, a - 0.6f * puff.halfSide * k);
            if (sum.nearestFront < 0.0f) {
                sum.nearestFront = front;
            } else if (front < sum.nearestFront) {
                const float fade = std::exp((front - sum.nearestFront) * 0.01f);
                sum.weight *= fade;
                sum.weightedFront *= fade;
                sum.nearestFront = front;
            }
            const float weight = amount * std::exp((sum.nearestFront - front) * 0.01f);
            sum.amount += amount;
            sum.greySum += amount * puff.grey;
            sum.weight += weight;
            sum.weightedFront += weight * front;
            counts = true;
        }
    }
    sum.counted += counts;
}

std::array<float, 3> ToFloats(Vec v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

Collected CollectAll(const std::vector<softsmoke::PuffConstants>& puffs, Vec direction, double distance) {
    Collected sum;
    for (const softsmoke::PuffConstants& puff : puffs) {
        Collect(puff, ToFloats(direction), static_cast<float>(distance), sum);
    }
    return sum;
}

Collected CollectListed(const std::vector<softsmoke::PuffConstants>& puffs, const softsmoke::TileLists& lists,
    std::size_t tile, Vec direction, double distance) {
    Collected sum;
    for (std::size_t word = 0; word < lists.WordsPerTile(); ++word) {
        const std::uint32_t bits = lists.Words()[tile * lists.WordsPerTile() + word];
        for (std::size_t bit = 0; bit < softsmoke::TileLists::PuffsPerWord; ++bit) {
            if (bits & (1u << bit)) {
                Collect(puffs.at(word * softsmoke::TileLists::PuffsPerWord + bit), ToFloats(direction),
                    static_cast<float>(distance), sum);
            }
        }
    }
    return sum;
}

struct Camera {
    std::string name;
    Vec eye;
    ViewAngles angles;
    double tanHalfWidth;
    int width;
    int height;

    double TanHalfHeight() const {
        return tanHalfWidth * height / width;
    }

    softsmoke::View View() const {
        const Axes axes = AxesOf(angles);
        softsmoke::View view{};
        const auto copy = [](Vec from, float (&to)[3]) {
            to[0] = static_cast<float>(from.x);
            to[1] = static_cast<float>(from.y);
            to[2] = static_cast<float>(from.z);
        };
        copy(axes.forward, view.forward);
        copy(axes.right, view.right);
        copy(axes.up, view.up);
        view.tanHalfWidth = static_cast<float>(tanHalfWidth);
        view.tanHalfHeight = static_cast<float>(TanHalfHeight());
        view.width = width;
        view.height = height;
        return view;
    }

    // x and y in pixels from the upper left corner.
    Vec Direction(double x, double y) const {
        const Axes axes = AxesOf(angles);
        return Normalized(axes.forward + axes.right * ((2.0 * x / width - 1.0) * tanHalfWidth)
            + axes.up * ((1.0 - 2.0 * y / height) * TanHalfHeight()));
    }
};

// Whole screens from outside, from the edge, from inside and through a scope. The odd size leaves a part of a tile at
// two edges.
std::vector<Camera> MakeCameras() {
    constexpr double Normal = 1.0;
    constexpr double Wide = 1.4;
    constexpr double Scope = 0.0875; // 10 degrees.
    return {
        {"outside", {-600, 40, 53}, {0, 0}, Normal, 1280, 720},
        {"edge of the smoke, odd size", {-190, 30, 53}, {-5, 10}, Wide, 1366, 769},
        {"inside", {10, 8, 53}, {20, 75}, Wide, 1280, 720},
        {"inside, looking up", {-60, 20, 53}, {-80, 200}, Wide, 1280, 720},
        {"beside the smoke, looking past it", {-250, 0, 53}, {0, 100}, Normal, 1280, 720},
        {"above", {30, -20, 320}, {85, 0}, Normal, 1280, 720},
        {"scope", {-1900, 100, 90}, {1, -3}, Scope, 1280, 720},
    };
}

constexpr double NoSurface = 4096.0;
// The cone around a tile and the sphere around a puff are both a little larger than needed.
constexpr double MostListedPerNeeded = 2.0;
constexpr double NearSurface = 150.0;

struct TileResult {
    int differences = 0;
    std::size_t listed = 0;
    std::size_t needed = 0;
    std::size_t outsideBounds = 0;
};

// Compares the lists with a loop over all puffs for a grid of rays in every tile, up to its very corners.
TileResult CompareTiles(const Camera& camera, const std::vector<softsmoke::PuffConstants>& puffs,
    const softsmoke::TileLists& lists, int raysPerEdge) {
    constexpr int TileSize = softsmoke::TileLists::TileSize;
    const softsmoke::PixelRect bounds = lists.Bounds();
    TileResult result;
    std::vector<char> needed(puffs.size());
    for (int row = 0; row < lists.Rows(); ++row) {
        for (int column = 0; column < lists.Columns(); ++column) {
            const std::size_t tile = static_cast<std::size_t>(row) * lists.Columns() + column;
            std::fill(needed.begin(), needed.end(), static_cast<char>(0));
            for (int i = 0; i < raysPerEdge * raysPerEdge; ++i) {
                const double x = (column + static_cast<double>(i % raysPerEdge) / (raysPerEdge - 1)) * TileSize;
                const double y = (row + static_cast<double>(i / raysPerEdge) / (raysPerEdge - 1)) * TileSize;
                const Vec direction = camera.Direction(x, y);
                const Collected all = CollectAll(puffs, direction, NoSurface);
                result.differences += !(all == CollectListed(puffs, lists, tile, direction, NoSurface));
                if (all.counted > 0 && x < camera.width && y < camera.height) {
                    result.outsideBounds += x < bounds.left || x > bounds.right || y < bounds.top || y > bounds.bottom;
                }
                for (std::size_t puff = 0; puff < puffs.size(); ++puff) {
                    Collected one;
                    Collect(puffs[puff], ToFloats(direction), static_cast<float>(NoSurface), one);
                    if (one.counted > 0) {
                        needed[puff] = 1;
                    }
                }
            }
            result.needed += std::count(needed.begin(), needed.end(), static_cast<char>(1));
            for (std::size_t word = 0; word < lists.WordsPerTile(); ++word) {
                for (std::uint32_t bits = lists.Words()[tile * lists.WordsPerTile() + word]; bits; bits &= bits - 1) {
                    ++result.listed;
                }
            }
        }
    }
    return result;
}

// The comparison goes through the tiles that exist, so it cannot notice a row or column that is missing.
bool CoversViewport(const Camera& camera, const softsmoke::TileLists& lists) {
    static constexpr int TileSize = softsmoke::TileLists::TileSize;
    const auto covers = [](int tiles, int pixels) {
        return tiles * TileSize >= pixels && (tiles - 1) * TileSize < pixels;
    };
    const softsmoke::PixelRect bounds = lists.Bounds();
    return covers(lists.Columns(), camera.width) && covers(lists.Rows(), camera.height)
        && lists.Words().size() == lists.WordsPerTile() * lists.Columns() * lists.Rows()
        && bounds.right <= camera.width && bounds.bottom <= camera.height;
}

void TestTiles(Checks& checks) {
    constexpr int RaysPerEdge = 9;
    softsmoke::TileLists lists; // One for all views, as in the engine.
    for (const Camera& camera : MakeCameras()) {
        for (const double time : {0.6, 9.0}) {
            const std::vector<softsmoke::PuffConstants> puffs = Constants(OneSmoke(77, time), camera.eye);
            lists.Build(camera.View(), puffs.data(), puffs.size());
            const TileResult result = CompareTiles(camera, puffs, lists, RaysPerEdge);
            const std::string name = camera.name + ", " + std::to_string(time) + " s";
            checks.True(name + ": the tiles cover the viewport", CoversViewport(camera, lists));
            checks.AtMost(name + ": rays that differ from a loop over all puffs", result.differences, 0);
            checks.AtMost(name + ": smoke outside the bounds", static_cast<double>(result.outsideBounds), 0);
            checks.AtMost(name + ": listed puffs for each one needed",
                result.needed > 0 ? static_cast<double>(result.listed) / result.needed : 0.0, MostListedPerNeeded);
        }
    }
}

// The client can have 1875 particles. All of them can be smoke, and none may be lost.
constexpr std::size_t MostPuffs = 1875;

// Puffs of any size on all sides of the eye. Thin ones next to it still count for rays that lead away from them.
void TestPuffsAroundEye(Checks& checks) {
    constexpr int RaysPerEdge = 9;
    const Camera camera{"around", {40, -60, 90}, {12, 130}, 1.4, 1280, 720};
    Random random(360);
    std::vector<Puff> puffs;
    while (puffs.size() < MostPuffs) {
        const double side = random.Between(5, 300);
        const Vec offset{random.Between(-1.0, 1.0), random.Between(-1.0, 1.0), random.Between(-1.0, 1.0)};
        puffs.push_back({camera.eye + offset * side, side, random.Between(-900, 900), random.Below(Sprite::Frames),
            190, 165});
    }
    const std::vector<softsmoke::PuffConstants> all = Constants(puffs, camera.eye);
    softsmoke::TileLists lists;
    lists.Build(camera.View(), all.data(), all.size());
    const TileResult result = CompareTiles(camera, all, lists, RaysPerEdge);
    checks.AtMost("rays that differ from a loop over all puffs", result.differences, 0);
    checks.AtMost("listed puffs for each one needed", static_cast<double>(result.listed) / result.needed,
        MostListedPerNeeded);
}

void TestManyPuffs(Checks& checks) {
    constexpr std::size_t WordsForAll = 59;
    constexpr int RaysPerEdge = 3;
    const Camera camera{"many", {-900, 0, 80}, {5, 0}, 1.0, 640, 360};
    Random random(1875);
    std::vector<Puff> puffs;
    while (puffs.size() < MostPuffs) {
        puffs.push_back({{random.Between(-1500, 1500), random.Between(-1500, 1500), random.Between(0, 400)},
            random.Between(175, 300), random.Between(-900, 900), random.Below(Sprite::Frames),
            1 + random.Below(190), 155 + random.Below(21)});
    }
    const std::vector<softsmoke::PuffConstants> all = Constants(puffs, camera.eye);
    checks.True("every puff has constants", all.size() == MostPuffs);
    softsmoke::TileLists lists;
    lists.Build(camera.View(), all.data(), all.size());
    checks.True("59 words for each tile", lists.WordsPerTile() == WordsForAll);
    checks.AtMost("1875 puffs: rays that differ from a loop over all puffs",
        CompareTiles(camera, all, lists, RaysPerEdge).differences, 0);

    // The same object with few puffs after many, and with none.
    const std::vector<softsmoke::PuffConstants> few(all.begin(), all.begin() + 33);
    lists.Build(camera.View(), few.data(), few.size());
    checks.True("two words for 33 puffs",
        lists.WordsPerTile() == 2 && lists.Words().size() == std::size_t(2) * lists.Columns() * lists.Rows());
    checks.AtMost("33 puffs after 1875: rays that differ",
        CompareTiles(camera, few, lists, RaysPerEdge).differences, 0);
    lists.Build(camera.View(), nullptr, 0);
    const softsmoke::PixelRect none = lists.Bounds();
    checks.True("no puffs, no bounds",
        lists.Words().empty() && none.left == 0 && none.top == 0 && none.right == 0 && none.bottom == 0);

    const std::vector<softsmoke::PuffConstants> behind =
        Constants({{{-1500, 0, 80}, 200, 0, 0, 190, 165}}, camera.eye);
    lists.Build(camera.View(), behind.data(), behind.size());
    checks.True("a puff behind the eye has no tiles", lists.Bounds().right == 0);
}

// The constants give the same smoke as the formulas of the design.
void TestConstants(Checks& checks) {
    constexpr int RaysPerCloud = 20000;
    constexpr double LargestDifferenceOfT = 0.001;
    constexpr double LargestDifferenceOfGrey = 0.05;
    constexpr double LargestDifferenceOfFront = 0.5;
    // The weights of the front jump where a puff begins to count, so thin smoke is left out there.
    constexpr double ThinSmoke = 0.05;
    double transmission = 0.0;
    double grey = 0.0;
    double front = 0.0;
    int smoky = 0;
    const ReferenceNoise noNoise{std::vector<std::uint8_t>(softsmoke::NoiseBytes)};
    for (int cloud = 0; cloud < 6; ++cloud) {
        const std::vector<Puff> puffs = OneSmoke(300 + cloud, 0.4 + 4.0 * cloud);
        Random random(cloud);
        // The last eyes are exactly in, above and below the middle of a puff.
        std::vector<Vec> eyes;
        for (int i = 0; i < 20; ++i) {
            eyes.push_back({random.Between(-500, 500), random.Between(-500, 500), random.Between(10, 300)});
        }
        eyes.push_back({3000.0, -2500.0, 800.0});
        for (const double above : {0.0, 60.0, -30.0}) {
            Vec eye = puffs.front().centre;
            eye = {static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.z)};
            eyes.push_back(eye + Vec{0.0, 0.0, above});
        }
        for (const Vec eye : eyes) {
            std::vector<Puff> rounded = puffs;
            for (Puff& puff : rounded) {
                puff.centre = {static_cast<float>(puff.centre.x), static_cast<float>(puff.centre.y),
                    static_cast<float>(puff.centre.z)};
            }
            const Vec from{static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.z)};
            const std::vector<softsmoke::PuffConstants> constants = Constants(rounded, from);
            const ReferenceSmoke reference(rounded, TestSprite(), from);
            for (int i = 0; i < RaysPerCloud / static_cast<int>(eyes.size()); ++i) {
                const Vec target{random.Between(-250, 250), random.Between(-250, 250), random.Between(0, 200)};
                const Vec direction = Normalized(target - from);
                const double distance = random.Between(5.0, 5000.0);
                const Collected sum = CollectAll(constants, direction, distance);
                const double depth = reference.OpticalDepth(direction, distance);
                transmission = std::max(transmission, std::fabs(std::exp(-sum.opticalDepth) - std::exp(-depth)));
                const Shade shade = reference.ShadeOf(direction, 0.0, noNoise);
                if (sum.amount > ThinSmoke) {
                    grey = std::max(grey, std::fabs(sum.greySum / sum.amount - shade.grey));
                    front = std::max(front, std::fabs(sum.weightedFront / sum.weight - shade.front));
                    ++smoky;
                }
            }
        }
    }
    checks.AtLeast("rays through smoke", smoky, RaysPerCloud);
    checks.AtMost("largest difference of T", transmission, LargestDifferenceOfT);
    checks.AtMost("largest difference of the grey, levels", grey, LargestDifferenceOfGrey);
    checks.AtMost("largest difference of the front, units", front, LargestDifferenceOfFront);
}

void TestDensity(Checks& checks) {
    constexpr double RelativeRounding = 1.0e-5;
    const softsmoke::SpriteDensity density = MakeDensity();
    for (int frame = 0; frame < Sprite::Frames; ++frame) {
        for (const int alpha : {1, 60, 190, 255}) {
            double sum = 0.0;
            for (const auto& row : TestSprite().pixels[frame]) {
                for (const std::uint8_t pixel : row) {
                    sum -= std::log(1.0 - alpha / ByteMaximum * (pixel / ByteMaximum));
                }
            }
            const double expected = 8.0 / Pi * sum / (Sprite::Size * Sprite::Size);
            const double made = density.FrontDensity(frame, static_cast<std::uint8_t>(alpha));
            checks.AtMost("frame " + std::to_string(frame) + ", alpha " + std::to_string(alpha) + ": relative error",
                std::fabs(made / expected - 1.0), RelativeRounding);
        }
    }
    checks.True("a frame that does not exist shows frame 0",
        density.ValidFrame(2) == 0 && density.FrontDensity(2, 190) == density.FrontDensity(0, 190));
    checks.True("no sprite, no density", softsmoke::SpriteDensity().FrontDensity(0, 190) == 0.0f);

    const std::uint8_t solid[4] = {255, 255, 255, 255};
    softsmoke::SpriteDensity opaque;
    opaque.Build(solid, sizeof(solid), 1);
    const double expected = 8.0 / Pi * -std::log(softsmoke::MinimumTransmission);
    checks.AtMost("a solid sprite has a finite density: relative error",
        std::fabs(opaque.FrontDensity(0, 255) / expected - 1.0), RelativeRounding);
}

void TestInvisiblePuffs(Checks& checks) {
    constexpr float NotANumber = std::numeric_limits<float>::quiet_NaN();
    constexpr float Infinite = std::numeric_limits<float>::infinity();
    const softsmoke::SpriteDensity density = MakeDensity();
    const float eye[3] = {0.0f, 0.0f, 0.0f};
    const softsmoke::Puff good{{100.0f, 0.0f, 0.0f}, 200.0f, 30.0f, 1, 190, 165};
    softsmoke::PuffConstants constants;
    checks.True("a normal puff is visible", softsmoke::MakePuffConstants(good, eye, density, constants));
    checks.True("alpha, grey, size and frame arrive",
        constants.alpha == 190.0f / 255.0f && constants.grey == 165.0f && constants.halfSide == 100.0f
            && constants.frame == 1.0f && constants.distanceSquared == 10000.0f);
    const auto invisible = [&](const std::string& name, softsmoke::Puff puff) {
        checks.True(name, !softsmoke::MakePuffConstants(puff, eye, density, constants));
    };
    softsmoke::Puff puff = good;
    puff.alpha = 0;
    invisible("transparent", puff);
    for (const float side : {0.0f, -10.0f, NotANumber, Infinite}) {
        puff = good;
        puff.side = side;
        invisible("side " + std::to_string(side), puff);
    }
    puff = good;
    puff.origin[2] = NotANumber;
    invisible("origin is not a number", puff);
    puff = good;
    puff.origin[0] = 1.0e25f;
    invisible("so far away that the squared distance is not finite", puff);
    puff = good;
    puff.rollDegrees = Infinite;
    invisible("roll is not finite", puff);
    puff = good;
    puff.alpha = 1;
    checks.True("the faintest puff is not dropped", softsmoke::MakePuffConstants(puff, eye, density, constants));
}

// The same eye and ray give exactly the same smoke wherever the player looks. Today's smoke changes.
void TestTurning(Checks& checks) {
    constexpr int Rays = 4000;
    constexpr double TurnedBy = 15.0;
    constexpr int TileSize = softsmoke::TileLists::TileSize;
    int differences = 0;
    double todaysLargest = 0.0;
    Random random(15);
    for (const Vec eye : {Vec{-400, 30, 53}, Vec{-120, 10, 53}, Vec{0, 100, 320}}) {
        const std::vector<Puff> puffs = OneSmoke(41, 6.0);
        const ViewAngles first = AnglesTo(eye, {0.0, 0.0, 60.0});
        std::vector<std::vector<Collected>> results;
        std::vector<std::vector<double>> todays;
        std::vector<Vec> directions;
        for (int i = 0; i < Rays; ++i) {
            const Vec target{random.Between(-150, 150), random.Between(-150, 150), random.Between(0, 150)};
            directions.push_back(Normalized(target - eye));
        }
        for (const ViewAngles angles : {first, ViewAngles{first.pitch + TurnedBy, first.yaw},
                 ViewAngles{first.pitch - TurnedBy, first.yaw + TurnedBy}}) {
            const Camera camera{"", eye, angles, 2.0, 1280, 1280};
            const Axes axes = AxesOf(angles);
            const std::vector<softsmoke::PuffConstants> constants = Constants(puffs, eye);
            softsmoke::TileLists lists;
            lists.Build(camera.View(), constants.data(), constants.size());
            const TodaysDrawing today(puffs, TestSprite(), eye, axes);
            results.emplace_back();
            todays.emplace_back();
            for (const Vec direction : directions) {
                const double depth = Dot(direction, axes.forward);
                const double x = (Dot(direction, axes.right) / depth / camera.tanHalfWidth + 1.0) / 2.0 * camera.width;
                const double y =
                    (1.0 - Dot(direction, axes.up) / depth / camera.TanHalfHeight()) / 2.0 * camera.height;
                if (depth <= 0.0 || x < 0.0 || x >= camera.width || y < 0.0 || y >= camera.height) {
                    results.back().emplace_back();
                    todays.back().push_back(-1.0);
                    continue;
                }
                const std::size_t tile =
                    static_cast<std::size_t>(y / TileSize) * lists.Columns() + static_cast<std::size_t>(x / TileSize);
                results.back().push_back(CollectListed(constants, lists, tile, direction, NearSurface));
                todays.back().push_back(today.Transmission(direction, NearSurface));
            }
        }
        int compared = 0;
        for (std::size_t view = 1; view < results.size(); ++view) {
            for (int i = 0; i < Rays; ++i) {
                if (todays[0][i] >= 0.0 && todays[view][i] >= 0.0) {
                    differences += !(results[0][i] == results[view][i]);
                    todaysLargest = std::max(todaysLargest, std::fabs(todays[0][i] - todays[view][i]));
                    ++compared;
                }
            }
        }
        checks.AtLeast("rays on the screen in two views", compared, Rays);
    }
    checks.AtMost("turned view, same eye and ray: rays that change", differences, 0);
    checks.AtLeast("today's largest change of T, shows that the views differ", todaysLargest, 0.05);
}

int ByteDifference(std::uint8_t a, std::uint8_t b) {
    return std::abs(static_cast<int>(a) - static_cast<int>(b));
}

// The whole tile against the reference.
void TestNoise(Checks& checks) {
    const std::vector<std::uint8_t> made = softsmoke::BuildNoiseTile();
    const ReferenceNoise reference = ReferenceNoise::Make();
    checks.True("size of the tile",
        made.size() == softsmoke::NoiseBytes && made.size() == reference.Bytes().size());
    int largest = 0;
    double lightSum = 0.0;
    double lightSquares = 0.0;
    for (std::size_t i = 0; i < made.size(); ++i) {
        largest = std::max(largest, ByteDifference(made[i], reference.Bytes()[i]));
        if (i % softsmoke::NoiseChannels == 1) {
            const double light =
                made[i] / ByteMaximum * softsmoke::NoiseLightRange + softsmoke::NoiseLightMinimum;
            lightSum += light;
            lightSquares += light * light;
        }
    }
    const double texels = static_cast<double>(made.size() / softsmoke::NoiseChannels);
    checks.AtMost("largest difference from the reference, steps of a byte", largest, 1);
    checks.InRange("mean of the light", lightSum / texels, -0.01, 0.01);
    checks.InRange("deviation of the light", std::sqrt(lightSquares / texels), 0.99, 1.01);
}

// Some texels that are fixed in noise_sample.h, so that every platform and every later version builds the same folds.
void TestNoiseSample(Checks& checks) {
    const std::vector<std::uint8_t> made = softsmoke::BuildNoiseTile();
    int largest = 0;
    for (const NoiseTexel& texel : NoiseSample) {
        const std::size_t index = softsmoke::NoiseChannels
            * ((static_cast<std::size_t>(texel.z) * softsmoke::NoiseSize + texel.y) * softsmoke::NoiseSize + texel.x);
        largest = std::max({largest, ByteDifference(made.at(index), texel.density),
            ByteDifference(made.at(index + 1), texel.light)});
    }
    checks.AtMost("largest difference from the sample, steps of a byte", largest, 1);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return RunCase(argumentCount, arguments,
        {{"constants", TestConstants}, {"density", TestDensity}, {"invisible-puffs", TestInvisiblePuffs},
            {"tiles", TestTiles}, {"puffs-around-eye", TestPuffsAroundEye}, {"many-puffs", TestManyPuffs},
            {"turning", TestTurning}, {"noise", TestNoise}, {"noise-sample", TestNoiseSample}});
}
