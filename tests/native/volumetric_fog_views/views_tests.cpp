// Follows the fog of a server from the client's decision through the views of a map: which draws take it from the
// renderer's grid, which fog they have until that is ready or when it fails, and what ends with the map.
#include "client.h"
#include "cse_client_features.h"
#include "cse_client_features_api.h"
#include "cse_fog.h"
#include "cvar.h"
#include "render.h"

#include "engine_side.h"
#include "volumetric_fog.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <map>
#include <utility>

extern cvar_t gl_envmapsize;
extern cvar_t gl_fog;
extern cvar_t gl_widescreen_yfov;
extern float scr_fov_value;
extern int glheight;
extern int glwidth;
extern int glx;
extern int gly;
extern qboolean envmap;
extern qboolean g_bUserFogOn;

namespace {

using namespace fog_views;
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::Status;
using cse::fog::Fog;
using cse::render::FogGrid;
using cse::volfog::FogMap;
using cse::volfog::FogViewFrame;
using cse::volfog::MapCopy;
using Events = std::vector<std::string>;

constexpr char kAllowed[] = "1,01";
constexpr char kRequired[] = "1,0!1";
constexpr char kNotAllowed[] = "1,1";
constexpr char kMatched[] = "1 1 200 190 170 500 15 90 15 100";
constexpr char kFree[] = "1 2 200 100 50 400 0 500 300";
constexpr char kUnlocked[] = "0 1 200 190 170 500 15 90 15 100";
// Longest wait of the first view, in seconds.
constexpr double kLongestWait = 10.0;

// What the last map or the water can leave behind.
const FogState kNoFog{};
const FogState kOtherFog{true, true, 0.009f, {0.1f, 0.2f, 0.3f, 1.0f}};
const FogState kWaterFog{true, false, 0.009f, {0.0f, 0.0f, 1.0f, 1.0f}};

// The text of the entities is not needed for most tests.
std::unique_ptr<World> SmallWorld(const std::string& entityText = "") {
    fog_test::TestMap map;
    const fog_test::Box room = {{-256.0, -256.0, 0.0}, {256.0, 256.0, 256.0}};
    map.Paint(room, fog_test::OpenContents);
    map.Paint({{-256.0, -256.0, 256.0}, {256.0, 256.0, 272.0}}, cse::volfog::SkyContents);
    return MakeWorld(map.Copy(room), entityText);
}

FogState FlatFogOf(const char* line) {
    constexpr float kWhite = 255.0f;
    Fog fog;
    Require(ParseFogLine(line, fog), "the test uses a valid line");
    const cse::fog::FlatFog flat = cse::fog::ToFlatFog(fog);
    return {true, true, flat.density, {static_cast<float>(flat.color[0]) / kWhite,
        static_cast<float>(flat.color[1]) / kWhite, static_cast<float>(flat.color[2]) / kWhite, 1.0f}};
}

bool Same(const FogState& first, const FogState& second) {
    return first.on == second.on && (!first.on || (first.squared == second.squared &&
        first.density == second.density && first.color == second.color));
}

Draw Find(const std::vector<Draw>& draws, const std::string& what) {
    const auto found = std::find_if(draws.begin(), draws.end(), [&what](const Draw& draw) {
        return draw.what == what;
    });
    Require(found != draws.end(), "the view draws " + what);
    return *found;
}

// Everything in the world. The weapon is drawn after the view.
const Events kSurfaces{"world", "water", "entities", "model", "next model", "glass", "lights", "particles"};

// Every draw of the view has this fog, and none takes it from the grid.
void RequireFlat(const std::string& what, const FogState& fog) {
    const std::vector<Draw> draws = TakeDraws();
    for (const std::string& surface : kSurfaces) {
        Require(Same(Find(draws, surface).fog, fog), what + ": fog of " + surface);
    }
    for (const Draw& draw : draws) {
        Require(draw.mark == FogGrid::None, what + ": " + draw.what + " does not use the grid");
        Require(draw.what != "sky" || !draw.fog.on, what + ": the sky has no flat fog");
    }
}

// Every draw takes its fog from the grid of this map, which was filled for this view.
void RequireGrid(const std::string& what, const FogState& fog, const FogMap* map) {
    const std::vector<Draw> draws = TakeDraws();
    for (const std::string& surface : kSurfaces) {
        const Draw draw = Find(draws, surface);
        // The marked draw uses the grid only with this fog switched on.
        Require(Same(draw.fog, fog), what + ": fog of " + surface);
        Require(draw.mark == FogGrid::Surface && draw.grid == map, what + ": " + surface + " uses the grid of the map");
    }
    const Draw sky = Find(draws, "sky");
    Require(sky.mark == FogGrid::Sky && sky.grid == map && !sky.fog.on, what + ": the sky uses the grid");
    Require(Find(draws, "weapon").mark == FogGrid::None && Find(draws, "blend").mark == FogGrid::None,
        what + ": the weapon does not use the grid");
}

void RequireEvents(const std::string& what, const Events& expected) {
    const Events events = TakeEvents();
    std::string text;
    for (const std::string& event : events) {
        text += " " + event;
    }
    Require(events == expected, what + ": what happened is" + text);
}

Status FogStatus() {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    FeatureState state{};
    state.size = sizeof(state);
    Require(api && api->State("volumetric_fog", &state), "the client knows volumetric fog");
    return static_cast<Status>(state.status);
}

// What the radar asks between the views.
void RequireReported(const std::string& what, bool isVolumetric) {
    const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    cse::clientfeatures::FogState state{};
    state.size = sizeof(state);
    Require(api && api->Fog(&state) && state.drawnAsVolumetric == (isVolumetric ? 1u : 0u),
        what + ": the radar knows how the fog is drawn");
}

// Without volumetric fog, the library sets the fog at the end of one view and the engine turns it on after the world of
// the next one, so the third view of a map is the first one that has it everywhere.
void DrawUntilFlatFogCounts() {
    DrawView();
    DrawView();
    TakeDraws();
}

// A map whose light is ready for its views.
const FogMap* StartMap(World& world, const char* line) {
    Join(world, kAllowed, line);
    return FinishBake();
}

// Geometry ---------------------------------------------------------------------

struct OldProjection {
    int x;
    int y;
    int width;
    int height;
    double right;
    double top;
};

// The arithmetic of R_SetupGL before volumetric fog needed it too.
OldProjection ExpectedProjection() {
    constexpr double kNearPlane = 4.0;
    constexpr double kDegrees = 3.14159265358979323846 / 360.0;
    int x = r_refdef.vrect.x;
    int x2 = x + r_refdef.vrect.width;
    int y = glheight - r_refdef.vrect.height - r_refdef.vrect.y;
    int y2 = glheight - r_refdef.vrect.y;
    if (x > 0) {
        x--;
    }
    if (x2 < glwidth) {
        x2++;
    }
    if (y < 0) {
        y--;
    }
    if (y2 < glheight) {
        y2++;
    }
    const float width = static_cast<float>(r_refdef.vrect.width);
    const float height = static_cast<float>(r_refdef.vrect.height);
    const float aspect = width / height;
    double tangent = std::tan(static_cast<double>(scr_fov_value) * kDegrees);
    if (gl_widescreen_yfov.value != 0.0f && aspect > 1.5f) {
        tangent *= aspect * 0.75;
    }
    return {glx + x, gly + y, x2 - x, y2 - y, kNearPlane * tangent, kNearPlane * tangent / aspect};
}

bool Near(double value, double expected) {
    constexpr double kTolerance = 1.0e-5;
    return std::fabs(value - expected) <= kTolerance * std::fabs(expected);
}

// The scene and the fog get the same rectangle and the same field of view, which are those from before.
void TestGeometry() {
    const auto world = SmallWorld();
    StartEngine();
    StartMap(*world, kMatched);
    const vrect_t whole = r_refdef.vrect;
    for (const float fov : {90.0f, 40.0f, 10.0f, 120.0f}) {
        for (const float widescreen : {0.0f, 1.0f}) {
            for (const std::array<int, 4>& place : {std::array<int, 4>{0, 0, kWidth, kHeight},
                     std::array<int, 4>{100, 40, 640, 480}, std::array<int, 4>{0, 10, kWidth, 700},
                     std::array<int, 4>{900, 500, 380, 220}, std::array<int, 4>{0, 100, 500, kHeight}}) {
                scr_fov_value = fov;
                gl_widescreen_yfov.value = widescreen;
                r_refdef.vrect.x = place[0];
                r_refdef.vrect.y = place[1];
                r_refdef.vrect.width = place[2];
                r_refdef.vrect.height = place[3];
                glx = place[0] / 4;
                gly = place[1] / 5;
                DrawView();
                const OldProjection expected = ExpectedProjection();
                const Projection projection = LastProjection();
                Require(projection.viewport == std::array<int, 4>{expected.x, expected.y, expected.width,
                    expected.height}, "the rectangle of the scene is the one from before");
                Require(Near(projection.frustum[1], expected.right) && Near(projection.frustum[3], expected.top) &&
                    projection.frustum[0] == -projection.frustum[1] &&
                    projection.frustum[2] == -projection.frustum[3], "the field of view is the one from before");
                const std::vector<FogViewFrame> frames = TakeFrames();
                Require(frames.size() == 1, "the grid is filled once");
                const FogViewFrame& frame = frames[0];
                Require(frame.viewport.x == expected.x && frame.viewport.y == expected.y &&
                    frame.viewport.width == expected.width && frame.viewport.height == expected.height,
                    "the fog has the rectangle of the scene");
                const double nearPlane = projection.frustum[4];
                Require(Near(frame.tanHalfWidth * nearPlane, projection.frustum[1]) &&
                    Near(frame.tanHalfHeight * nearPlane, projection.frustum[3]),
                    "the fog has the field of view of the scene");
            }
        }
    }
    r_refdef.vrect = whole;
    glx = 0;
    gly = 0;
    gl_widescreen_yfov.value = 0.0f;

    // The pictures of an environment map have a size of their own.
    envmap = TRUE;
    gl_envmapsize.value = 256.0f;
    DrawView();
    envmap = FALSE;
    Require(LastProjection().viewport == std::array<int, 4>{0, 0, 256, 256} && glwidth == 256 && glheight == 256,
        "an environment map has its own size");
    StopEngine();
}

// Copy -------------------------------------------------------------------------

std::string Entity(const std::vector<std::pair<std::string, std::string>>& keys) {
    std::string text = "{\n";
    for (const auto& [key, value] : keys) {
        text += "\"" + key + "\" \"" + value + "\"\n";
    }
    return text + "}\n";
}

bool SameNodes(const std::vector<cse::volfog::MapNode>& first, const std::vector<cse::volfog::MapNode>& second) {
    return std::equal(first.begin(), first.end(), second.begin(), second.end(),
        [](const cse::volfog::MapNode& one, const cse::volfog::MapNode& other) {
            return std::equal(one.normal, one.normal + 3, other.normal) && one.distance == other.distance &&
                one.children[0] == other.children[0] && one.children[1] == other.children[1];
        });
}

void TestCopy() {
    fog_test::TestMap map;
    const fog_test::Box room = {{-512.0, -384.0, -64.0}, {512.0, 384.0, 256.0}};
    map.Paint(room, fog_test::OpenContents);
    map.Paint({{-512.0, -384.0, 256.0}, {512.0, 384.0, 272.0}}, cse::volfog::SkyContents);
    map.Paint({{-512.0, -384.0, -64.0}, {0.0, 0.0, -32.0}}, fog_test::WaterContents);
    map.Paint({{100.0, 100.0, -64.0}, {200.0, 200.0, 100.0}}, cse::volfog::SolidContents);
    const fog_test::Box block = {{-32.0, -32.0, -32.0}, {32.0, 32.0, 32.0}};
    // A wall, a door and a wall that has been moved.
    for (int brush = 0; brush < 3; ++brush) {
        map.AddBrush(block, {});
    }
    const MapCopy expected = map.Copy(room);
    const std::string entityText = Entity({{"classname", "worldspawn"}}) +
        Entity({{"classname", "func_wall"}, {"model", "*1"}}) +
        Entity({{"classname", "func_door"}, {"model", "*2"}}) +
        Entity({{"classname", "func_wall"}, {"model", "*3"}, {"origin", "10 20 30"}}) +
        // The map has no such model.
        Entity({{"classname", "func_wall"}, {"model", "*4"}}) +
        Entity({{"classname", "func_wall"}, {"model", "*99999"}});
    auto world = MakeWorld(expected, entityText);
    AddSurfaces(*world);

    StartEngine();
    Join(*world, kAllowed, kFree);
    Require(Bakes().size() == 1, "the map starts one bake");
    const Bake& bake = Bakes()[0];
    // The copy has to outlive the map.
    world.reset();
    Require(SameNodes(bake.map.nodes, expected.nodes) && bake.map.headNode == expected.headNode,
        "the tree is the one of the map");
    Require(std::equal(expected.mins, expected.mins + 3, bake.map.mins) &&
        std::equal(expected.maxs, expected.maxs + 3, bake.map.maxs), "the box is around the open leaves only");
    Require(bake.map.entities == entityText, "the entities are the ones of the map");
    Require(bake.map.skyTriangles == ExpectedSkyTriangles(), "the triangles are those of the world's sky");
    Require(bake.map.brushes.size() == 2, "walls block the sun, a door and a missing model do not");
    Require(bake.map.brushes[0].headNode == expected.brushes[0].headNode &&
        bake.map.brushes[1].headNode == expected.brushes[2].headNode, "the walls have their own trees");
    const float origin[3] = {10.0f, 20.0f, 30.0f};
    Require(std::equal(origin, origin + 3, bake.map.brushes[1].origin) && bake.map.brushes[1].mins[0] == -32.0f &&
        bake.map.brushes[1].maxs[2] == 32.0f, "a moved wall keeps its box and its origin");
    StopEngine();

    // A map can come without entities.
    world = SmallWorld();
    world->model.entities = nullptr;
    StartEngine();
    Join(*world, kAllowed, kFree);
    Require(Bakes().size() == 1 && Bakes()[0].map.entities.empty() && Bakes()[0].map.brushes.empty(),
        "a map without entities has fog too");
    StopEngine();
}

void TestCubes() {
    const auto world = SmallWorld();
    StartEngine();
    struct Choice {
        const char* line;
        float quality;
        float cell;
    };
    for (const Choice& choice : {Choice{kFree, 1.0f, 16.0f}, Choice{kFree, 0.0f, 32.0f}, Choice{kMatched, 1.0f, 32.0f},
             Choice{kMatched, 0.0f, 32.0f}}) {
        effectQuality->value = choice.quality;
        Join(*world, kAllowed, choice.line);
        Require(Bakes().back().sunCell == choice.cell, "only free fog at high quality gets small cubes");
        Fog fog;
        Require(ParseFogLine(choice.line, fog) && Bakes().back().fog.color == fog.color &&
            Bakes().back().fog.kind == fog.kind, "the bake gets the fog of the server");
    }
    StopEngine();
}

// Views ------------------------------------------------------------------------

void TestFirstView() {
    for (const char* const line : {kMatched, kFree}) {
        for (const FogState& before : {kNoFog, kOtherFog, kWaterFog}) {
            const auto world = SmallWorld();
            StartEngine();
            SetFog(before);
            const FogMap* const light = StartMap(*world, line);
            RequireEvents("load", {"prepare", "bake"});
            for (const char* const view : {"first view", "second view", "third view"}) {
                DrawView();
                RequireGrid(view, FlatFogOf(line), light);
            }
            RequireEvents("three views", {"end bake", "flush", "upload", "fill", "flush", "fill", "flush", "fill"});
            Require(Pauses() == 0 && TakeConsoleText().empty(), "nothing waits for light that is ready");
            StopEngine();
        }
    }
}

// Flat fog takes the place of matched fog without waiting. Free fog waits once.
void TestWaiting() {
    const auto world = SmallWorld();
    StartEngine();
    SetFog(kOtherFog);
    Join(*world, kAllowed, kMatched);
    TakeEvents();
    for (int view = 0; view < 3; ++view) {
        DrawView();
        RequireFlat("matched fog without light", FlatFogOf(kMatched));
    }
    RequireEvents("matched fog without light", {});
    Require(Pauses() == 0, "matched fog does not wait");
    const FogMap* light = FinishBake();
    DrawView();
    RequireGrid("matched fog with light", FlatFogOf(kMatched), light);

    // Ready after half of the longest wait.
    SetFog(kNoFog);
    Join(*world, kAllowed, kFree);
    double start = Now();
    WhenPaused([start, &light]() {
        if (IsBaking() && Now() - start >= kLongestWait / 2.0) {
            light = FinishBake();
        }
    });
    DrawView();
    RequireGrid("free fog after a wait", FlatFogOf(kFree), light);
    Require(Now() - start < kLongestWait * 0.6, "the wait ends with the light");

    // A bake that fails ends the wait too.
    Join(*world, kAllowed, kFree);
    WhenPaused([]() {
        if (IsBaking()) {
            FailBake();
        }
    });
    start = Now();
    DrawView();
    RequireFlat("free fog without light", FlatFogOf(kFree));
    Require(Now() - start < 1.0, "the wait ends with the failure");

    // Too long.
    WhenPaused(nullptr);
    Join(*world, kAllowed, kFree);
    start = Now();
    DrawView();
    RequireFlat("free fog after the longest wait", FlatFogOf(kFree));
    RequireReported("free fog after the longest wait", false);
    Require(CL_CseFeatureVersion("volumetric_fog") != 0, "the feature stays in use while the light is late");
    Require(Now() - start >= kLongestWait && Now() - start < kLongestWait + 0.5, "the wait has an end");
    const int pauses = Pauses();
    DrawView();
    RequireFlat("free fog still without light", FlatFogOf(kFree));
    Require(Pauses() == pauses, "only one view waits");
    light = FinishBake();
    // The last view still had flat fog.
    RequireReported("free fog before its first view", false);
    DrawView();
    RequireGrid("free fog with late light", FlatFogOf(kFree), light);
    RequireReported("free fog with late light", true);
    StopEngine();
}

// The library knows the depth of the water only at the end of a view, for the next one.
void TestWater() {
    for (const char* const line : {kMatched, kFree, kUnlocked}) {
        const auto world = SmallWorld();
        StartEngine();
        const FogMap* const light = StartMap(*world, line);
        const bool locked = line != kUnlocked;
        DrawView();
        TakeDraws();
        int previous = 0;
        for (const int level : {1, 3, 0, 2, 3, 2, 0, 3, 3, 1, 2, 2, 0}) {
            SetWaterLevel(level, previous);
            previous = level;
            TakeEvents();
            DrawView();
            const std::string what = std::string(line) + " at level " + std::to_string(level);
            if (level <= (locked ? 2 : 1)) {
                RequireGrid(what, FlatFogOf(line), light);
                RequireEvents(what, {"flush", "fill"});
                continue;
            }
            const std::vector<Draw> draws = TakeDraws();
            const FogState fog = Find(draws, "world").fog;
            // Under water there is the water's own fog, whose curve is a line.
            Require(level == 3 ? fog.on && !fog.squared : !fog.on, what + ": fog of the world");
            Require(Find(draws, "world").mark == FogGrid::None && Find(draws, "sky").mark == FogGrid::None,
                what + ": no grid");
            Require(!Find(draws, "glass").fog.on, what + ": the server's fog is off");
            RequireEvents(what, {});
        }
        StopEngine();
    }
}

void TestFogSwitch() {
    const auto world = SmallWorld();
    StartEngine();
    const FogMap* light = StartMap(*world, kMatched);
    for (const float setting : {0.0f, 1.0f}) {
        gl_fog.value = setting;
        DrawView();
        RequireGrid("locked fog", FlatFogOf(kMatched), light);
    }
    light = StartMap(*world, kUnlocked);
    TakeEvents();
    SetFog(kOtherFog);
    gl_fog.value = 0.0f;
    for (int view = 0; view < 2; ++view) {
        DrawView();
        RequireFlat("the player has turned the fog off", kNoFog);
    }
    RequireEvents("the player has turned the fog off", {});
    gl_fog.value = 1.0f;
    DrawView();
    RequireGrid("the player has turned the fog on", FlatFogOf(kUnlocked), light);

    // Fog of no density is none, for every kind and also for a locked player.
    for (const char* const line : {"1 1 200 190 170 0 15 90 15 100", "1 2 200 100 50 0 0 500 300"}) {
        SetFog(kOtherFog);
        Join(*world, kAllowed, line);
        TakeEvents();
        DrawView();
        RequireFlat("fog without density", kNoFog);
        RequireEvents("fog without density", {});
        Require(!IsBaking(), "fog without density needs no light");
    }
    StopEngine();
}

void TestAdditive() {
    const auto world = SmallWorld();
    const FogState black{true, true, 0.0f, {}};
    for (const bool withRenderer : {true, false}) {
        StartEngine(withRenderer);
        for (const char* const line : {kMatched, kFree}) {
            Join(*world, kAllowed, line);
            if (withRenderer) {
                FinishBake();
            }
            DrawUntilFlatFogCounts();
            DrawView();
            const std::vector<Draw> draws = TakeDraws();
            const FogState fog = FlatFogOf(line);
            Require(Same(Find(draws, "model").fog, fog) && Same(Find(draws, "next model").fog, fog),
                "other models keep the color of the fog");
            const FogState additive = Find(draws, "additive").fog;
            Require(additive.on && additive.density == fog.density && additive.color == black.color,
                "a mesh that is added to the picture has black fog");
        }
        // Without a server's fog everything is as it was.
        Join(*world, kAllowed, "");
        SetGameFog({10.0f, 20.0f, 30.0f}, 0.002f);
        DrawUntilFlatFogCounts();
        DrawView();
        const std::vector<Draw> draws = TakeDraws();
        Require(Find(draws, "model").fog.on && Same(Find(draws, "additive").fog, Find(draws, "model").fog),
            "the game's own fog does not change");
        StopEngine();
    }
}

// Whoever has no volumetric fog pays nothing for it and sees what players saw before.
void TestWithoutFog() {
    const auto world = SmallWorld();
    struct Setup {
        const char* name;
        const char* policy;
        const char* line;
        float setting;
        bool renderer;
    };
    for (const Setup& setup : {Setup{"no fog", kAllowed, "", 1.0f, true}, Setup{"no fog", kRequired, "", 1.0f, true},
             Setup{"not allowed", kNotAllowed, kMatched, 1.0f, true}, Setup{"no policy", "1", kFree, 1.0f, true},
             Setup{"turned off", kAllowed, kMatched, 0.0f, true}, Setup{"turned off", kAllowed, kFree, 0.0f, true},
             Setup{"single-player", nullptr, "", 1.0f, true}, Setup{"OpenGL", kAllowed, kMatched, 1.0f, false},
             Setup{"OpenGL", kAllowed, kFree, 1.0f, false}, Setup{"OpenGL", kRequired, kMatched, 1.0f, false}}) {
        StartEngine(setup.renderer);
        fogSetting->value = setup.setting;
        Join(*world, setup.policy, setup.line);
        const bool hasLine = *setup.line != 0;
        for (int view = 0; view < 3; ++view) {
            DrawView();
            const std::vector<Draw> draws = TakeDraws();
            const FogState expected = hasLine && view == 2 ? FlatFogOf(setup.line) : kNoFog;
            Require(Same(Find(draws, "world").fog, expected), std::string(setup.name) + ": fog of the world");
            for (const Draw& draw : draws) {
                Require(draw.mark == FogGrid::None, std::string(setup.name) + ": no grid");
            }
        }
        RequireEvents(setup.name, {});
        Require(Bakes().empty() && TakeConsoleText().empty(), std::string(setup.name) + ": the map is not copied");
        StopEngine();
    }
}

void TestViewKinds() {
    const auto world = SmallWorld();
    StartEngine();
    const FogMap* const light = StartMap(*world, kFree);
    DrawView();
    RequireGrid("normal view", FlatFogOf(kFree), light);
    TakeEvents();

    r_refdef.onlyClientDraws = TRUE;
    DrawView();
    r_refdef.onlyClientDraws = FALSE;
    for (const Draw& draw : TakeDraws()) {
        Require(draw.mark == FogGrid::None && draw.what != "world", "the client's overview has no grid");
    }
    RequireEvents("the client's overview", {});

    SetDeveloperOverview(true);
    DrawView();
    SetDeveloperOverview(false);
    RequireFlat("the developer's overview", FlatFogOf(kFree));
    RequireEvents("the developer's overview", {});

    envmap = TRUE;
    gl_envmapsize.value = 256.0f;
    DrawView();
    envmap = FALSE;
    RequireFlat("an environment map", FlatFogOf(kFree));
    RequireEvents("an environment map", {});
    glwidth = kWidth;
    glheight = kHeight;

    DrawView();
    RequireGrid("the view after them", FlatFogOf(kFree), light);
    StopEngine();
}

// The view of another player in a corner, drawn after the player's own.
void TestTwoViews() {
    const auto world = SmallWorld();
    StartEngine();
    const FogMap* const light = StartMap(*world, kMatched);
    DrawView();
    TakeDraws();
    TakeEvents();
    TakeFrames();
    const vrect_t whole = r_refdef.vrect;
    for (int picture = 0; picture < 2; ++picture) {
        r_refdef.vieworg[0] = 10.0f;
        DrawView();
        const int fills = Find(TakeDraws(), "world").fills;
        r_refdef.vieworg[0] = 20.0f;
        r_refdef.vrect.x = 900;
        r_refdef.vrect.y = 20;
        r_refdef.vrect.width = 320;
        r_refdef.vrect.height = 180;
        DrawView();
        Require(Find(TakeDraws(), "world").fills == fills + 1, "each view has a grid of its own");
        r_refdef.vrect = whole;
        const std::vector<FogViewFrame> frames = TakeFrames();
        Require(frames.size() == 2 && frames[0].eye[0] == 10.0f && frames[1].eye[0] == 20.0f &&
            frames[0].viewport.width == kWidth && frames[1].viewport.width == 322, "each view has its own values");
        // What the first view has recorded goes to the renderer before the grid changes.
        RequireEvents("two views", {"flush", "fill", "flush", "fill"});
    }
    DrawView();
    RequireGrid("the next picture", FlatFogOf(kMatched), light);
    StopEngine();
}

void TestValues() {
    const auto world = SmallWorld();
    StartEngine();
    StartMap(*world, kFree);
    const float eye[3] = {-120.0f, 33.0f, 64.0f};
    std::copy(eye, eye + 3, r_refdef.vieworg);
    r_refdef.viewangles[0] = 20.0f;
    r_refdef.viewangles[1] = 130.0f;
    r_refdef.viewangles[2] = 0.0f;
    DrawView();
    const std::vector<FogViewFrame> frames = TakeFrames();
    Require(frames.size() == 1, "the grid is filled once");
    const FogViewFrame& frame = frames[0];
    // Right in the first view too, before the engine has set up its own vectors.
    const smoke_test::Axes axes = smoke_test::AxesOf({20.0, 130.0});
    const auto same = [](const float (&vector)[3], smoke_test::Vec expected) {
        constexpr double kTolerance = 1.0e-6;
        return std::fabs(vector[0] - expected.x) < kTolerance && std::fabs(vector[1] - expected.y) < kTolerance &&
            std::fabs(vector[2] - expected.z) < kTolerance;
    };
    Require(std::equal(eye, eye + 3, frame.eye) && same(frame.forward, axes.forward) &&
        same(frame.right, axes.right) && same(frame.up, axes.up),
        "the fog has the place and the directions of the view");
    Require(frame.fog.kind == cse::fog::Kind::Free && frame.fog.density == 400 && frame.fog.falloff == 500 &&
        frame.fog.sun == 300 && frame.fog.color[2] == 50, "the fog has the values of the server");
    StopEngine();
}

// Failures ---------------------------------------------------------------------

constexpr char kConsoleStart[] = "Volumetric fog unavailable: ";

int Lines(const std::string& text) {
    return static_cast<int>(std::count(text.begin(), text.end(), '\n'));
}

void RequireFailed(const std::string& what, const char* line, const std::string& reason) {
    for (int view = 0; view < 2; ++view) {
        DrawView();
        RequireFlat(what, FlatFogOf(line));
    }
    Require(FogStatus() == Status::RendererFlatFog && CL_CseFeatureVersion("volumetric_fog") == 0,
        what + ": the options page knows that the fog is flat");
    RequireReported(what, false);
    const std::string text = TakeConsoleText();
    Require(Lines(text) == 1 && text.find(kConsoleStart + reason) == 0, what + ": one line in the console: " + text);
    Require(CL_CseLeaveReason() == nullptr, what + ": the player stays");
}

// The next map tries again.
void RequireRecovery(const std::string& what, const char* line) {
    const auto world = SmallWorld();
    const FogMap* const light = StartMap(*world, line);
    DrawView();
    RequireGrid(what + ": next map", FlatFogOf(line), light);
    Require(TakeConsoleText().empty(), what + ": the next map works");
}

void TestBakeFailure() {
    for (const char* const line : {kMatched, kFree}) {
        for (const char* const policy : {kAllowed, kRequired}) {
            const auto world = SmallWorld();
            StartEngine();
            Join(*world, policy, line);
            FailBake();
            RequireFailed("no light", line, "the light of the map could not be worked out");
            RequireEvents("no light", {"prepare", "bake", "end bake"});
            RequireRecovery("no light", line);
            StopEngine();
        }
    }
}

void TestPrepareFailure() {
    const auto world = SmallWorld();
    for (const char* const line : {kMatched, kFree}) {
        StartEngine();
        FailPreparing(true);
        Join(*world, kAllowed, line);
        Require(Bakes().empty(), "a map is not copied for a renderer that has failed");
        DrawUntilFlatFogCounts();
        RequireFailed("no pipelines", line, "test pipeline");
        RequireEvents("no pipelines", {"prepare"});
        // Only a player who has to have free fog leaves, while the map loads.
        Join(*world, kRequired, line);
        Require((CL_CseLeaveReason() != nullptr) == (line == kFree), "who has to leave");
        TakeConsoleText();
        FailPreparing(false);
        RequireRecovery("no pipelines", line);
        StopEngine();
    }
}

void TestFillFailure() {
    for (const char* const line : {kMatched, kFree}) {
        const auto world = SmallWorld();
        StartEngine();
        const FogMap* const light = StartMap(*world, line);
        DrawView();
        RequireGrid("before the failure", FlatFogOf(line), light);
        FailFilling(true);
        // Its draws are marked, but there is no grid, so they have the flat fog that is switched on.
        DrawView();
        const std::vector<Draw> draws = TakeDraws();
        for (const std::string& surface : kSurfaces) {
            const Draw draw = Find(draws, surface);
            Require(Same(draw.fog, FlatFogOf(line)) && draw.grid == nullptr, "a failed view has flat fog");
        }
        TakeEvents();
        RequireFailed("failed view", line, "test fill");
        RequireEvents("failed view", {});
        FailFilling(false);
        RequireRecovery("failed view", line);
        StopEngine();
    }

    // The render thread can be views behind.
    const auto world = SmallWorld();
    StartEngine(true, Threading::Threaded);
    StartMap(*world, kFree);
    DrawView();
    TakeEvents();
    FailFilling(true);
    HoldRenderThread();
    DrawView();
    DrawView();
    ReleaseRenderThread();
    RequireEvents("two views behind", {"flush", "flush", "fill", "drop"});
    TakeDraws();
    RequireFailed("two views behind", kFree, "test fill");
    FailFilling(false);
    StopEngine();

    // A failure of the last map says nothing about this one.
    StartEngine(true, Threading::Threaded);
    StartMap(*world, kFree);
    FailFilling(true);
    HoldRenderThread();
    DrawView();
    const FogMap* const light = StartMap(*world, kMatched);
    ReleaseRenderThread();
    FailFilling(false);
    DrawView();
    WaitForRenderThread();
    TakeDraws();
    DrawView();
    WaitForRenderThread();
    RequireGrid("map after a late failure", FlatFogOf(kMatched), light);
    Require(TakeConsoleText().empty(), "the late failure belongs to the last map");
    StopEngine();
}

// Ends -------------------------------------------------------------------------

void TestMapChange() {
    const auto first = SmallWorld();
    const auto second = SmallWorld();
    for (const char* const line : {kMatched, kFree}) {
        StartEngine();
        const FogMap* const oldLight = StartMap(*first, line);
        DrawView();
        RequireGrid("first map", FlatFogOf(line), oldLight);
        TakeEvents();
        Join(*second, kAllowed, kMatched);
        RequireEvents("map change", {"drop", "bake"});
        DrawView();
        RequireFlat("second map without light", FlatFogOf(kMatched));
        const FogMap* const newLight = FinishBake();
        DrawView();
        RequireGrid("second map", FlatFogOf(kMatched), newLight);
        TakeEvents();

        // While the light is worked out.
        Join(*first, kAllowed, line);
        RequireEvents("another change", {"drop", "bake"});
        Join(*second, kAllowed, line);
        RequireEvents("change without light", {"cancel", "bake"});
        ClearMap();
        RequireEvents("disconnect without light", {"cancel"});
        ClearMap();
        RequireEvents("nothing left to forget", {});
        StopEngine();
    }

    // The engine can load the map again without a new decision.
    StartEngine();
    StartMap(*first, kMatched);
    DrawView();
    TakeDraws();
    TakeEvents();
    LoadWorld(*second);
    RequireEvents("the map is loaded again", {"drop", "bake"});
    DrawView();
    RequireFlat("the map is loaded again", FlatFogOf(kMatched));
    StopEngine();
}

void TestNextServer() {
    const auto world = SmallWorld();
    StartEngine();
    StartMap(*world, kFree);
    DrawView();
    DrawView();
    TakeDraws();
    TakeEvents();
    Join(*world, kAllowed, "");
    RequireEvents("server without fog", {"drop"});
    // The last fog ends as slowly as flat fog always has.
    DrawUntilFlatFogCounts();
    DrawView();
    RequireFlat("server without fog", kNoFog);
    RequireEvents("views without fog", {});
    Require(FogStatus() == Status::NoFog, "the next server has no fog");
    StopEngine();
}

// A new video mode ends the renderer in the middle of a map.
void TestRendererRestart() {
    const auto world = SmallWorld();
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        StartEngine(true, threading);
        const FogMap* light = StartMap(*world, kFree);
        DrawView();
        TakeEvents();
        StopRenderer();
        RequireEvents("the renderer stops", {"release"});
        Require(LiveRenderers() == 0, "the renderer is gone");
        TakeDraws();
        DrawView();
        RequireFlat("no renderer", FlatFogOf(kFree));
        StartRenderer();
        DrawView();
        WaitForRenderThread();
        TakeDraws();
        RequireEvents("the renderer starts again", {"prepare", "flush", "upload", "fill"});
        DrawView();
        WaitForRenderThread();
        RequireGrid("the renderer has started again", FlatFogOf(kFree), light);

        // In the middle of the work on the light, which goes on.
        Join(*world, kAllowed, kMatched);
        StopRenderer();
        Require(IsBaking(), "the light does not need the renderer");
        StartRenderer();
        light = FinishBake();
        DrawView();
        WaitForRenderThread();
        TakeDraws();
        DrawView();
        RequireGrid("light after the restart", FlatFogOf(kMatched), light);
        Require(TakeConsoleText().empty(), "a restart is no failure");
        StopEngine();
    }
}

void TestQuit() {
    const auto world = SmallWorld();
    // With work still waiting for the render thread, and in either order.
    for (const bool rendererFirst : {false, true}) {
        StartEngine(true, Threading::Threaded);
        StartMap(*world, kFree);
        for (int view = 0; view < 3; ++view) {
            DrawView();
        }
        if (rendererFirst) {
            StopRenderer();
        }
        StopEngine();
        StartEngine(true, Threading::Threaded);
        Join(*world, kAllowed, kMatched);
        DrawView();
        if (rendererFirst) {
            StopRenderer();
        }
        ClearMap();
        const Events events = TakeEvents();
        Require(std::find(events.begin(), events.end(), "cancel") != events.end(), "quitting ends the work");
        StopEngine();
    }
}

void TestViewers() {
    const auto world = SmallWorld();
    StartEngine();
    // A demo can start in the middle of a map, when the server has long sent everything.
    cls.demoplayback = TRUE;
    const FogMap* light = StartMap(*world, kMatched);
    DrawView();
    RequireGrid("demo", FlatFogOf(kMatched), light);
    // Its viewer is not locked, unlike the player who recorded it.
    gl_fog.value = 0.0f;
    DrawView();
    RequireFlat("viewer without fog", kNoFog);
    gl_fog.value = 1.0f;
    cls.demoplayback = FALSE;

    ClearMap();
    CL_SetCseServerinfo("\\proxy\\10.0.0.1:27015\\cse\\1,0!1\\csefog\\1 2 200 100 50 400 0 500 300");
    LoadWorld(*world);
    light = FinishBake();
    DrawView();
    RequireGrid("HLTV", FlatFogOf(kFree), light);
    SetWaterLevel(2);
    DrawView();
    RequireFlat("HLTV viewer in the water", kNoFog);
    StopEngine();
}

void TestQuality() {
    const auto world = SmallWorld();
    StartEngine();
    StartMap(*world, kFree);
    for (const float setting : {1.0f, 0.0f, 1.0f}) {
        effectQuality->value = setting;
        DrawView();
        const std::vector<FogViewFrame> frames = TakeFrames();
        Require(frames.size() == 1 && frames[0].quality ==
            (setting != 0.0f ? cse::volfog::FogQualityHigh : cse::volfog::FogQualityLow), "the quality acts at once");
    }
    Require(Bakes().size() == 1, "the light keeps its cubes until the next map");
    StopEngine();
}

// A window without pixels for a moment is no reason to give up the fog of the map.
void TestEmptyView() {
    const auto world = SmallWorld();
    StartEngine();
    const FogMap* const light = StartMap(*world, kMatched);
    const vrect_t whole = r_refdef.vrect;
    r_refdef.vrect.width = 0;
    r_refdef.vrect.height = 0;
    DrawView();
    RequireFlat("empty view", FlatFogOf(kMatched));
    r_refdef.vrect = whole;
    DrawView();
    RequireGrid("the view after it", FlatFogOf(kMatched), light);
    Require(TakeConsoleText().empty(), "an empty view is no failure");
    StopEngine();
}

const std::map<std::string, void (*)()> kCases{{"geometry", TestGeometry}, {"copy", TestCopy}, {"cubes", TestCubes},
    {"first-view", TestFirstView}, {"waiting", TestWaiting}, {"water", TestWater}, {"fog-switch", TestFogSwitch},
    {"additive", TestAdditive}, {"without-fog", TestWithoutFog}, {"view-kinds", TestViewKinds},
    {"two-views", TestTwoViews}, {"values", TestValues}, {"bake-failure", TestBakeFailure},
    {"prepare-failure", TestPrepareFailure}, {"fill-failure", TestFillFailure}, {"map-change", TestMapChange},
    {"next-server", TestNextServer}, {"renderer-restart", TestRendererRestart}, {"quit", TestQuit},
    {"viewers", TestViewers}, {"quality", TestQuality}, {"empty-view", TestEmptyView}};

} // namespace

int main(int argc, char** argv) {
    const auto found = argc == 2 ? kCases.find(argv[1]) : kCases.end();
    if (found == kCases.end()) {
        std::fprintf(stderr, "usage: volumetric_fog_views_tests CASE\n");
        return 2;
    }
    try {
        found->second();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s: %s\n", argv[1], error.what());
        return 1;
    }
    return 0;
}
