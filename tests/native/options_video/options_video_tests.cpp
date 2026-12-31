#include "model_fixture.inc"
#include "controls.h"
#include "CheckButton.h"
#include "../server_browser_ui/check.h"
#include "../server_browser_ui/geometry_fixture.h"
#include "../server_browser_ui/system_fixture.h"
#include "../../../src/GameUI/GameUI_Interface.h"
#include "../../../src/GameUI/ModInfo.h"
#include "../../../src/GameUI/OptionsSubVideo.h"
#include "ComboBox.h"
#include "Label.h"
#include "Menu.h"
#include "TextImage.h"
#include "wrect.h"
#include "cl_dll.h"
#include "cse_client_features_api.h"
#include "filesystem.h"
#include "igameuifuncs.h"
#include "modes.h"
#include "vgui/ILocalize.h"
#include "vgui/IScheme.h"
#include "vgui/IVGui.h"
#include "vgui/KeyValues.h"
#include "vgui_background_controls.h"

#include <SDL3/SDL.h>

#include <clocale>
#include <cstring>
#include <cwchar>
#include <dlfcn.h>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Checks the section "Depends on the server" and the box for smooth colors and light of the actual Video page with
// actual controls and translations. The engine's cvars and its feature service are the test's own.

extern "C" void CseSteamModuleInitialize() {}

namespace {

using cse::clientfeatures::ClientFeaturesApi;
using cse::clientfeatures::ClientFeaturesVersion;
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::FogState;
using cse::clientfeatures::Status;

constexpr int ArgumentCount = 7;
constexpr int ScreenWidth = 640;
constexpr int ScreenHeight = 480;
// About the size of a page in the Options dialog on this screen, so the rows scroll as they do there.
constexpr int PageWidth = 500;
constexpr int PageHeight = 340;
constexpr int SettleFrames = 8;
constexpr int TextCells = 512;
constexpr int BitsPerPixel = 32;
constexpr int ScrollDownNotches = -100;

constexpr char SmokeCvar[] = "cl_cse_example_smoke";
constexpr char FogFeature[] = "volumetric_fog";
constexpr char FogCvar[] = "cl_cse_volumetric_fog";
constexpr char OcclusionFeature[] = "ambient_occlusion";
constexpr char BloomFeature[] = "bloom";
constexpr char SmokeList[] = "Feature_example_smoke";
constexpr char SmokeStatus[] = "Feature_example_smokeStatus";
constexpr char FogList[] = "Feature_volumetric_fog";
constexpr char FogStatus[] = "Feature_volumetric_fogStatus";
constexpr char QualityCvar[] = "cl_effect_quality";
constexpr char QualityList[] = "EffectQuality";
constexpr char QualityLabel[] = "EffectQualityLabel";
constexpr char SmoothLightCvar[] = "gl_smooth_light";
constexpr char SmoothLightSupportedCvar[] = "gl_smooth_light_supported";
constexpr char SmoothLightBox[] = "SmoothLight";
constexpr char SmoothLightNote[] = "SmoothLightNote";

const char* gameDirectory = "cstrike";
std::map<std::string, float> cvars;
// Writes to the settings of the features and to cl_effect_quality.
std::vector<std::string> featureWrites;
std::vector<std::string> commands;

std::vector<std::string> featureNames;
std::map<std::string, FeatureState> featureStates;

std::uint32_t FeatureCount() {
    return static_cast<std::uint32_t>(featureNames.size());
}

const char* FeatureName(std::uint32_t index) {
    return index < featureNames.size() ? featureNames[index].c_str() : nullptr;
}

bool GetFeatureState(const char* name, FeatureState* state) {
    const auto found = featureStates.find(name);
    if (found == featureStates.end() || state->size < sizeof(FeatureState)) {
        return false;
    }
    *state = found->second;
    return true;
}

bool GetFog(FogState*) {
    return false;
}

constexpr ClientFeaturesApi FeatureService = {
    sizeof(ClientFeaturesApi), ClientFeaturesVersion, FeatureCount, FeatureName, GetFeatureState, GetFog};

void SetState(const char* name, Status status, bool fixedByServer = false) {
    const bool on = status == Status::On || status == Status::Required;
    featureStates[name] = {sizeof(FeatureState), on ? 1u : 0u, static_cast<std::uint32_t>(status),
        fixedByServer ? 1u : 0u, 0u};
}

float GetCvarFloat(char* name) {
    const auto found = cvars.find(name);
    return found == cvars.end() ? 0.0f : found->second;
}

void SetCvarValue(char* name, float value) {
    const std::string text = name;
    if (text.rfind("cl_cse_", 0) == 0 || text == QualityCvar) {
        featureWrites.push_back(text + "=" + std::to_string(static_cast<int>(value)));
    }
    cvars[text] = value;
}

int ClientCommand(char* command) {
    commands.emplace_back(command);
    return 1;
}

const char* GetGameDirectory() {
    return gameDirectory;
}

const char* GetLevelName() {
    return "";
}

class VideoFunctions final : public IGameUIFuncs {
public:
    bool IsKeyDown(const char*, bool&) override {
        return false;
    }

    const char* Key_NameForKey(int) override {
        return "";
    }

    const char* Key_BindingForKey(int) override {
        return "";
    }

    vgui2::KeyCode GetVGUI2KeyCodeForBind(const char*) override {
        return vgui2::KEY_NONE;
    }

    void GetVideoModes(vmode_s** modes, int* count) override {
        static vmode_s mode{ScreenWidth, ScreenHeight, BitsPerPixel};
        *modes = &mode;
        *count = 1;
    }

    void GetCurrentVideoMode(int* width, int* height, int* bitsPerPixel) override {
        *width = ScreenWidth;
        *height = ScreenHeight;
        *bitsPerPixel = BitsPerPixel;
    }

    void GetCurrentRenderer(char* name, int nameLength, int* windowed, int*, int*) override {
        std::snprintf(name, static_cast<std::size_t>(nameLength), "gl");
        *windowed = 1;
    }

    bool IsConnectedToVACSecureServer() override {
        return false;
    }

    int Key_KeyStringToKeyNum(const char*) override {
        return 0;
    }
};

// Stands for the Options dialog, whose Apply button the page turns on.
class Dialog : public vgui2::Panel {
    DECLARE_CLASS_SIMPLE(Dialog, vgui2::Panel);

public:
    explicit Dialog(vgui2::Panel* parent) : vgui2::Panel(parent, "FixtureDialog") {
        SetBounds(0, 0, ScreenWidth, ScreenHeight);
    }

    int applyEnabled = 0;

private:
    MESSAGE_FUNC(OnApplyButtonEnable, "ApplyButtonEnable") {
        ++applyEnabled;
    }
};

class VideoPage final : public COptionsSubVideo {
public:
    using COptionsSubVideo::COptionsSubVideo;
    using COptionsSubVideo::ChoiceValue;
    using COptionsSubVideo::OnMouseWheeled;
    using COptionsSubVideo::SelectChoice;
};

class Fixture {
public:
    explicit Fixture(vgui2::Panel& root) : m_root(root) {
    }

    ~Fixture() {
        Close();
    }

    void Open() {
        Close();
        m_dialog = new Dialog(&m_root);
        m_page = new VideoPage(m_dialog);
        m_page->SetBounds(0, 0, PageWidth, PageHeight);
        m_page->AddActionSignalTarget(m_dialog);
        static_cast<vgui2::Panel*>(m_page)->SetVisible(true);
        Settle();
        m_dialog->applyEnabled = 0;
    }

    void Close() {
        delete m_dialog;
        m_dialog = nullptr;
        m_page = nullptr;
    }

    void Settle() {
        for (int frame = 0; frame < SettleFrames; ++frame) {
            vgui2::ivgui()->RunFrame();
            vgui2::surface()->SolveTraverse(m_root.GetVPanel(), true);
        }
    }

    vgui2::Panel* Find(const char* name) {
        return m_page->FindChildByName(name, false);
    }

    template <class Control>
    Control& Get(const char* name) {
        auto* control = dynamic_cast<Control*>(Find(name));
        Require(control != nullptr, (std::string("missing control ") + name).c_str());
        return *control;
    }

    void Choose(const char* list, bool on) {
        Require(VideoPage::SelectChoice(&Get<vgui2::ComboBox>(list), on ? 1 : 0), "the list has both choices");
        Settle();
    }

    bool ShowsOn(const char* list) {
        return Shows(list, "#CSEVideo_FeatureOff", "#CSEVideo_FeatureIfAllowed");
    }

    bool ShowsHighQuality() {
        return Shows(QualityList, "#CSEVideo_EffectQualityLow", "#CSEVideo_EffectQualityHigh");
    }

    // Whether a list with the values 0 and 1 shows the second one.
    bool Shows(const char* list, const char* zeroToken, const char* oneToken) {
        constexpr int NoChoice = -1;
        const int choice = VideoPage::ChoiceValue(&Get<vgui2::ComboBox>(list), NoChoice);
        Require(choice == 0 || choice == 1, "the list always shows a choice");
        // The text on the screen has to agree with the selected item.
        Require(ListText(list) == Localized(choice == 1 ? oneToken : zeroToken),
            "the list shows the text of its choice");
        return choice == 1;
    }

    std::wstring ListText(const char* list) {
        wchar_t text[TextCells]{};
        Get<vgui2::ComboBox>(list).GetText(text, TextCells);
        return text;
    }

    std::wstring LabelText(const char* name) {
        wchar_t text[TextCells]{};
        Get<vgui2::Label>(name).GetText(text, TextCells);
        return text;
    }

    static std::wstring Localized(const char* token) {
        const wchar_t* text = vgui2::localize()->Find(token);
        Require(text != nullptr && text[0] != L'\0', (std::string("missing translation ") + token).c_str());
        return text;
    }

    VideoPage& Page() {
        return *m_page;
    }

    Dialog& Owner() {
        return *m_dialog;
    }

private:
    vgui2::Panel& m_root;
    Dialog* m_dialog = nullptr;
    VideoPage* m_page = nullptr;
};

int Bottom(vgui2::Panel& panel) {
    int x = 0;
    int y = 0;
    panel.GetPos(x, y);
    return y + panel.GetTall();
}

int Top(vgui2::Panel& panel) {
    return Bottom(panel) - panel.GetTall();
}

// An invented feature without a translation and the real volumetric fog, both turned on by the player, outside a game.
void Prepare() {
    gameDirectory = "cstrike";
    clientFeatures = &FeatureService;
    featureNames = {"example_smoke", FogFeature};
    featureStates.clear();
    SetState("example_smoke", Status::NoServer);
    SetState(FogFeature, Status::NoServer);
    cvars = {{SmokeCvar, 1.0f}, {FogCvar, 1.0f}, {QualityCvar, 1.0f}, {SmoothLightCvar, 1.0f},
        {"brightness", 1.0f}, {"gamma", 2.5f}, {"fps_max", 100.0f}};
    featureWrites.clear();
    commands.clear();
}

void RequireNoSection(Fixture& fixture, const char* message) {
    fixture.Open();
    Require(!fixture.Find("ServerSection") && !fixture.Find("ServerNote") && !fixture.Find(SmokeList), message);
    Require(fixture.Get<vgui2::Panel>("PictureSection").IsVisible(), "the other sections stay");
    fixture.Page().OnApplyChanges();
    Require(featureWrites.empty(), "a page without the section writes no feature setting");
}

void TestHiddenSection(Fixture& fixture) {
    Prepare();
    clientFeatures = nullptr;
    RequireNoSection(fixture, "no section without the engine service");

    Prepare();
    featureNames.clear();
    RequireNoSection(fixture, "no section without a feature");

    Prepare();
    gameDirectory = "valve";
    RequireNoSection(fixture, "no section in Half-Life");

    Prepare();
    gameDirectory = "czero";
    fixture.Open();
    Require(fixture.Find("ServerSection") != nullptr, "Condition Zero has the section");
}

void TestRows(Fixture& fixture) {
    Prepare();
    cvars[FogCvar] = 0.0f;
    fixture.Open();
    Require(fixture.LabelText("ServerSection") == Fixture::Localized("#CSEVideo_SectionServer") &&
        fixture.LabelText("ServerNote") == Fixture::Localized("#CSEVideo_ServerNote"), "heading and explanation");
    Require(fixture.LabelText("Feature_example_smokeLabel") == L"example_smoke",
        "a feature without a translation shows its name");
    Require(fixture.LabelText("Feature_volumetric_fogLabel") == Fixture::Localized("#CSEVideo_Feature_volumetric_fog"),
        "a feature of this build shows its translation");
    Require(fixture.ShowsOn(SmokeList) && !fixture.ShowsOn(FogList), "each list starts with the saved choice");
    for (const char* list : {SmokeList, FogList}) {
        auto& combo = fixture.Get<vgui2::ComboBox>(list);
        Require(combo.IsEnabled() && combo.GetItemCount() == 2, "outside a game the player chooses freely");
    }
    Require(!fixture.Find(SmokeStatus)->IsVisible() && !fixture.Find(FogStatus)->IsVisible(),
        "no status line outside a game");
    Require(fixture.Owner().applyEnabled == 0, "opening the page changes nothing");
}

void TestTranslatedName(Fixture& fixture) {
    Prepare();
    wchar_t name[] = L"Translated smoke";
    vgui2::localize()->AddString("CSEVideo_Feature_example_smoke", name, "");
    fixture.Open();
    Require(fixture.LabelText("Feature_example_smokeLabel") == name, "a translated feature shows its translation");
}

void RequireFits(vgui2::Label& label, const char* message) {
    int width = 0;
    int height = 0;
    label.GetTextImage()->GetContentSize(width, height);
    Require(width > 0 && width <= label.GetWide() && height <= label.GetTall(), message);
}

// Every feature of this build has a name in every language.
void TestRealNames(Fixture& fixture) {
    Prepare();
    featureNames = {"soft_smoke", FogFeature, OcclusionFeature, BloomFeature};
    for (const std::string& name : featureNames) {
        SetState(name.c_str(), Status::On);
    }
    fixture.Open();
    fixture.Page().OnMouseWheeled(ScrollDownNotches);
    fixture.Settle();
    int end = Bottom(fixture.Get<vgui2::Label>("ServerNote"));
    for (const std::string& name : featureNames) {
        const std::string label = "Feature_" + name + "Label";
        const std::string token = "#CSEVideo_Feature_" + name;
        Require(vgui2::localize()->Find(token.c_str()) != nullptr, "a feature of this build is translated");
        Require(fixture.LabelText(label.c_str()) == Fixture::Localized(token.c_str()), "the row shows the translation");
        RequireFits(fixture.Get<vgui2::Label>(label.c_str()), "the name of the feature fits");
        auto& list = fixture.Get<vgui2::Panel>(("Feature_" + name).c_str());
        Require(end <= Top(list), "the features stand below each other in the order of the table");
        end = Bottom(fixture.Get<vgui2::Panel>(("Feature_" + name + "Status").c_str()));
        Require(Bottom(list) <= end, "each has its status line below it");
    }
    Require(end <= PageHeight, "the last one can be scrolled into view");
}

bool QualityShown(Fixture& fixture) {
    const bool shown = fixture.Get<vgui2::ComboBox>(QualityList).IsVisible();
    Require(fixture.Find(QualityLabel)->IsVisible() == shown, "the list and its label belong together");
    return shown;
}

void TestEffectQuality(Fixture& fixture) {
    Prepare();
    fixture.Open();
    Require(!QualityShown(fixture), "no row while the renderer draws nothing that uses it");
    // It does not matter which feature uses it, or what the server allows.
    for (const Status status : {Status::NoServer, Status::Prohibited, Status::TurnedOff, Status::Required}) {
        for (const char* feature : {"example_smoke", FogFeature}) {
            SetState(feature, status);
            featureStates[feature].usesEffectQuality = 1;
            fixture.Settle();
            Require(QualityShown(fixture), "a row while a feature uses it");
            SetState(feature, status);
            fixture.Settle();
            Require(!QualityShown(fixture), "and no longer afterwards");
        }
    }
    // With both, the row stays until neither uses it.
    featureStates["example_smoke"].usesEffectQuality = 1;
    featureStates[FogFeature].usesEffectQuality = 1;
    fixture.Settle();
    Require(QualityShown(fixture), "a row while both features use it");
    featureStates["example_smoke"].usesEffectQuality = 0;
    fixture.Settle();
    Require(QualityShown(fixture), "a row while only the fog uses it");
    featureStates[FogFeature].usesEffectQuality = 0;
    fixture.Settle();
    Require(!QualityShown(fixture), "no row while neither uses it");

    Prepare();
    featureStates["example_smoke"].usesEffectQuality = 1;
    gameDirectory = "valve";
    fixture.Open();
    Require(!QualityShown(fixture), "Half-Life has no such feature");

    for (const bool high : {true, false}) {
        Prepare();
        featureStates["example_smoke"].usesEffectQuality = 1;
        cvars[QualityCvar] = high ? 1.0f : 0.0f;
        fixture.Open();
        Require(fixture.ShowsHighQuality() == high, "the list starts with the saved choice");
        Require(fixture.Owner().applyEnabled == 0, "opening the page changes nothing");
        fixture.Choose(QualityList, !high);
        Require(fixture.Owner().applyEnabled > 0 && featureWrites.empty(), "a changed choice waits for Apply");
        fixture.Page().OnResetData();
        fixture.Settle();
        Require(fixture.ShowsHighQuality() == high, "a discarded choice is gone");
        fixture.Choose(QualityList, !high);
        fixture.Page().OnApplyChanges();
        fixture.Page().OnApplyChanges();
        Require(featureWrites == std::vector<std::string>{high ? "cl_effect_quality=0" : "cl_effect_quality=1"},
            "Apply saves the choice once");
        Require(commands.empty(), "the quality never restarts the game");
    }

    auto& list = fixture.Get<vgui2::ComboBox>(QualityList);
    RequireFits(fixture.Get<vgui2::Label>(QualityLabel), "the name of the quality fits");
    Require(Bottom(fixture.Get<vgui2::Panel>("FrameRateLimit")) <= Top(list) &&
        Bottom(list) <= Top(fixture.Get<vgui2::Panel>("Vsync")), "the row belongs to Performance");
}

bool SmoothLightSaved() {
    return cvars.at(SmoothLightCvar) != 0.0f;
}

// Presses and releases Space with the keyboard focus on the box, as a player does.
void PressSpace(Fixture& fixture, vgui2::Panel& box) {
    box.OnKeyCodePressed(vgui2::KEY_SPACE);
    box.OnKeyCodeReleased(vgui2::KEY_SPACE);
    fixture.Settle();
}

void TestSmoothLight(Fixture& fixture) {
    // It depends on the renderer alone: not on the game, the server or the features.
    for (const char* game : {"cstrike", "czero", "valve"}) {
        for (const bool saved : {true, false}) {
            Prepare();
            gameDirectory = game;
            cvars[SmoothLightCvar] = saved ? 1.0f : 0.0f;
            cvars[SmoothLightSupportedCvar] = 1.0f;
            fixture.Open();
            auto& box = fixture.Get<vgui2::CheckButton>(SmoothLightBox);
            Require(box.IsVisible() && box.IsEnabled() && box.IsSelected() == saved, "the box shows the saved setting");
            Require(!fixture.Find(SmoothLightNote)->IsVisible(), "no line under a box that works");
            Require(QualityShown(fixture), "the quality counts for smooth light, whether it is on or off");
            Require(fixture.Owner().applyEnabled == 0, "opening the page changes nothing");

            PressSpace(fixture, box);
            Require(box.IsSelected() != saved && fixture.Owner().applyEnabled > 0, "a changed box turns on Apply");
            Require(SmoothLightSaved() == saved, "nothing is saved before Apply");
            fixture.Page().OnResetData();
            fixture.Settle();
            Require(box.IsSelected() == saved, "a discarded change is gone");

            PressSpace(fixture, box);
            fixture.Page().OnApplyChanges();
            Require(SmoothLightSaved() != saved, "Apply saves the change");
            Require(commands.empty(), "smooth light never restarts the game");
        }
    }

    for (const bool saved : {true, false}) {
        Prepare();
        cvars[SmoothLightCvar] = saved ? 1.0f : 0.0f;
        fixture.Open();
        auto& box = fixture.Get<vgui2::CheckButton>(SmoothLightBox);
        Require(box.IsVisible() && !box.IsEnabled() && box.IsSelected() == saved,
            "a renderer without it greys the box out");
        Require(fixture.Find(SmoothLightNote)->IsVisible() &&
            fixture.LabelText(SmoothLightNote) == Fixture::Localized("#CSEVideo_FeatureRenderer"), "the line says why");
        Require(!QualityShown(fixture), "no quality for what the renderer cannot draw");
        PressSpace(fixture, box);
        Require(box.IsSelected() == saved && fixture.Owner().applyEnabled == 0, "a key does not change a grey box");
        fixture.Page().OnApplyChanges();
        Require(SmoothLightSaved() == saved, "Apply keeps the setting for another renderer");
    }

    // The renderer can fail while the page is open.
    Prepare();
    cvars[SmoothLightSupportedCvar] = 1.0f;
    fixture.Open();
    cvars[SmoothLightSupportedCvar] = 0.0f;
    fixture.Settle();
    Require(!fixture.Get<vgui2::CheckButton>(SmoothLightBox).IsEnabled() &&
        fixture.Find(SmoothLightNote)->IsVisible() && !QualityShown(fixture), "a failure greys the box out at once");
}

void TestSmoothLightLayout(Fixture& fixture) {
    Prepare();
    fixture.Open();
    auto& box = fixture.Get<vgui2::CheckButton>(SmoothLightBox);
    auto& note = fixture.Get<vgui2::Label>(SmoothLightNote);
    Require(fixture.LabelText(SmoothLightBox) == Fixture::Localized("#CSEVideo_SmoothLight"), "the text of the box");
    int width = 0;
    int height = 0;
    box.GetContentSize(width, height);
    Require(width > 0 && width <= box.GetWide() && height <= box.GetTall(), "the text of the box fits");
    RequireFits(note, "the line under the box fits");
    Require(Bottom(fixture.Get<vgui2::Panel>("TextureFiltering")) <= Top(box) && Bottom(box) <= Top(note) &&
        Bottom(note) <= Top(fixture.Get<vgui2::Panel>("WidescreenFOV")), "the box stands below Smooth textures");
}

void TestStatusLines(Fixture& fixture) {
    struct Line {
        Status status;
        const char* token;
    };
    constexpr Line Lines[] = {
        {Status::On, "#CSEVideo_FeatureOn"},
        {Status::Required, "#CSEVideo_FeatureRequired"},
        {Status::TurnedOff, nullptr},
        {Status::TurnedOffFlatFog, "#CSEVideo_FeatureTurnedOffFlatFog"},
        {Status::Changed, "#CSEVideo_FeatureChanged"},
        {Status::Prohibited, "#CSEVideo_FeatureProhibited"},
        {Status::NoFog, "#CSEVideo_FeatureNoFog"},
        {Status::Renderer, "#CSEVideo_FeatureRenderer"},
        {Status::RendererFlatFog, "#CSEVideo_FeatureRendererFlatFog"},
        {Status::Hltv, "#CSEVideo_FeatureProhibited"},
        {Status::LowQuality, "#CSEVideo_FeatureLowQuality"},
        {static_cast<Status>(99), nullptr},
        {Status::NoServer, nullptr},
    };
    Prepare();
    fixture.Open();
    for (const Line& line : Lines) {
        SetState(FogFeature, line.status);
        fixture.Settle();
        auto& note = fixture.Get<vgui2::Label>(FogStatus);
        Require(note.IsVisible() == (line.token != nullptr), "a line exactly where the table has a text");
        if (line.token) {
            Require(fixture.LabelText(FogStatus) == Fixture::Localized(line.token), "the text of the status");
            int width = 0;
            int height = 0;
            note.GetTextImage()->GetContentSize(width, height);
            Require(width <= note.GetWide() && height <= note.GetTall(), "the status line fits");
        }
        Require(!fixture.Find(SmokeStatus)->IsVisible(), "the other feature keeps its own state");
    }

    // A service that does not know a name gives no state.
    SetState(FogFeature, Status::Prohibited, true);
    fixture.Settle();
    featureStates.erase(FogFeature);
    fixture.Settle();
    Require(!fixture.Find(FogStatus)->IsVisible() && fixture.Get<vgui2::ComboBox>(FogList).IsEnabled(),
        "a feature without a state is as outside a game");
}

void TestApply(Fixture& fixture) {
    Prepare();
    fixture.Open();
    fixture.Choose(SmokeList, false);
    Require(fixture.Owner().applyEnabled > 0, "a changed choice turns on Apply");
    Require(featureWrites.empty(), "nothing is saved before Apply");
    fixture.Page().OnApplyChanges();
    Require(featureWrites == std::vector<std::string>{"cl_cse_example_smoke=0"}, "Apply saves the changed choice only");
    fixture.Page().OnApplyChanges();
    Require(featureWrites.size() == 1, "a second Apply saves nothing");
    Require(commands.empty(), "a feature setting never restarts the game");

    fixture.Choose(SmokeList, true);
    fixture.Page().OnApplyChanges();
    Require(featureWrites.back() == "cl_cse_example_smoke=1" && featureWrites.size() == 2, "and back on");

    fixture.Choose(FogList, false);
    fixture.Page().OnResetData();
    fixture.Settle();
    Require(fixture.ShowsOn(FogList), "opening the dialog again shows the saved choice");
    fixture.Page().OnApplyChanges();
    Require(featureWrites.size() == 2, "a discarded choice is not saved");
}

void TestFixedByServer(Fixture& fixture) {
    struct Case {
        Status status;
        bool saved;
    };
    constexpr Case Cases[] = {
        {Status::Required, false},
        {Status::Required, true},
        {Status::Prohibited, false},
        {Status::Prohibited, true},
    };
    for (const Case& current : Cases) {
        Prepare();
        cvars[FogCvar] = current.saved ? 1.0f : 0.0f;
        fixture.Open();
        // An unapplied choice, then the player joins the server.
        fixture.Choose(FogList, !current.saved);
        fixture.Choose(SmokeList, false);
        SetState(FogFeature, current.status, true);
        SetState("example_smoke", Status::On);
        fixture.Settle();
        Require(!fixture.Get<vgui2::ComboBox>(FogList).IsEnabled(), "the server's decision disables the list");
        Require(fixture.ShowsOn(FogList) == current.saved, "a disabled list shows the saved choice");
        Require(fixture.Get<vgui2::ComboBox>(SmokeList).IsEnabled() && !fixture.ShowsOn(SmokeList),
            "the other list keeps its unapplied choice");

        fixture.Page().OnApplyChanges();
        Require(featureWrites == std::vector<std::string>{"cl_cse_example_smoke=0"},
            "Apply keeps the saved choice of a disabled list");

        SetState(FogFeature, Status::NoServer);
        fixture.Settle();
        Require(fixture.Get<vgui2::ComboBox>(FogList).IsEnabled() && fixture.ShowsOn(FogList) == current.saved,
            "the player's choice returns with the next server");
    }

    // The server decides in the same frame as the player applies.
    Prepare();
    fixture.Open();
    fixture.Choose(FogList, false);
    SetState(FogFeature, Status::Required, true);
    fixture.Page().OnApplyChanges();
    Require(featureWrites.empty(), "Apply asks the service first");
}

// A list that the server disables while it has the keyboard focus still gets the keys.
void TestKeysOnDisabledList(Fixture& fixture) {
    Prepare();
    fixture.Open();
    auto& list = fixture.Get<vgui2::ComboBox>(FogList);
    // The menu closes again in the next frame, because no window has the focus here. So look at once.
    const auto enterOpensList = [&] {
        list.OnKeyCodeTyped(vgui2::KEY_ENTER);
        const bool opened = list.IsDropdownVisible();
        list.HideMenu();
        fixture.Settle();
        return opened;
    };
    const auto typeFirstLetterOfOff = [&] {
        list.OnKeyTyped(Fixture::Localized("#CSEVideo_FeatureOff")[0]);
        fixture.Settle();
    };
    Require(enterOpensList(), "Enter opens a list");

    list.OnKeyCodeTyped(vgui2::KEY_ENTER);
    SetState(FogFeature, Status::Required, true);
    fixture.Page().OnThink();
    Require(!list.IsDropdownVisible(), "the server's decision closes an open list");
    fixture.Settle();

    fixture.Owner().applyEnabled = 0;
    Require(!enterOpensList(), "Enter does not open a disabled list");
    typeFirstLetterOfOff();
    Require(fixture.ShowsOn(FogList), "a letter does not change a disabled list");
    Require(fixture.Owner().applyEnabled == 0, "a key on a disabled list does not turn on Apply");

    SetState(FogFeature, Status::On);
    fixture.Settle();
    Require(enterOpensList(), "Enter opens the list again on the next server");
    typeFirstLetterOfOff();
    Require(!fixture.ShowsOn(FogList) && fixture.Owner().applyEnabled > 0, "and a letter changes it");
}

int Left(vgui2::Panel& panel) {
    int x = 0;
    int y = 0;
    panel.GetPos(x, y);
    return x;
}

// Saves a picture of the page for a look by eye.
void Capture(vgui2::Panel& panel, const std::filesystem::path& path) {
    vgui2::surface()->SolveTraverse(panel.GetVPanel(), true);
    panel.Repaint();
    vgui2::surface()->PaintTraverse(panel.GetVPanel());
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    // The drop-down menus have windows of their own.
    SDL_Renderer* renderer = nullptr;
    for (int index = 0; index < count; ++index) {
        int width = 0;
        int height = 0;
        SDL_GetWindowSize(windows[index], &width, &height);
        if (width == panel.GetWide() && height == panel.GetTall()) {
            renderer = SDL_GetRenderer(windows[index]);
        }
    }
    SDL_free(windows);
    Require(renderer != nullptr, "the page was drawn");
    SDL_Surface* pixels = SDL_RenderReadPixels(renderer, nullptr);
    Require(pixels != nullptr, "read the drawn page");
    const bool saved = SDL_SaveBMP(pixels, path.c_str());
    SDL_DestroySurface(pixels);
    Require(saved, "save the drawn page");
}

int CSE_ABI_CALL SmokedStyle() {
    return cse::ui::SmokedTacticalGlassVGuiStyle;
}

bool CSE_ABI_CALL NoGlass(const cse::ui::BackdropRect*, const cse::ui::BackdropRect*, const cse::ui::BackdropStyle*,
    float) {
    return false;
}

constexpr cse::ui::StyleApi SmokedStyleService = {
    sizeof(cse::ui::StyleApi), cse::ui::StyleApiVersion, SmokedStyle, NoGlass};

void TestLayout(Fixture& fixture, vgui2::Panel& root, const std::filesystem::path& picture) {
    Prepare();
    SetState("example_smoke", Status::On);
    SetState(FogFeature, Status::Required, true);
    fixture.Open();
    fixture.Page().OnMouseWheeled(ScrollDownNotches);
    fixture.Settle();
    auto& heading = fixture.Get<vgui2::Panel>("ServerSection");
    auto& explanation = fixture.Get<vgui2::Label>("ServerNote");
    auto& smoke = fixture.Get<vgui2::ComboBox>(SmokeList);
    auto& smokeStatus = fixture.Get<vgui2::Panel>(SmokeStatus);
    auto& fog = fixture.Get<vgui2::ComboBox>(FogList);
    auto& fogStatus = fixture.Get<vgui2::Panel>(FogStatus);
    Require(Bottom(fixture.Get<vgui2::Panel>("WidescreenFOV")) <= Top(heading), "the section follows the picture rows");
    Require(Bottom(heading) <= Top(explanation) && Bottom(explanation) <= Top(smoke) &&
        Bottom(smoke) <= Top(smokeStatus) && Bottom(smokeStatus) <= Top(fog) && Bottom(fog) <= Top(fogStatus),
        "the rows stand below each other");
    Require(Bottom(fogStatus) <= PageHeight, "the whole section can be scrolled into view");
    Require(Left(explanation) == Left(heading) && Left(smokeStatus) == Left(smoke),
        "the explanation starts at the edge of the page and a status line under its list");
    // The widest choice has to fit beside the arrow of the list.
    int textWidth = 0;
    int textHeight = 0;
    const std::wstring choice = Fixture::Localized("#CSEVideo_FeatureIfAllowed");
    for (const wchar_t character : choice) {
        Require(vgui2::surface()->GetCharacterWidth(smoke.GetFont(), character) > 0, "every character has a width");
    }
    vgui2::surface()->GetTextSize(smoke.GetFont(), choice.c_str(), textWidth, textHeight);
    Require(textWidth > 0 && textWidth + smoke.GetTall() <= smoke.GetWide(), "the choice fits into the list");
    Capture(root, picture);
}

} // namespace

cl_enginefuncs_s gEngfuncs{};
cl_enginefuncs_s* engine = &gEngfuncs;
IGameUIFuncs* gameuifuncs = nullptr;
const cse::clientfeatures::ClientFeaturesApi* clientFeatures = nullptr;

int main(int argc, char** argv) {
    Require(argc == ArgumentCount, "usage: options_video_tests vgui fs resources output language platform");
    return RunCase([&] {
        const std::filesystem::path output = argv[4];
        std::filesystem::create_directories(output);
        void* guiImage = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        void* fsImage = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
        Require(guiImage && fsImage, "load the actual VGUI and filesystem");
        auto guiFactory = reinterpret_cast<CreateInterfaceFn>(dlsym(guiImage, "CreateInterface"));
        auto fsFactory = reinterpret_cast<CreateInterfaceFn>(dlsym(fsImage, "CreateInterface"));
        auto* fs = static_cast<IFileSystem*>(fsFactory("VFileSystem009", nullptr));
        system_fixture::BorrowedSystem privateSystem(guiImage,
            static_cast<vgui2::ISystem*>(guiFactory("VGUI_System009", nullptr)));
        fs->Mount();
        fs->AddSearchPathNoWrite(argv[6], "PLATFORM");
        for (const char* folder : {"platform", "valve", "cstrike"}) {
            fs->AddSearchPathNoWrite((std::string(argv[3]) + "/" + folder).c_str(), "GAME");
        }
        geometry_fixture::BaseUISurface geometry(
            static_cast<vgui2::ISurface*>(guiFactory("VGUI_Surface026", nullptr)));
        geometry_fixture::surface = &geometry;
        geometry.Resize(ScreenWidth, ScreenHeight);
        CreateInterfaceFn factories[] = {system_fixture::Factory, geometry_fixture::Factory, guiFactory, fsFactory};
        Require(vgui2::VGuiControls_Init("OPTIONS_VIDEO", factories, static_cast<int>(std::size(factories))),
            "initialize actual controls");
        // Characters that the locale does not know get no width. The controls have just taken it from the environment,
        // which is the launcher's in the game.
        Require(std::setlocale(LC_CTYPE, "en_US.UTF-8") != nullptr, "a locale with the letters of every language");
        vgui2::ivgui()->Start();
        vgui2::ivgui()->SetSleep(false);
        vgui2::surface()->SetLanguage(argv[5]);
        auto* root = new vgui2::Panel(nullptr, "VideoRoot");
        root->SetBounds(0, 0, ScreenWidth, ScreenHeight);
        geometry.Root(root->GetVPanel());
        const auto scheme = vgui2::scheme()->LoadSchemeFromFile("resource/TrackerScheme.res", "Tracker");
        Require(scheme != 0, "load the Tracker scheme");
        root->SetScheme(scheme);
        for (const char* file : {"resource/valve_%language%.txt", "resource/gameui_%language%.txt",
                 "resource/cse_%language%.txt"}) {
            Require(vgui2::localize()->AddFile(fs, file), "load the actual translations");
        }

        VideoFunctions videoFunctions;
        gameuifuncs = &videoFunctions;
        gEngfuncs.pfnGetCvarFloat = GetCvarFloat;
        gEngfuncs.Cvar_SetValue = SetCvarValue;
        gEngfuncs.pfnClientCmd = ClientCommand;
        gEngfuncs.pfnGetGameDirectory = GetGameDirectory;
        gEngfuncs.pfnGetLevelName = GetLevelName;

        {
            Fixture fixture(*root);
            TestHiddenSection(fixture);
            TestRows(fixture);
            TestStatusLines(fixture);
            TestRealNames(fixture);
            TestEffectQuality(fixture);
            TestSmoothLight(fixture);
            TestSmoothLightLayout(fixture);
            TestApply(fixture);
            TestFixedByServer(fixture);
            TestKeysOnDisabledList(fixture);
            TestLayout(fixture, *root, output / "server-features.bmp");
            cse::ui::ControlsStyle() = &SmokedStyleService;
            TestRealNames(fixture);
            TestSmoothLightLayout(fixture);
            TestLayout(fixture, *root, output / "server-features-smoked.bmp");
            fixture.Close();
            cse::ui::ControlsStyle() = nullptr;
            TestTranslatedName(fixture);
        }

        vgui2::surface()->SetEmbeddedPanel(0);
        delete root;
        vgui2::ivgui()->Shutdown();
        vgui2::scheme()->Shutdown(true);
        vgui2::surface()->Shutdown();
        vgui2::VGuiControls_Shutdown();
        fs->Unmount();
        privateSystem.Restore();
        std::printf("PASS: server features and smooth light on the Video page, %s\n", argv[5]);
    });
}
