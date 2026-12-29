// Compares the cover of soft smoke with today's smoke, both calculated in double precision. The limits are those of
// section 15 of the design. T is the share of the background that reaches the eye; a difference above 0 means that
// soft smoke is clearer.

#include "check.h"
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
#include <mutex>
#include <string>
#include <vector>

namespace {
using namespace smoke_test;

constexpr double FramesPerSecond = 100.0;
constexpr double TimeRounding = 1.0e-6;

const Sprite& TestSprite() {
    // CSE_SMOKE_SPRITE names gas_puff_01.spr of an installed game, for a run by hand.
    static const Sprite sprite = [] {
        const char* path = std::getenv("CSE_SMOKE_SPRITE");
        return path && *path ? LoadSprite(path) : MakeSprite();
    }();
    return sprite;
}

// Plays a smoke and stops at chosen moments.
class Playback {
public:
    Playback(const Place& where, std::uint64_t seed) : place(where), cloud(where.world, seed, FramesPerSecond) {
    }

    std::vector<Puff> At(double time) {
        while (frame / FramesPerSecond <= time + TimeRounding) {
            const double now = frame / FramesPerSecond + TimeRounding;
            while (nextGrenade < place.grenades.size() && place.grenades[nextGrenade].time <= now) {
                cloud.AddSmoke(place.grenades[nextGrenade].origin);
                ++nextGrenade;
            }
            cloud.Step();
            ++frame;
        }
        return cloud.Puffs();
    }

private:
    const Place& place;
    Cloud cloud;
    int frame = 0;
    std::size_t nextGrenade = 0;
};

Place OpenPlace() {
    return MakeScenes().places.front();
}

struct Spread {
    double mean;
    double percentile99;
    double worst;
    double shareClearer; // Percent above ClearerBy.
};

Spread SpreadOf(std::vector<double> values) {
    constexpr double ClearerBy = 0.02;
    std::sort(values.begin(), values.end());
    double sum = 0.0;
    for (const double value : values) {
        sum += value;
    }
    const auto clearer = values.end() - std::upper_bound(values.begin(), values.end(), ClearerBy);
    const std::size_t last = values.size() - 1;
    return {sum / values.size(), values[static_cast<std::size_t>(std::lround(0.99 * last))], values.back(),
        100.0 * clearer / values.size()};
}

// The average cover of a player over many clouds, for every fixed view.
void TestCover(Checks& checks) {
    constexpr int Clouds = 16;
    constexpr std::uint64_t FirstSeed = 1500;
    constexpr std::array<double, 8> Times{0.3, 1.0, 3.5, 7.5, 14.9, 16.0, 20.0, 25.3};
    constexpr std::size_t ExpectedViews = 293;
    constexpr double AlmostClear = 0.995;
    struct Cover {
        double drawn = 0.0; // Today, with the crosshair of the view.
        double aimed = 0.0; // Today, with the crosshair on each ray.
        double soft = 0.0;
    };
    const Scenes scenes = MakeScenes();
    checks.True("there are 293 views", scenes.sights.size() == ExpectedViews);
    const Sprite& sprite = TestSprite();
    std::vector<Cover> covers(scenes.sights.size() * Times.size());
    std::mutex mutex;
    InParallel(Clouds * static_cast<int>(scenes.places.size()), [&](int job) {
        const std::size_t placeIndex = job / Clouds;
        Playback playback(scenes.places[placeIndex], FirstSeed + job % Clouds);
        std::vector<Cover> own(covers.size());
        for (std::size_t time = 0; time < Times.size(); ++time) {
            const std::vector<Puff> puffs = playback.At(Times[time]);
            for (std::size_t i = 0; i < scenes.sights.size(); ++i) {
                const Sight& sight = scenes.sights[i];
                if (sight.place != placeIndex) {
                    continue;
                }
                const TodaysDrawing today(puffs, sprite, sight.eye, ViewOf(sight));
                const ReferenceSmoke soft(puffs, sprite, sight.eye);
                Cover& cover = own[i * Times.size() + time];
                for (const Ray& ray : RaysToPlayer(sight)) {
                    const TodaysDrawing aimed(puffs, sprite, sight.eye, AxesOf(AnglesTo({}, ray.direction)));
                    cover.drawn += today.Transmission(ray.direction, ray.distance);
                    cover.aimed += aimed.Transmission(ray.direction, ray.distance);
                    cover.soft += std::exp(-soft.OpticalDepth(ray.direction, ray.distance));
                }
            }
        }
        const std::lock_guard<std::mutex> lock(mutex);
        for (std::size_t i = 0; i < covers.size(); ++i) {
            covers[i].drawn += own[i].drawn / (Clouds * RaysPerPlayer);
            covers[i].aimed += own[i].aimed / (Clouds * RaysPerPlayer);
            covers[i].soft += own[i].soft / (Clouds * RaysPerPlayer);
        }
    });

    std::vector<double> drawn;
    std::vector<double> aimed;
    std::vector<double> behind;
    for (std::size_t i = 0; i < covers.size(); ++i) {
        const Cover& cover = covers[i];
        if (std::min({cover.drawn, cover.aimed, cover.soft}) >= AlmostClear) {
            continue;
        }
        const Sight& sight = scenes.sights[i / Times.size()];
        drawn.push_back(cover.soft - cover.drawn);
        aimed.push_back(cover.soft - cover.aimed);
        if (IsBehindSmoke(sight, scenes.places[sight.place])) {
            behind.push_back(cover.soft - cover.aimed);
        }
    }
    std::printf("%zu averages, %zu of them behind the cloud\n", drawn.size(), behind.size());
    const Spread onTarget = SpreadOf(aimed);
    checks.InRange("crosshair on the target, mean", onTarget.mean, -0.046, -0.036);
    checks.AtMost("crosshair on the target, 99 %", onTarget.percentile99, 0.013);
    checks.AtMost("crosshair on the target, worst average", onTarget.worst, 0.048);
    checks.AtMost("crosshair on the target, percent of averages above +0.02", onTarget.shareClearer, 1.2);
    const Spread behindCloud = SpreadOf(behind);
    checks.InRange("target behind the cloud, mean", behindCloud.mean, -0.001, 0.001);
    checks.AtMost("target behind the cloud, worst average", behindCloud.worst, 0.015);
    const Spread asDrawn = SpreadOf(drawn);
    checks.InRange("as drawn today, mean", asDrawn.mean, -0.064, -0.052);
    checks.AtMost("as drawn today, 99 %", asDrawn.percentile99, 0.018);
    checks.AtMost("as drawn today, worst average", asDrawn.worst, 0.055);
}

// From far away both drawings must agree for every single ray. This finds a sprite that is mirrored or turned.
void TestFarAway(Checks& checks) {
    constexpr int Clouds = 4;
    constexpr int RaysPerCloud = 1000;
    constexpr std::uint64_t FirstSeed = 888;
    constexpr double Time = 8.0;
    constexpr double EyeDistance = 2000.0;
    constexpr double NoWall = 5000.0;
    constexpr double AlmostClear = 0.98;
    const Place open = OpenPlace();
    double sum = 0.0;
    double largest = 0.0;
    int rays = 0;
    for (int seed = 0; seed < Clouds; ++seed) {
        const std::vector<Puff> puffs = Playback(open, FirstSeed + seed).At(Time);
        Random random(FirstSeed + seed);
        for (int i = 0; i < RaysPerCloud; ++i) {
            const Vec around = AxesOf({0.0, random.Between(0.0, 360.0)}).forward;
            const Vec eye = around * EyeDistance + Vec{0.0, 0.0, random.Between(50.0, 150.0)};
            const Vec target{random.Between(-150.0, 150.0), random.Between(-150.0, 150.0), random.Between(5.0, 150.0)};
            const Vec direction = Normalized(target - eye);
            const double today = TodaysDrawing(puffs, TestSprite(), eye, AxesOf(AnglesTo(eye, target)))
                                     .Transmission(direction, NoWall);
            if (today > AlmostClear) {
                continue;
            }
            const double soft = std::exp(-ReferenceSmoke(puffs, TestSprite(), eye).OpticalDepth(direction, NoWall));
            sum += std::fabs(soft - today);
            largest = std::max(largest, std::fabs(soft - today));
            ++rays;
        }
    }
    checks.AtLeast("rays through the smoke", rays, Clouds * RaysPerCloud / 4);
    checks.AtMost("eye 2000 units away, mean difference", sum / rays, 0.001);
    checks.AtMost("eye 2000 units away, largest difference", largest, 0.005);
}

struct RandomRay {
    Vec eye;
    Vec direction;
};

RandomRay AnyRay(Random& random) {
    const Vec eye{random.Between(-450.0, 450.0), random.Between(-450.0, 450.0), random.Between(10.0, 300.0)};
    const Vec target{random.Between(-250.0, 250.0), random.Between(-250.0, 250.0), random.Between(0.0, 200.0)};
    return {eye, Normalized(target - eye)};
}

// A surface that moves away never gets clearer, and the folds never make anything clearer.
void TestAnyRay(Checks& checks) {
    constexpr int Clouds = 16;
    constexpr int RaysPerCloud = 500;
    constexpr std::uint64_t FirstSeed = 4000;
    constexpr double FarthestSurface = 1200.0;
    constexpr double DistanceStep = 3.0;
    constexpr double Rounding = 1.0e-12;
    constexpr std::array<double, 4> Times{0.5, 5.0, 14.0, 24.0};
    const Place open = OpenPlace();
    const ReferenceNoise noise(cse::softsmoke::BuildNoiseTile());
    double largestRise = 0.0;
    double largestGain = 0.0;
    double darkest = 1.0;
    double brightest = 0.0;
    std::mutex mutex;
    InParallel(Clouds, [&](int cloud) {
        double rise = 0.0;
        double gain = 0.0;
        double low = 1.0;
        double high = 0.0;
        Playback playback(open, FirstSeed + cloud);
        Random random(FirstSeed + cloud);
        for (const double time : Times) {
            const std::vector<Puff> puffs = playback.At(time);
            for (int i = 0; i < RaysPerCloud; ++i) {
                const RandomRay ray = AnyRay(random);
                const ReferenceSmoke soft(puffs, TestSprite(), ray.eye);
                const Shade shade = soft.ShadeOf(ray.direction, 100.0 * cloud + time, noise);
                low = std::min(low, ReferenceSmoke::Darkening(shade));
                high = std::max(high, ReferenceSmoke::Darkening(shade));
                double before = 1.0;
                for (double distance = 0.0; distance <= FarthestSurface; distance += DistanceStep) {
                    const double depth = soft.OpticalDepth(ray.direction, distance);
                    const double transmission = ReferenceSmoke::Transmission(depth, shade);
                    rise = std::max(rise, transmission - before);
                    gain = std::max(gain, transmission - std::exp(-depth));
                    before = transmission;
                }
            }
        }
        const std::lock_guard<std::mutex> lock(mutex);
        largestRise = std::max(largestRise, rise);
        largestGain = std::max(largestGain, gain);
        darkest = std::min(darkest, low);
        brightest = std::max(brightest, high);
    });
    checks.AtMost("a surface moves away, largest rise of T", largestRise, Rounding);
    checks.AtMost("with the folds, largest T above exp(-tau)", largestGain, Rounding);
    checks.AtLeast("shading factor, smallest", darkest, 0.88);
    checks.AtMost("shading factor, largest", brightest, 1.0);
    checks.AtMost("shading factor, smallest of all, shows that the folds are drawn", darkest, 0.92);
}

// Sums of a picture over any rectangle.
class BoxSums {
public:
    BoxSums(int pictureWidth, int pictureHeight, const std::vector<double>& values)
        : columns(pictureWidth + 1), sums(static_cast<std::size_t>(columns) * (pictureHeight + 1)) {
        for (int y = 0; y < pictureHeight; ++y) {
            double row = 0.0;
            for (int x = 0; x < pictureWidth; ++x) {
                row += values[static_cast<std::size_t>(y) * pictureWidth + x];
                sums[Index(x + 1, y + 1)] = sums[Index(x + 1, y)] + row;
            }
        }
    }

    double Mean(int x, int y, int width, int height) const {
        return (sums[Index(x + width, y + height)] - sums[Index(x, y + height)] - sums[Index(x + width, y)]
                   + sums[Index(x, y)])
            / (width * height);
    }

private:
    std::size_t Index(int x, int y) const {
        return static_cast<std::size_t>(y) * columns + x;
    }

    int columns;
    std::vector<double> sums;
};

struct WindowSum {
    double sum = 0.0;
    double squares = 0.0;
    std::int64_t count = 0;
    std::int64_t dark = 0;

    void Add(double difference) {
        constexpr double DarkerBy = 2.0;
        sum += difference;
        squares += difference * difference;
        ++count;
        dark += difference < -DarkerBy;
    }

    void Add(const WindowSum& other) {
        sum += other.sum;
        squares += other.squares;
        count += other.count;
        dark += other.dark;
    }

    double Deviation() const {
        const double mean = sum / count;
        return std::sqrt(squares / count - mean * mean);
    }

    double PercentDark() const {
        return 100.0 * dark / count;
    }
};

struct Camera {
    Place place;
    Vec eye;
    ViewAngles angles;
};

// The same distances and angles to the smoke as in the pictures of the investigation: outdoors, through a doorway and
// in a room.
std::vector<Camera> MakeCameras() {
    const Brush floor{MakePlane({0, 0, 1}, 0)};
    const Vec grenade{0.0, 0.0, 0.03125};
    const Place outdoors{"outdoors", {{floor}}, {{0.0, grenade}}};
    const Place doorway{"doorway",
        {{floor, MakeBox({-8, 32, 0}, {8, 4000, 400}), MakeBox({-8, -4000, 0}, {8, -32, 400}),
            MakeBox({-8, -32, 112}, {8, 32, 400})}},
        {{0.0, grenade}}};
    const Place room{"room",
        {{floor, {MakePlane({-1, 0, 0}, -60)}, {MakePlane({0, -1, 0}, -60)}, {MakePlane({0, 0, -1}, -200)}}},
        {{0.0, grenade}}};
    return {
        {outdoors, {-340, -340, 60}, {4, 45}},
        {doorway, {-490, 116, 48}, {2, -15}},
        {room, {-340, -196, 98}, {5, 30}},
    };
}

// Looks for dark or bright patches of the size of a player where no player is: compares each window of 32x72 units with
// its surroundings of 64x108 units, wherever the smoke is dense.
void TestWindows(Checks& checks) {
    constexpr int Clouds = 16;
    constexpr std::uint64_t FirstSeed = 610000;
    constexpr std::array<double, 4> Times{1.0, 5.0, 12.0, 20.0};
    constexpr int Width = 480;
    constexpr int Height = 270;
    constexpr double PixelsPerTangent = 180.0;
    constexpr double PlayerWidth = 32.0;
    constexpr double PlayerHeight = 72.0;
    constexpr double Background = 100.0;
    constexpr double Dense = 0.3;
    constexpr double Farthest = 4096.0;
    constexpr double MapSize = 3000.0;
    const std::vector<Camera> cameras = MakeCameras();
    const ReferenceNoise noise(cse::softsmoke::BuildNoiseTile());
    WindowSum todaysWindows;
    WindowSum softWindows;
    std::mutex mutex;
    InParallel(Clouds * static_cast<int>(cameras.size()), [&](int job) {
        const Camera& camera = cameras[job / Clouds];
        const std::uint64_t seed = FirstSeed + job;
        const Axes view = AxesOf(camera.angles);
        Playback playback(camera.place, seed);
        Random random(seed);
        // The noise is fixed to the map, so every smoke needs its own place in it.
        const Vec move{random.Between(-MapSize, MapSize), random.Between(-MapSize, MapSize),
            random.Between(-MapSize, MapSize)};
        const double clock = random.Between(0.0, 1000.0);
        const double smokeDistance = Length(camera.place.grenades[0].origin - camera.eye);
        const int width = static_cast<int>(std::lround(PixelsPerTangent / smokeDistance * PlayerWidth));
        const int height = static_cast<int>(std::lround(PixelsPerTangent / smokeDistance * PlayerHeight));
        const int aroundWidth = 2 * width;
        const int aroundHeight = static_cast<int>(std::lround(1.5 * height));
        const double inside = static_cast<double>(width * height) / (aroundWidth * aroundHeight);
        WindowSum today;
        WindowSum soft;
        for (const double time : Times) {
            std::vector<Puff> puffs = playback.At(time);
            const TodaysDrawing todaysDrawing(puffs, TestSprite(), camera.eye, view);
            for (Puff& puff : puffs) {
                puff.centre = puff.centre + move;
            }
            const ReferenceSmoke smoke(puffs, TestSprite(), camera.eye + move);
            std::vector<double> todaysLevels(static_cast<std::size_t>(Width) * Height);
            std::vector<double> softLevels(todaysLevels.size());
            std::vector<double> transmissions(todaysLevels.size());
            for (int y = 0; y < Height; ++y) {
                for (int x = 0; x < Width; ++x) {
                    const Vec direction = Normalized(view.forward
                        + view.right * ((x + 0.5 - Width / 2.0) / PixelsPerTangent)
                        + view.up * ((Height / 2.0 - y - 0.5) / PixelsPerTangent));
                    const double distance = Farthest
                        * camera.place.world.Trace(camera.eye, camera.eye + direction * Farthest).fraction;
                    const std::size_t pixel = static_cast<std::size_t>(y) * Width + x;
                    const double depth = smoke.OpticalDepth(direction, distance);
                    const Shade shade = smoke.ShadeOf(direction, clock + time, noise);
                    const double transmission = ReferenceSmoke::Transmission(depth, shade);
                    todaysLevels[pixel] = todaysDrawing.Level(direction, distance, Background);
                    softLevels[pixel] = Background * transmission
                        + shade.grey * ReferenceSmoke::Darkening(shade) * (1.0 - transmission);
                    transmissions[pixel] = std::exp(-depth);
                }
            }
            const BoxSums todaysSums(Width, Height, todaysLevels);
            const BoxSums softSums(Width, Height, softLevels);
            const BoxSums transmissionSums(Width, Height, transmissions);
            for (int y = 0; y + aroundHeight <= Height; ++y) {
                for (int x = 0; x + aroundWidth <= Width; ++x) {
                    if (transmissionSums.Mean(x, y, aroundWidth, aroundHeight) >= Dense) {
                        continue;
                    }
                    const auto difference = [&](const BoxSums& sums) {
                        const double window =
                            sums.Mean(x + (aroundWidth - width) / 2, y + (aroundHeight - height) / 2, width, height);
                        const double all = sums.Mean(x, y, aroundWidth, aroundHeight);
                        return window - (all - inside * window) / (1.0 - inside);
                    };
                    today.Add(difference(todaysSums));
                    soft.Add(difference(softSums));
                }
            }
        }
        const std::lock_guard<std::mutex> lock(mutex);
        todaysWindows.Add(today);
        softWindows.Add(soft);
    });
    constexpr double EnoughWindows = 100000.0;
    checks.AtLeast("windows in dense smoke", static_cast<double>(softWindows.count), EnoughWindows);
    std::printf("today: deviation %.3f levels, %.3f %% darker than their surroundings\n", todaysWindows.Deviation(),
        todaysWindows.PercentDark());
    checks.AtMost("deviation in levels, limit is today's + 0.1", softWindows.Deviation(),
        todaysWindows.Deviation() + 0.1);
    checks.AtMost("percent of windows darker by more than 2 levels", softWindows.PercentDark(), 0.3);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return RunCase(argumentCount, arguments,
        {{"cover", TestCover}, {"far-away", TestFarAway}, {"any-ray", TestAnyRay}, {"windows", TestWindows}});
}
