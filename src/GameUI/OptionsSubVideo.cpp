#include "OptionsSubVideo.h"
#include "CvarSlider.h"
#include "CvarToggleCheckButton.h"
#include "GameUI_Interface.h"
#include "ModInfo.h"

#include "ComboBox.h"
#include "Label.h"
#include "Menu.h"
#include "igameuifuncs.h"
#include "modes.h"
#include "../common/command_safe_text.h"
#include "../public/cse_client_features_api.h"
#include "vgui/ILocalize.h"
#include "vgui/KeyValues.h"
#include "vgui_controls/Controls.h"
#include "wrect.h"
#include "cl_dll.h"

#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <functional>
#include <iterator>
#include <utility>

#ifndef _WIN32
#include <strings.h>
#define stricmp strcasecmp
#endif

namespace {

// Resolutions below the classic minimum leave no room for the menus.
constexpr int MinimumWidth = 640;
constexpr int MinimumHeight = 480;
constexpr int VisibleListRows = 12;
constexpr int VisibleChoiceRows = 2;

// Common frame rate limits: console refresh rates, common monitor refresh rates and competitive uncapped values.
constexpr int FrameRatePresets[] = {60, 100, 120, 144, 165, 240, 360, 500, 1000};
// Without fps_override the engine caps the frame rate at this value (DEFAULT_MAX_FRAME_RATE in host.cpp).
constexpr int StockFrameRateCap = 100;

// vid_stretch_aspect values: fullscreen keeps the game's aspect ratio with black bars, or stretches to fill.
constexpr int ScalingKeepAspect = 0;
constexpr int ScalingStretch = 1;

// The renderers in this build, in list order: the name _setrenderer takes and GetCurrentRenderer returns, and the text
// shown. API names are the same in every language. OpenGL comes first, as the row for a name that is not listed.
struct RendererChoice {
    const char* name;
    const char* label;
};
constexpr char OpenGLRenderer[] = "gl";
constexpr RendererChoice RendererChoices[] = {
    {OpenGLRenderer, "#GameUI_OpenGL"},
#if defined(CSE_GPU_METAL)
    {"metal", "Metal"},
#endif
#if defined(CSE_GPU_D3D12)
    {"d3d12", "Direct3D 12"},
#endif
#if defined(CSE_GPU_VULKAN)
    {"vulkan", "Vulkan"},
#endif
};
constexpr int RendererCount = static_cast<int>(std::size(RendererChoices));

// Brightness and gamma show two decimals, as the cvars hold them; the sliders run in hundredths.
constexpr float SliderUnitsPerValue = 100.0f;

// Aspect ratios named in the resolution list. Ultrawide panels come in several exact ratios that are all sold
// as 21:9.
struct AspectRatio {
    int width;
    int height;
    const wchar_t* name;
};
constexpr AspectRatio AspectRatios[] = {
    {4, 3, L"4:3"},
    {5, 4, L"5:4"},
    {3, 2, L"3:2"},
    {16, 10, L"16:10"},
    {16, 9, L"16:9"},
    {64, 27, L"21:9"},
    {43, 18, L"21:9"},
    {12, 5, L"21:9"},
    {32, 9, L"32:9"},
};
// Ratios within one percent share a name, so 1366 x 768 still reads as 16:9.
constexpr long long AspectTolerancePercent = 1;
constexpr long long PercentScale = 100;

bool SameAspect(int width, int height, int otherWidth, int otherHeight) {
    const long long left = static_cast<long long>(width) * otherHeight;
    const long long right = static_cast<long long>(height) * otherWidth;
    return std::llabs(left - right) * PercentScale <= right * AspectTolerancePercent;
}

const wchar_t* AspectName(int width, int height) {
    for (const AspectRatio& ratio : AspectRatios) {
        if (SameAspect(width, height, ratio.width, ratio.height)) {
            return ratio.name;
        }
    }
    return nullptr;
}

std::wstring Number(int value) {
    wchar_t text[16]{};
    std::swprintf(text, std::size(text), L"%d", value);
    return text;
}

std::wstring SizeText(int width, int height) {
    // The resolution text starts with "<width> x <height>", which ApplyVidSettings reads back.
    wchar_t text[32]{};
    std::swprintf(text, std::size(text), L"%d x %d", width, height);
    return text;
}

int CvarInt(const char* name) {
    return static_cast<int>(std::lround(engine->pfnGetCvarFloat(const_cast<char*>(name))));
}

// The values of cl_effect_quality.
constexpr char EffectQualityCvar[] = "cl_effect_quality";
constexpr int EffectQualityLow = 0;
constexpr int EffectQualityHigh = 1;

// The choices for a feature that depends on the server, as its cvar holds them.
constexpr int FeatureOff = 0;
constexpr int FeatureIfAllowed = 1;

// The engine treats every value but 0 as on.
int SavedFeatureChoice(const std::string& cvar) {
    return engine->pfnGetCvarFloat(const_cast<char*>(cvar.c_str())) == 0.0f ? FeatureOff : FeatureIfAllowed;
}

// The line under a feature: what this server does with it. Null for none.
const char* FeatureStatusText(std::uint32_t status) {
    using cse::clientfeatures::Status;
    switch (static_cast<Status>(status)) {
    case Status::On:
        return "#CSEVideo_FeatureOn";
    case Status::Required:
        return "#CSEVideo_FeatureRequired";
    case Status::TurnedOffFlatFog:
        return "#CSEVideo_FeatureTurnedOffFlatFog";
    case Status::Changed:
        return "#CSEVideo_FeatureChanged";
    case Status::Prohibited:
    case Status::Hltv:
        return "#CSEVideo_FeatureProhibited";
    case Status::NoFog:
        return "#CSEVideo_FeatureNoFog";
    case Status::Renderer:
        return "#CSEVideo_FeatureRenderer";
    case Status::RendererFlatFog:
        return "#CSEVideo_FeatureRendererFlatFog";
    case Status::LowQuality:
        return "#CSEVideo_FeatureLowQuality";
    case Status::NoServer:
    case Status::TurnedOff:
        return nullptr;
    }
    return nullptr;
}

} // namespace

COptionsSubVideo::COptionsSubVideo(vgui2::Panel* parent) : BaseClass(parent, nullptr) {
    std::memset(&m_OrigSettings, 0, sizeof(m_OrigSettings));
    std::memset(&m_CurrentSettings, 0, sizeof(m_CurrentSettings));
    GetVidSettings();
    LoadDisplays();

    m_pDisplay = new vgui2::ComboBox(this, "Display", VisibleChoiceRows, false);
    m_pDisplayMode = new vgui2::ComboBox(this, "DisplayMode", VisibleChoiceRows, false);
    m_pDisplayMode->AddItem("#CSEVideo_Fullscreen", nullptr);
    m_pDisplayMode->AddItem("#CSEVideo_Windowed", nullptr);
    m_pMode = new vgui2::ComboBox(this, "Resolution", VisibleListRows, false);
    m_pScaling = new vgui2::ComboBox(this, "Scaling", VisibleChoiceRows, false);
    AddChoice(m_pScaling, "#CSEVideo_ScalingKeepAspect", ScalingKeepAspect);
    AddChoice(m_pScaling, "#CSEVideo_ScalingStretch", ScalingStretch);

    m_pRenderer = new vgui2::ComboBox(this, "Renderer", RendererCount, false);
    for (const RendererChoice& choice : RendererChoices) {
        m_pRenderer->AddItem(choice.label, nullptr);
    }

    m_pVsync = new CCvarToggleCheckButton(this, "Vsync", "#CSEVideo_VSync", "gl_vsync");
    m_pFrameRate = new vgui2::ComboBox(this, "FrameRateLimit", VisibleListRows, false);
    m_pEffectQuality = new vgui2::ComboBox(this, "EffectQuality", VisibleChoiceRows, false);
    AddChoice(m_pEffectQuality, "#CSEVideo_EffectQualityHigh", EffectQualityHigh);
    AddChoice(m_pEffectQuality, "#CSEVideo_EffectQualityLow", EffectQualityLow);
    m_pLowLatency = new CCvarToggleCheckButton(this, "LowLatency", "#GameUI_LowLatency", "gl_lowlatency");
    m_pShowFrameRate = new CCvarToggleCheckButton(this, "ShowFrameRate", "#CSEVideo_ShowFrameRate", "cl_showfps");

    m_pBrightnessSlider = new CCvarSlider(this, "Brightness", "#GameUI_Brightness", 0.0f, 2.0f, "brightness", false);
    m_pGammaSlider = new CCvarSlider(this, "Gamma", "#GameUI_Gamma", 1.0f, 3.0f, "gamma", false);
    for (CCvarSlider* slider : {m_pBrightnessSlider, m_pGammaSlider}) {
        // The value is shown next to the slider instead of the range under it.
        slider->SetTickCaptions("", "");
    }
    m_pBrightnessValue = CreateValueLabel("BrightnessValue");
    m_pGammaValue = CreateValueLabel("GammaValue");
    m_pWidescreenFOV = new CCvarToggleCheckButton(this, "WidescreenFOV", "#CSEVideo_WidescreenFOV",
        "gl_widescreen_yfov");
    m_pTextureFiltering = new CCvarToggleCheckButton(this, "TextureFiltering", "#CSEVideo_TextureFiltering",
        "r_prefertexturefiltering");
    m_pSmoothLight = new CCvarToggleCheckButton(this, "SmoothLight", "#CSEVideo_SmoothLight", "gl_smooth_light");
    m_pUseShaders = new CCvarToggleCheckButton(this, "UseShaders", "#CSEVideo_UseShaders", "gl_use_shaders");

    m_pRestartNote = AddNotice("RestartNote", "#CSEVideo_RestartNote");
    AddSection("DisplaySection", "#CSEVideo_SectionDisplay");
    AddRow("#CSEVideo_Monitor", m_pDisplay);
    AddRow("#CSEVideo_DisplayMode", m_pDisplayMode);
    AddRow("#GameUI_Resolution", m_pMode);
    AddRow("#CSEVideo_Scaling", m_pScaling);
    m_pScalingNote = AddNote("ScalingNote", "#CSEVideo_ScalingNote");
    AddRow("#GameUI_Renderer", m_pRenderer);
    AddSection("PerformanceSection", "#CSEVideo_SectionPerformance");
    AddRow("#CSEVideo_FrameRateLimit", m_pFrameRate);
    AddRow("#CSEVideo_EffectQuality", m_pEffectQuality);
    AddRow(nullptr, m_pVsync);
    AddRow(nullptr, m_pLowLatency);
    AddRow(nullptr, m_pShowFrameRate);
    AddSection("PictureSection", "#CSEVideo_SectionPicture");
    AddRow("#GameUI_Brightness", m_pBrightnessSlider, m_pBrightnessValue);
    AddRow("#GameUI_Gamma", m_pGammaSlider, m_pGammaValue);
    AddRow(nullptr, m_pTextureFiltering);
    AddRow(nullptr, m_pSmoothLight);
    m_pSmoothLightNote = AddNote("SmoothLightNote", "#CSEVideo_FeatureRenderer");
    AddRow(nullptr, m_pWidescreenFOV);
    AddRow(nullptr, m_pUseShaders);
    m_pServerShadersNote = AddNote("ServerShadersNote", "#CSEVideo_ServerShadersNote");
    AddServerFeatures();

    for (vgui2::Panel* control : std::initializer_list<vgui2::Panel*>{m_pDisplay, m_pDisplayMode, m_pMode,
             m_pScaling, m_pRenderer, m_pVsync, m_pFrameRate, m_pEffectQuality, m_pLowLatency, m_pShowFrameRate,
             m_pBrightnessSlider, m_pGammaSlider, m_pWidescreenFOV, m_pTextureFiltering, m_pSmoothLight,
             m_pUseShaders}) {
        control->AddActionSignalTarget(this);
    }

    SetRowShown(m_pDisplay, m_displays.size() > 1);
    SetRowShown(m_pRenderer, m_pRenderer->GetItemCount() > 1);
    OnResetData();
}

COptionsSubVideo::~COptionsSubVideo() {
}

void COptionsSubVideo::OnResetData() {
    GetVidSettings();
    LoadDisplays();
    m_pDisplay->DeleteAllItems();
    for (std::size_t index = 0; index < m_displays.size(); ++index) {
        const DisplayInfo& display = m_displays[index];
        std::wstring name = WideText(display.name.c_str());
        // Identical monitors share a name, so number the later ones.
        const auto sameName = [&display](const DisplayInfo& other) { return other.name == display.name; };
        const auto first = m_displays.begin();
        const auto earlier = std::count_if(first, first + static_cast<std::ptrdiff_t>(index), sameName);
        if (earlier > 0) {
            name += L" " + Number(static_cast<int>(earlier) + 1);
        }
        std::wstring details = SizeText(display.nativeWidth, display.nativeHeight);
        if (display.refreshRate > 0) {
            details += L", " + Number(display.refreshRate) + L" Hz";
        }
        AddChoice(m_pDisplay, FormatText("#CSEVideo_MonitorItem", name.c_str(), details.c_str()).c_str(),
            static_cast<int>(index));
    }
    SelectChoice(m_pDisplay, m_startDisplay);
    m_pDisplayMode->ActivateItemByRow(m_CurrentSettings.windowed ? kWindowedRow : kFullscreenRow);
    PrepareResolutionList(m_CurrentSettings.w, m_CurrentSettings.h);
    m_startScaling = CvarInt("vid_stretch_aspect") != 0 ? ScalingStretch : ScalingKeepAspect;
    SelectChoice(m_pScaling, m_startScaling);
    SetCurrentRendererComboItem();
    m_startFrameRate = CvarInt("fps_max");
    // An empty list makes PrepareFrameRateList select the saved limit rather than keep an unapplied choice.
    m_pFrameRate->DeleteAllItems();
    PrepareFrameRateList();

    m_pBrightnessSlider->Reset();
    m_pGammaSlider->Reset();
    m_pVsync->Reset();
    m_pLowLatency->Reset();
    m_pShowFrameRate->Reset();
    m_pWidescreenFOV->Reset();
    m_pTextureFiltering->Reset();
    m_pSmoothLight->Reset();
    m_pUseShaders->Reset();
    ResetEffectQuality();
    ResetServerFeatures();
    UpdatePictureValues();
    UpdateRows();
}

void COptionsSubVideo::SetCurrentRendererComboItem() {
    m_iStartRenderer = 0;
    for (int row = 0; row < RendererCount; ++row) {
        if (stricmp(m_CurrentSettings.renderer, RendererChoices[row].name) == 0) {
            m_iStartRenderer = row;
        }
    }
    m_pRenderer->ActivateItemByRow(m_iStartRenderer);
}

void COptionsSubVideo::LoadDisplays() {
    m_displays.clear();
    m_startDisplay = 0;
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    if (!displays) {
        return;
    }
    for (int index = 0; index < count; ++index) {
        const SDL_DisplayID id = displays[index];
        const char* name = SDL_GetDisplayName(id);
        DisplayInfo info{id, name ? name : "", 0, 0, 0, 0, 0};
        if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(id)) {
            info.nativeWidth = desktop->w;
            info.nativeHeight = desktop->h;
            const float density = desktop->pixel_density > 0.0f ? desktop->pixel_density : 1.0f;
            info.pixelWidth = static_cast<int>(std::lround(desktop->w * density));
            info.pixelHeight = static_cast<int>(std::lround(desktop->h * density));
            info.refreshRate = static_cast<int>(std::lround(desktop->refresh_rate));
        }
        m_displays.push_back(info);
    }
    SDL_free(displays);

    // The game window is on the display the game opened on, which is the saved choice when it is connected.
    SDL_DisplayID current = 0;
    int windowCount = 0;
    SDL_Window** windows = SDL_GetWindows(&windowCount);
    if (windows && windowCount > 0) {
        current = SDL_GetDisplayForWindow(windows[0]);
    }
    SDL_free(windows);
    if (!current) {
        current = SDL_GetPrimaryDisplay();
    }
    for (std::size_t index = 0; index < m_displays.size(); ++index) {
        if (m_displays[index].id == current) {
            m_startDisplay = static_cast<int>(index);
        }
    }
}

const COptionsSubVideo::DisplayInfo* COptionsSubVideo::SelectedDisplay() const {
    const int index = ChoiceValue(m_pDisplay, m_startDisplay);
    if (index < 0 || index >= static_cast<int>(m_displays.size())) {
        return nullptr;
    }
    return &m_displays[static_cast<std::size_t>(index)];
}

void COptionsSubVideo::PrepareResolutionList(int preferredWidth, int preferredHeight) {
    std::vector<std::pair<int, int>> sizes;
    const DisplayInfo* display = SelectedDisplay();
    if (display) {
        int count = 0;
        SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display->id, &count);
        for (int index = 0; modes && index < count; ++index) {
            sizes.emplace_back(modes[index]->w, modes[index]->h);
        }
        SDL_free(modes);
        if (display->nativeWidth > 0 && display->nativeHeight > 0) {
            sizes.emplace_back(display->nativeWidth, display->nativeHeight);
        }
    }
    if (sizes.empty()) {
        vmode_s* modes = nullptr;
        int count = 0;
        gameuifuncs->GetVideoModes(&modes, &count);
        for (int index = 0; index < count; ++index) {
            sizes.emplace_back(modes[index].width, modes[index].height);
        }
    }
    // Sizes beyond the panel's pixels only render more than the monitor can show, and tiny ones leave no room for
    // the menus; drop them unless nothing else is left.
    const int maximumWidth = display && display->pixelWidth > 0 ? display->pixelWidth : INT_MAX;
    const int maximumHeight = display && display->pixelHeight > 0 ? display->pixelHeight : INT_MAX;
    const auto unsuitable = [maximumWidth, maximumHeight](const std::pair<int, int>& size) {
        return size.first < MinimumWidth || size.second < MinimumHeight || size.first > maximumWidth ||
            size.second > maximumHeight;
    };
    if (!std::all_of(sizes.begin(), sizes.end(), unsuitable)) {
        sizes.erase(std::remove_if(sizes.begin(), sizes.end(), unsuitable), sizes.end());
    }
    // The size the game runs at stays listed on its own monitor, even one the monitor does not offer (-forceres),
    // so opening Options never proposes another resolution.
    if (ChoiceValue(m_pDisplay, m_startDisplay) == m_startDisplay && m_OrigSettings.w > 0 && m_OrigSettings.h > 0) {
        sizes.emplace_back(m_OrigSettings.w, m_OrigSettings.h);
    }
    // Largest first, each size once: refresh rates and pixel densities do not change the game's resolution.
    std::sort(sizes.begin(), sizes.end(), std::greater<>());
    sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());

    // Native is the panel's own pixel size when the display offers it as a mode, otherwise the desktop size.
    int nativeWidth = display ? display->nativeWidth : 0;
    int nativeHeight = display ? display->nativeHeight : 0;
    if (display && std::find(sizes.begin(), sizes.end(), std::make_pair(display->pixelWidth, display->pixelHeight)) !=
        sizes.end()) {
        nativeWidth = display->pixelWidth;
        nativeHeight = display->pixelHeight;
    }

    m_pMode->DeleteAllItems();
    int preferredRow = -1;
    int nativeRow = -1;
    for (std::size_t row = 0; row < sizes.size(); ++row) {
        const int width = sizes[row].first;
        const int height = sizes[row].second;
        const bool native = width == nativeWidth && height == nativeHeight;
        const wchar_t* aspect = AspectName(width, height);
        std::wstring text = SizeText(width, height);
        if (native) {
            text += L" " + FormatText(aspect ? "#CSEVideo_ResolutionNativeAspect" : "#CSEVideo_ResolutionNative",
                aspect ? aspect : L"");
        } else if (aspect) {
            text += L" (" + std::wstring(aspect) + L")";
        }
        AddChoice(m_pMode, text.c_str(), static_cast<int>(row));
        if (width == preferredWidth && height == preferredHeight) {
            preferredRow = static_cast<int>(row);
        }
        if (native) {
            nativeRow = static_cast<int>(row);
        }
    }
    const int selected = preferredRow >= 0 ? preferredRow : (nativeRow >= 0 ? nativeRow : 0);
    if (!sizes.empty()) {
        m_pMode->ActivateItemByRow(selected);
    }
}

void COptionsSubVideo::PrepareFrameRateList() {
    const int selected = m_pFrameRate->GetItemCount() > 0 ? ChoiceValue(m_pFrameRate, m_startFrameRate) :
        m_startFrameRate;
    const DisplayInfo* display = SelectedDisplay();
    const int refreshRate = display ? display->refreshRate : 0;
    std::vector<int> rates(std::begin(FrameRatePresets), std::end(FrameRatePresets));
    if (refreshRate > 0) {
        rates.push_back(refreshRate);
    }
    rates.push_back(m_startFrameRate);
    if (selected != m_startFrameRate) {
        rates.push_back(selected);
    }
    std::sort(rates.begin(), rates.end());
    rates.erase(std::unique(rates.begin(), rates.end()), rates.end());

    m_pFrameRate->DeleteAllItems();
    for (const int rate : rates) {
        const bool preset = std::find(std::begin(FrameRatePresets), std::end(FrameRatePresets), rate) !=
            std::end(FrameRatePresets);
        const char* format = "#CSEVideo_FrameRate";
        if (rate == refreshRate) {
            format = "#CSEVideo_FrameRateDisplay";
        } else if (!preset) {
            format = "#CSEVideo_FrameRateCustom";
        }
        AddChoice(m_pFrameRate, FormatText(format, Number(rate).c_str()).c_str(), rate);
    }
    SelectChoice(m_pFrameRate, selected);
}

bool COptionsSubVideo::SelectedResolution(int& width, int& height) const {
    char text[256]{};
    m_pMode->GetText(text, sizeof(text));
    return std::sscanf(text, "%i x %i", &width, &height) == 2;
}

bool COptionsSubVideo::RestartPending() const {
    int width = 0;
    int height = 0;
    const bool resized = SelectedResolution(width, height) &&
        (width != m_OrigSettings.w || height != m_OrigSettings.h);
    const bool windowed = m_pDisplayMode->GetActiveItem() == kWindowedRow;
    return ChoiceValue(m_pDisplay, m_startDisplay) != m_startDisplay || resized ||
        windowed != (m_OrigSettings.windowed != 0) || m_pRenderer->GetActiveItem() != m_iStartRenderer ||
        GammaChanged();
}

// Gamma is built into the uploaded textures, so a new value needs a restart. The slider's modified flag stays set
// after it is dragged back, so compare the position with the saved value instead.
bool COptionsSubVideo::GammaChanged() const {
    const float saved = engine->pfnGetCvarFloat(const_cast<char*>("gamma"));
    // CCvarSlider truncates the cvar to a position the same way.
    return m_pGammaSlider->GetValue() != static_cast<int>(saved * SliderUnitsPerValue);
}

void COptionsSubVideo::UpdateRows() {
    // Scaling only matters when a fullscreen resolution has another shape than the monitor.
    const DisplayInfo* display = SelectedDisplay();
    int width = 0;
    int height = 0;
    const bool fullscreen = m_pDisplayMode->GetActiveItem() == kFullscreenRow;
    const bool reshaped = display && display->nativeWidth > 0 && SelectedResolution(width, height) &&
        !SameAspect(width, height, display->nativeWidth, display->nativeHeight);
    SetRowShown(m_pScaling, fullscreen && reshaped);
    SetRowShown(m_pScalingNote, fullscreen && reshaped);
    SetRowShown(m_pRestartNote, RestartPending());
    UpdateShaderRow();
    UpdateSmoothLightRow();
    UpdateServerFeatures();
}

void COptionsSubVideo::OnThink() {
    BaseClass::OnThink();
    // The page stays open while the player joins or leaves a server.
    UpdateShaderRow();
    UpdateSmoothLightRow();
    UpdateServerFeatures();
}

void COptionsSubVideo::UpdateShaderRow() {
    // gl_use_shaders switches the OpenGL world shaders. Other renderers and older OpenGL contexts have none, and a
    // server can turn them off for everyone on it.
    const bool supported = CvarInt("gl_shaders_supported") != 0;
    const char* level = engine->pfnGetLevelName();
    const bool serverDisallows = level && level[0] && CvarInt("sv_allow_shaders") == 0;
    SetRowShown(m_pUseShaders, supported);
    m_pUseShaders->SetEnabled(!serverDisallows);
    SetRowShown(m_pServerShadersNote, supported && serverDisallows);
}

bool COptionsSubVideo::SmoothLightSupported() const {
    return CvarInt("gl_smooth_light_supported") != 0;
}

void COptionsSubVideo::UpdateSmoothLightRow() {
    const bool supported = SmoothLightSupported();
    m_pSmoothLight->SetEnabled(supported);
    SetRowShown(m_pSmoothLightNote, !supported);
}

void COptionsSubVideo::ResetEffectQuality() {
    // The engine treats every value but 0 as high.
    m_startEffectQuality = engine->pfnGetCvarFloat(const_cast<char*>(EffectQualityCvar)) == 0.0f ?
        EffectQualityLow : EffectQualityHigh;
    SelectChoice(m_pEffectQuality, m_startEffectQuality);
}

bool COptionsSubVideo::EffectQualityChanged() const {
    return ChoiceValue(m_pEffectQuality, m_startEffectQuality) != m_startEffectQuality;
}

void COptionsSubVideo::ApplyEffectQuality() {
    if (!EffectQualityChanged()) {
        return;
    }
    m_startEffectQuality = ChoiceValue(m_pEffectQuality, m_startEffectQuality);
    engine->Cvar_SetValue(const_cast<char*>(EffectQualityCvar), static_cast<float>(m_startEffectQuality));
}

void COptionsSubVideo::AddServerFeatures() {
    if (!clientFeatures || !ModInfo()->IsCounterStrike()) {
        return;
    }
    const std::uint32_t count = clientFeatures->Count();
    if (count == 0) {
        return;
    }
    AddSection("ServerSection", "#CSEVideo_SectionServer");
    AddSectionNote("ServerNote", "#CSEVideo_ServerNote");
    for (std::uint32_t index = 0; index < count; ++index) {
        const char* name = clientFeatures->Name(index);
        if (!name) {
            continue;
        }
        const std::string controlName = std::string("Feature_") + name;
        auto* choice = new vgui2::ComboBox(this, controlName.c_str(), VisibleChoiceRows, false);
        AddChoice(choice, "#CSEVideo_FeatureOff", FeatureOff);
        AddChoice(choice, "#CSEVideo_FeatureIfAllowed", FeatureIfAllowed);
        choice->AddActionSignalTarget(this);
        // A feature without a translated name shows its own.
        const std::string token = std::string("#CSEVideo_Feature_") + name;
        const bool translated = vgui2::localize()->Find(token.c_str()) != nullptr;
        AddRow(translated ? token.c_str() : name, choice);
        vgui2::Label* statusNote = AddNote((controlName + "Status").c_str(), "");
        SetRowShown(statusNote, false);
        m_serverFeatures.push_back({name, std::string(cse::clientfeatures::FeatureCvarPrefix) + name, choice,
            statusNote, FeatureIfAllowed, false, nullptr});
    }
}

void COptionsSubVideo::ResetServerFeatures() {
    for (ServerFeature& feature : m_serverFeatures) {
        feature.startChoice = SavedFeatureChoice(feature.cvar);
        SelectChoice(feature.choice, feature.startChoice);
    }
}

void COptionsSubVideo::UpdateServerFeatures() {
    bool effectQualityUsed = SmoothLightSupported();
    for (ServerFeature& feature : m_serverFeatures) {
        cse::clientfeatures::FeatureState state{};
        state.size = sizeof(state);
        if (!clientFeatures->State(feature.name.c_str(), &state)) {
            state = {};
        }
        effectQualityUsed = effectQualityUsed || state.usesEffectQuality != 0;

        const bool fixedByServer = state.fixedByServer != 0;
        if (fixedByServer != feature.fixedByServer) {
            feature.fixedByServer = fixedByServer;
            feature.choice->HideMenu();
            feature.choice->SetEnabled(!fixedByServer);
            // A disabled list keeps the keyboard focus it had, and Enter opens every menu that is not disabled itself.
            feature.choice->GetMenu()->SetEnabled(!fixedByServer);
        }
        if (fixedByServer) {
            // The list shows the player's saved choice, which counts again on the next server, and no unapplied one.
            feature.startChoice = SavedFeatureChoice(feature.cvar);
            if (ChoiceValue(feature.choice, feature.startChoice) != feature.startChoice) {
                SelectChoice(feature.choice, feature.startChoice);
            }
        }

        const char* statusText = FeatureStatusText(state.status);
        if (statusText != feature.statusText) {
            feature.statusText = statusText;
            feature.statusNote->SetText(statusText ? statusText : "");
            // Another text can take another number of lines.
            InvalidateLayout(false, false);
        }
        SetRowShown(feature.statusNote, statusText != nullptr);
    }
    SetRowShown(m_pEffectQuality, effectQualityUsed);
}

bool COptionsSubVideo::ServerFeaturesChanged() const {
    return std::any_of(m_serverFeatures.begin(), m_serverFeatures.end(), [](const ServerFeature& feature) {
        return ChoiceValue(feature.choice, feature.startChoice) != feature.startChoice;
    });
}

void COptionsSubVideo::ApplyServerFeatures() {
    // The server may have fixed a feature since the last frame, which takes an unapplied choice back.
    UpdateServerFeatures();
    for (ServerFeature& feature : m_serverFeatures) {
        const int choice = ChoiceValue(feature.choice, feature.startChoice);
        if (choice == feature.startChoice) {
            continue;
        }
        engine->Cvar_SetValue(const_cast<char*>(feature.cvar.c_str()), static_cast<float>(choice));
        feature.startChoice = choice;
    }
}

void COptionsSubVideo::UpdatePictureValues() {
    const std::pair<CCvarSlider*, vgui2::Label*> pairs[] = {
        {m_pBrightnessSlider, m_pBrightnessValue},
        {m_pGammaSlider, m_pGammaValue},
    };
    for (const auto& [slider, label] : pairs) {
        wchar_t text[16]{};
        std::swprintf(text, std::size(text), L"%.2f", slider->GetValue() / SliderUnitsPerValue);
        label->SetText(text);
    }
}

void COptionsSubVideo::OnDataChanged() {
    UpdateRows();
    PostActionSignal(new KeyValues("ApplyButtonEnable"));
}

void COptionsSubVideo::OnButtonChecked(KeyValues* data) {
    auto* panel = static_cast<vgui2::Panel*>(data->GetPtr("panel", nullptr));
    auto* toggle = dynamic_cast<CCvarToggleCheckButton*>(panel);
    // Reset notifications describe the saved value, not an edit.
    if (toggle && toggle->HasBeenModified()) {
        OnDataChanged();
    }
}

void COptionsSubVideo::OnSliderMoved() {
    UpdatePictureValues();
}

void COptionsSubVideo::OnTextChanged(vgui2::Panel* panel) {
    if (panel == m_pDisplay) {
        // Another monitor offers its own resolutions and refresh rate; keep the chosen size when it has it.
        int width = m_OrigSettings.w;
        int height = m_OrigSettings.h;
        SelectedResolution(width, height);
        PrepareResolutionList(width, height);
        PrepareFrameRateList();
    }
    // Takes back what was typed into a list that the server has disabled.
    UpdateServerFeatures();
    const bool changed = RestartPending() || ChoiceValue(m_pScaling, m_startScaling) != m_startScaling ||
        ChoiceValue(m_pFrameRate, m_startFrameRate) != m_startFrameRate || EffectQualityChanged() ||
        ServerFeaturesChanged();
    UpdateRows();
    if (changed) {
        OnDataChanged();
    }
}

void COptionsSubVideo::GetVidSettings() {
    gameuifuncs->GetCurrentVideoMode(&m_OrigSettings.w, &m_OrigSettings.h, &m_OrigSettings.bpp);
    int hdModels = 0;
    int addons = 0;
    gameuifuncs->GetCurrentRenderer(m_OrigSettings.renderer, sizeof(m_OrigSettings.renderer),
        &m_OrigSettings.windowed, &hdModels, &addons);
#ifdef _WIN32
    strlwr(m_OrigSettings.renderer);
#endif
    m_CurrentSettings = m_OrigSettings;
}

void COptionsSubVideo::RevertVidSettings() {
    m_CurrentSettings = m_OrigSettings;
}

void COptionsSubVideo::ApplyVidSettings( bool forceRefresh )
{
    char text[256];
    if (m_pMode) {
        m_pMode->GetText(text, sizeof(text));
        int width = 0;
        int height = 0;
        if (sscanf(text, "%i x %i", &width, &height) == 2) {
            m_CurrentSettings.w = width;
            m_CurrentSettings.h = height;
            m_CurrentSettings.bpp = 32;
        }
    }
    if (m_pRenderer) {
        const int rendererRow = m_pRenderer->GetActiveItem();
        if (rendererRow >= 0 && rendererRow < RendererCount) {
            // The settings are compared as bytes, so nothing of a longer name may stay behind a shorter one.
            memset(m_CurrentSettings.renderer, 0, sizeof(m_CurrentSettings.renderer));
            snprintf(m_CurrentSettings.renderer, sizeof(m_CurrentSettings.renderer), "%s",
                RendererChoices[rendererRow].name);
        }
        if (stricmp(m_CurrentSettings.renderer, m_OrigSettings.renderer) == 0 && m_OrigSettings.bpp == 16) {
            m_CurrentSettings.bpp = 16;
        }
    }
    if (m_pDisplayMode) {
        m_CurrentSettings.windowed = m_pDisplayMode->GetActiveItem() == kWindowedRow;
    }
    if (m_pVsync) {
        m_pVsync->ApplyChanges();
    }

    if (memcmp(&m_OrigSettings, &m_CurrentSettings, sizeof(m_OrigSettings)) != 0 || forceRefresh) {
        snprintf(text, sizeof(text), "_setvideomode %i %i %i\n", m_CurrentSettings.w, m_CurrentSettings.h,
            m_CurrentSettings.bpp);
        engine->pfnClientCmd(text);
        snprintf(text, sizeof(text), "_setrenderer %s %s\n", m_CurrentSettings.renderer,
            m_CurrentSettings.windowed ? "windowed" : "fullscreen");
        engine->pfnClientCmd(text);
        engine->pfnClientCmd(const_cast<char*>("_restart\n"));
    }
}

// Saves the chosen monitor for the next start, and returns whether it changed. The form starts on the monitor the
// window is on; a window can be dragged off the saved monitor, so that one is saved too when the game restarts.
bool COptionsSubVideo::ApplyDisplaySelection(bool restarting) {
    const int index = ChoiceValue(m_pDisplay, m_startDisplay);
    const DisplayInfo* display = SelectedDisplay();
    const bool changed = index != m_startDisplay;
    const bool moved = restarting && m_OrigSettings.windowed != 0;
    if (!display || (!changed && !moved)) {
        return false;
    }
    const std::string command = "_setdisplay " + std::to_string(index) + " \"" +
        cse::CommandSafeText(display->name) + "\"\n";
    engine->pfnClientCmd(const_cast<char*>(command.c_str()));
    return changed;
}

void COptionsSubVideo::ApplyFrameRateLimit() {
    const int rate = ChoiceValue(m_pFrameRate, m_startFrameRate);
    if (rate == m_startFrameRate) {
        return;
    }
    engine->Cvar_SetValue(const_cast<char*>("fps_max"), static_cast<float>(rate));
    // A limit above the stock cap only works with fps_override, so choosing one turns it on.
    if (rate > StockFrameRateCap && CvarInt("fps_override") == 0) {
        engine->Cvar_SetValue(const_cast<char*>("fps_override"), 1.0f);
    }
    m_startFrameRate = rate;
}

void COptionsSubVideo::OnApplyChanges() {
    // Read before the sliders apply, while gamma still compares with its saved value.
    const bool restarting = RestartPending();
    bool restart = GammaChanged();
    m_pBrightnessSlider->ApplyChanges();
    m_pGammaSlider->ApplyChanges();
    m_pWidescreenFOV->ApplyChanges();
    m_pTextureFiltering->ApplyChanges();
    m_pSmoothLight->ApplyChanges();
    m_pUseShaders->ApplyChanges();
    m_pLowLatency->ApplyChanges();
    // cl_showfps has detailed levels above 1; keep them unless the box was changed.
    if (m_pShowFrameRate->HasBeenModified()) {
        m_pShowFrameRate->ApplyChanges();
    }
    const int scaling = ChoiceValue(m_pScaling, m_startScaling);
    if (scaling != m_startScaling) {
        engine->Cvar_SetValue(const_cast<char*>("vid_stretch_aspect"), static_cast<float>(scaling));
        m_startScaling = scaling;
    }
    ApplyFrameRateLimit();
    ApplyEffectQuality();
    ApplyServerFeatures();
    restart = ApplyDisplaySelection(restarting) || restart;
    ApplyVidSettings(restart);
}
