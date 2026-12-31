// The order in which the engine draws a view with bloom and without it, which views get a glow, which lamps it hands to
// the renderer, and what happens when the glow cannot be drawn.
#include "ambient_occlusion.h"
#include "bloom.h"
#include "check.h"
#include "engine_view.h"
#include "recording.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace occlusion_views;
using cse::EffectSupport;
using cse::bloom::BloomLamp;
using smoke_test::Checks;
using Events = std::vector<std::string>;
using Place = std::array<float, 3>;

constexpr char kStep[] = "flush and resolve";
constexpr bool kWithLamps = true;
constexpr std::size_t kSidesOfBox = 6;
constexpr std::size_t kLampsOfMap = 1 + 2 * kSidesOfBox + 1; // On the wall, the lantern, the shade and the glow.

const Events kUsualOrder = {"begin smooth colors", "wall", "lamp", "sky", "water", "player", "lantern",
    "remember shade", "remember glow", "triangles", "see-through things", "shade", "glow", "lights", "particles",
    "weapon", "end smooth colors", "night vision", "blend"};
const Events kGlowingOrder = {"begin smooth colors", "wall", "lamp", "lantern", kStep, "sky", "water", "player",
    "remember shade", "remember glow", "triangles", "see-through things", "shade", "glow", "lights", "particles",
    "weapon", "end smooth colors", kStep, "night vision", "blend"};

std::string Text(const Events& events) {
    std::string text;
    for (const std::string& event : events) {
        text += text.empty() ? event : ", " + event;
    }
    return text;
}

void RequireOrder(Checks& checks, const std::string& what, const Events& expected) {
    const Events events = TakeEvents();
    checks.True(what, events == expected);
    if (events != expected) {
        std::printf("     is %s\n not as %s\n", Text(events).c_str(), Text(expected).c_str());
    }
}

// A map with lamps of every kind, and no shade.
void StartGlow(Threading threading = Threading::Inline, DepthReads depth = DepthReads::Yes) {
    Start(threading, depth, kWithLamps);
    settings.allowed = false;
    settings.bloomAllowed = true;
    SetThings({{"player", "lantern", "shade", "glow"}});
    // As the start of a map.
    Bloom_ClearMap();
    Bloom_NewMap();
}

// The lamps of the next view. Empty if it has no glow.
std::vector<GlowWork> GlowsOf(ViewKind kind = ViewKind::Main) {
    TakeEvents();
    TakeGlows();
    DrawView(kind);
    std::vector<GlowWork> glows = TakeGlows();
    const Events events = TakeEvents();
    const auto steps = std::count(events.begin(), events.end(), kStep);
    if (steps != static_cast<std::ptrdiff_t>(2 * glows.size()) || glows.size() > 1) {
        throw std::runtime_error("a view with a glow takes two steps, any other none");
    }
    if (!glows.empty() && !glows[0].isDrawn) {
        throw std::runtime_error("the lamps of a view are drawn");
    }
    return glows;
}

bool Glows(ViewKind kind = ViewKind::Main) {
    return !GlowsOf(kind).empty();
}

cse::bloom::BloomLamps LampsOfNextView() {
    const std::vector<GlowWork> glows = GlowsOf();
    return glows.empty() ? cse::bloom::BloomLamps{} : glows[0].lamps;
}

std::size_t CountLate(const cse::bloom::BloomLamps& lamps) {
    return static_cast<std::size_t>(std::count_if(lamps.lamps.begin(), lamps.lamps.end(), [](const BloomLamp& lamp) {
        return lamp.isLate;
    }));
}

bool IsNear(const Place& first, const Place& second) {
    constexpr float kRounding = 0.01f;
    return std::fabs(first[0] - second[0]) < kRounding && std::fabs(first[1] - second[1]) < kRounding &&
        std::fabs(first[2] - second[2]) < kRounding;
}

// The middle of the corners of some lamps.
Place MiddleOf(const cse::bloom::BloomLamps& lamps, std::size_t first, std::size_t count) {
    Place sum = {};
    std::size_t corners = 0;
    for (std::size_t index = first; index < first + count; ++index) {
        const BloomLamp& lamp = lamps.lamps.at(index);
        for (std::size_t corner = 0; corner < lamp.corners; ++corner) {
            for (std::size_t axis = 0; axis < sum.size(); ++axis) {
                sum[axis] += lamps.corners.at(lamp.firstCorner + corner)[axis];
            }
        }
        corners += lamp.corners;
    }
    for (float& value : sum) {
        value /= static_cast<float>(corners);
    }
    return sum;
}

void Off(Checks& checks) {
    StartGlow();
    settings.bloomAllowed = false;
    // The first view finds other settings in the graphics API than the later ones.
    DrawView();
    TakeEvents();
    TakeCalls();
    DrawView();
    RequireOrder(checks, "without the effect everything is drawn in the usual order", kUsualOrder);
    checks.True("nothing is created", ReadyRenderers() == 0 && TakeGlows().empty());
    const Events usual = TakeCalls();
    Restart(DepthReads::No);
    settings.bloomAllowed = true;
    DrawView();
    checks.True("a renderer that cannot draw the effect makes the same calls", TakeCalls() == usual);
    Restart(DepthReads::Yes);
    settings.wantsNightVision = true;
    DrawView();
    checks.True("so does a view with night vision", TakeCalls() == usual);
    settings.wantsNightVision = false;
    Bloom_StopRenderer();
    DrawView();
    checks.True("so does the engine without a renderer for it", TakeCalls() == usual);
    Stop();
}

void MapWithoutLamps(Checks& checks) {
    Start();
    settings.allowed = false;
    DrawView();
    TakeCalls();
    DrawView();
    const Events usual = TakeCalls();
    settings.bloomAllowed = true;
    Bloom_ClearMap();
    Bloom_NewMap();
    DrawView();
    checks.True("a map without lamps makes the same calls", TakeCalls() == usual);
    checks.True("and creates nothing", ReadyRenderers() == 0 && TakeGlows().empty());
    Stop();
}

void On(Checks& checks) {
    StartGlow();
    DrawView();
    RequireOrder(checks, "the lamps are found in the solid world, and the glow comes before night vision and the "
        "colors that lie over the whole view", kGlowingOrder);
    const std::vector<GlowWork> glows = TakeGlows();
    checks.True("the view has one glow", glows.size() == 1 && glows.at(0).isDrawn);
    const cse::render::EffectView& view = glows.at(0).frame.view;
    checks.True("the whole view", view.viewport.x == 0 && view.viewport.y == 0 && view.viewport.width == kWidth &&
        view.viewport.height == kHeight);
    checks.True("with the strength of the game", glows.at(0).frame.strength == 1.0f);
    DrawView();
    RequireOrder(checks, "the next view has the same order", kGlowingOrder);

    settings.allowed = true;
    DrawView();
    RequireOrder(checks, "shade and glow share the order", kGlowingOrder);
    checks.True("and both are drawn", TakeFrames().size() == 1 && TakeGlows().size() == 2);
    settings.bloomAllowed = false;
    DrawView();
    Events shaded = kGlowingOrder;
    shaded.erase(std::find(shaded.begin() + 5, shaded.end(), kStep));
    RequireOrder(checks, "the shade alone", shaded);
    settings.allowed = false;
    DrawView();
    RequireOrder(checks, "switched off, the usual order is back", kUsualOrder);
    Stop();
}

void Lamps(Checks& checks) {
    StartGlow();
    const cse::bloom::BloomLamps all = LampsOfNextView();
    checks.True("every lamp of the map", all.lamps.size() == kLampsOfMap);
    checks.True("those that hide what is behind them are not late", CountLate(all) == kSidesOfBox + 1 &&
        std::none_of(all.lamps.begin(), all.lamps.begin() + 1 + kSidesOfBox, [](const BloomLamp& lamp) {
            return lamp.isLate;
        }));
    checks.True("the lamp on the wall", IsNear(MiddleOf(all, 0, 1), {255, 16, 146}));
    checks.True("the lantern stands where its entity is", IsNear(MiddleOf(all, 1, kSidesOfBox), {100, 150, 120}));
    checks.True("so does the shade", IsNear(MiddleOf(all, 1 + kSidesOfBox, kSidesOfBox), {150, -60, 130}));
    const BloomLamp& disc = all.lamps.back();
    checks.True("the sprite is a small disc", disc.corners == 1 && disc.radius > 0.0f &&
        IsNear(MiddleOf(all, all.lamps.size() - 1, 1), {120, 185, 75}));

    // Every side looks away from the middle of its lamp, or it would not be drawn.
    bool looksOut = true;
    for (std::size_t index = 1; index <= kSidesOfBox; ++index) {
        const Place* corners = &all.corners.at(all.lamps[index].firstCorner);
        const Place out = MiddleOf(all, index, 1);
        const Place middle = {100, 150, 120};
        double volume = 0.0;
        for (std::size_t axis = 0; axis < out.size(); ++axis) {
            const std::size_t next = (axis + 1) % out.size();
            const std::size_t last = (axis + 2) % out.size();
            const double normal = (corners[1][next] - corners[0][next]) * (corners[2][last] - corners[0][last]) -
                (corners[1][last] - corners[0][last]) * (corners[2][next] - corners[0][next]);
            volume += normal * (out[axis] - middle[axis]);
        }
        looksOut = looksOut && volume < 0.0;
    }
    checks.True("the corners are in clockwise order", looksOut);
    Stop();
}

// A lamp that is broken, gone, dark or faded does not glow, and one that moves takes its glow along.
void ChangingLamps(Checks& checks) {
    StartGlow();
    SetThings({{"player", "shade", "glow"}});
    checks.True("a lantern that is broken is gone", LampsOfNextView().lamps.size() == kLampsOfMap - kSidesOfBox);
    SetThings({{"player", "lantern"}});
    checks.True("so are the shade and the sprite", LampsOfNextView().lamps.size() == 1 + kSidesOfBox);
    SetThings({{"player", "lantern", "shade", "glow"}});
    checks.True("they can come back", LampsOfNextView().lamps.size() == kLampsOfMap);

    SwitchOff("lantern", true);
    SwitchOff("shade", true);
    checks.True("a switch turns lamps off", LampsOfNextView().lamps.size() == 2);
    SwitchOff("lantern", false);
    SwitchOff("shade", false);
    checks.True("and on again", LampsOfNextView().lamps.size() == kLampsOfMap);

    PlaceEntity("lantern", {-40, 30, 90}, {0, 45, 0});
    checks.True("a lamp that moves takes its glow along",
        IsNear(MiddleOf(LampsOfNextView(), 1, kSidesOfBox), {-40, 30, 90}));

    constexpr int kFaint = 100;
    SetStrengthOf("shade", kFaint);
    checks.True("a lamp that one sees through too much has none", LampsOfNextView().lamps.size() ==
        kLampsOfMap - kSidesOfBox);
    constexpr int kMostAmount = 255;
    SetStrengthOf("shade", kMostAmount);

    constexpr int kHalf = 51;
    SetStrengthOf("glow", kMostAmount, {255, 0, 0});
    const Place red = LampsOfNextView().lamps.back().most;
    SetStrengthOf("glow", kHalf, {255, 0, 0});
    const Place faint = LampsOfNextView().lamps.back().most;
    checks.True("a sprite glows in its color", red[0] == 1.0f && red[1] < 1.0f && red[1] == red[2]);
    checks.True("and no more than it shows", faint[0] < red[0] && faint[1] == red[1]);
    PlaceEntity("glow", {0, 0, 40}, {0, 0, 0});
    checks.True("a sprite in another place is no lamp", LampsOfNextView().lamps.size() == kLampsOfMap - 1);

    SetDrawEntities(false);
    checks.True("without entities the world still glows", LampsOfNextView().lamps.size() == 1);
    Stop();
}

// Where the graphics API draws the model of the last entity.
Place PlaceOfLastDrawn() {
    const std::string move = "Translatef ";
    Place place = {};
    for (const std::string& call : TakeCalls()) {
        if (call.rfind(move, 0) == 0) {
            std::istringstream(call.substr(move.size())) >> place[0] >> place[1] >> place[2];
        }
    }
    return place;
}

// The engine draws a door between its last places, also when one of them is the place in the map, 0 0 0.
void MovingDoor(Checks& checks) {
    StartGlow();
    SetThings({{"lantern"}});
    const Place mapPlace = {0, 0, 0};
    for (const auto& [name, from, to] : {std::tuple<const char*, Place, Place>{"starts", mapPlace, {10, 0, 5}},
            {"comes back", {10, 0, 5}, mapPlace}, {"goes on", {30, -20, 5}, {40, -20, 5}}}) {
        MoveEntity("lantern", from, to);
        TakeCalls();
        const cse::bloom::BloomLamps lamps = LampsOfNextView();
        const Place drawn = PlaceOfLastDrawn();
        checks.True(std::string("a door that ") + name + " is between two places", !IsNear(drawn, to));
        checks.True("its lamp is where it is drawn", IsNear(MiddleOf(lamps, 1, kSidesOfBox), drawn));
    }
    Stop();
}

void Views(Checks& checks) {
    StartGlow();
    checks.True("the player's view has a glow", Glows());
    checks.True("an inset has none", !Glows(ViewKind::Inset));
    checks.True("the picture of an environment map has none", !Glows(ViewKind::EnvironmentMap));
    checks.True("the developer's overview has none", !Glows(ViewKind::DeveloperOverview));
    checks.True("the client's overview has none", !Glows(ViewKind::OnlyClientDraws));
    constexpr int kUnderWater = 3;
    SetWaterLevel(kUnderWater);
    checks.True("a view under water has none", !Glows());
    SetWaterLevel(0);
    settings.wantsNightVision = true;
    checks.True("night vision has none", !Glows());
    settings.wantsNightVision = false;
    checks.True("the first view after it has one", Glows());
    SetSceneSize(kWidth / 2, kHeight);
    checks.True("a view that is larger than the scene has none", !Glows());
    SetSceneSize(kWidth, kHeight);
    checks.True("the next view has one again", Glows());

    // An error can end a view in the middle, before the glow.
    FailNextWorld();
    try {
        DrawView();
    } catch (const std::exception&) {
    }
    TakeEvents();
    checks.True("a view after a broken one decides anew", !Glows(ViewKind::Inset));
    Stop();
}

// Whether lamps go on from their light in the last picture.
bool GoesOn() {
    const std::vector<GlowWork> glows = GlowsOf();
    if (glows.empty()) {
        throw std::runtime_error("the view has a glow");
    }
    return glows[0].frame.isNextPicture;
}

// The light of the last picture counts only for a view that shows the same.
void NextPictures(Checks& checks) {
    constexpr Place kEye = {-190, -150, 110};
    constexpr Place kAngles = {14, 32, 0};
    StartGlow();
    checks.True("the first view starts anew", !GoesOn());
    checks.True("the next one goes on", GoesOn());
    SetEye({-175, -140, 105}, {5, 50, 0});
    checks.True("also while the eye moves and turns", GoesOn());
    DrawView(ViewKind::Inset);
    DrawView(ViewKind::Inset);
    checks.True("and with other views in between", GoesOn());

    SetEye({-100, 60, 110}, {14, 0, 0});
    checks.True("the eyes of another player start anew", !GoesOn());
    checks.True("and go on", GoesOn());
    SetEye(kEye, kAngles);
    checks.True("the way back starts anew", !GoesOn());

    const auto interrupt = [&checks](const std::string& what, const auto& change, const auto& undo) {
        checks.True("a view before " + what + " goes on", GoesOn());
        change();
        checks.True(what + " has no glow", !Glows());
        undo();
        checks.True("the view after " + what + " starts anew", !GoesOn());
    };
    interrupt("night vision", [] { settings.wantsNightVision = true; }, [] { settings.wantsNightVision = false; });
    interrupt("a time without the feature", [] { settings.bloomAllowed = false; },
        [] { settings.bloomAllowed = true; });
    interrupt("water over the eyes", [] { SetWaterLevel(3); }, [] { SetWaterLevel(0); });
    checks.True("a view before the overview goes on", GoesOn());
    DrawView(ViewKind::OnlyClientDraws);
    checks.True("the view after it starts anew", !GoesOn());

    checks.True("the last view of a map goes on", GoesOn());
    Bloom_ClearMap();
    Bloom_NewMap();
    checks.True("the first one of the next map starts anew", !GoesOn());
    checks.True("and the second goes on", GoesOn());
    Stop();
}

// Grenade smoke and rain in one view.
void DrawSmokeAndRain() {
    ChooseSprite("sprites/gas_puff_01.spr");
    DrawTriangle();
    DrawTriangle();
    ChooseSprite("sprites/effects/rain.spr");
    DrawTriangle();
    ChooseSprite("sprites/black_smoke4.spr");
    DrawTriangle();
    Bloom_MarkSmoke(false);
}

// The parts of the scene with the lamps of a view, as for glScissor.
std::vector<std::array<int, 4>> PartsOf(const GlowWork& glow) {
    const cse::render::EffectView& view = glow.frame.view;
    std::vector<std::array<int, 4>> parts;
    for (const cse::render::EffectViewport& part : cse::bloom::PartsWithLamps(glow.lamps, view,
        cse::bloom::GridOf(view.viewport))) {
        parts.push_back({{part.x, kHeight - part.y - part.height, part.width, part.height}});
    }
    return parts;
}

// Between the two steps of a view the alpha of the scene says what smoke lets through.
void Smoke(Checks& checks) {
    constexpr std::size_t kSmokeDraws = 3;
    StartGlow();
    settings.smoke = DrawSmokeAndRain;
    for (int view = 0; view < 2; ++view) {
        TakeGlows();
        DrawView();
        const std::vector<GlowWork> glows = TakeGlows();
        // The display.
        DrawTriangle();
        const std::vector<DrawMarks> marks = TakeMarks();
        checks.True("the two steps part the view", marks.size() == 3);
        const DrawMarks& world = marks.at(0);
        const DrawMarks& things = marks.at(1);
        const DrawMarks& rest = marks.at(2);
        checks.True("the solid world writes the alpha as usual", world.keepAlpha == 0 &&
            world.withSmoke == 0 && world.alphaClears.empty());
        checks.True("it becomes 1 where the lamps are", things.alphaClears == PartsOf(glows.at(0)));
        checks.True("smoke alone writes it", things.withSmoke == kSmokeDraws &&
            things.keepAlpha == things.draws - kSmokeDraws && things.keepAlpha > 0);
        checks.True("what comes after the glow writes it as usual", rest.keepAlpha == 0 && rest.withSmoke == 0 &&
            rest.alphaClears.empty());
    }

    for (const bool isAllowed : {true, false}) {
        settings.bloomAllowed = isAllowed;
        SetThings({{"player"}});
        settings.wantsNightVision = isAllowed;
        DrawView();
        for (const DrawMarks& marks : TakeMarks()) {
            checks.True("a view without a glow leaves the alpha alone", marks.keepAlpha == 0 &&
                marks.withSmoke == 0 && marks.alphaClears.empty());
        }
    }
    settings.smoke = nullptr;
    Stop();
}

// The server can allow bloom during a map, for example when a player joins it before the settings arrive.
void LateStart(Checks& checks) {
    StartGlow();
    settings.bloomAllowed = false;
    Bloom_ClearMap();
    Bloom_NewMap();
    checks.True("no glow yet", !Glows());
    settings.bloomAllowed = true;
    checks.True("the lamps are found when they are needed", LampsOfNextView().lamps.size() == kLampsOfMap);
    Stop();
}

void Failures(Checks& checks) {
    const std::string preparing = "Bloom unavailable: test pipeline.\n";
    const std::string drawing = "Bloom unavailable: test pass.\n";
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        StartGlow(threading);
        FailPreparing(true);
        checks.True("a renderer that fails to start answers no", Bloom_Support() == EffectSupport::No &&
            !Bloom_MayDraw());
        DrawView();
        RequireOrder(checks, "the view looks as usual", kUsualOrder);
        checks.True("the console says why, once", TakeConsoleText() == preparing);
        FailPreparing(false);
        checks.True("the rest of the map has no glow", !Glows() && TakeConsoleText().empty());
        Bloom_ClearMap();
        checks.True("the next map tries again", Glows() && ReadyRenderers() == 1);

        FailDrawing(true);
        DrawView();
        WaitForRenderThread();
        FailDrawing(false);
        checks.True("the view after a failure looks as usual", !Glows());
        checks.True("the console says why, once", TakeConsoleText() == drawing);
        checks.True("nothing stays on the graphics card", ReadyRenderers() == 0);
        checks.True("the answer is no", Bloom_Support() == EffectSupport::No && !Bloom_MayDraw());
        Bloom_ClearMap();
        checks.True("the next map has a glow", Glows());

        // The failure of the last map must not end the glow of this one.
        FailDrawing(true);
        DrawView();
        Bloom_ClearMap();
        WaitForRenderThread();
        FailDrawing(false);
        checks.True("a failure at the end of a map ends with it", Glows() && TakeConsoleText().empty());
        Stop();
    }
}

void Support(Checks& checks) {
    StartGlow();
    checks.True("nothing is created for the question alone", Bloom_MayDraw() && ReadyRenderers() == 0);
    checks.True("the first answer creates everything", Bloom_Support() == EffectSupport::Yes && ReadyRenderers() == 1);
    Bloom_ClearMap();
    checks.True("the end of a map releases it", ReadyRenderers() == 0);
    settings.bloomAllowed = false;
    checks.True("a map without the effect does not bring it back", !Glows() && ReadyRenderers() == 0);
    settings.bloomAllowed = true;
    checks.True("one with it does", Glows() && ReadyRenderers() == 1);

    Restart(DepthReads::OnlyWithoutAntialiasing);
    checks.True("a renderer that needs one sample says so",
        Bloom_Support() == EffectSupport::OnlyWithoutAntialiasing && !Bloom_MayDraw() && !Glows());
    Restart(DepthReads::No);
    checks.True("a renderer without depth answers no", Bloom_Support() == EffectSupport::No && !Bloom_MayDraw() &&
        !Glows());
    Restart(DepthReads::Yes);
    checks.True("a new renderer starts anew", Glows());
    Stop();
}

// The engine describes the next views while the render thread is still behind.
void Queued(Checks& checks) {
    StartGlow(Threading::Threaded);
    DrawView();
    TakeGlows();
    constexpr int kViews = 3;
    HoldRenderThread();
    for (int view = 0; view < kViews; ++view) {
        SetEye({-190.0f + view, -150, 110}, {14, 32.0f + view, 0});
        PlaceEntity("lantern", {100.0f + view, 150, 120}, {0, 0, 0});
        DrawView();
    }
    ReleaseRenderThread();
    const std::vector<GlowWork> glows = TakeGlows();
    checks.True("every view glows", glows.size() == kViews);
    for (int view = 0; view < kViews; ++view) {
        const GlowWork& glow = glows.at(view);
        checks.True("each from its own place, with the lamps where they were", glow.isDrawn &&
            glow.frame.view.eye[0] == -190.0f + view &&
            IsNear(MiddleOf(glow.lamps, 1, kSidesOfBox), {100.0f + view, 150, 120}));
    }
    HoldRenderThread();
    DrawView();
    StopHeldRenderer();
    checks.True("the renderer waits for the last view before it stops", ReadyRenderers() == 0 &&
        TakeGlows().size() == 1);
    Stop();
}

} // namespace

int main(int argc, char** argv) {
    return smoke_test::RunCase(argc, argv, {
        {"off", Off},
        {"map-without-lamps", MapWithoutLamps},
        {"on", On},
        {"lamps", Lamps},
        {"changing-lamps", ChangingLamps},
        {"moving-door", MovingDoor},
        {"views", Views},
        {"next-pictures", NextPictures},
        {"smoke", Smoke},
        {"late-start", LateStart},
        {"failures", Failures},
        {"support", Support},
        {"queued", Queued},
    });
}
