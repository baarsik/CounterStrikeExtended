// Which surfaces and sprites of a map are lamps, one rule after the other, and that a map with hostile numbers cannot
// ask for more than the limits.

#include "bloom_map.h"
#include "check.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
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

void TestHostile(Checks& checks) {
    TestMap map;
    WallSettings wall;
    for (std::size_t index = 0; index < kMostSurfaceLamps + 100; ++index) {
        map.Add(wall);
    }
    for (std::size_t index = 0; index < 2000; ++index) {
        map.AddEntity("\"classname\" \"env_glow\" \"model\" \"glow\" \"rendermode\" \"3\" \"renderamt\" \"255\" "
            "\"origin\" \"0 " + std::to_string(1000 + index) + " 0\"");
    }
    MapLamps lamps = map.Find();
    checks.True("the most surfaces", lamps.surfaces.size() == kMostSurfaceLamps);
    checks.True("the most sprites", lamps.sprites.size() == kMostSpriteLamps);

    TestMap round;
    for (std::size_t index = 0; index < kMostSurfaceLamps; ++index) {
        round.Add(wall);
        MapSurface& surface = round.map.surfaces.back();
        // The first corner once more, as often as a lamp can have it.
        const Place corner = round.map.corners[surface.firstCorner];
        round.map.corners.insert(round.map.corners.end(), kMostLampCorners - surface.corners, corner);
        surface.corners = kMostLampCorners;
    }
    checks.True("the most corners", round.Find().surfaces.size() == kMostSurfaceLampCorners / kMostLampCorners);

    TestMap broken;
    for (const float value : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
            1.0e30f}) {
        wall.middle = {0.0f, value, 0.0f};
        broken.Add(wall);
    }
    broken.map.surfaces.push_back({});
    MapSurface many;
    many.texture = 0;
    many.corners = kMostLampCorners + 1;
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
        {"hostile", TestHostile},
    });
}
