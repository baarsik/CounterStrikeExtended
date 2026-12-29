// Checks what a server does on a map with a cse_features.json: features, fog and who may join.
#include "cse_feature_file.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace cse::features;
using cse::fog::FlatFog;
using cse::fog::Kind;

namespace {
constexpr bool kOwnServer = true;
constexpr bool kModule = false;
const FlatFog kMapFog{{10, 20, 30}, 0.002f};

std::shared_ptr<const FeatureFile> Read(const std::string& text) {
    std::vector<Message> messages;
    std::shared_ptr<const FeatureFile> file = ReadFeatureFile(text, Features(), messages);
    if (file == nullptr) {
        std::fprintf(stderr, "%s\n%s\n", text.c_str(), messages.front().text.c_str());
        std::exit(EXIT_FAILURE);
    }
    return file;
}

Decision DecideOn(const std::string& text, const char* map, bool ownServer = kModule,
                  const PluginChoices& plugin = {}, const std::optional<FlatFog>& mapFog = std::nullopt,
                  int spawnHeight = 0) {
    return Decide(Read(text).get(), Features(), ownServer, plugin, {map, mapFog, spawnHeight});
}

std::string PolicyOf(const Decision& decision) {
    return WritePolicy(decision.policy);
}

// The fog line that clients get, or empty.
std::string LineOf(const Decision& decision) {
    // The caller makes the map's fog from it.
    assert(decision.show != FogShow::On || decision.fog);
    assert(decision.show != FogShow::Off || !decision.fog);
    if (!decision.fog) {
        return {};
    }
    const std::string line = WriteFogLine(*decision.fog);
    assert(!line.empty());
    return line;
}

std::string FogText(const std::string& values) {
    return "{\"fog\": {" + values + "}}";
}

// Module: off. Our server: the choice of the table.
void TestDefaults() {
    for (const std::string& text : {std::string("{}"), DefaultFeatureFile(Features()),
                                    std::string(R"({"features": {"example_smoke": "default"}})")}) {
        Decision decision = DecideOn(text, "de_dust2", kModule, {}, kMapFog);
        assert(PolicyOf(decision) == "1" && !decision.required && LineOf(decision).empty());
        assert(decision.show == FogShow::Map && PolicyCommand(decision.policy, LineOf(decision)).empty());

        decision = DecideOn(text, "de_dust2", kOwnServer);
        assert(PolicyOf(decision) == "1,21" && !decision.required && LineOf(decision).empty());
        assert(decision.show == FogShow::Map);
        assert(decision.origins == std::vector<Origin>(3, Origin::BuiltIn));
    }
}

void TestFeatures() {
    const std::string text =
        R"({"features": {"example_smoke": "allow", "example_fog": "off", "example_radar": "require"}})";
    for (const bool ownServer : {kModule, kOwnServer}) {
        const Decision decision = DecideOn(text, "de_dust2", ownServer);
        // The newest version that the server knows.
        assert(PolicyOf(decision) == "1,20!1" && decision.required);
        assert(decision.origins == std::vector<Origin>(3, Origin::File));
    }
    assert(!DecideOn(R"({"features": {"example_smoke": "allow"}})", "x").required);
}

void TestMapChoice() {
    const std::string text = R"({
        "features": {"example_smoke": "off"},
        "maps": {
            "*": {"features": {"example_smoke": "allow"}},
            "aim_*": {"features": {"example_fog": "allow"}},
            "AIM_AK*": {"features": {"example_radar": "allow"}},
            "aim_ak_colt": {"features": {"example_radar": "require"}},
            "cs_italy": {"features": {"example_smoke": "default"}}
        }})";
    const auto policy = [&text](const char* map) { return PolicyOf(DecideOn(text, map)); };
    // Only one entry applies: the exact name, otherwise the longest pattern.
    assert(policy("de_dust2") == "1,2" && policy("aim_map") == "1,01" && policy("aim_") == "1,01");
    assert(policy("aim_ak") == "1,001" && policy("aim_ak_colt2") == "1,001" && policy("aim_ak_colt") == "1,00!1");
    assert(policy("Aim_AK_Colt") == "1,00!1" && policy("CS_ITALY") == "1" && policy("cs_italy2") == "1,2");
    assert(policy("aim") == "1,2" && policy("") == "1,2");

    // An entry changes only what it names, and "default" takes the choice of the top back.
    Decision decision = DecideOn(text, "aim_map", kOwnServer);
    assert(PolicyOf(decision) == "1,01");
    assert(decision.origins == (std::vector<Origin>{Origin::File, Origin::MapEntry, Origin::BuiltIn}));
    decision = DecideOn(text, "cs_italy", kOwnServer);
    assert(PolicyOf(decision) == "1,21" && decision.origins[0] == Origin::BuiltIn);
}

// The table "Setup" in section 3 of the specification.
void TestFogSetups() {
    struct Setup {
        const char* show;
        const char* feature;
        bool mapHasFog;
        const char* line;
        bool refusesOthers;
    };
    constexpr char kFileFog[] = "1 1 200 190 170 500 15 90 15 100";
    constexpr char kLocked[] = "1 1 10 20 30 2000 15 90 15 100";
    constexpr char kUnlocked[] = "0 1 10 20 30 2000 15 90 15 100";
    for (const Setup& setup : {
             Setup{"on", "off", false, kFileFog, false},
             Setup{"on", "off", true, kFileFog, false},
             Setup{"on", "allow", false, kFileFog, false},
             Setup{"on", "require", true, kFileFog, true},
             Setup{"map", "off", true, "", false},
             Setup{"map", "allow", true, kUnlocked, false},
             Setup{"map", "require", true, kLocked, true},
             Setup{"map", "allow", false, "", false},
             Setup{"map", "require", false, "", true},
             Setup{"off", "allow", true, "", false},
             Setup{"off", "require", true, "", true},
         }) {
        const std::string text = std::string(R"({"features": {"example_fog": ")") + setup.feature +
            R"("}, "fog": {"show": ")" + setup.show + "\"}}";
        const Decision decision = DecideOn(text, "de_dust2", kModule, {},
                                           setup.mapHasFog ? std::optional<FlatFog>(kMapFog) : std::nullopt);
        assert(LineOf(decision) == setup.line && decision.required == setup.refusesOthers);
        const FogShow show = std::string(setup.show) == "on" ? FogShow::On :
            std::string(setup.show) == "off" ? FogShow::Off : FogShow::Map;
        assert(decision.show == show);
    }
    // Another required feature refuses other players too, but does not lock the map's fog.
    const Decision decision = DecideOn(R"({"features": {"example_fog": "allow", "example_smoke": "require"}})",
                                       "x", kModule, {}, kMapFog);
    assert(decision.required && LineOf(decision) == kUnlocked);
}

void TestMapFog() {
    const auto line = [](const FlatFog& fog, const char* values) {
        return LineOf(DecideOn(std::string(R"({"features": {"example_fog": "allow"}, "fog": {)") + values + "}}", "x",
                               kModule, {}, fog));
    };
    // Color and density of the map, the rest from the file.
    assert(line(kMapFog, R"("light": 5, "tint": 6, "color": [1, 1, 1], "density": 0.0001, "sun_angle": [7, -8])") ==
           "0 1 10 20 30 2000 5 90 15 6 7 -8");
    // Always matched, also when the file describes free fog.
    assert(line(kMapFog, R"("kind": "free", "sun": 5, "sun_angle": [7, -8])") ==
           "0 1 10 20 30 2000 15 90 15 100 7 -8");
    assert(line({{10, 20, 30}, 0.01f}, "") == "0 1 10 20 30 10000 15 90 15 100");
    assert(line({{-5, 300, 30}, 0.002f}, "") == "0 1 0 255 30 2000 15 90 15 100");
    // As in the game, other densities mean no fog.
    for (const float density : {0.0f, -0.001f, 0.0101f, 5.0f, 1e-7f, std::numeric_limits<float>::infinity(),
                                std::numeric_limits<float>::quiet_NaN()}) {
        assert(line({{10, 20, 30}, density}, "").empty());
    }
}

void TestFogValues() {
    assert(LineOf(DecideOn(FogText(R"("show": "on", "color": [1, 2, 3], "density": 0.0012, "light": 4, "sky_color": 5,
        "sky_brightness": 6, "tint": 7, "sun_angle": [8, -9])"), "x")) == "1 1 1 2 3 1200 4 5 6 7 8 -9");
    assert(LineOf(DecideOn(FogText(R"("show": "on", "kind": "free", "color": [1, 2, 3], "density": 0.0003,
        "base": -4, "falloff": 5, "sun": 6, "sun_angle": [8, -9])"), "x")) == "1 2 1 2 3 300 -4 5 6 8 -9");

    // The height of the spawns is the default, and stays inside the limits of the line.
    const auto base = [](const char* values, int spawnHeight) {
        return DecideOn(FogText(std::string(R"("show": "on", "kind": "free")") + values), "x", kModule, {},
                        std::nullopt, spawnHeight).fog->base;
    };
    assert(base("", -100) == -100 && base(R"(, "base": "spawns")", 7) == 7 && base(R"(, "base": 0)", 7) == 0);
    assert(base("", 5000) == 4096 && base("", -5000) == -4096);

    // No density is no fog.
    const Decision decision = DecideOn(FogText(R"("show": "on", "density": 0)"), "x", kModule, {}, kMapFog);
    assert(decision.show == FogShow::Off && LineOf(decision).empty());
}

void TestFogPerMap() {
    const auto line = [](const std::string& top, const std::string& map) {
        return LineOf(DecideOn("{\"fog\": {\"show\": \"on\"" + top + "}, \"maps\": {\"a\": {\"fog\": {" + map + "}}}}",
                               "a"));
    };
    assert(line(R"(, "color": [1, 2, 3], "light": 4)", R"("density": 0.0008)") == "1 1 1 2 3 800 4 90 15 100");
    // Another kind has its own default density, even after a density at the top.
    assert(line(R"(, "color": [1, 2, 3], "density": 0.005)", R"("kind": "free")") == "1 2 1 2 3 400 0 500 300");
    assert(line(R"(, "kind": "free", "density": 0.0001, "sun": 5)", R"("kind": "matched")") ==
           "1 1 200 190 170 500 15 90 15 100");
    assert(line(R"(, "density": 0.005)", R"("kind": "free", "density": 0.0002)") ==
           "1 2 200 190 170 200 0 500 300");
    // The same kind keeps it.
    assert(line(R"(, "kind": "free", "density": 0.0001)", R"("kind": "free")") == "1 2 200 190 170 100 0 500 300");
    assert(line(R"(, "kind": "free", "base": 9)", R"("base": "spawns")") == "1 2 200 190 170 400 0 500 300");
    assert(line("", R"("show": "off")").empty());
}

// The example in section 3 of the specification, with the names of the test features.
void TestExample() {
    const std::string text = R"({
      // "default", "off", "allow" or "require"
      "features": {
        "example_smoke": "allow",
        "example_fog":   "require"
      },

      "fog": {
        "show": "on",
        "kind": "matched",
        "color": [200, 190, 170],
        "density": 0.0005
      },

      "maps": {
        "cs_italy": { "fog": { "density": 0.0008 } },
        "aim_*":    { "features": { "example_fog": "off" }, "fog": { "show": "off" } }
      }
    })";
    const auto command = [](const Decision& decision) { return PolicyCommand(decision.policy, LineOf(decision)); };
    Decision decision = DecideOn(text, "de_dust2");
    assert(command(decision) == "cse_features \"1,2!1\" \"1 1 200 190 170 500 15 90 15 100\"\n" && decision.required);
    decision = DecideOn(text, "cs_italy");
    assert(command(decision) == "cse_features \"1,2!1\" \"1 1 200 190 170 800 15 90 15 100\"\n" && decision.required);
    decision = DecideOn(text, "aim_headshot");
    assert(command(decision) == "cse_features \"1,2\"\n" && !decision.required && decision.show == FogShow::Off);
}

void TestPluginFeatures() {
    const std::string text = R"({"features": {"example_smoke": "require", "example_fog": "allow"},
        "maps": {"a": {"features": {"example_radar": "allow"}}}})";
    PluginChoices plugin;
    plugin.features = {{Mode::Off, 0}, {Mode::Require, 0}};
    Decision decision = DecideOn(text, "a", kModule, plugin);
    assert(PolicyOf(decision) == "1,0!11" && decision.required);
    assert(decision.origins == (std::vector<Origin>{Origin::Plugin, Origin::Plugin, Origin::MapEntry}));

    // A version, and a choice that was taken back.
    plugin.features = {{Mode::Allow, 1}, {Mode::Default, 0}, {Mode::Off, 0}, {Mode::Require, 1}};
    decision = DecideOn(text, "a", kModule, plugin);
    assert(PolicyOf(decision) == "1,11" && !decision.required && decision.origins[1] == Origin::File);

    // The caller refuses these. If they get here, the file decides.
    plugin.features = {{Mode::Allow, 3}, {static_cast<Mode>(4), 0}, {Mode::Allow, -1}};
    assert(PolicyOf(DecideOn(text, "a", kModule, plugin)) == "1,!211");
}

void TestPluginFog() {
    const std::string matched = FogText(R"("show": "on", "color": [1, 2, 3], "density": 0.005, "light": 4,
        "sun_angle": [8, -9])");
    const std::string free = FogText(R"("show": "off", "kind": "free", "base": 5, "sun": 6, "sun_angle": [8, -9])");
    const auto line = [](const std::string& text, const FogChoice& choice) {
        PluginChoices plugin;
        plugin.fog = choice;
        return LineOf(DecideOn(text, "x", kModule, plugin));
    };
    // The other values come from the file if it has the same kind, otherwise from the defaults.
    assert(line(matched, {FogShow::On, Kind::Matched, {7, 8, 9}, 0}) == "1 1 7 8 9 500 4 90 15 100 8 -9");
    assert(line(matched, {FogShow::On, Kind::Free, {7, 8, 9}, 50}) == "1 2 7 8 9 50 0 500 300");
    assert(line(free, {FogShow::On, Kind::Free, {7, 8, 9}, 0}) == "1 2 7 8 9 400 5 500 6 8 -9");
    assert(line(free, {FogShow::On, Kind::Matched, {7, 8, 9}, 0}) == "1 1 7 8 9 500 15 90 15 100");
    // With these the rest does not count, not even when it is invalid.
    assert(line(matched, {FogShow::Off, static_cast<Kind>(9), {-1, 8, 9}, -5}).empty());
    assert(line(matched, {FogShow::Map, static_cast<Kind>(9), {-1, 8, 9}, -5}).empty());
    // The caller refuses these. If they get here, the file decides.
    const std::string fromFile = "1 1 1 2 3 5000 4 90 15 100 8 -9";
    assert(line(matched, {static_cast<FogShow>(5), Kind::Matched, {7, 8, 9}, 0}) == fromFile);
    assert(line(matched, {FogShow::On, static_cast<Kind>(3), {7, 8, 9}, 0}) == fromFile);
    assert(line(matched, {FogShow::On, Kind::Matched, {7, 256, 9}, 0}) == fromFile);
    assert(line(matched, {FogShow::On, Kind::Free, {7, 8, 9}, 1001}) == fromFile);

    // A plugin also beats the entry of the map, and a feature that it requires locks the map's own fog.
    const std::string perMap = R"({"fog": {"show": "off"}, "maps": {"a": {
        "features": {"example_fog": "off"}, "fog": {"show": "on", "light": 4}}}})";
    PluginChoices strict;
    strict.features = {{}, {Mode::Require, 0}};
    strict.fog = FogChoice{};
    const Decision decision = DecideOn(perMap, "a", kModule, strict, kMapFog);
    assert(decision.required && decision.show == FogShow::Map);
    assert(LineOf(decision) == "1 1 10 20 30 2000 4 90 15 100");

    // Back to the map's own fog, with the other values of the file.
    PluginChoices plugin;
    plugin.features = {{}, {Mode::Allow, 0}};
    plugin.fog = FogChoice{};
    assert(LineOf(DecideOn(matched, "x", kModule, plugin, kMapFog)) == "0 1 10 20 30 2000 4 90 15 100 8 -9");
}

// After a mistake without an earlier version.
void TestNoFile() {
    PluginChoices plugin;
    plugin.features = {{Mode::Require, 0}};
    plugin.fog = FogChoice{FogShow::On, Kind::Free, {1, 2, 3}, 0};
    for (const bool ownServer : {kModule, kOwnServer}) {
        const Decision decision = Decide(nullptr, Features(), ownServer, plugin, {"de_dust2", kMapFog, 0});
        assert(PolicyOf(decision) == "1" && !decision.required && decision.show == FogShow::Map);
        assert(LineOf(decision).empty() && decision.origins == std::vector<Origin>(3, Origin::BuiltIn));
    }
}

void TestUnevenFog() {
    const auto uneven = [](const char* kind, const char* feature) {
        return DecideOn(std::string(R"({"fog": {"show": "on", "kind": ")") + kind +
            R"("}, "features": {"example_fog": ")" + feature + "\"}}", "x").unevenFog;
    };
    assert(uneven("free", "allow") && !uneven("free", "require") && !uneven("free", "off"));
    assert(!uneven("matched", "allow"));
}

void TestSpawnHeight() {
    constexpr float kInfinity = std::numeric_limits<float>::infinity();
    assert(SpawnHeight({}) == 0 && SpawnHeight({36.0f}) == 0 && SpawnHeight({-100.0f}) == -136);
    assert(SpawnHeight({1000.0f, 46.0f, 136.0f}) == 100);
    // Between the two in the middle.
    assert(SpawnHeight({1000.0f, 46.0f, 56.0f, -500.0f}) == 15);
    assert(SpawnHeight({1.0e30f}) == 4096 && SpawnHeight({-1.0e30f}) == -4096);
    assert(SpawnHeight({kInfinity, std::nanf(""), 46.0f}) == 10);
}

// The library must not use the features of the build, and numbers may have gaps.
void TestOtherTables() {
    const Feature features[] = {{5, "five", 2, 3, true, false, true, "Five.", ""}};
    const FeatureTable table{features, 1};
    std::vector<Message> messages;
    const auto file = ReadFeatureFile(R"({"features": {"five": "require"}})", table, messages);
    assert(file != nullptr && messages.empty());
    const Decision decision = Decide(file.get(), table, kModule, {}, {});
    assert(PolicyOf(decision) == "1,0000!3" && decision.origins.size() == 5);

    // The list of this build is still empty. Fog for everybody works without a feature.
    const FeatureTable empty{nullptr, 0};
    const auto foggy = ReadFeatureFile(FogText("\"show\": \"on\""), empty, messages);
    assert(foggy != nullptr && messages.empty());
    const Decision fog = Decide(foggy.get(), empty, kOwnServer, {}, {});
    assert(PolicyOf(fog) == "1" && LineOf(fog) == "1 1 200 190 170 500 15 90 15 100");
    assert(DescribeDecision(empty, fog).size() == 2);
}

void TestDescription() {
    PluginChoices plugin;
    plugin.features = {{}, {}, {Mode::Off, 0}};
    const Decision decision = DecideOn(R"({"features": {"example_smoke": "require"}, "fog": {"show": "on"},
        "maps": {"a": {"features": {"example_fog": "allow"}}}})", "a", kModule, plugin);
    assert(DescribeDecision(Features(), decision) == (std::vector<std::string>{
        "example_smoke: required, version 2 (from cse_features.json)",
        "example_fog: allowed, version 1 (from the map's entry in cse_features.json)",
        "example_radar: off (from a plugin)",
        "Fog: on, matched, color 200 190 170, density 0.0005, our players cannot turn it off"}));
    const std::vector<std::string> lines = DescribeDecision(Features(), DecideOn("{}", "a", kOwnServer, {}, kMapFog));
    assert(lines[2] == "example_radar: off (from the default)");
    assert(lines[3] == "Fog: the map's own, matched, color 10 20 30, density 0.002, players can turn it off");
    assert(DescribeDecision(Features(), DecideOn("{}", "a")).back() == "Fog: only what the map has");
    assert(DescribeDecision(Features(), DecideOn(FogText(R"("show": "off")"), "a")).back() == "Fog: off");
}
}

int main() {
    TestDefaults();
    TestFeatures();
    TestMapChoice();
    TestFogSetups();
    TestMapFog();
    TestFogValues();
    TestFogPerMap();
    TestExample();
    TestPluginFeatures();
    TestPluginFog();
    TestNoFile();
    TestUnevenFog();
    TestSpawnHeight();
    TestOtherTables();
    TestDescription();
    return 0;
}
