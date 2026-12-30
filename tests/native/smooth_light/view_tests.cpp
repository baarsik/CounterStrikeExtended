// The engine's side of smooth colors and light: which draws are marked, and what the light pages hold after everything
// that changes the light of a map.

#include "check.h"
#include "engine_view.h"
#include "reference.h"
#include "smooth_light_page.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

namespace {

using namespace view_test;
using cse::smoothlight::Luxel;
using cse::smoothlight::PageFormat;
using smoke_test::Checks;

constexpr int Rgba = 0x1908; // Names of the graphics API.
constexpr int Rgba8 = 0x8058;
constexpr int Rgb10A2 = 0x8059;
constexpr unsigned Bytes = 0x1401;
constexpr unsigned PackedTenBits = 0x8368;

constexpr int TexelsPerLuxel = cse::smoothlight::TexelsPerLuxel;
constexpr Settings On;
constexpr Settings Off = {0.0f};

bool IsLightmap(const Texture& page) {
    return page.internalFormat == Rgba && page.width == LuxelsPerPage && page.height == LuxelsPerPage
        && page.format == Rgba && page.type == Bytes;
}

bool IsPage(const Texture& page, bool tenBits) {
    constexpr int Width = TexelsPerLuxel * LuxelsPerPage;
    return page.internalFormat == (tenBits ? Rgb10A2 : Rgba8) && page.width == Width && page.height == Width
        && page.format == Rgba && page.type == (tenBits ? PackedTenBits : Bytes);
}

bool AllLightmaps(const std::vector<Texture>& pages) {
    return pages.size() > 1 && std::all_of(pages.begin(), pages.end(), IsLightmap);
}

bool AllPages(const std::vector<Texture>& pages, bool tenBits) {
    return pages.size() > 1
        && std::all_of(pages.begin(), pages.end(), [&](const Texture& page) { return IsPage(page, tenBits); });
}

double Channel(std::uint32_t texel, int channel, bool tenBits) {
    const int bits = tenBits ? 10 : 8;
    const int most = (1 << bits) - 1;
    return ((texel >> (channel * bits)) & most) * 255.0 / most;
}

// The light that a draw should have with the setting on, from the same draw with the setting off. A lightmap is cut
// to 8 bits, so it says a little less than a level too little; the middle of the cut values takes its place.
double WorstDifference(const Draw& smooth, const Draw& old, bool tenBits) {
    constexpr int MiddleOfCut = 2;
    constexpr int ValuesPerLevel = 4;
    const int width = WidthOf(old.surface);
    const int height = static_cast<int>(old.light.size()) / width;
    std::vector<Luxel> luxels(old.light.size());
    for (std::size_t index = 0; index < luxels.size(); ++index) {
        for (int channel = 0; channel < cse::smoothlight::ColorChannels; ++channel) {
            const int level = old.light[index] >> (channel * 8) & 255;
            luxels[index].color[channel] = static_cast<std::uint16_t>(level * ValuesPerLevel + MiddleOfCut);
        }
    }
    std::vector<std::uint32_t> expected(old.light.size() * TexelsPerLuxel * TexelsPerLuxel);
    if (smooth.surface != old.surface || smooth.light.size() != expected.size()) {
        return 255.0;
    }
    const std::vector<Luxel> bordered = light_test::WithoutNeighbors(luxels, width, height);
    WriteBlock(bordered.data(), width, height, tenBits ? PageFormat::RGB10A2 : PageFormat::RGBA8, expected.data(),
        TexelsPerLuxel * width);
    double worst = 0.0;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        for (int channel = 0; channel < cse::smoothlight::ColorChannels; ++channel) {
            worst = std::max(worst, std::abs(Channel(smooth.light[index], channel, tenBits)
                - Channel(expected[index], channel, tenBits)));
        }
    }
    return worst;
}

std::vector<Draw> Surfaces(const std::vector<Draw>& draws) {
    std::vector<Draw> surfaces;
    std::copy_if(draws.begin(), draws.end(), std::back_inserter(surfaces),
        [](const Draw& draw) { return draw.surface >= 0; });
    return surfaces;
}

// Runs the same pictures with the setting off and on and compares the light of each draw.
void CompareLight(Checks& checks, const std::string& what, const std::function<void()>& pictures) {
    constexpr double CutAndRounding = 1.2; // Levels. An edge that continues in a straight line can double the cut.
    Start(true, true, Off);
    pictures();
    const std::vector<Draw> old = Surfaces(TakeDraws());
    for (const bool tenBits : {true, false}) {
        Start(true, tenBits, On);
        pictures();
        const std::vector<Draw> smooth = Surfaces(TakeDraws());
        double worst = old.size() == smooth.size() && !old.empty() ? 0.0 : 255.0;
        for (std::size_t index = 0; index < std::min(old.size(), smooth.size()); ++index) {
            worst = std::max(worst, WorstDifference(smooth[index], old[index], tenBits));
        }
        checks.AtMost(what + (tenBits ? ", 10 bits" : ", 8 bits") + ", worst difference", worst, CutAndRounding);
    }
}

int ChangedDraws(const std::vector<Draw>& first, const std::vector<Draw>& second) {
    int changed = 0;
    for (std::size_t index = 0; index < std::min(first.size(), second.size()); ++index) {
        changed += first[index].light != second[index].light;
    }
    return changed;
}

bool MarkedAs(const std::vector<Draw>& draws, SmoothColor scene) {
    return !draws.empty() && std::all_of(draws.begin(), draws.end(), [&](const Draw& draw) {
        const bool overScene = draw.what == "night vision" || draw.what == "blend";
        return draw.mark == (overScene ? SmoothColor::Off : scene);
    });
}

bool Drew(const std::vector<Draw>& draws, const std::string& what) {
    return std::any_of(draws.begin(), draws.end(), [&](const Draw& draw) { return draw.what == what; });
}

// The tests. -------------------------------------------------------------------

void SettingOff(Checks& checks) {
    for (const bool withRenderer : {true, false}) {
        const std::string renderer = withRenderer ? "off" : "OpenGL with the setting on";
        Start(withRenderer, true, withRenderer ? Off : On);
        checks.True(renderer + ": lightmaps as before", AllLightmaps(Pages()));
        const std::vector<Texture> first = Pages();
        DrawView();
        const std::vector<Draw> draws = TakeDraws();
        checks.True(renderer + ": no draw is marked", MarkedAs(draws, SmoothColor::Off) && Drew(draws, "weapon"));
        checks.AtMost(renderer + ": calls that mark", TakeMarkCalls(), 0);
        const Uploads uploads = TakeUploads();
        checks.AtMost(renderer + ": uploads for still light", uploads.whole + uploads.parts, 0);
        checks.True(renderer + ": the lightmaps stay", Pages() == first);
        SetMovingLight(true, WallCenter(0));
        DrawView();
        checks.True(renderer + ": a moving light changes a lightmap", AllLightmaps(Pages()) && Pages() != first);
        checks.True(renderer + ": the option says what the renderer can", OptionSupported() == withRenderer);
    }
}

void Marks(Checks& checks) {
    Start(true, true, On);
    DrawView();
    std::vector<Draw> draws = TakeDraws();
    checks.True("High marks all of the scene and the weapon, and nothing after it",
        MarkedAs(draws, SmoothColor::NoiseAndLight) && Drew(draws, "weapon") && Drew(draws, "sprites")
            && Drew(draws, "night vision") && Drew(draws, "blend"));
    const std::vector<Texture> high = Pages();
    Settings low = On;
    low.effectQuality = 0.0f;
    Change(low);
    TakeUploads();
    DrawView();
    checks.True("Low marks for noise only", MarkedAs(TakeDraws(), SmoothColor::Noise));
    checks.True("Low and High have the same pages", Pages() == high && TakeUploads().whole == 0);
    Change(On);

    DrawView(ViewKind::EnvironmentMap);
    checks.True("no mark in an environment map", MarkedAs(TakeDraws(), SmoothColor::Off));
    DrawView(ViewKind::DeveloperOverview);
    checks.True("no mark in the developer's overview", MarkedAs(TakeDraws(), SmoothColor::Off));
    checks.AtMost("those views build no pages", TakeUploads().whole, 0);
    DrawView(ViewKind::OnlyClientDraws);
    draws = TakeDraws();
    checks.True("a view of the client library ends its mark", !Drew(draws, "weapon") && Drew(draws, "sprites"));
    DrawView();
    checks.True("the next view is marked again", MarkedAs(TakeDraws(), SmoothColor::NoiseAndLight));
}

void NewPages(Checks& checks) {
    for (const bool tenBits : {true, false}) {
        Start(true, tenBits, On);
        checks.True(tenBits ? "pages with 10 bits" : "pages with 8 bits", AllPages(Pages(), tenBits));
    }
    CompareLight(checks, "still light", [] { DrawView(); });
}

void Switching(Checks& checks) {
    Start(true, true, Off);
    const std::vector<Texture> lightmaps = Pages();
    const std::vector<float> coordinates = LightCoordinates();
    Start(true, true, On);
    const std::vector<Texture> pages = Pages();
    checks.True("the places on a page do not depend on the setting", LightCoordinates() == coordinates);

    Change(Off);
    DrawView();
    checks.True("off builds the lightmaps", Pages() == lightmaps && LightCoordinates() == coordinates);
    checks.True("off unmarks at once", MarkedAs(TakeDraws(), SmoothColor::Off));
    Change(On);
    DrawView();
    checks.True("on builds the pages", Pages() == pages && LightCoordinates() == coordinates);
    checks.True("on marks at once", MarkedAs(TakeDraws(), SmoothColor::NoiseAndLight));
    TakeUploads();
    DrawView();
    checks.AtMost("whole uploads without a change", TakeUploads().whole, 0);

    // Light that moves while the setting changes must not stay behind in either of them.
    SetMovingLight(true, WallCenter(3));
    DrawView();
    Change(Off);
    DrawView();
    SetMovingLight(false);
    DrawView();
    checks.True("a light that goes out after switching off", Pages() == lightmaps);
    SetMovingLight(true, WallCenter(3));
    DrawView();
    Change(On);
    DrawView();
    SetMovingLight(false);
    DrawView();
    checks.True("a light that goes out after switching on", Pages() == pages);

    Settings inAlpha = On;
    inAlpha.lightInAlpha = 1.0f;
    Change(inAlpha);
    TakeDraws();
    DrawView();
    checks.True("gl_monolights counts as off", AllLightmaps(Pages()) && MarkedAs(TakeDraws(), SmoothColor::Off));
    Change(On);
    DrawView();
    checks.True("without gl_monolights the pages return", Pages() == pages);
}

// Building the light again starts the count of the views again, by which the marks of moving lights are known.
void SwitchingWhileLit(Checks& checks) {
    const auto check = [&](const std::string& what, const Settings& from, int viewsBefore, auto change) {
        Start(true, true, from);
        SetBoxes({{0.0f, 0.0f, 0.0f}});
        SetMovingLight(true, WallCenter(3));
        for (int view = 0; view < viewsBefore; ++view) {
            DrawView();
        }
        change();
        SetMovingLight(true, WallCenter(WallCount));
        TakeDraws();
        DrawView();
        const std::vector<Draw> first = Surfaces(TakeDraws());
        DrawView();
        const std::vector<Draw> second = Surfaces(TakeDraws());
        SetMovingLight(false);
        DrawView();
        checks.AtMost(what + ": surfaces with other light than in the next view", ChangedDraws(first, second), 0);
        checks.AtLeast(what + ": surfaces that the light reaches", ChangedDraws(first, Surfaces(TakeDraws())), 1);
    };
    // Without a view before, the lights are marked twice for the same count.
    for (const int viewsBefore : {0, 3}) {
        const std::string after = " after " + std::to_string(viewsBefore) + " views";
        check("on" + after, Off, viewsBefore, [] { Change(On); });
        check("off" + after, On, viewsBefore, [] { Change(Off); });
        check("without shaders" + after, On, viewsBefore, FailShaders);
    }
}

// The shaders are created with the light of a map, so that neither a view nor the player waits for them later.
void Preparation(Checks& checks) {
    Start(true, true, Off);
    ChangeMap(0);
    DrawView();
    checks.AtMost("off: the shaders are not created", TakePreparations(), 0);
    Change(On);
    BuildWithoutMap();
    checks.AtMost("without a map they are not created", TakePreparations(), 0);
    ChangeMap(0);
    checks.InRange("a map asks for them", TakePreparations(), 1, 1);
    DrawView();
    checks.AtMost("its views do not", TakePreparations(), 0);
    Start(false, true, On);
    ChangeMap(0);
    checks.AtMost("OpenGL does not ask for them", TakePreparations(), 0);

    Start(true, true, Off);
    const std::vector<Texture> lightmaps = Pages();
    const int lightmapCount = static_cast<int>(lightmaps.size());
    FailPreparation();
    Change(On);
    DrawView();
    checks.True("switched on without shaders: the lightmaps stay", Pages() == lightmaps);
    checks.InRange("they are built once", TakeUploads().whole, lightmapCount, lightmapCount);
    checks.True("nothing is marked", MarkedAs(TakeDraws(), SmoothColor::Off));
    checks.True("the option is gone at once", !OptionSupported());
    DrawView();
    checks.AtMost("whole uploads after that", TakeUploads().whole, 0);

    Start(true, true, On);
    FailPreparation();
    ChangeMap(0);
    checks.True("a map without shaders starts with lightmaps", Pages() == lightmaps);
    TakeUploads();
    DrawView();
    checks.AtMost("its first view builds nothing", TakeUploads().whole, 0);
    checks.True("the option is gone after it", !OptionSupported());
}

void Failure(Checks& checks) {
    Start(true, true, Off);
    const std::vector<Texture> lightmaps = Pages();
    Start(true, true, On);
    checks.True("the option is there", OptionSupported());
    FailShaders();
    DrawView();
    checks.True("without shaders the lightmaps return", Pages() == lightmaps);
    checks.True("without shaders nothing is marked", MarkedAs(TakeDraws(), SmoothColor::Off));
    checks.AtLeast("the renderer is asked, so that it tells the player", TakeMarkCalls(), 1);
    checks.True("without shaders the option is not there", !OptionSupported());
    TakeUploads();
    DrawView();
    checks.AtMost("whole uploads after that", TakeUploads().whole, 0);
}

void Gamma(Checks& checks) {
    Settings bright = On;
    bright.gamma = 3.0f;
    Start(true, true, bright);
    const std::vector<Texture> brightPages = Pages();
    Start(true, true, On);
    const std::vector<Texture> pages = Pages();
    checks.True("gamma changes the pages", brightPages != pages);
    DrawView();
    Change(bright);
    DrawView();
    checks.True("pages after a change of gamma", Pages() == brightPages);
    Change(On);
    DrawView();
    checks.True("pages after changing it back", Pages() == pages);
}

void MapChange(Checks& checks) {
    constexpr int OtherMap = 23;
    Start(true, true, On, OtherMap);
    const std::vector<Texture> other = Pages();
    Start(true, true, On);
    const std::vector<Texture> first = Pages();
    checks.True("the maps differ", first != other);
    SetMovingLight(true, WallCenter(5));
    DrawView();
    SetMovingLight(false);
    ChangeMap(OtherMap);
    checks.True("nothing of the last map is left", Pages() == other);
    DrawView();
    checks.True("the first view changes nothing", Pages() == other);
    Change(Off);
    ChangeMap(0);
    checks.True("a map that starts with the setting off", AllLightmaps(Pages()));
}

void MovingLight(Checks& checks) {
    CompareLight(checks, "a light that moves", [] {
        for (const int wall : {0, 1, 9}) {
            SetMovingLight(true, WallCenter(wall));
            DrawView();
        }
        SetMovingLight(false);
        DrawView();
    });
    CompareLight(checks, "a light on walls that the early update misses", [] {
        MissWalls(true);
        SetMovingLight(true, WallCenter(0));
        DrawView();
        SetMovingLight(false);
        DrawView();
    });

    for (const bool tenBits : {true, false}) {
        const std::string bits = tenBits ? ", 10 bits" : ", 8 bits";
        Start(true, tenBits, On);
        const std::vector<Texture> before = Pages();
        DrawView();
        const std::vector<Draw> still = Surfaces(TakeDraws());
        SetMovingLight(true, WallCenter(0));
        DrawView();
        const int lit = ChangedDraws(still, Surfaces(TakeDraws()));
        checks.InRange("walls that the light reaches" + bits, lit, 1, WallCount / 2);
        SetMovingLight(true, WallCenter(1));
        DrawView();
        SetMovingLight(false);
        DrawView();
        checks.True("the pages return to their first texels" + bits, Pages() == before);
        TakeUploads();
        DrawView();
        checks.AtMost("uploads after that" + bits, TakeUploads().parts, 0);

        // The light goes out while the player looks away.
        SetMovingLight(true, WallCenter(0));
        DrawView();
        SetMovingLight(false);
        HideWalls(true);
        DrawView();
        checks.True("a hidden wall keeps its light" + bits, Pages() != before);
        HideWalls(false);
        DrawView();
        checks.True("it is right when it is seen again" + bits, Pages() == before);
    }
}

void Flicker(Checks& checks) {
    CompareLight(checks, "a light that flickers", [] {
        for (const int brightness : {264, 100, 0, 180}) {
            SetLightStyle(brightness);
            DrawView();
        }
    });
}

void SeveralViews(Checks& checks) {
    // The second view sees the light at another place, as mirrors and split pictures do.
    CompareLight(checks, "two views in one picture", [] {
        SetMovingLight(true, WallCenter(0));
        DrawView();
        SetMovingLight(true, WallCenter(20));
        DrawView();
        SetMovingLight(false);
        DrawView();
    });

    const auto showBoxTwice = [] {
        const Place box = WallCenter(WallCount);
        SetBoxes({{0.0f, 0.0f, 0.0f}, {40.0f, 60.0f, -30.0f}});
        SetMovingLight(true, box);
        DrawView();
        SetMovingLight(false);
        DrawView();
    };
    CompareLight(checks, "one brush model at two places", showBoxTwice);
    Start(true, true, On);
    showBoxTwice();
    std::vector<Draw> boxes = Surfaces(TakeDraws());
    boxes.erase(std::remove_if(boxes.begin(), boxes.end(), [](const Draw& draw) { return draw.surface != WallCount; }),
        boxes.end());
    checks.True("each place has its own light, and later the same",
        boxes.size() == 4 && boxes[0].light != boxes[1].light && boxes[2].light == boxes[3].light);
}

int ChangedPages(const std::vector<Texture>& first, const std::vector<Texture>& second) {
    int changed = 0;
    for (std::size_t page = 0; page < std::min(first.size(), second.size()); ++page) {
        changed += !(first[page] == second[page]);
    }
    return changed;
}

void FewestUploads(Checks& checks) {
    Start(true, true, On);
    DrawView();
    std::vector<Draw> lastDraws = Surfaces(TakeDraws());
    std::vector<Texture> lastPages = Pages();
    TakeUploads();
    int mostPartsOfAPage = 0;
    int mostPages = 0;
    int mostWalls = 0;
    int missing = 0;
    for (int wall = 0; wall <= WallCount; ++wall) {
        // After the last wall the light goes out.
        SetMovingLight(wall < WallCount, WallCenter(wall % WallCount));
        DrawView();
        const std::vector<Draw> draws = Surfaces(TakeDraws());
        const std::vector<Texture> pages = Pages();
        const Uploads uploads = TakeUploads();
        const int changed = ChangedPages(lastPages, pages);
        missing += uploads.parts < changed || uploads.whole != 0;
        mostPartsOfAPage = std::max(mostPartsOfAPage, uploads.mostPartsOfAPage);
        mostPages = std::max(mostPages, changed);
        mostWalls = std::max(mostWalls, ChangedDraws(lastDraws, draws));
        lastDraws = draws;
        lastPages = pages;
    }
    checks.InRange("most uploads of one page in one view", mostPartsOfAPage, 1, 1);
    checks.AtMost("views with fewer uploads than changed pages", missing, 0);
    checks.AtLeast("pages that change in one view", mostPages, 2);
    checks.AtLeast("walls that change in one view", mostWalls, mostPages + 1);

    for (const int wall : {WallCount - 1, 0}) {
        SetMovingLight(true, WallCenter(wall));
        DrawView();
    }
    TakeUploads();
    DrawView();
    checks.InRange("uploads when the light has left one page for another", TakeUploads().parts, 1, 1);

    HideWalls(true);
    for (const BoxKind kind : {BoxKind::Solid, BoxKind::Grating}) {
        const std::string boxes = kind == BoxKind::Solid ? "solid boxes: " : "gratings: ";
        SetBoxes({{0.0f, 0.0f, 0.0f}, {40.0f, 60.0f, -30.0f}}, kind);
        SetMovingLight(true, WallCenter(WallCount + 1));
        TakeDraws();
        DrawView();
        lastDraws = Surfaces(TakeDraws());
        checks.InRange(boxes + "uploads for two lit ones on one page", TakeUploads().parts, 2, 2);
        SetMovingLight(false);
        DrawView();
        checks.AtLeast(boxes + "faces that were lit", ChangedDraws(lastDraws, Surfaces(TakeDraws())), 3);
        checks.InRange(boxes + "uploads when their light goes out", TakeUploads().parts, 1, 2);
        DrawView();
        checks.AtMost(boxes + "uploads after that", TakeUploads().parts, 0);
    }
    SetBoxes({{0.0f, 0.0f, 0.0f}}, BoxKind::Glass);
    SetMovingLight(true, WallCenter(WallCount));
    DrawView();
    checks.AtMost("uploads for lit glass, which does not show its light", TakeUploads().parts, 0);

    // With the setting off each surface still changes its lightmap when it is drawn.
    Start(true, true, Off);
    DrawView();
    lastDraws = Surfaces(TakeDraws());
    SetMovingLight(true, WallCenter(0));
    DrawView();
    checks.AtLeast("off: uploads", TakeUploads().parts, ChangedDraws(lastDraws, Surfaces(TakeDraws())));

    Settings still = On;
    still.dynamicLight = 0.0f;
    Start(true, true, still);
    SetMovingLight(true, WallCenter(0));
    SetLightStyle(100);
    DrawView();
    checks.AtMost("uploads without r_dynamic", TakeUploads().parts, 0);

    Start(true, true, On);
    SetColorFilter(true);
    SetMovingLight(true, WallCenter(0));
    SetLightStyle(100);
    DrawView();
    checks.AtMost("uploads behind a color filter, which hides the light", TakeUploads().parts, 0);
}

// How a change of the light can happen while the walls are not in the picture.
struct UnseenChange {
    std::string what;
    std::function<void()> change;
};

std::vector<UnseenChange> UnseenChanges() {
    const auto drawUnseen = [](void (*hide)(bool)) {
        hide(true);
        DrawView();
        SetLightStyle(100);
        DrawView();
        hide(false);
    };
    return {
        {"a light switched behind a wall", [=] { drawUnseen(HideWalls); }},
        {"a light switched outside the picture", [=] { drawUnseen(LookAway); }},
        {"a light that flickers behind a wall", [] {
            HideWalls(true);
            for (const int brightness : {100, 264, 0}) {
                SetLightStyle(brightness);
                DrawView();
            }
            HideWalls(false);
        }},
        {"a light that a new map starts without", [] {
            // The last view of the old map had the same light.
            SetLightStyle(0);
            DrawView();
            ChangeMap(0);
            SetLightStyle(0);
        }},
        {"walls that are seen first long after a new map has started without a light", [] {
            ChangeMap(0);
            HideWalls(true);
            SetLightStyle(0);
            DrawView();
            DrawView();
            HideWalls(false);
        }},
        {"a moving light that goes out behind a wall", [] {
            SetMovingLight(true, WallCenter(0));
            DrawView();
            HideWalls(true);
            SetMovingLight(false);
            DrawView();
            DrawView();
            HideWalls(false);
        }},
        {"a light switched while a color filter hides it", [] {
            SetColorFilter(true);
            SetLightStyle(100);
            DrawView();
            SetColorFilter(false);
        }},
        {"a light switched while r_dynamic is off", [] {
            Settings still = On;
            still.dynamicLight = 0.0f;
            Change(still);
            SetLightStyle(100);
            DrawView();
            Change(On);
        }},
        {"a light switched behind a wall, and other effects", [] {
            Settings low = On;
            low.effectQuality = 0.0f;
            HideWalls(true);
            SetLightStyle(100);
            DrawView();
            Change(low);
            HideWalls(false);
        }},
        {"a light switched behind a wall and seen in the second view of a picture", [] {
            HideWalls(true);
            SetLightStyle(100);
            DrawView();
            LookAway(true);
            HideWalls(false);
            DrawView();
            LookAway(false);
        }},
    };
}

// Light that has changed unseen is right in the first view that shows it, and each page is uploaded once for that.
void ChangesUnseen(Checks& checks) {
    for (const UnseenChange& unseen : UnseenChanges()) {
        Start(true, true, On);
        DrawView();
        unseen.change();
        TakeDraws();
        const std::vector<Texture> before = Pages();
        TakeUploads();
        DrawView();
        const std::vector<Draw> first = Surfaces(TakeDraws());
        const Uploads uploads = TakeUploads();
        const int changed = ChangedPages(before, Pages());
        checks.AtLeast(unseen.what + ": pages that change when the walls are seen", changed, 1);
        checks.InRange(unseen.what + ": most uploads of one page", uploads.mostPartsOfAPage, 1, 1);
        checks.InRange(unseen.what + ": uploads", uploads.parts, changed, changed);
        DrawView();
        checks.AtMost(unseen.what + ": uploads after that", TakeUploads().parts, 0);
        checks.AtMost(unseen.what + ": walls that change after that", ChangedDraws(first, Surfaces(TakeDraws())), 0);
    }

    // Building the light again brings all of it up to date.
    Settings bright = On;
    bright.gamma = 3.0f;
    Start(true, true, On);
    HideWalls(true);
    SetLightStyle(100);
    DrawView();
    Change(bright);
    HideWalls(false);
    TakeUploads();
    DrawView();
    checks.AtMost("uploads after a new gamma", TakeUploads().parts, 0);

    Start(true, true, On);
    HideWalls(true);
    SetBoxes({{0.0f, 0.0f, 0.0f}});
    TakeUploads();
    SetLightStyle(100);
    DrawView();
    checks.InRange("uploads for a brush model whose light has changed unseen", TakeUploads().parts, 1, 1);
    HideWalls(false);
    DrawView();
    TakeUploads();
    DrawView();
    checks.AtMost("uploads when all light is right", TakeUploads().parts, 0);

    CompareLight(checks, "light that changes unseen", [] {
        const auto away = [](int brightness, bool moving) {
            HideWalls(true);
            SetLightStyle(brightness);
            SetMovingLight(moving, WallCenter(7));
            DrawView();
            HideWalls(false);
            DrawView();
        };
        away(100, false);
        away(100, true);
        away(0, false);
        away(264, true);
        away(264, false);
    });
}

// The surfaces with old light are searched for when the light changes, and once more when the player sees such light.
void FewestSearches(Checks& checks) {
    const auto drawViews = [](int count) {
        TakeSearches();
        for (int view = 0; view < count; ++view) {
            DrawView();
        }
        return TakeSearches();
    };
    Start(true, true, On);
    checks.AtMost("light that never changes", drawViews(3), 0);
    LookAway(true);
    LookAway(false);
    checks.AtMost("after turning, without any change", drawViews(3), 0);

    SetLightStyle(100);
    checks.InRange("a light that has been switched", drawViews(5), 1, 1);
    LookAway(true);
    checks.AtMost("after turning, with all light up to date", drawViews(3), 0);
    SetLightStyle(0);
    checks.InRange("a light switched outside the picture", drawViews(5), 1, 1);
    HideWalls(true);
    checks.AtMost("at another place, while old light is left", drawViews(5), 0);
    HideWalls(false);
    LookAway(false);
    checks.InRange("when the walls are seen", drawViews(5), 1, 1);
    checks.AtMost("after that", drawViews(5), 0);

    SetMovingLight(true, WallCenter(0));
    checks.InRange("a moving light", drawViews(3), 3, 3);
    SetMovingLight(false);
    checks.InRange("a moving light that has gone out", drawViews(5), 1, 1);

    // Two still views in each picture, of which only one shows light that has changed unseen.
    HideWalls(true);
    SetLightStyle(100);
    DrawView();
    HideWalls(false);
    TakeSearches();
    for (int picture = 0; picture < 3; ++picture) {
        LookAway(true);
        DrawView();
        checks.AtMost("the view without it, picture " + std::to_string(picture), TakeSearches(), 0);
        LookAway(false);
        DrawView();
        const int expected = picture == 0 ? 1 : 0;
        checks.InRange("the view with it, picture " + std::to_string(picture), TakeSearches(), expected, expected);
    }
}

void EarlyUpdate(Checks& checks) {
    // The same pictures without the update, which the lightmaps do not have, and with it.
    std::vector<std::vector<Draw>> pictures;
    for (const Settings& settings : {Off, On}) {
        Start(true, true, settings);
        SetBoxes({{0.0f, 0.0f, 0.0f}});
        for (const int wall : {0, 20, 40}) {
            SetMovingLight(true, WallCenter(wall));
            DrawView();
        }
        HideWalls(true);
        DrawView();
        pictures.push_back(TakeDraws());
    }
    checks.True("the same draws and entities in the same order", Drew(pictures[0], "entity")
        && std::equal(pictures[0].begin(), pictures[0].end(), pictures[1].begin(), pictures[1].end(),
            [](const Draw& first, const Draw& second) {
                return first.what == second.what && first.surface == second.surface;
            }));

    Start(true, true, On);
    DrawView();
    SetMovingLight(true, WallCenter(0));
    const std::vector<Texture> before = Pages();
    checks.True("the update marks and stores nothing for drawing", UpdateWorldOnlyReads());
    checks.True("the update changes the pages", Pages() != before);
    DrawView();
    TakeUploads();
    HideWalls(true);
    SetMovingLight(true, WallCenter(1));
    DrawView();
    checks.AtMost("uploads for hidden walls", TakeUploads().parts, 0);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"setting-off", SettingOff},
        {"marks", Marks},
        {"new-pages", NewPages},
        {"switching", Switching},
        {"switching-while-lit", SwitchingWhileLit},
        {"preparation", Preparation},
        {"failure", Failure},
        {"gamma", Gamma},
        {"map-change", MapChange},
        {"moving-light", MovingLight},
        {"flicker", Flicker},
        {"several-views", SeveralViews},
        {"fewest-uploads", FewestUploads},
        {"changes-unseen", ChangesUnseen},
        {"fewest-searches", FewestSearches},
        {"early-update", EarlyUpdate},
    });
}
