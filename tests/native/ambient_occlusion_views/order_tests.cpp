// The order in which the engine draws a view with ambient occlusion and without it, which views get shade, and what
// happens when the shade cannot be drawn.
#include "ambient_occlusion.h"
#include "check.h"
#include "engine_view.h"
#include "recording.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace occlusion_views;
using cse::EffectSupport;
using cse::occlusion::OcclusionFrame;
using cse::occlusion::OcclusionQuality;
using cse::render::EffectFogKind;
using smoke_test::Checks;
using Events = std::vector<std::string>;

constexpr char kShade[] = "flush and resolve";

const Events kUsualOrder = {"begin smooth colors", "wall", "sky", "water", "remember glass", "player", "door",
    "bones of player", "carried weapon", "pool", "remember fence", "crate", "remember glow", "sprite", "triangles",
    "see-through things", "glass", "fence", "glow", "lights", "particles", "weapon", "end smooth colors",
    "night vision", "blend"};
const Events kShadedOrder = {"begin smooth colors", "wall", "door", "pool", "crate", kShade, "sky", "water",
    "remember glass", "player", "bones of player", "carried weapon", "remember fence", "remember glow", "sprite",
    "triangles", "see-through things", "glass", "fence", "glow", "lights", "particles", "weapon",
    "end smooth colors", "night vision", "blend"};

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

// Whether the views since the last call have asked for shade.
bool TakeShaded() {
    const Events events = TakeEvents();
    return std::find(events.begin(), events.end(), kShade) != events.end();
}

bool DrawsShade(ViewKind kind = ViewKind::Main) {
    TakeEvents();
    TakeFrames();
    DrawView(kind);
    const bool shaded = TakeShaded();
    if (TakeFrames().size() != (shaded ? 1u : 0u)) {
        throw std::runtime_error("the renderer shades exactly the views that wait for it");
    }
    return shaded;
}

// The place and the strength of every sprite of the last view.
void RequireSprites(Checks& checks, const std::string& order, const std::vector<SpriteDraw>& expected) {
    const std::vector<SpriteDraw> sprites = TakeSprites();
    checks.True(order + ": each sprite is drawn once", sprites.size() == expected.size());
    for (std::size_t index = 0; index < std::min(sprites.size(), expected.size()); ++index) {
        const SpriteDraw& sprite = sprites[index];
        checks.True(order + ": " + expected[index].name + " is drawn in its turn", sprite.name == expected[index].name);
        checks.True(order + ": " + expected[index].name + " has its place", sprite.place == expected[index].place);
        checks.True(order + ": " + expected[index].name + " has its full strength", sprite.strength == 1.0f);
    }
}

void Off(Checks& checks) {
    Start();
    settings.allowed = false;
    // The first view finds other settings in the graphics API than the later ones.
    DrawView();
    TakeEvents();
    TakeCalls();
    DrawView();
    RequireOrder(checks, "without the effect everything is drawn in the usual order", kUsualOrder);
    checks.True("nothing is created", ReadyRenderers() == 0 && TakeFrames().empty());
    const Events usual = TakeCalls();
    Restart(DepthReads::No);
    settings.allowed = true;
    DrawView();
    checks.True("a renderer that cannot draw the effect makes the same calls", TakeCalls() == usual);
    AmbientOcclusion_StopRenderer();
    DrawView();
    checks.True("so does the engine without a renderer for it", TakeCalls() == usual);
    Stop();
}

void On(Checks& checks) {
    Start();
    DrawView();
    RequireOrder(checks, "the shade comes after the solid parts of the map and before the rest", kShadedOrder);
    const std::vector<OcclusionFrame> frames = TakeFrames();
    checks.True("the view is shaded once", frames.size() == 1);
    const OcclusionFrame& frame = frames.at(0);
    checks.True("the whole view", frame.viewport.x == 0 && frame.viewport.y == 0 &&
        frame.viewport.width == kWidth && frame.viewport.height == kHeight);
    checks.True("with the strength of the game", frame.strength == cse::occlusion::kOcclusionStrength);
    checks.True("without fog", frame.fog.kind == EffectFogKind::None);
    TakeCalls();
    DrawView();
    RequireOrder(checks, "the next view has the same order", kShadedOrder);
    settings.allowed = false;
    DrawView();
    RequireOrder(checks, "switched off, the usual order is back", kUsualOrder);
    Stop();
}

// Everything is drawn as often as without the effect, whatever the list holds, and the see-through things keep their
// order.
void Entities(Checks& checks) {
    Start();
    const std::vector<std::vector<std::string>> lists = {
        {},
        {"door"},
        {"player"},
        {"carried weapon"}, // Its owner is not in the list, so it is not drawn.
        {"glow", "glass", "fence"},
        {"fence", "door", "glass", "crate", "glow"},
        {"sprite", "carried weapon", "crate", "glow", "player", "pool", "fence", "door", "glass"},
    };
    for (const std::vector<std::string>& list : lists) {
        SetThings({list});
        settings.allowed = false;
        DrawView();
        Events usual = TakeEvents();
        settings.allowed = true;
        DrawView();
        Events shaded = TakeEvents();
        const std::string what = "[" + Text(list) + "]";
        const auto isRemembered = [](const std::string& event) {
            return event.rfind("remember ", 0) == 0;
        };
        Events usualQueue;
        Events shadedQueue;
        std::copy_if(usual.begin(), usual.end(), std::back_inserter(usualQueue), isRemembered);
        std::copy_if(shaded.begin(), shaded.end(), std::back_inserter(shadedQueue), isRemembered);
        checks.True(what + ": the see-through things keep their order", usualQueue == shadedQueue);
        checks.True(what + ": the view is shaded",
            shaded.end() != std::find(shaded.begin(), shaded.end(), kShade));
        shaded.erase(std::remove(shaded.begin(), shaded.end(), kShade), shaded.end());
        std::sort(usual.begin(), usual.end());
        std::sort(shaded.begin(), shaded.end());
        checks.True(what + ": everything is drawn once", usual == shaded);
    }
    Stop();
}

// A sprite can follow a point of a model. What was drawn before it does not make it fainter.
void Sprites(Checks& checks) {
    constexpr std::array<float, 3> kOrigin = {150.0f, -20.0f, 60.0f};
    constexpr std::array<float, 3> kMuzzle = {80.0f, 110.0f, 46.0f};
    constexpr int kOwner = 1;
    constexpr int kPoint = 2;
    constexpr int kMissingPoint = 3;
    Start();
    SetThings({{"player", "door", "sprite", "glass"}});
    SetAttachmentPoint(kOwner, kPoint, kMuzzle);
    for (const bool allowed : {false, true}) {
        settings.allowed = allowed;
        const std::string order = allowed ? "with shade" : "without shade";
        PlaceSprite(kOrigin);
        DrawView();
        RequireSprites(checks, order + ", free", {{"sprite", kOrigin}});
        PlaceSprite(kOrigin, kOwner, kPoint);
        DrawView();
        RequireSprites(checks, order + ", at a point", {{"sprite", kMuzzle}});
        PlaceSprite(kOrigin, kOwner, kMissingPoint);
        DrawView();
        RequireSprites(checks, order + ", at a point that the model has not", {{"sprite", kOrigin}});
        checks.True(order + ": the view is shaded", TakeShaded() == allowed);
    }
    Stop();
}

// A view under water takes its color from the water that was drawn last.
void WaterColors(Checks& checks) {
    for (const bool worldHasWater : {true, false}) {
        for (const bool showsPool : {true, false}) {
            Start();
            ShowWorldWater(worldHasWater);
            if (!showsPool) {
                SetThings({{"door", "player"}});
            }
            settings.allowed = false;
            DrawView();
            const auto shift = WaterShift();
            const auto color = WaterColor();
            SetUp(kWidth, kHeight);
            ShowWorldWater(worldHasWater);
            if (!showsPool) {
                SetThings({{"door", "player"}});
            }
            settings.allowed = true;
            DrawView();
            checks.True(std::string("the color under water stays, ") + (worldHasWater ? "with" : "without") +
                " water in the world and " + (showsPool ? "with" : "without") + " a pool",
                WaterShift() == shift && WaterColor() == color && TakeShaded());
            Stop();
        }
    }
}

void Views(Checks& checks) {
    Start();
    checks.True("the player's view has shade", DrawsShade());
    checks.True("an inset has none", !DrawsShade(ViewKind::Inset));
    checks.True("the picture of an environment map has none", !DrawsShade(ViewKind::EnvironmentMap));
    checks.True("the developer's overview has none", !DrawsShade(ViewKind::DeveloperOverview));
    checks.True("the client's overview has none", !DrawsShade(ViewKind::OnlyClientDraws));
    for (const int level : {1, 2}) {
        SetWaterLevel(level);
        checks.True("a view over the water has shade", DrawsShade());
    }
    SetWaterLevel(3);
    checks.True("a view under water has none", !DrawsShade());
    SetWaterLevel(0);

    SetDrawEntities(false);
    DrawView();
    const Events events = TakeEvents();
    checks.True("without entities the world still has shade", events.size() > 4 && events[1] == "wall" &&
        events[2] == kShade && events[3] == "sky" && events[4] == "water" && events[5] == "triangles");
    SetDrawEntities(true);

    SetSceneSize(kWidth / 2, kHeight);
    checks.True("a view that is larger than the scene has none", !DrawsShade());
    SetSceneSize(0, 0);
    checks.True("nor has one without a scene", !DrawsShade());
    SetSceneSize(kWidth, kHeight);
    checks.True("the next view has shade again", DrawsShade());

    // An error can end a view in the middle, before the shade.
    FailNextWorld();
    try {
        DrawView();
    } catch (const std::exception&) {
    }
    TakeEvents();
    DrawView(ViewKind::Inset);
    checks.True("a view after a broken one decides anew", !TakeShaded());
    Stop();
}

void Fogs(Checks& checks) {
    constexpr float kDensity = 0.002f;
    const auto kindOfNextView = [&checks](const std::string& what) {
        DrawView();
        const std::vector<OcclusionFrame> frames = TakeFrames();
        checks.True(what + ": the view is shaded", frames.size() == 1);
        return frames.at(0).fog;
    };
    for (const auto& [fog, kind] : {std::pair{Fog::None, EffectFogKind::Flat}, {Fog::Flat, EffectFogKind::Flat},
             {Fog::Matched, EffectFogKind::Matched}, {Fog::Free, EffectFogKind::Free}}) {
        Start();
        SetGameFog(kDensity);
        SetServerFog(fog);
        // The library chooses the fog at the end of a view, and the engine switches it on after the world of the next.
        for (const char* view : {"first view", "second view"}) {
            checks.True("the world has no fog yet", kindOfNextView(view).kind == EffectFogKind::None);
        }
        const cse::render::EffectFog described = kindOfNextView("third view");
        checks.True("the third view has the fog", described.kind == kind && described.density == kDensity);
        SetGameFog(0.0f);
        checks.True("so has the view in which the game ends it", kindOfNextView("last view").kind == kind);
        checks.True("the world after that still has fog that is not known, so it gets no shade", !DrawsShade());
        checks.True("then the fog is gone", kindOfNextView("view without fog").kind == EffectFogKind::None);
        Stop();
    }
}

// The marks of volumetric fog and smooth colors last until the end of the world's drawing, also after the shade.
void Marks(Checks& checks) {
    Start();
    settings.smoothColors = true;
    SetServerFog(Fog::Matched);
    settings.allowed = false;
    DrawView();
    TakeMarks();
    DrawView();
    const std::vector<DrawMarks> usual = TakeMarks();
    settings.allowed = true;
    DrawView();
    const std::vector<DrawMarks> shaded = TakeMarks();
    checks.True("the shade parts the draws of the view", usual.size() == 1 && shaded.size() == 2);
    const DrawMarks& all = usual.at(0);
    const DrawMarks& before = shaded.at(0);
    const DrawMarks& after = shaded.at(1);
    checks.True("every draw before the shade has both marks", before.draws > 0 && before.withFogGrid == before.draws &&
        before.withSmoothColor == before.draws);
    checks.True("many after it have them too", after.withFogGrid > 0 && after.withSmoothColor > 0);
    checks.True("as many draws as without shade", before.draws + after.draws == all.draws);
    checks.True("as many of them with the fog's grid", before.withFogGrid + after.withFogGrid == all.withFogGrid);
    checks.True("as many of them with smooth colors",
        before.withSmoothColor + after.withSmoothColor == all.withSmoothColor);
    Stop();
}

void Failures(Checks& checks) {
    const std::string preparing = "Ambient occlusion unavailable: test pipeline.\n";
    const std::string drawing = "Ambient occlusion unavailable: test pass.\n";
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        Start(threading);
        FailPreparing(true);
        checks.True("a renderer that fails to start answers no", AmbientOcclusion_Support() == EffectSupport::No &&
            !AmbientOcclusion_MayDraw());
        DrawView();
        RequireOrder(checks, "the view looks as usual", kUsualOrder);
        checks.True("the console says why, once", TakeConsoleText() == preparing);
        FailPreparing(false);
        DrawView();
        checks.True("the rest of the map has no shade", !TakeShaded() && TakeConsoleText().empty());
        AmbientOcclusion_ClearMap();
        checks.True("the next map tries again", DrawsShade() && ReadyRenderers() == 1);

        FailDrawing(true);
        DrawView();
        WaitForRenderThread();
        RequireOrder(checks, "a view whose shade fails is complete", kShadedOrder);
        FailDrawing(false);
        DrawView();
        RequireOrder(checks, "the next one looks as usual", kUsualOrder);
        checks.True("the console says why, once", TakeConsoleText() == drawing);
        checks.True("nothing stays on the graphics card", ReadyRenderers() == 0);
        DrawView();
        checks.True("the rest of the map has no shade", !TakeShaded() && TakeConsoleText().empty());
        checks.True("the answer is no", AmbientOcclusion_Support() == EffectSupport::No &&
            !AmbientOcclusion_MayDraw());
        AmbientOcclusion_ClearMap();
        checks.True("the next map has shade", DrawsShade());

        // The failure of the last map must not end the shade of this one.
        FailDrawing(true);
        DrawView();
        AmbientOcclusion_ClearMap();
        WaitForRenderThread();
        FailDrawing(false);
        TakeEvents();
        checks.True("a failure at the end of a map ends with it", DrawsShade() && TakeConsoleText().empty());
        Stop();
    }
}

void Support(Checks& checks) {
    Start();
    checks.True("nothing is created for the question alone", AmbientOcclusion_MayDraw() && ReadyRenderers() == 0);
    checks.True("the first answer creates everything", AmbientOcclusion_Support() == EffectSupport::Yes &&
        ReadyRenderers() == 1);
    AmbientOcclusion_ClearMap();
    checks.True("the end of a map releases it", ReadyRenderers() == 0);
    settings.allowed = false;
    checks.True("a map without the effect does not bring it back", !DrawsShade() && ReadyRenderers() == 0);
    settings.allowed = true;
    checks.True("one with it does", DrawsShade() && ReadyRenderers() == 1);

    Restart(DepthReads::OnlyWithoutAntialiasing);
    checks.True("a renderer that needs one sample says so",
        AmbientOcclusion_Support() == EffectSupport::OnlyWithoutAntialiasing && !AmbientOcclusion_MayDraw());
    checks.True("and draws no shade", !DrawsShade() && TakeConsoleText().empty());
    Restart(DepthReads::No);
    checks.True("a renderer without depth answers no", AmbientOcclusion_Support() == EffectSupport::No &&
        !AmbientOcclusion_MayDraw() && !DrawsShade());
    AmbientOcclusion_ClearMap();
    checks.True("also on the next map", AmbientOcclusion_Support() == EffectSupport::No);
    Restart(DepthReads::Yes);
    checks.True("a new renderer starts anew", DrawsShade());
    Stop();
}

void Quality(Checks& checks) {
    Start();
    for (const bool high : {true, false, true}) {
        settings.highQuality = high;
        DrawView();
        const std::vector<OcclusionFrame> frames = TakeFrames();
        checks.True(high ? "high quality" : "low quality", frames.size() == 1 &&
            frames[0].quality == (high ? OcclusionQuality::High : OcclusionQuality::Low));
    }
    Stop();
}

// The engine describes the next views while the render thread is still behind.
void Queued(Checks& checks) {
    Start(Threading::Threaded);
    DrawView();
    TakeFrames();
    constexpr int kViews = 3;
    HoldRenderThread();
    for (int view = 0; view < kViews; ++view) {
        SetEye({-190.0f + view, -150, 110}, {14, 32.0f + view, 0});
        DrawView();
    }
    ReleaseRenderThread();
    const std::vector<OcclusionFrame> frames = TakeFrames();
    checks.True("every view is shaded", frames.size() == kViews);
    for (int view = 0; view < kViews; ++view) {
        checks.True("each from its own place", frames.at(view).eye[0] == -190.0f + view);
    }
    HoldRenderThread();
    DrawView();
    StopHeldRenderer();
    checks.True("the renderer waits for the last view before it stops", ReadyRenderers() == 0 &&
        TakeFrames().size() == 1);
    Stop();
}

// Not a test: writes the calls of a view without shade, to compare them with those of other sources.
void PrintCalls(Checks&) {
    Start();
    settings.allowed = false;
    settings.smoothColors = true;
    constexpr float kDensity = 0.002f;
    SetGameFog(kDensity);
    for (const ViewKind kind : {ViewKind::Main, ViewKind::Main, ViewKind::Inset, ViewKind::EnvironmentMap,
             ViewKind::DeveloperOverview, ViewKind::OnlyClientDraws}) {
        DrawView(kind);
    }
    for (const std::string& call : TakeCalls()) {
        std::printf("%s\n", call.c_str());
    }
    std::printf("%s\n", Text(TakeEvents()).c_str());
    Stop();
}

} // namespace

int main(int argc, char** argv) {
    return smoke_test::RunCase(argc, argv, {
        {"off", Off},
        {"on", On},
        {"entities", Entities},
        {"sprites", Sprites},
        {"water-colors", WaterColors},
        {"views", Views},
        {"fog", Fogs},
        {"marks", Marks},
        {"failures", Failures},
        {"support", Support},
        {"quality", Quality},
        {"queued", Queued},
        {"print-calls", PrintCalls},
    });
}
