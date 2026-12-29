// What volumetric fog reads from a map: the sun, and the grids of sun and sky.

#include "volumetric_fog_bake.h"

#include "check.h"
#include "test_map.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace cse::volfog;
using cse::fog::Fog;
using fog_test::Box;
using fog_test::OpenContents;
using fog_test::TestMap;
using smoke_test::Checks;
using smoke_test::DegreesToRadians;
using smoke_test::Vec;

using Keys = std::vector<std::pair<std::string, std::string>>;

std::string EntityText(const Keys& keys) {
    std::string text = "{\n";
    for (const auto& [key, value] : keys) {
        text += "\"" + key + "\" \"" + value + "\"\n";
    }
    return text + "}\n";
}

// A sun with a light that is bright enough.
std::string SunText(Keys keys) {
    keys.insert(keys.begin(), {{"classname", "light_environment"}, {"_light", "255 255 128 200"}});
    return EntityText({{"classname", "worldspawn"}}) + EntityText(keys);
}

std::string Name(const Keys& keys) {
    std::string name;
    for (const auto& [key, value] : keys) {
        name += (name.empty() ? "" : ", ") + key + " " + value;
    }
    return name.empty() ? "no key" : name;
}

// Angles -----------------------------------------------------------------------

void CheckDirection(Checks& checks, const std::string& name, const Sun& sun, Vec expected) {
    constexpr double Tolerance = 1.0e-6;
    const double error = std::max({std::fabs(sun.direction[0] - expected.x), std::fabs(sun.direction[1] - expected.y),
        std::fabs(sun.direction[2] - expected.z)});
    checks.True(name + ": usable", sun.usable);
    checks.AtMost(name + ": error of the direction", error, Tolerance);
}

// The direction to the sun is the opposite of the way the light travels.
Vec ToSun(double yaw, double pitch) {
    return {-std::cos(pitch * DegreesToRadians) * std::cos(yaw * DegreesToRadians),
        -std::cos(pitch * DegreesToRadians) * std::sin(yaw * DegreesToRadians), -std::sin(pitch * DegreesToRadians)};
}

void Angles(Checks& checks) {
    // By hand: light toward +x and 30 degrees down comes from (-cos 30, 0, sin 30).
    CheckDirection(checks, "toward +x, 30 down", ReadSun(SunText({{"pitch", "-30"}}), {}), {-0.8660254, 0.0, 0.5});
    CheckDirection(checks, "toward +y, 30 down", ReadSun(SunText({{"pitch", "-30"}, {"angle", "90"}}), {}),
        {0.0, -0.8660254, 0.5});

    // Every combination of the three keys; an empty text leaves the key out.
    for (const char* const angle : {"", "0", "40", "-1", "-2"}) {
        for (const char* const angles : {"", "0 0 0", "-50 120 0", "0 120 0", "-50 0 0"}) {
            for (const char* const pitch : {"", "0", "-70", "330"}) {
                Keys keys;
                double yaw = 0.0;
                double down = 0.0;
                if (*angles != 0) {
                    keys.push_back({"angles", angles});
                    down = std::string(angles).substr(0, 3) == "-50" ? -50.0 : 0.0;
                    yaw = std::string(angles).find("120") != std::string::npos ? 120.0 : 0.0;
                }
                if (*angle != 0) {
                    keys.push_back({"angle", angle});
                    yaw = std::string(angle) == "40" ? 40.0 : yaw;
                }
                if (*pitch != 0) {
                    keys.push_back({"pitch", pitch});
                    down = std::string(pitch) == "-70" ? -70.0 : std::string(pitch) == "330" ? -30.0 : down;
                }
                const Sun sun = ReadSun(SunText(keys), {});
                if (down == 0.0) {
                    checks.True(Name(keys) + ": no usable sun", !sun.usable);
                } else if (*angle == '-') {
                    CheckDirection(checks, Name(keys), sun, {0.0, 0.0, 1.0});
                } else {
                    CheckDirection(checks, Name(keys), sun, ToSun(yaw, down));
                }
            }
        }
    }
    for (const char* const pitch : {"30", "90", "180", "-180", "360", "-360"}) {
        checks.True(std::string("pitch ") + pitch + ": no usable sun",
            !ReadSun(SunText({{"pitch", pitch}}), {}).usable);
    }

    // Whatever follows a number does not change it, on any system.
    for (const char* const pitch : {"-45", "-45deg", "-45 deg", "-45,", "-45e", "-45e+", "-45.0f", "-4.5e1x", "-45x10",
             "-45-", "\t-45", "-45.", "-045"}) {
        CheckDirection(checks, std::string("pitch ") + pitch, ReadSun(SunText({{"pitch", pitch}}), {}),
            ToSun(0.0, -45.0));
    }
    CheckDirection(checks, "angle with a unit", ReadSun(SunText({{"pitch", "-45"}, {"angle", "+90deg"}}), {}),
        ToSun(90.0, -45.0));
    CheckDirection(checks, "angles where a letter ends the list", ReadSun(SunText({{"angles", "-45 90a 0"}}), {}),
        ToSun(90.0, -45.0));
    CheckDirection(checks, "angles after a letter are not read", ReadSun(SunText({{"angles", "-45a 90 0"}}), {}),
        ToSun(0.0, -45.0));
    CheckDirection(checks, "fractions", ReadSun(SunText({{"angles", "-.5e2 22.5 0"}}), {}), ToSun(22.5, -50.0));
    for (const char* const pitch : {"nan", "-nan", "inf", "-inf", "-infinity", "deg", "-deg", "-", "--45", "-.", "e1",
             "-1e999", "- 45"}) {
        checks.True(std::string("no number: pitch ") + pitch, !ReadSun(SunText({{"pitch", pitch}}), {}).usable);
    }
}

// Light -----------------------------------------------------------------------

void Light(Checks& checks) {
    const auto usable = [](const std::string& light) {
        return ReadSun(SunText({{"pitch", "-45"}, {"_light", light}}), {}).usable;
    };
    // Four numbers: a strength of 255 leaves the brightness as it is.
    checks.True("brightness 14 is not a sun", !usable("14 14 14 255"));
    checks.True("brightness 15 is a sun", usable("15 15 15 255"));
    // Exactly 15 again, but the product is a tiny bit smaller in floating point.
    checks.True("brightness 15 from another strength", usable("51 51 51 75"));
    checks.True("strength counts", !usable("150 150 150 25") && usable("150 150 150 26"));
    // Green counts most: 0.587*26 is 15.3, 0.299*50 is 14.95, 0.114*131 is 14.9.
    checks.True("each color has its weight", usable("0 26 0 255") && !usable("50 0 0 255") && !usable("0 0 131 255"));
    // Three numbers: the strength is 200. 19*200/255 is 14.9 and 20*200/255 is 15.7.
    checks.True("three numbers", !usable("19 19 19") && usable("20 20 20"));
    // One number: grey, and again a strength of 200.
    checks.True("one number", !usable("19") && usable("20"));
    checks.True("no light", !usable("") && !usable("0 0 0 200") && !usable("-255 -255 -255 200") && !usable("sun"));
    checks.True("a line with more numbers", usable("255 255 128 200 1 1 1 1"));
    // The strength is 25, not the 200 of a missing one.
    checks.True("a letter behind the strength", !usable("150 150 150 25a") && usable("150 150 150 26a"));
}

void WhichSun(Checks& checks) {
    const std::string first = SunText({{"pitch", "-30"}});
    const std::string second = SunText({{"pitch", "-60"}, {"angle", "90"}});
    CheckDirection(checks, "the last light_environment wins", ReadSun(first + second, {}), ToSun(90.0, -60.0));
    CheckDirection(checks, "and in the other order", ReadSun(second + first, {}), ToSun(0.0, -30.0));
    checks.True("a last sun that is too weak",
        !ReadSun(first + SunText({{"pitch", "-60"}, {"_light", "10 10 10 200"}}), {}).usable);
    checks.True("no light_environment", !ReadSun(EntityText({{"classname", "light"}, {"pitch", "-60"}}), {}).usable);
    checks.True("no entities", !ReadSun("", {}).usable);
    CheckDirection(checks, "the last value of a key wins", ReadSun(SunText({{"pitch", "-10"}, {"pitch", "-20"}}), {}),
        ToSun(0.0, -20.0));
    CheckDirection(checks, "braces inside a value", ReadSun(SunText({{"message", "a } b { c"}, {"pitch", "-20"}}), {}),
        ToSun(0.0, -20.0));
    CheckDirection(checks, "comment, no quotes, no line breaks",
        ReadSun("// {\n{classname light_environment _light 200 pitch -20}", {}), ToSun(0.0, -20.0));
    for (const char* const broken : {"{", "{ \"classname", "{ \"classname\"", "}", "\"", "{ classname }", "/", "//",
             "{ \"classname\" \"light_environment\" \"pitch\" \"-60\" \"_light\" \"255 255 255 200\""}) {
        checks.True(std::string("text that breaks off: ") + broken, !ReadSun(broken, {}).usable);
    }

    Fog fog;
    fog.hasSunAngle = true;
    fog.sunYaw = 90;
    fog.sunPitch = -30;
    CheckDirection(checks, "sun_angle without a sun in the map", ReadSun("", fog), {0.0, -0.8660254, 0.5});
    CheckDirection(checks, "sun_angle instead of the map's sun", ReadSun(first, fog), {0.0, -0.8660254, 0.5});
    const std::string weak = SunText({{"pitch", "40"}, {"_light", "0 0 0 0"}});
    CheckDirection(checks, "sun_angle and a map without a usable sun", ReadSun(weak, fog), {0.0, -0.8660254, 0.5});
    for (const int pitch : {-90, 0, 45, 90}) {
        fog.sunPitch = pitch;
        CheckDirection(checks, "sun_angle with pitch " + std::to_string(pitch), ReadSun("", fog), ToSun(90.0, pitch));
    }
}

void Warmth(Checks& checks) {
    const auto warmth = [](const std::string& light) {
        return ReadSun(SunText({{"pitch", "-45"}, {"_light", light}}), {}).warmth;
    };
    const auto check = [&checks](const std::string& what, double value, double expected) {
        constexpr double Tolerance = 1.0e-6;
        checks.InRange("warmth of " + what, value, expected - Tolerance, expected + Tolerance);
    };
    // 2*(r - b)/largest, by hand.
    check("a yellow sun", warmth("255 230 204 200"), 0.4);
    check("a deep yellow sun, limited", warmth("255 200 60 200"), 1.0);
    check("a grey sun", warmth("180 180 180 200"), 0.0);
    check("one number", warmth("180"), 0.0);
    check("a blue sun", warmth("150 170 200 200"), -0.5);
    check("a deep blue sun, limited", warmth("20 40 200 200"), -1.0);
    check("a green sun", warmth("100 200 50 200"), 0.5);
    check("a black sun", warmth("0 0 0 200"), 0.0);
    check("no light_environment", ReadSun("", {}).warmth, 1.0);

    Fog fog;
    fog.hasSunAngle = true;
    check("the map's sun with sun_angle", ReadSun(SunText({{"_light", "150 170 200 200"}}), fog).warmth, -0.5);
    check("sun_angle without a sun in the map", ReadSun("", fog).warmth, 1.0);
}

void StaticBrushes(Checks& checks) {
    const auto brush = [](const char* name, const char* model, const char* mode, const char* origin) {
        Keys keys = {{"classname", name}, {"model", model}};
        if (*mode != 0) {
            keys.push_back({"rendermode", mode});
        }
        if (*origin != 0) {
            keys.push_back({"origin", origin});
        }
        return EntityText(keys);
    };
    const std::string text = brush("func_wall", "*1", "", "") + brush("func_wall", "*2", "2", "")
        + brush("func_door", "*3", "0", "") + brush("func_breakable", "*4", "0", "8 -16.5 24")
        + brush("func_pushable", "*5", "4", "") + brush("func_door_rotating", "*6", "", "")
        + brush("func_illusionary", "*7", "", "") + brush("func_breakable", "*8", "5", "")
        + brush("func_wall", "models/x.mdl", "", "") + brush("func_wall", "*0", "", "") + brush("func_wall", "", "", "")
        + brush("func_water", "*9", "", "") + brush("func_wall", "*10", "1", "");
    const std::vector<StaticBrush> found = ReadStaticBrushes(text);
    std::string models;
    for (const StaticBrush& item : found) {
        models += std::to_string(item.model) + " ";
    }
    checks.True("models that block the sun: " + models, models == "1 4 5 ");
    checks.True("origin", found.size() == 3 && found[1].origin[0] == 8.0f && found[1].origin[1] == -16.5f
        && found[1].origin[2] == 24.0f && found[0].origin[0] == 0.0f);
    const std::vector<StaticBrush> unit = ReadStaticBrushes(brush("func_wall", "*1", "", "8 -16.5 24d"));
    checks.True("origin with a letter behind it", unit.size() == 1 && unit[0].origin[0] == 8.0f
        && unit[0].origin[1] == -16.5f && unit[0].origin[2] == 24.0f);

    checks.True("threads", BakeThreadCount(0) == 1 && BakeThreadCount(1) == 1 && BakeThreadCount(2) == 1
        && BakeThreadCount(3) == 2 && BakeThreadCount(9) == 8 && BakeThreadCount(64) == 8);
}

// Grids -----------------------------------------------------------------------

constexpr float SunCell = 32.0f;

Fog SunFrom(int yaw, int pitch) {
    Fog fog;
    fog.hasSunAngle = true;
    fog.sunYaw = yaw;
    fog.sunPitch = pitch;
    return fog;
}

std::shared_ptr<const FogMap> Bake(MapCopy map, const Fog& fog, float cell, unsigned threads = 0) {
    FogBake bake(std::move(map), fog, cell, threads);
    return bake.Wait();
}

std::size_t IndexOf(const Grid& grid, int x, int y, int z) {
    return (static_cast<std::size_t>(z) * grid.size[1] + y) * grid.size[0] + x;
}

int ValueAt(const Grid& grid, Vec point) {
    return grid.values[IndexOf(grid, static_cast<int>(std::floor((point.x - grid.origin[0]) / grid.cell)),
        static_cast<int>(std::floor((point.y - grid.origin[1]) / grid.cell)),
        static_cast<int>(std::floor((point.z - grid.origin[2]) / grid.cell)))];
}

struct Yard {
    TestMap map;
    Box open;
};

// A yard under the sky with a roof, a wall, a ramp, water, a room with a doorway, a pillar that is an entity, and
// another one hidden above the sky. The door in the doorway is not part of the copy, like in the game. No face passes
// exactly through a point that is looked at, where rounding would decide.
Yard MakeYard() {
    constexpr int Solid = SolidContents;
    Yard yard;
    yard.open = {{-403.0, -301.0, 3.0}, {397.0, 300.3, 259.0}};
    yard.map.Paint(yard.open, OpenContents);
    yard.map.Paint({{-403.0, -301.0, 259.0}, {397.0, 300.3, 291.0}}, SkyContents);
    yard.map.Paint({{-403.0, -301.0, 201.0}, {-105.0, 300.3, 300.0}}, Solid);
    yard.map.Paint({{85.0, -301.0, 3.0}, {107.0, 99.0, 151.0}}, Solid);
    yard.map.PaintSloped({{150.0, -200.0, 3.0}, {300.0, -50.0, 103.0}}, {-0.6, 0.0, 0.8}, -87.6, OpenContents, Solid);
    yard.map.Paint({{150.0, 100.0, 3.0}, {390.0, 290.0, 21.0}}, fog_test::WaterContents);
    yard.map.Paint({{-300.0, 40.0, 3.0}, {-120.0, 60.0, 201.0}}, Solid);
    yard.map.Paint({{-240.0, 40.0, 3.0}, {-180.0, 60.0, 113.0}}, OpenContents);
    yard.map.AddBrush({{-20.0, -20.0, 0.0}, {21.0, 19.0, 180.0}}, {-33.0, -90.0, 3.0});
    yard.map.AddBrush({{-20.0, -20.0, 0.0}, {21.0, 19.0, 30.0}}, {-33.0, 90.0, 293.0});
    return yard;
}

// The light of a cube by the rules of the design, from plain traces. -1 inside walls.
double PlainShare(const Yard& yard, const Grid& grid, int x, int y, int z, Vec toSun, int pointsPerEdge) {
    int open = 0;
    int lit = 0;
    for (int index = 0; index < pointsPerEdge * pointsPerEdge * pointsPerEdge; ++index) {
        const auto place = [&](int axis, int cube, int part) {
            return grid.origin[axis] + (cube + (part + 0.5) / pointsPerEdge) * grid.cell;
        };
        const Vec point = {place(0, x, index % pointsPerEdge), place(1, y, index / pointsPerEdge % pointsPerEdge),
            place(2, z, index / pointsPerEdge / pointsPerEdge)};
        if (!yard.map.IsWall(point)) {
            ++open;
            lit += yard.map.SeesSky(point, toSun, true) ? 1 : 0;
        }
    }
    return open > 0 ? static_cast<double>(lit) / open : -1.0;
}

void CompareSunGrid(Checks& checks, const Yard& yard, const Fog& fog, float cell) {
    const std::shared_ptr<const FogMap> made = Bake(yard.map.Copy(yard.open), fog, cell);
    const std::string name = "cubes of " + std::to_string(static_cast<int>(cell)) + " units: ";
    checks.True(name + "ready", made != nullptr);
    if (!made) {
        return;
    }
    const Grid& grid = made->sunGrid;
    const Vec toSun = ToSun(fog.sunYaw, fog.sunPitch);
    const int sizes[3] = {static_cast<int>(std::ceil(864.0 / cell)), static_cast<int>(std::ceil(665.3 / cell)),
        static_cast<int>(std::ceil(320.0 / cell))};
    checks.True(name + "size, the box plus 32 units on each side", grid.size[0] == sizes[0]
        && grid.size[1] == sizes[1] && grid.size[2] == sizes[2] && grid.origin[0] == -435.0f
        && grid.origin[1] == -333.0f && grid.origin[2] == -29.0f && grid.cell == cell);
    checks.True(name + "number of values",
        grid.values.size() == static_cast<std::size_t>(sizes[0]) * sizes[1] * sizes[2]);

    std::vector<double> middles(grid.values.size());
    for (int z = 0; z < sizes[2]; ++z) {
        for (int y = 0; y < sizes[1]; ++y) {
            for (int x = 0; x < sizes[0]; ++x) {
                middles[IndexOf(grid, x, y, z)] = PlainShare(yard, grid, x, y, z, toSun, 1);
            }
        }
    }
    int counts[3] = {};
    int wrong = 0;
    for (int z = 0; z < sizes[2]; ++z) {
        for (int y = 0; y < sizes[1]; ++y) {
            for (int x = 0; x < sizes[0]; ++x) {
                const std::size_t index = IndexOf(grid, x, y, z);
                double share = middles[index];
                const auto differs = [&](int otherX, int otherY, int otherZ) {
                    return otherX >= 0 && otherY >= 0 && otherZ >= 0 && otherX < sizes[0] && otherY < sizes[1]
                        && otherZ < sizes[2] && middles[IndexOf(grid, otherX, otherY, otherZ)] != share;
                };
                if (differs(x - 1, y, z) || differs(x + 1, y, z) || differs(x, y - 1, z) || differs(x, y + 1, z)
                    || differs(x, y, z - 1) || differs(x, y, z + 1)) {
                    share = PlainShare(yard, grid, x, y, z, toSun, 2);
                }
                if (share < 0.0) {
                    continue;
                }
                wrong += grid.values[index] != std::lround(share * 255.0) ? 1 : 0;
                ++counts[share == 0.0 ? 0 : share == 1.0 ? 2 : 1];
            }
        }
    }
    checks.AtMost(name + "open cubes that differ from a plain trace", wrong, 0);
    checks.True(name + std::to_string(counts[0]) + " dark, " + std::to_string(counts[1]) + " mixed, "
        + std::to_string(counts[2]) + " bright cubes", counts[0] > 0 && counts[1] > 0 && counts[2] > 0);
}

// The share of 64 rays, spread along a spiral over the upper half of a sphere, that end at the sky. -1 inside walls.
double PlainSkyShare(const TestMap& map, Vec point) {
    constexpr int Rays = 64;
    constexpr double GoldenAngle = 2.399963229728653;
    if (map.ContentsAt(point) == SolidContents) {
        return -1.0;
    }
    int seen = 0;
    for (int ray = 0; ray < Rays; ++ray) {
        const double height = (ray + 0.5) / Rays;
        const double level = std::sqrt(1.0 - height * height);
        const Vec direction = {level * std::cos(ray * GoldenAngle), level * std::sin(ray * GoldenAngle), height};
        seen += map.SeesSky(point, direction, false) ? 1 : 0;
    }
    return static_cast<double>(seen) / Rays;
}

// One round: the mean of the open cubes around each wall, weighted by 1/distance.
std::vector<double> PlainFill(const Grid& grid, const std::vector<double>& values) {
    std::vector<double> filled = values;
    for (int cube = 0; cube < static_cast<int>(values.size()); ++cube) {
        if (values[cube] >= 0.0) {
            continue;
        }
        double sum = 0.0;
        double weights = 0.0;
        for (int other = 0; other < static_cast<int>(values.size()); ++other) {
            const int x = other % grid.size[0] - cube % grid.size[0];
            const int y = other / grid.size[0] % grid.size[1] - cube / grid.size[0] % grid.size[1];
            const int z = other / grid.size[0] / grid.size[1] - cube / grid.size[0] / grid.size[1];
            if (std::max({std::abs(x), std::abs(y), std::abs(z)}) != 1 || values[other] < 0.0) {
                continue;
            }
            const double weight = 1.0 / std::sqrt(static_cast<double>(x * x + y * y + z * z));
            sum += weight * values[other];
            weights += weight;
        }
        if (weights > 0.0) {
            filled[cube] = sum / weights;
        }
    }
    return filled;
}

// 1-2-1 along all axes at once. A cube at the edge stands in for its missing neighbor.
double PlainSmooth(const Grid& grid, const std::vector<double>& values, int x, int y, int z) {
    double sum = 0.0;
    for (int shiftZ = -1; shiftZ <= 1; ++shiftZ) {
        for (int shiftY = -1; shiftY <= 1; ++shiftY) {
            for (int shiftX = -1; shiftX <= 1; ++shiftX) {
                const double weight = (2 - std::abs(shiftX)) * (2 - std::abs(shiftY)) * (2 - std::abs(shiftZ)) / 64.0;
                sum += weight * values[IndexOf(grid, std::clamp(x + shiftX, 0, grid.size[0] - 1),
                    std::clamp(y + shiftY, 0, grid.size[1] - 1), std::clamp(z + shiftZ, 0, grid.size[2] - 1))];
            }
        }
    }
    return sum;
}

void CompareSkyGrid(Checks& checks, const Yard& yard, const Fog& fog) {
    // The middle of the first cube is the corner of the box, so the box must not begin at a face. A larger one also
    // brings in walls that are more than two cubes thick.
    const Box box = {{yard.open.mins.x - 40.0, yard.open.mins.y - 40.0, yard.open.mins.z - 150.0}, yard.open.maxs};
    const std::shared_ptr<const FogMap> made = Bake(yard.map.Copy(box), fog, SunCell);
    const Grid& grid = made->skyGrid;
    checks.True("sky: size", grid.cell == 64.0f && grid.size[0] == 15 && grid.size[1] == 12 && grid.size[2] == 8
        && grid.origin[0] == -475.0f && grid.origin[1] == -373.0f && grid.origin[2] == -179.0f);
    std::vector<double> plain;
    for (int z = 0; z < grid.size[2]; ++z) {
        for (int y = 0; y < grid.size[1]; ++y) {
            for (int x = 0; x < grid.size[0]; ++x) {
                plain.push_back(PlainSkyShare(yard.map, {grid.origin[0] + (x + 0.5) * grid.cell,
                    grid.origin[1] + (y + 0.5) * grid.cell, grid.origin[2] + (z + 0.5) * grid.cell}));
            }
        }
    }
    const std::ptrdiff_t walls = std::count(plain.begin(), plain.end(), -1.0);
    checks.True("sky: " + std::to_string(walls) + " cubes in walls", walls > 0);
    plain = PlainFill(grid, PlainFill(grid, plain));
    for (double& value : plain) {
        value = std::max(value, 0.0);
    }
    double largest = 0.0;
    for (int z = 0; z < grid.size[2]; ++z) {
        for (int y = 0; y < grid.size[1]; ++y) {
            for (int x = 0; x < grid.size[0]; ++x) {
                const double expected = 255.0 * PlainSmooth(grid, plain, x, y, z);
                largest = std::max(largest, std::fabs(grid.values[IndexOf(grid, x, y, z)] - expected));
            }
        }
    }
    // Half a level is lost by rounding.
    checks.AtMost("sky: levels between any cube and plain traces, filled and smoothed", largest, 0.501);
}

void OpenCubes(Checks& checks) {
    const Yard yard = MakeYard();
    const Fog fog = SunFrom(27, -52);
    CompareSunGrid(checks, yard, fog, SunCell);

    // By hand, away from every edge.
    const std::shared_ptr<const FogMap> made = Bake(yard.map.Copy(yard.open), fog, SunCell);
    checks.True("under the open sky", ValueAt(made->sunGrid, {340.0, 200.0, 200.0}) == 255);
    checks.True("under the roof", ValueAt(made->sunGrid, {-330.0, 0.0, 100.0}) == 0);
    // The sun stands toward (-0.55, -0.28, 0.79): the pillar is between it and the place behind.
    checks.True("behind the pillar", ValueAt(made->sunGrid, {15.0, -70.0, 60.0}) < 128);

    CompareSkyGrid(checks, yard, fog);
    checks.True("the middle of the yard sees much sky, the room little",
        ValueAt(made->skyGrid, {250.0, 0.0, 200.0}) > 150 && ValueAt(made->skyGrid, {-300.0, 200.0, 60.0}) < 60);
}

void CubeSizes(Checks& checks) {
    const Yard yard = MakeYard();
    const Fog fog = SunFrom(-140, -38);
    for (const float cell : {16.0f, 32.0f, 64.0f}) {
        CompareSunGrid(checks, yard, fog, cell);
    }
    const auto invalid = [&](float cell) {
        FogBake bake(yard.map.Copy(yard.open), fog, cell, 1);
        return bake.Wait() == nullptr && bake.Failed();
    };
    checks.True("sizes that make no sense", invalid(0.0f) && invalid(-16.0f)
        && invalid(std::numeric_limits<float>::quiet_NaN()) && invalid(std::numeric_limits<float>::infinity()));

    // The longest edge would need 2,064 cubes of 16 units, more than a texture can have.
    TestMap tunnel;
    const Box open = {{-16480.0, 0.0, 0.0}, {16480.0, 64.0, 64.0}};
    tunnel.Paint(open, OpenContents);
    const std::shared_ptr<const FogMap> made = Bake(tunnel.Copy(open), fog, 16.0f);
    checks.True("cubes grow on a map that is too long", made && made->sunGrid.cell == 32.0f
        && made->sunGrid.size[0] == 1032 && made->sunGrid.size[1] == 4 && made->skyGrid.cell == 64.0f);

    // Here each edge would fit, but 1024*1024*34 cubes of 16 units are more than 2^25. Nearly all of it is solid,
    // which keeps the test fast.
    TestMap wide;
    const Box room = {{8000.0, 8000.0, 0.0}, {8320.0, 8320.0, 480.0}};
    wide.Paint(room, OpenContents);
    wide.Paint({{8000.0, 8000.0, 480.0}, {8320.0, 8320.0, 544.0}}, SkyContents);
    const std::shared_ptr<const FogMap> large =
        Bake(wide.Copy({{0.0, 0.0, 0.0}, {16320.0, 16320.0, 480.0}}), SunFrom(0, -90), 16.0f);
    checks.True("cubes grow on a map with too many of them", large && large->sunGrid.cell == 32.0f
        && large->sunGrid.size[0] == 512 && large->sunGrid.size[1] == 512 && large->sunGrid.size[2] == 17
        && ValueAt(large->sunGrid, {8160.0, 8160.0, 200.0}) == 255);
}

// The sky of a large map is far away. Only a few cubes at the place that is looked at are worked out.
void CheckFarSky(Checks& checks) {
    constexpr double Edge = 8192.0;
    constexpr double Middle = Edge / 2.0;
    TestMap map;
    map.Paint({{-64.0, -64.0, 0.0}, {Edge + 64.0, Edge + 64.0, Edge + 64.0}}, SkyContents);
    map.Paint({{0.0, 0.0, 0.0}, {Edge, Edge, Edge}}, OpenContents);

    // From one corner to the opposite one, about 14,100 units.
    const std::shared_ptr<const FogMap> corner =
        Bake(map.Copy({{32.0, 32.0, 32.0}, {96.0, 96.0, 96.0}}), SunFrom(225, -35), SunCell);
    checks.InRange("the sun across the whole map", ValueAt(corner->sunGrid, {64.0, 64.0, 64.0}), 255, 255);

    // All around the middle of the floor is sky, between 4,000 and 10,000 units away.
    const std::shared_ptr<const FogMap> center = Bake(
        map.Copy({{Middle, Middle, 32.0}, {Middle + 64.0, Middle + 64.0, 96.0}}), SunFrom(0, -90), SunCell);
    checks.InRange("the sky all around", ValueAt(center->skyGrid, {Middle, Middle, 64.0}), 255, 255);
}

// Values inside walls and smoothing, worked out by hand. The sun stands straight above, all faces lie between cubes.
void Walls(Checks& checks) {
    constexpr double Cell = 32.0;
    TestMap map;
    const Box open = {{0.0, 0.0, 0.0}, {416.0, 416.0, 416.0}};
    map.Paint(open, OpenContents);
    map.Paint({{0.0, 0.0, 416.0}, {416.0, 416.0, 480.0}}, SkyContents);
    // One cube in the air: the sun reaches 25 of its 26 neighbors, all but the one below.
    map.Paint({{192.0, 192.0, 192.0}, {224.0, 224.0, 224.0}}, SolidContents);
    // A thick floor below the box; a wall of three cubes.
    MapCopy copy = map.Copy({{0.0, 0.0, -64.0}, {416.0, 416.0, 416.0}});
    const std::shared_ptr<const FogMap> made = Bake(copy, SunFrom(0, -90), static_cast<float>(Cell));
    const Grid& grid = made->sunGrid;
    checks.True("size", grid.size[0] == 15 && grid.size[1] == 15 && grid.size[2] == 17);
    const auto value = [&](double x, double y, double z) {
        return static_cast<double>(ValueAt(grid, {x + Cell / 2.0, y + Cell / 2.0, z + Cell / 2.0}));
    };
    checks.InRange("next to the block, in the sun", value(160.0, 192.0, 192.0), 255, 255);
    checks.InRange("below the block, in its shadow", value(192.0, 192.0, 160.0), 0, 0);
    // Weights 6*1 + 12/sqrt(2) + 8/sqrt(3) = 19.104. One neighbor at distance 1 is dark: 1 - 1/19.104 = 0.94766.
    // The plain mean would be 25/26, or 245.
    checks.InRange("the block", value(192.0, 192.0, 192.0), 242, 242);
    checks.InRange("first cube of the floor", value(64.0, 64.0, -32.0), 255, 255);
    checks.InRange("second cube of the floor, from the second round", value(64.0, 64.0, -64.0), 255, 255);
    checks.InRange("third cube of the floor, left at 0", value(64.0, 64.0, -96.0), 0, 0);
    // The first cube of the floor under the shadow: 9 open neighbors above, the one at distance 1 is dark.
    // Weights 1 + 4/sqrt(2) + 4/sqrt(3) = 6.1378: 1 - 1/6.1378 = 0.83708.
    checks.InRange("floor under the shadow", value(192.0, 192.0, -32.0), 213, 213);
    // Its neighbors in the first cube of the floor, where a value of 9 above counts:
    // shadow at distance sqrt(2) beside it: 1 - 0.70711/6.1378 = 0.88480; at a corner: 1 - 0.57735/6.1378 = 0.90593.
    checks.InRange("floor beside the shadow", value(224.0, 192.0, -32.0), 226, 226);
    checks.InRange("floor at the corner of the shadow", value(224.0, 224.0, -32.0), 231, 231);
    // Second round, below the shadow: (0.83708 + 4*0.88480/sqrt(2) + 4*0.90593/sqrt(3))/6.1378 = 0.88500.
    checks.InRange("second cube under the shadow", value(192.0, 192.0, -64.0), 226, 226);
    // Not smoothed: the shadow has a hard edge.
    checks.InRange("shadow", value(192.0, 192.0, 64.0), 0, 0);
    checks.InRange("beside the shadow", value(224.0, 192.0, 64.0), 255, 255);

    // An entity that blocks the sun is a wall as well, not a dark place.
    TestMap pillar;
    pillar.Paint(open, OpenContents);
    pillar.Paint({{0.0, 0.0, 416.0}, {416.0, 416.0, 480.0}}, SkyContents);
    pillar.AddBrush({{0.0, 0.0, 0.0}, {32.0, 32.0, 32.0}}, {192.0, 192.0, 192.0});
    const std::shared_ptr<const FogMap> other = Bake(pillar.Copy(open), SunFrom(0, -90), static_cast<float>(Cell));
    checks.InRange("a block that is an entity", ValueAt(other->sunGrid, {208.0, 208.0, 208.0}), 242, 242);
    checks.InRange("below it", ValueAt(other->sunGrid, {208.0, 208.0, 176.0}), 0, 0);
}

void Smoothing(Checks& checks) {
    // Rays only go up: the lower half is sky and gives 1, the upper half is a closed room and gives 0.
    constexpr double Edge = 640.0;
    TestMap map;
    const Box all = {{0.0, 0.0, 0.0}, {Edge, Edge, Edge}};
    map.Paint(all, OpenContents);
    map.Paint({{0.0, 0.0, 0.0}, {Edge, Edge, Edge / 2.0}}, SkyContents);
    // The origin of the grid lies 32 units further out; this puts the faces between cubes of 64 units.
    const Box box = {{-32.0, -32.0, -32.0}, {Edge + 32.0, Edge + 32.0, Edge + 32.0}};
    const std::shared_ptr<const FogMap> made = Bake(map.Copy(box), SunFrom(0, -90), SunCell);
    const Grid& grid = made->skyGrid;
    checks.True("size", grid.cell == 64.0f && grid.size[0] == 12 && grid.size[1] == 12 && grid.size[2] == 12);
    const auto value = [&](double z) {
        return static_cast<double>(ValueAt(grid, {Edge / 2.0, Edge / 2.0, z}));
    };
    checks.InRange("two cubes below the border", value(Edge / 2.0 - 96.0), 255, 255);
    checks.InRange("below the border: 3/4", value(Edge / 2.0 - 32.0), 191, 191);
    checks.InRange("above the border: 1/4", value(Edge / 2.0 + 32.0), 64, 64);
    checks.InRange("two cubes above the border", value(Edge / 2.0 + 96.0), 0, 0);

    // A floor of four cubes below the sky. Two rounds fill the first two with 1, and smoothing comes after that:
    // 1 1 1 | 1 1 0 0 becomes 1 1 1 | 1 3/4 1/4 0. Without filling, the first cube would only have 1/4.
    TestMap ground;
    ground.Paint(all, SkyContents);
    const std::shared_ptr<const FogMap> filled =
        Bake(ground.Copy({{-32.0, -32.0, -224.0}, box.maxs}), SunFrom(0, -90), SunCell);
    const auto inFloor = [&](double depth) {
        return static_cast<double>(ValueAt(filled->skyGrid, {Edge / 2.0, Edge / 2.0, -depth}));
    };
    checks.InRange("sky above a floor", inFloor(-32.0), 255, 255);
    checks.InRange("first cube of the floor", inFloor(32.0), 255, 255);
    checks.InRange("second cube of the floor: 3/4", inFloor(96.0), 191, 191);
    checks.InRange("third cube of the floor: 1/4", inFloor(160.0), 64, 64);
    checks.InRange("fourth cube of the floor", inFloor(224.0), 0, 0);

    // The world only: a roof that is an entity does not hide the sky.
    TestMap roofed;
    roofed.Paint({{0.0, 0.0, 0.0}, {2048.0, 2048.0, 128.0}}, OpenContents);
    roofed.Paint({{0.0, 0.0, 128.0}, {2048.0, 2048.0, 192.0}}, SkyContents);
    roofed.AddBrush({{0.0, 0.0, 96.0}, {2048.0, 2048.0, 128.0}}, {});
    const std::shared_ptr<const FogMap> under =
        Bake(roofed.Copy({{0.0, 0.0, 0.0}, {2048.0, 2048.0, 128.0}}), SunFrom(0, -90), SunCell);
    // Only the lowest rays, at most 5 of 64, meet the walls before the sky.
    checks.AtLeast("sky under a roof that is an entity", ValueAt(under->skyGrid, {1024.0, 1024.0, 64.0}), 235);
    checks.InRange("sun there", ValueAt(under->sunGrid, {1024.0, 1024.0, 48.0}), 0, 0);

    // Rays spread evenly over the half sphere. A sky surface in a black ceiling, seen from below at an angle of 60
    // degrees to each side, covers 1 - cos 60 = half of it.
    TestMap hole;
    hole.Paint({{0.0, 0.0, 0.0}, {4096.0, 4096.0, 1024.0}}, OpenContents);
    constexpr double Middle = 2048.0;
    constexpr double SquareAsWideAsCircle = 0.886227; // Half the edge of a square with the area of a circle.
    const double reach = 1024.0 * 1.7320508 * SquareAsWideAsCircle;
    hole.Paint({{Middle - reach, Middle - reach, 1024.0}, {Middle + reach, Middle + reach, 1088.0}}, SkyContents);
    const std::shared_ptr<const FogMap> seen =
        Bake(hole.Copy({{0.0, 0.0, 0.0}, {4096.0, 4096.0, 1024.0}}), SunFrom(0, -90), 64.0f);
    checks.InRange("half of the sky", ValueAt(seen->skyGrid, {Middle, Middle, 16.0}) / 255.0, 0.45, 0.55);

    CheckFarSky(checks);
}

void NoSun(Checks& checks) {
    const Yard yard = MakeYard();
    MapCopy copy = yard.map.Copy(yard.open);
    copy.skyTriangles = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f};
    copy.entities = SunText({{"pitch", "20"}});
    const std::shared_ptr<const FogMap> dark = Bake(copy, {}, SunCell);
    checks.True("a single dark cube", dark && !dark->sun.usable && dark->sunGrid.values == std::vector<std::uint8_t>{0}
        && dark->sunGrid.size[0] == 1 && dark->sunGrid.size[1] == 1 && dark->sunGrid.size[2] == 1
        && dark->sunGrid.cell > 0.0f);
    checks.True("sky triangles are handed on", dark && dark->skyTriangles == copy.skyTriangles);

    copy.entities = SunText({{"pitch", "-60"}, {"angle", "40"}});
    const std::shared_ptr<const FogMap> bright = Bake(copy, {}, SunCell);
    CheckDirection(checks, "the sun of the map is used", bright->sun, ToSun(40.0, -60.0));
    checks.True("the sky does not depend on the sun", dark->skyGrid.values == bright->skyGrid.values);
    checks.True("the grid does", bright->sunGrid.values.size() > 1);
}

void Threads(Checks& checks) {
    const Yard yard = MakeYard();
    const std::shared_ptr<const FogMap> one = Bake(yard.map.Copy(yard.open), SunFrom(27, -52), 16.0f, 1);
    for (const unsigned threads : {0u, 2u, 8u}) {
        const std::shared_ptr<const FogMap> many = Bake(yard.map.Copy(yard.open), SunFrom(27, -52), 16.0f, threads);
        checks.True("the same bytes with " + std::to_string(threads) + " threads",
            many->sunGrid.values == one->sunGrid.values && many->skyGrid.values == one->skyGrid.values);
    }
}

// A large yard full of pillars.
MapCopy MakeLargeMap() {
    constexpr double Width = 2560.0;
    constexpr double Height = 512.0;
    constexpr double Step = 320.0;
    TestMap map;
    const Box open = {{0.0, 0.0, 0.0}, {Width, Width, Height}};
    map.Paint(open, OpenContents);
    map.Paint({{0.0, 0.0, Height}, {Width, Width, Height + 64.0}}, SkyContents);
    for (double x = 100.0; x < Width; x += Step) {
        for (double y = 100.0; y < Width; y += Step) {
            map.Paint({{x, y, 0.0}, {x + 90.0, y + 90.0, 100.0 + (x + y) / 16.0}}, SolidContents);
        }
    }
    return map.Copy(open);
}

double MillisecondsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void Cancel(Checks& checks) {
    constexpr double Limit = 50.0;
    constexpr int Moments = 40;
    // Another program can hold up a thread for longer than that, so the best of a few tries counts.
    constexpr int Tries = 4;
    const MapCopy map = MakeLargeMap();
    const Fog fog = SunFrom(27, -52);
    for (const unsigned threads : {1u, 4u}) {
        const auto begin = std::chrono::steady_clock::now();
        checks.True("ready without a cancel", Bake(map, fog, 16.0f, threads) != nullptr);
        const double whole = MillisecondsSince(begin);
        double slowest = 0.0;
        int unfinished = 0;
        for (int moment = 0; moment < Moments; ++moment) {
            double best = std::numeric_limits<double>::infinity();
            for (int attempt = 0; attempt < Tries && best > Limit; ++attempt) {
                auto bake = std::make_unique<FogBake>(map, fog, 16.0f, threads);
                std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(whole * moment / Moments));
                unfinished += bake->Result() ? 0 : 1;
                const auto cancel = std::chrono::steady_clock::now();
                bake.reset();
                best = std::min(best, MillisecondsSince(cancel));
            }
            slowest = std::max(slowest, best);
        }
        checks.AtMost("milliseconds until a cancel is done, " + std::to_string(threads) + " threads", slowest, Limit);
        checks.AtLeast("cancelled before the end", unfinished, Moments / 2);
    }
}

void Broken(Checks& checks) {
    const Yard yard = MakeYard();
    const auto fails = [&](const std::string& what, const std::function<void(MapCopy&)>& damage) {
        MapCopy copy = yard.map.Copy(yard.open);
        damage(copy);
        FogBake bake(std::move(copy), SunFrom(27, -52), SunCell, 2);
        const bool empty = bake.Wait() == nullptr;
        checks.True(what, empty && bake.Failed() && bake.Result() == nullptr);
    };
    const float notANumber = std::numeric_limits<float>::quiet_NaN();
    const float infinite = std::numeric_limits<float>::infinity();
    fails("no nodes", [](MapCopy& map) { map.nodes.clear(); });
    fails("no nodes and no brushes", [](MapCopy& map) {
        map.nodes.clear();
        map.brushes.clear();
    });
    fails("an empty map", [](MapCopy& map) { map = MapCopy(); });
    fails("a node that is its own child",
        [](MapCopy& map) { map.nodes[map.headNode].children[1] = map.headNode; });
    fails("a loop over several nodes", [](MapCopy& map) { map.nodes.back().children[0] = map.headNode; });
    fails("a loop in a brush", [](MapCopy& map) {
        const int head = map.brushes.front().headNode;
        map.nodes[head + 1].children[0] = head;
    });
    fails("a child out of range",
        [](MapCopy& map) { map.nodes.back().children[1] = static_cast<int>(map.nodes.size()); });
    fails("a head node out of range", [](MapCopy& map) { map.headNode = static_cast<int>(map.nodes.size()); });
    fails("a head node that is a leaf", [](MapCopy& map) { map.headNode = SolidContents; });
    fails("a brush out of range",
        [](MapCopy& map) { map.brushes.back().headNode = static_cast<int>(map.nodes.size()); });
    fails("a plane that is not a number", [&](MapCopy& map) { map.nodes[3].distance = notANumber; });
    fails("an endless normal", [&](MapCopy& map) { map.nodes[3].normal[1] = infinite; });
    fails("a brush that is nowhere", [&](MapCopy& map) { map.brushes.front().origin[2] = notANumber; });
    fails("an empty box", [](MapCopy& map) { map.maxs[1] = map.mins[1]; });
    fails("a box inside out", [](MapCopy& map) { std::swap(map.mins, map.maxs); });
    fails("a box without numbers", [&](MapCopy& map) { map.mins[0] = notANumber; });
    fails("an endless box", [&](MapCopy& map) { map.maxs[0] = infinite; });

    // A tree without branches, as deep as the map format allows, must not use up the stack of a thread.
    MapCopy deep = yard.map.Copy(yard.open);
    constexpr int Depth = 32767;
    deep.nodes.assign(Depth, MapNode{{0.0f, 0.0f, 1.0f}, 100.0f, {OpenContents, OpenContents}});
    for (int node = 0; node + 1 < Depth; ++node) {
        deep.nodes[node].distance = 200.0f - 0.005f * static_cast<float>(node);
        deep.nodes[node].children[1] = node + 1;
    }
    deep.headNode = 0;
    deep.brushes.clear();
    // Few cubes, because every ray crosses all planes.
    std::fill(std::begin(deep.mins), std::end(deep.mins), 0.0f);
    std::fill(std::begin(deep.maxs), std::end(deep.maxs), 64.0f);
    checks.True("a very deep tree", Bake(std::move(deep), SunFrom(27, -52), 64.0f) != nullptr);

    // Two ways to the same nodes are unusual, but end.
    MapCopy shared = yard.map.Copy(yard.open);
    shared.nodes.push_back({{1.0f, 0.0f, 0.0f}, 0.0f, {shared.headNode, shared.headNode}});
    shared.headNode = static_cast<int>(shared.nodes.size()) - 1;
    checks.True("a node with two parents", Bake(std::move(shared), SunFrom(27, -52), SunCell) != nullptr);

    FogBake good(yard.map.Copy(yard.open), SunFrom(27, -52), SunCell, 2);
    checks.True("the map without damage", good.Wait() != nullptr && !good.Failed() && good.Result() == good.Wait());
}

// Each part of this map is valid, but the entity text repeats one brush model as often as it likes, and every ray has
// to cross all of them.
MapCopy MakeCostlyMap() {
    constexpr int Brushes = 20000;
    constexpr int Planes = 4000;
    constexpr double Edge = 512.0;
    TestMap map;
    const Box open = {{0.0, 0.0, 0.0}, {Edge, Edge, Edge}};
    map.Paint(open, OpenContents);
    map.Paint({{0.0, 0.0, Edge}, {Edge, Edge, Edge + 64.0}}, SkyContents);
    MapCopy copy = map.Copy(open);
    BrushEntity brush = {};
    brush.headNode = static_cast<int>(copy.nodes.size());
    for (int plane = 0; plane < Planes; ++plane) {
        const bool last = plane + 1 == Planes;
        const float height = static_cast<float>(Edge) - 0.0001f * static_cast<float>(plane);
        copy.nodes.push_back(
            {{0.0f, 0.0f, 1.0f}, height, {OpenContents, last ? OpenContents : brush.headNode + plane + 1}});
    }
    std::fill(std::begin(brush.maxs), std::end(brush.maxs), static_cast<float>(Edge));
    copy.brushes.assign(Brushes, brush);
    return copy;
}

void Costly(Checks& checks) {
    constexpr double Limit = 50.0;
    constexpr int Tries = 4;
    const MapCopy costly = MakeCostlyMap();
    double best = std::numeric_limits<double>::infinity();
    for (int attempt = 0; attempt < Tries && best > Limit; ++attempt) {
        auto bake = std::make_unique<FogBake>(costly, SunFrom(27, -52), SunCell, 2);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto cancel = std::chrono::steady_clock::now();
        bake.reset();
        best = std::min(best, MillisecondsSince(cancel));
    }
    checks.AtMost("milliseconds until a cancel is done", best, Limit);

    // Without a limit this map would keep free fog, and with it the game, waiting for hours.
    constexpr std::uint64_t FewSteps = 10000000;
    FogBake limited(costly, SunFrom(27, -52), SunCell, 2, FewSteps);
    checks.True("a map that takes too much work", limited.Wait() == nullptr && limited.Failed());

    // The limit must not depend on the threads: look for the exact number of steps that a map needs.
    const Yard yard = MakeYard();
    const MapCopy plain = yard.map.Copy(yard.open);
    const auto passes = [&](unsigned threads, std::uint64_t steps) {
        FogBake bake(plain, SunFrom(27, -52), 64.0f, threads, steps);
        return bake.Wait() != nullptr;
    };
    std::uint64_t tooFew = 0;
    std::uint64_t enough = MostBakeSteps;
    checks.True("the usual limit is enough", passes(1, enough));
    while (enough - tooFew > 1) {
        const std::uint64_t middle = tooFew + (enough - tooFew) / 2;
        (passes(1, middle) ? enough : tooFew) = middle;
    }
    checks.True("the same limit with 8 threads, " + std::to_string(enough) + " steps",
        passes(8, enough) && !passes(8, enough - 1));
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments,
        {{"angles", Angles}, {"light", Light}, {"which-sun", WhichSun}, {"warmth", Warmth},
            {"static-brushes", StaticBrushes}, {"open-cubes", OpenCubes}, {"walls", Walls}, {"smoothing", Smoothing},
            {"cube-sizes", CubeSizes}, {"no-sun", NoSun}, {"threads", Threads}, {"cancel", Cancel},
            {"costly", Costly}, {"broken", Broken}});
}
