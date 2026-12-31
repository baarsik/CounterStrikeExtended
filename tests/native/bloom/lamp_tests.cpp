// Which surfaces and sprites of a map are lamps, one rule after the other, and that a map with hostile numbers cannot
// ask for more than the limits.

#include "bloom_map.h"
#include "check.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace cse::bloom;
using smoke_test::Checks;

constexpr float kFull = 255.0f;

struct WallSettings {
    std::string texture = "wall";
    int model = 0;
    Place middle{};
    float size = 32.0f;
    Place normal{0.0f, 0.0f, 1.0f};
    LightLook light{true, kFull, kFull};
};

class TestMap {
public:
    TestMap() {
        // White lamp glass, stone, and a lamp whose picture is mostly dark.
        AddTexture("wall", 250.0f, 240.0f);
        AddTexture("stone", 150.0f, 120.0f);
        AddTexture("+0~light", 250.0f, 90.0f);
        AddTexture("wall_LAMP", 250.0f, 90.0f);
        AddTexture("sky_lamp", 250.0f, 240.0f);
        AddTexture("!water_lamp", 250.0f, 240.0f);
        AddTexture("+0~lightoff", 198.0f, 100.0f);
    }

    std::size_t Add(const WallSettings& wall) {
        MapSurface surface;
        surface.model = wall.model;
        for (std::size_t index = 0; index < map.textures.size(); ++index) {
            if (map.textures[index].name == wall.texture) {
                surface.texture = static_cast<int>(index);
            }
        }
        surface.firstCorner = map.corners.size();
        surface.corners = 4;
        surface.normal = wall.normal;
        surface.light = wall.light;
        const float half = wall.size / 2.0f;
        for (const auto& [x, y] : {std::array<float, 2>{-half, -half}, {-half, half}, {half, half}, {half, -half}}) {
            map.corners.push_back({wall.middle[0] + x, wall.middle[1] + y, wall.middle[2]});
        }
        map.surfaces.push_back(surface);
        return map.surfaces.size() - 1;
    }

    // Surfaces far away that keep a texture from counting as one that lights itself.
    void AddDarkOnes(const std::string& texture) {
        for (int index = 0; index < 3; ++index) {
            WallSettings wall;
            wall.texture = texture;
            wall.middle = {2000.0f, 200.0f * static_cast<float>(index), 0.0f};
            wall.light = {true, 20.0f, 40.0f};
            Add(wall);
        }
    }

    void AddEntity(const std::string& keys) {
        entities += "{\n" + keys + "\n}\n";
    }

    MapLamps Find() {
        map.entities = entities;
        return FindLamps(map);
    }

    bool IsLamp(std::size_t surface) {
        for (const SurfaceLamp& lamp : Find().surfaces) {
            if (lamp.surface == surface) {
                return true;
            }
        }
        return false;
    }

    MapCopy map;

private:
    void AddTexture(const std::string& name, float top, float mean) {
        map.textures.push_back({name, {top, {top, top, top}, mean}});
    }

    std::string entities;
};

void TestTextures(Checks& checks) {
    std::array<std::uint8_t, kPaletteColors * 3> palette{};
    const auto setColor = [&palette](std::size_t index, std::uint8_t red, std::uint8_t green, std::uint8_t blue) {
        palette[index * 3] = red;
        palette[index * 3 + 1] = green;
        palette[index * 3 + 2] = blue;
    };
    setColor(1, 250, 240, 200);
    setColor(2, 10, 20, 30);
    setColor(255, 255, 255, 255);

    std::vector<std::uint8_t> texels(100, 2);
    for (std::size_t index = 0; index < 10; ++index) {
        texels[index] = 1;
    }
    const TextureLook lamp = LookOf(texels.data(), texels.size(), palette.data(), false);
    checks.InRange("brightest twentieth", lamp.top, 238.4, 238.5);
    checks.True("its color", lamp.topColor == std::array<float, 3>{250.0f, 240.0f, 200.0f});
    checks.InRange("mean", lamp.mean, 40.1, 40.3);
    checks.True("a tenth of the picture is enough", IsBright(lamp));

    for (std::size_t index = 4; index < 10; ++index) {
        texels[index] = 2;
    }
    checks.True("a few texels are not", !IsBright(LookOf(texels.data(), texels.size(), palette.data(), false)));

    const std::vector<std::uint8_t> holes(64, 255);
    checks.True("the last color is white", IsBright(LookOf(holes.data(), holes.size(), palette.data(), false)));
    checks.True("but a hole in a texture with holes",
        LookOf(holes.data(), holes.size(), palette.data(), true).top == 0);
    checks.True("no texels", LookOf(nullptr, 0, palette.data(), false).top == 0);
}

void TestLight(Checks& checks) {
    checks.True("no lightmap", !LightOf(nullptr, 4, 1).known);
    checks.True("no styles", !LightOf(reinterpret_cast<const std::uint8_t*>("abc"), 1, 0).known);
    // Two styles with 100 places each: the second one switches a lamp on.
    std::vector<std::uint8_t> samples(600, 60);
    for (std::size_t index = 300; index < 600; ++index) {
        samples[index] = 100;
    }
    const LightLook both = LightOf(samples.data(), 100, 2);
    checks.InRange("two styles together", both.median, 159.9, 160.1);
    checks.InRange("and their darkest part", both.dark, 159.9, 160.1);
    for (std::size_t index = 0; index < 30; ++index) {
        samples[index] = 0;
        samples[300 + index] = 0;
    }
    const LightLook shaded = LightOf(samples.data(), 100, 2);
    checks.True("a dark tenth", shaded.dark == 0.0f && shaded.median > 159.0f);
    samples.assign(600, 200);
    checks.InRange("never brighter than white", LightOf(samples.data(), 100, 2).median, 254.9, 255.1);
}

void TestSurfaces(Checks& checks) {
    TestMap map;
    map.AddEntity("\"classname\" \"worldspawn\"");
    map.AddDarkOnes("wall_LAMP");

    WallSettings wall;
    checks.True("a bright texture that is always fully lit", map.IsLamp(map.Add(wall)));
    wall.texture = "stone";
    checks.True("no stone, however bright its light", !map.IsLamp(map.Add(wall)));
    wall.texture = "+0~light";
    wall.light = {true, 20.0f, 120.0f};
    wall.size = 512.0f;
    checks.True("a marked texture, also a large one", map.IsLamp(map.Add(wall)));
    wall.light = {true, 20.0f, 80.0f};
    checks.True("not in the dark", !map.IsLamp(map.Add(wall)));
    wall.light = {};
    checks.True("not without light", !map.IsLamp(map.Add(wall)));
    wall.light = {true, kFull, kFull};
    wall.texture = "+0~lightoff";
    checks.True("not a lamp that is off", !map.IsLamp(map.Add(wall)));
    wall.texture = "wall_LAMP";
    checks.True("no large surface because of its name", !map.IsLamp(map.Add(wall)));
    wall.size = 64.0f;
    checks.True("but a small one", map.IsLamp(map.Add(wall)));
    wall.texture = "sky_lamp";
    checks.True("no sky", !map.IsLamp(map.Add(wall)));
    wall.texture = "!water_lamp";
    checks.True("no water", !map.IsLamp(map.Add(wall)));
}

void TestSun(Checks& checks) {
    // A white wall in the sun and in the shade.
    TestMap map;
    WallSettings wall;
    const std::size_t lit = map.Add(wall);
    wall.normal = {0.0f, 0.0f, -1.0f};
    wall.light = {true, 20.0f, 60.0f};
    map.Add(wall);
    wall.normal = {1.0f, 0.0f, 0.0f};
    map.Add(wall);
    checks.True("no wall of a texture that is mostly dark", !map.IsLamp(lit));

    TestMap sunny;
    wall = {};
    std::size_t last = 0;
    for (int index = 0; index < 5; ++index) {
        last = sunny.Add(wall);
    }
    checks.True("without a sun they light themselves", sunny.IsLamp(last));
    sunny.AddEntity("\"classname\" \"light_environment\" \"pitch\" \"-60\" \"_light\" \"255 255 255 200\"");
    checks.True("in the sun nothing says so", !sunny.IsLamp(last));
    wall.normal = {0.0f, 0.0f, -1.0f};
    const std::size_t ceiling = sunny.Add(wall);
    checks.True("until one in the shade is as bright", sunny.IsLamp(ceiling) && sunny.IsLamp(last));
}

void TestEntities(Checks& checks) {
    TestMap map;
    map.AddDarkOnes("wall");
    WallSettings wall;
    wall.model = 1;
    const std::size_t window = map.Add(wall);
    checks.True("a model that no entity shows", !map.IsLamp(window));
    map.AddEntity("\"classname\" \"func_illusionary\" \"model\" \"*1\" \"rendermode\" \"2\" \"renderamt\" \"220\"");
    checks.True("a small bright glass", map.IsLamp(window));

    wall.model = 2;
    const std::size_t weak = map.Add(wall);
    map.AddEntity("\"classname\" \"func_wall\" \"model\" \"*2\" \"rendermode\" \"2\" \"renderamt\" \"120\"");
    checks.True("no glass that is nearly clear", !map.IsLamp(weak));

    wall.model = 3;
    wall.texture = "+0~light";
    const std::size_t area = map.Add(wall);
    map.AddEntity("\"classname\" \"func_buyzone\" \"model\" \"*3\"");
    checks.True("no area that nobody sees", !map.IsLamp(area));

    wall.model = 4;
    const std::size_t door = map.Add(wall);
    map.AddEntity("\"classname\" \"func_door\" \"model\" \"*4\" \"origin\" \"10 20 30\"");
    checks.True("a lamp on a door", map.IsLamp(door));

    wall.model = 5;
    const std::size_t additive = map.Add(wall);
    map.AddEntity("\"classname\" \"func_illusionary\" \"model\" \"*5\" \"rendermode\" \"5\" \"renderamt\" \"255\"");
    checks.True("no beam of light", !map.IsLamp(additive));
}

void TestSprites(Checks& checks) {
    const std::string sprite = "\"classname\" \"env_glow\" \"model\" \"sprites/Glow01.spr\" \"rendermode\" \"3\" ";
    TestMap map;
    map.AddDarkOnes("wall");
    WallSettings wall;
    const std::size_t glass = map.Add(wall);
    checks.True("a white wall alone", !map.IsLamp(glass));
    map.AddEntity(sprite + "\"renderamt\" \"100\" \"origin\" \"20 0 10\"");
    checks.True("the same beside the sprite of a glow", map.IsLamp(glass));
    checks.True("which is no lamp of its own then", map.Find().sprites.empty());

    map.AddEntity(sprite + "\"renderamt\" \"200\" \"origin\" \"0 500 0\"");
    MapLamps lamps = map.Find();
    checks.True("a strong sprite alone", lamps.sprites.size() == 1 && lamps.sprites[0].behind == 0.0f &&
        lamps.sprites[0].place == Place{0.0f, 500.0f, 0.0f});
    map.AddEntity(sprite + "\"renderamt\" \"100\" \"origin\" \"0 900 0\"");
    checks.True("no weak one in the air", map.Find().sprites.size() == 1);
    wall.texture = "stone";
    wall.middle = {0.0f, 900.0f, -10.0f};
    map.Add(wall);
    lamps = map.Find();
    checks.True("but in front of something bright", lamps.sprites.size() == 2);
    checks.InRange("which it adds", lamps.sprites.back().behind, 0.58, 0.60);
    map.AddEntity(sprite + "\"renderamt\" \"255\" \"rendercolor\" \"60 0 0\" \"origin\" \"0 1500 0\"");
    checks.True("no dark red one", map.Find().sprites.size() == 2);
    map.AddEntity("\"classname\" \"env_sprite\" \"model\" \"sprites/fire.spr\" \"rendermode\" \"5\" "
        "\"renderamt\" \"255\" \"origin\" \"0 1500 0\"");
    checks.True("no other sprite", map.Find().sprites.size() == 2);
}

// Far enough apart that no lamp is near another.
Place PlaceInGrid(std::size_t index) {
    constexpr std::size_t kColumns = 40;
    constexpr float kApart = 200.0f;
    return {static_cast<float>(index % kColumns) * kApart, static_cast<float>(index / kColumns) * kApart, 0.0f};
}

// Gives the last surface of the map other corners, clockwise as those of all surfaces here.
void SetCorners(TestMap& map, const std::vector<Place>& corners) {
    MapSurface& surface = map.map.surfaces.back();
    surface.firstCorner = map.map.corners.size();
    surface.corners = corners.size();
    map.map.corners.insert(map.map.corners.end(), corners.begin(), corners.end());
}

std::vector<Place> Round(const Place& middle, float radius, std::size_t count) {
    std::vector<Place> corners;
    for (std::size_t corner = 0; corner < count; ++corner) {
        const double angle = 2.0 * 3.14159265358979323846 * static_cast<double>(corner) / static_cast<double>(count);
        corners.push_back({middle[0] + radius * static_cast<float>(std::sin(angle)),
            middle[1] + radius * static_cast<float>(std::cos(angle)), middle[2]});
    }
    return corners;
}

double AreaOf(const std::vector<Place>& corners) {
    double sum = 0.0;
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const Place& a = corners[corner];
        const Place& b = corners[(corner + 1) % corners.size()];
        sum += static_cast<double>(a[1]) * b[0] - static_cast<double>(a[0]) * b[1];
    }
    return sum / 2.0;
}

std::vector<Place> DrawnCorners(const TestMap& map, const SurfaceLamp& lamp) {
    std::vector<Place> corners;
    for (const std::size_t corner : lamp.corners) {
        corners.push_back(map.map.corners.at(map.map.surfaces[lamp.surface].firstCorner + corner));
    }
    return corners;
}

// A round lamp keeps its shape with fewer corners, and a square one its real corners.
void TestCorners(Checks& checks) {
    constexpr float kRadius = 16.0f;
    WallSettings wall;
    for (const std::size_t count : {3, 4, 8, 9, 12, 32, 64}) {
        TestMap map;
        map.Add(wall);
        const std::vector<Place> corners = Round(wall.middle, kRadius, count);
        SetCorners(map, corners);
        const MapLamps lamps = map.Find();
        const std::string name = "a lamp of " + std::to_string(count) + " corners";
        checks.True(name + " is there", lamps.surfaces.size() == 1);
        const std::vector<Place> drawn = DrawnCorners(map, lamps.surfaces.at(0));
        checks.True(name + " is drawn with at most 8", drawn.size() == std::min(count, kMostLampCorners));
        checks.InRange(name + ", share of its area", AreaOf(drawn) / AreaOf(corners), 0.88, 1.0001);
    }
    TestMap square;
    square.Add(wall);
    std::vector<Place> corners;
    for (const auto& [from, way] : {std::pair<Place, Place>{{0, 0, 0}, {0, 1, 0}}, {{0, 10, 0}, {1, 0, 0}},
            {{10, 10, 0}, {0, -1, 0}}, {{10, 0, 0}, {-1, 0, 0}}}) {
        for (int step = 0; step < 10; ++step) {
            corners.push_back({from[0] + way[0] * static_cast<float>(step), from[1] + way[1] * static_cast<float>(step),
                0.0f});
        }
    }
    SetCorners(square, corners);
    checks.True("a square with corners along its edges keeps its area",
        AreaOf(DrawnCorners(square, square.Find().surfaces.at(0))) == AreaOf(corners));
}

// Many lamps in one place: some of them stay, whatever is elsewhere or shines to the other side.
void TestNearby(Checks& checks) {
    const auto add = [](TestMap& map, float x, float direction, std::size_t count) {
        WallSettings wall;
        wall.normal = {0.0f, 0.0f, direction};
        for (std::size_t index = 0; index < count; ++index) {
            wall.middle = {x, 0.0f, static_cast<float>(index) * 0.1f};
            map.Add(wall);
        }
    };
    TestMap map;
    add(map, 0.0f, 1.0f, 100);
    checks.True("the most lamps in one place", map.Find().surfaces.size() == kMostLampsNearby);
    add(map, 0.0f, -1.0f, 100);
    checks.True("as many to the other side", map.Find().surfaces.size() == 2 * kMostLampsNearby);
    add(map, 500.0f, 1.0f, 100);
    const MapLamps lamps = map.Find();
    checks.True("as many elsewhere", lamps.surfaces.size() == 3 * kMostLampsNearby);
    checks.True("the first of each place", lamps.surfaces.at(0).surface == 0 &&
        lamps.surfaces.at(kMostLampsNearby).surface == 100 && lamps.surfaces.at(2 * kMostLampsNearby).surface == 200);
}

void TestHostile(Checks& checks) {
    TestMap map;
    WallSettings wall;
    for (std::size_t index = 0; index < kMostSurfaceLamps + 100; ++index) {
        wall.middle = PlaceInGrid(index);
        map.Add(wall);
    }
    checks.True("the most corners of square lamps", map.Find().surfaces.size() == kMostDrawnCorners / 4);

    TestMap round;
    for (std::size_t index = 0; index < kMostSurfaceLamps; ++index) {
        wall.middle = PlaceInGrid(index);
        round.Add(wall);
        SetCorners(round, Round(wall.middle, 16.0f, 64));
    }
    checks.True("the most corners of round lamps",
        round.Find().surfaces.size() == kMostDrawnCorners / kMostLampCorners);

    TestMap triangles;
    for (std::size_t index = 0; index < kMostSurfaceLamps + 100; ++index) {
        wall.middle = PlaceInGrid(index);
        triangles.Add(wall);
        SetCorners(triangles, Round(wall.middle, 16.0f, 3));
    }
    checks.True("the most surfaces", triangles.Find().surfaces.size() == kMostSurfaceLamps);

    TestMap glows;
    for (std::size_t index = 0; index < 2000; ++index) {
        glows.AddEntity("\"classname\" \"env_glow\" \"model\" \"glow\" \"rendermode\" \"3\" \"renderamt\" \"255\" "
            "\"origin\" \"0 " + std::to_string(1000 + index) + " 0\"");
    }
    MapLamps lamps = glows.Find();
    checks.True("the most sprites", lamps.sprites.size() == kMostSpriteLamps);

    TestMap broken;
    for (const float value : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
            1.0e30f}) {
        wall.middle = {0.0f, value, 0.0f};
        broken.Add(wall);
    }
    broken.map.surfaces.push_back({});
    MapSurface many;
    many.texture = 0;
    many.corners = 65;
    many.light = {true, kFull, kFull};
    broken.map.corners.resize(many.corners);
    broken.map.surfaces.push_back(many);
    for (const char* model : {"*0", "*-1", "*99999999999999999999", "*", "*x", "**1"}) {
        broken.AddEntity("\"classname\" \"func_wall\" \"model\" \"" + std::string(model) +
            "\" \"rendermode\" \"1e300\" \"renderamt\" \"-1e300\" \"origin\" \"1e300 nan inf\"");
    }
    broken.AddEntity("\"classname\" \"env_glow\" \"model\" \"glow\" \"rendermode\" \"3\" \"renderamt\" \"1e300\" "
        "\"origin\" \"1e300 0 0\" \"rendercolor\" \"-1e300 1e300 0\"");
    lamps = broken.Find();
    checks.True("no lamp from broken numbers", lamps.surfaces.empty() && lamps.sprites.empty());
    checks.True("an empty map", FindLamps({}).surfaces.empty());
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"textures", TestTextures},
        {"light", TestLight},
        {"surfaces", TestSurfaces},
        {"sun", TestSun},
        {"entities", TestEntities},
        {"sprites", TestSprites},
        {"corners", TestCorners},
        {"nearby", TestNearby},
        {"hostile", TestHostile},
    });
}
