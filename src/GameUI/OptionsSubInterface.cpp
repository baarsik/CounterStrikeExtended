#include "OptionsSubInterface.h"
#include "HudRadarDialog.h"
#include "CvarToggleCheckButton.h"
#include "Button.h"
#include "GameUI_Interface.h"
#include "wrect.h"
#include "cl_dll.h"

#include "ComboBox.h"
#include "Label.h"
#include "TextImage.h"
#include "RadioButton.h"
#include "Slider.h"
#include "Menu.h"
#include "../vgui2/controls/SmokedGlass.h"
#include "interface_language.h"
#include "interface_language_preference.h"
#include "localization_controls.h"
#include "../public/night_vision_api.h"
#include "../public/vgui_style.h"
#include "vgui/ILocalize.h"
#include "vgui/ISystem.h"
#include "vgui/KeyValues.h"
#include "vgui_controls/Controls.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <tuple>

namespace {

constexpr char LanguageItemKey[] = "language";
constexpr char UIStyleItemKey[] = "style";
constexpr int UIStyleRows = 2;
constexpr int UIStyleTabPosition = 2;
constexpr int RadarTabPosition = UIStyleTabPosition + 1;
constexpr int ChatWindowTabPosition = RadarTabPosition + 1;
constexpr char ChatWindowCvar[] = "hud_chat_window";
constexpr int KillfeedTabPosition = ChatWindowTabPosition + 1;

struct KillfeedSetting {
    const char* cvar;
    const char* label;
    // Localized "%s1 <unit>" format for the value next to the slider, or null for a bare number.
    const char* unitFormat;
    int minimum;
    int maximum;
};

// Both are whole numbers in the client: rows, and seconds (the CS HUD truncates hud_deathnotice_time). The row maximum
// matches kDeathNoticeCapacity in cstrike/cl_dll/death.cpp, which clamps anything above it.
constexpr KillfeedSetting KillfeedSettings[] = {
    {"hud_deathnotice_max", "#CSEInterface_KillfeedRows", nullptr, 1, 16},
    {"hud_deathnotice_time", "#CSEInterface_KillfeedTime", "#CSE_Unit_Seconds", 1, 30},
};
constexpr int NightVisionTabPosition = KillfeedTabPosition + static_cast<int>(std::size(KillfeedSettings));
constexpr char NightVisionItemKey[] = "nightvision";

struct NightVisionChoice {
    const char* label;
    cse::nightvision::Style style;
};

constexpr NightVisionChoice NightVisionChoices[] = {
    {"#CSEInterface_NightVisionClassic", cse::nightvision::Style::Classic},
    {"#CSEInterface_NightVisionGreen", cse::nightvision::Style::GreenPhosphor},
    {"#CSEInterface_NightVisionWhite", cse::nightvision::Style::WhitePhosphor},
};
constexpr int NightVisionRows = static_cast<int>(std::size(NightVisionChoices));
constexpr int ClassicNightVision = static_cast<int>(cse::nightvision::Style::Classic);
constexpr int SmoothInterpolationTabPosition = NightVisionTabPosition + 1;
constexpr char SmoothInterpolationCvar[] = "cl_smoothinterp";
constexpr int MatchHudTabPosition = SmoothInterpolationTabPosition + 1;

struct MatchHudSetting {
    const char* name;
    const char* label;
    const char* cvar;
};

// The score bar and bomb timer share a row when both captions fit; server HUD elements take the next one.
constexpr MatchHudSetting MatchHudSettings[] = {
    {"ScoreBar", "#CSEInterface_ScoreBar", "hud_scorebar"},
    {"BombTimer", "#CSEInterface_BombTimer", "hud_c4timer"},
    {"ServerHud", "#CSEInterface_ServerHud", "cl_cse_server_hud"},
};
constexpr int MatchHudPairedSettings = 2;
// The caption inset vgui2::Button applies, in resource units.
constexpr int ButtonTextInset = 6;
constexpr int VisibleLanguageRows = static_cast<int>(
    sizeof(cse::interface_language::BundledLanguages) / sizeof(cse::interface_language::BundledLanguages[0])) + 1;
constexpr int LanguageTabPosition = 1;
constexpr int ContentInset = 16;
constexpr int LanguageComboHeight = 24;
constexpr int ControlGap = 8;
constexpr int NoticeGap = 12;
constexpr int MinimumNoticeHeight = 20;

class InterfaceStyleChoice : public vgui2::RadioButton {
public:
    InterfaceStyleChoice(vgui2::Panel* parent, const char* name, const char* text,
        vgui2::ComboBox* choices, int index) : RadioButton(parent, name, text), m_choices(choices), m_index(index) {
        KeyValues* settings = new KeyValues("InterfaceStyleChoice");
        settings->SetInt("tabPosition", UIStyleTabPosition);
        settings->SetInt("SubTabPosition", index);
        ApplySettings(settings);
        settings->deleteThis();
        SetVisible(false);
    }

    void SetSelected(bool selected) override {
        RadioButton::SetSelected(selected);
        if (selected) {
            m_choices->ActivateItem(m_choices->GetMenu()->GetMenuID(m_index));
        }
    }

private:
    vgui2::ComboBox* m_choices;
    int m_index;
};

class InterfaceNotice : public vgui2::Label {
public:
    InterfaceNotice(vgui2::Panel* parent, const char* name, const char* text)
        : vgui2::Label(parent, name, text) {
        // Label exposes wrapping through resource settings rather than a public setter.
        KeyValues* settings = new KeyValues("InterfaceNotice", "wrap", 1);
        ApplySettings(settings);
        settings->deleteThis();
        SetContentAlignment(vgui2::Label::a_northwest);
        SetTextInset(0, 0);
        SetTabPosition(0);
    }
};

int LayoutNotice(vgui2::Label* label, int inset, int top, int width, int minimumHeight) {
    label->SetBounds(inset, top, width, minimumHeight);
    label->GetTextImage()->SetSize(width, minimumHeight);
    int contentWidth = 0;
    int contentHeight = 0;
    // GetContentSize initializes the label font; measure wrapped text rather than the previous image height.
    label->GetContentSize(contentWidth, contentHeight);
    label->GetTextImage()->GetContentSize(contentWidth, contentHeight);
    const int height = (std::max)(minimumHeight, contentHeight);
    label->SetTall(height);
    return height;
}

} // namespace

COptionsSubInterface::COptionsSubInterface(vgui2::Panel* parent)
    : vgui2::PropertyPage(parent, "Interface", true) {
    m_languageLabel = new vgui2::Label(this, "LanguageLabel", "#CSEInterface_Language");
    m_languageLabel->SetTabPosition(0);
    m_languageCombo = new vgui2::ComboBox(this, "Language", VisibleLanguageRows, false);
    m_languageCombo->SetTabPosition(LanguageTabPosition);
    m_languageCombo->AddActionSignalTarget(this);
    m_languageLabel->SetAssociatedControl(m_languageCombo);

    KeyValues* automatic = new KeyValues("Language", LanguageItemKey, "");
    m_languageItemIds.push_back(m_languageCombo->AddItem("#CSEInterface_Automatic", automatic));
    automatic->deleteThis();
    for (const auto& language : cse::interface_language::BundledLanguages) {
        KeyValues* item = new KeyValues("Language", LanguageItemKey, language.id);
        m_languageItemIds.push_back(m_languageCombo->AddItem(language.nativeName, item));
        item->deleteThis();
    }

    m_saveFailed = new InterfaceNotice(this, "SaveFailed", "#CSEInterface_SaveFailed");
    m_launchOverride = new InterfaceNotice(this, "LaunchOverride", "#CSEInterface_LaunchOverride");
    m_uiStyleLabel = new vgui2::Label(this, "UIStyleLabel", "#CSEInterface_Style");
    m_uiStyleLabel->SetTabPosition(0);
    m_uiStyleCombo = new vgui2::ComboBox(this, "UIStyle", UIStyleRows, false);
    m_uiStyleCombo->SetTabPosition(UIStyleTabPosition);
    m_uiStyleCombo->AddActionSignalTarget(this);
    m_uiStyleLabel->SetAssociatedControl(m_uiStyleCombo);
    KeyValues* original = new KeyValues("UIStyle", UIStyleItemKey, cse::ui::OriginalVGuiStyle);
    m_uiStyleItemIds.push_back(m_uiStyleCombo->AddItem("#CSEInterface_StyleOriginal", original));
    original->deleteThis();
    KeyValues* smoked = new KeyValues("UIStyle", UIStyleItemKey, cse::ui::SmokedTacticalGlassVGuiStyle);
    m_uiStyleItemIds.push_back(m_uiStyleCombo->AddItem("#CSEInterface_StyleSmokedTacticalGlass", smoked));
    smoked->deleteThis();
    m_originalStyle = new InterfaceStyleChoice(this, "OriginalStyle", "#CSEInterface_StyleOriginal",
        m_uiStyleCombo, cse::ui::OriginalVGuiStyle);
    m_smokedStyle = new InterfaceStyleChoice(this, "SmokedStyle", "#CSEInterface_StyleSmokedTacticalGlass",
        m_uiStyleCombo, cse::ui::SmokedTacticalGlassVGuiStyle);
    m_radarSettings = new vgui2::Button(this, "RadarSettings", "#GameUI_HudRadarSettings");
    m_radarSettings->SetCommand("RadarSettings");
    m_radarSettings->AddActionSignalTarget(this);
    m_radarSettings->SetTabPosition(RadarTabPosition);
    // The shared GameUI is also loaded by Half-Life, which has no advanced radar or chat window.
    m_radarSettings->SetEnabled(engine->pfnGetCvarPointer
        && engine->pfnGetCvarPointer(const_cast<char*>("hud_radar_mode")) != nullptr);
    m_chatWindow = new CCvarToggleCheckButton(this, "ChatWindow", "#CSEInterface_ChatWindow", ChatWindowCvar);
    m_chatWindow->SetTabPosition(ChatWindowTabPosition);
    m_chatWindow->AddActionSignalTarget(this);
    m_chatWindow->SetEnabled(engine->pfnGetCvarPointer
        && engine->pfnGetCvarPointer(const_cast<char*>(ChatWindowCvar)) != nullptr);
    static_assert(std::size(KillfeedSettings) == KillfeedSettingCount);
    for (int index = 0; index < KillfeedSettingCount; ++index) {
        const KillfeedSetting& setting = KillfeedSettings[index];
        const std::string name = std::string("Killfeed") + std::to_string(index);
        m_killfeedLabels[index] = new vgui2::Label(this, (name + "Label").c_str(), setting.label);
        m_killfeedSliders[index] = new vgui2::Slider(this, (name + "Slider").c_str());
        m_killfeedSliders[index]->SetRange(setting.minimum, setting.maximum);
        m_killfeedSliders[index]->SetTabPosition(KillfeedTabPosition + index);
        m_killfeedSliders[index]->AddActionSignalTarget(this);
        m_killfeedLabels[index]->SetAssociatedControl(m_killfeedSliders[index]);
        m_killfeedValues[index] = new vgui2::Label(this, (name + "Value").c_str(), "");
        m_killfeedValues[index]->SetContentAlignment(vgui2::Label::a_east);
        // Half-Life has the display time but not the row limit, which only the CS HUD registers.
        const bool available = engine->pfnGetCvarPointer
            && engine->pfnGetCvarPointer(const_cast<char*>(setting.cvar)) != nullptr;
        m_killfeedLabels[index]->SetEnabled(available);
        m_killfeedSliders[index]->SetEnabled(available);
        m_killfeedValues[index]->SetEnabled(available);
    }
    m_nightVisionLabel = new vgui2::Label(this, "NightVisionLabel", "#CSEInterface_NightVision");
    m_nightVisionLabel->SetTabPosition(0);
    m_nightVisionCombo = new vgui2::ComboBox(this, "NightVision", NightVisionRows, false);
    m_nightVisionCombo->SetTabPosition(NightVisionTabPosition);
    m_nightVisionCombo->AddActionSignalTarget(this);
    m_nightVisionLabel->SetAssociatedControl(m_nightVisionCombo);
    for (const NightVisionChoice& choice : NightVisionChoices) {
        KeyValues* item = new KeyValues("NightVision", NightVisionItemKey, static_cast<int>(choice.style));
        m_nightVisionItemIds.push_back(m_nightVisionCombo->AddItem(choice.label, item));
        item->deleteThis();
    }
    // Only the CS client registers cl_nvgstyle; Half-Life shows the row disabled, like the chat window.
    const bool nightVisionAvailable = engine->pfnGetCvarPointer
        && engine->pfnGetCvarPointer(const_cast<char*>(cse::nightvision::StyleCvar)) != nullptr;
    m_nightVisionLabel->SetEnabled(nightVisionAvailable);
    m_nightVisionCombo->SetEnabled(nightVisionAvailable);
    // The engine registers cl_smoothinterp for every game; an older engine without it shows the row disabled.
    m_smoothInterpolation = new CCvarToggleCheckButton(this, "SmoothInterpolation",
        "#CSEInterface_SmoothInterpolation", SmoothInterpolationCvar);
    m_smoothInterpolation->SetTabPosition(SmoothInterpolationTabPosition);
    m_smoothInterpolation->AddActionSignalTarget(this);
    m_smoothInterpolation->SetEnabled(engine->pfnGetCvarPointer
        && engine->pfnGetCvarPointer(const_cast<char*>(SmoothInterpolationCvar)) != nullptr);
    static_assert(std::size(MatchHudSettings) == std::tuple_size_v<decltype(m_matchHud)>);
    for (std::size_t index = 0; index < m_matchHud.size(); ++index) {
        const MatchHudSetting& setting = MatchHudSettings[index];
        m_matchHud[index] = new CCvarToggleCheckButton(this, setting.name, setting.label, setting.cvar);
        m_matchHud[index]->SetTabPosition(MatchHudTabPosition + static_cast<int>(index));
        m_matchHud[index]->AddActionSignalTarget(this);
        m_matchHud[index]->SetEnabled(engine->pfnGetCvarPointer
            && engine->pfnGetCvarPointer(const_cast<char*>(setting.cvar)) != nullptr);
    }
    m_saveFailed->SetVisible(false);
    OnResetData();
}

void COptionsSubInterface::UpdateKillfeedValues() {
    for (int index = 0; index < KillfeedSettingCount; ++index) {
        wchar_t number[16]{};
        std::swprintf(number, std::size(number), L"%d", m_killfeedSliders[index]->GetValue());
        const char* unitFormat = KillfeedSettings[index].unitFormat;
        wchar_t* format = unitFormat ? vgui2::localize()->Find(unitFormat) : nullptr;
        if (!format) {
            m_killfeedValues[index]->SetText(number);
            continue;
        }
        wchar_t text[32]{};
        vgui2::localize()->ConstructString(text, sizeof(text), format, 1, number);
        m_killfeedValues[index]->SetText(text);
    }
}

void COptionsSubInterface::OnSliderMoved() {
    UpdateKillfeedValues();
    for (int index = 0; index < KillfeedSettingCount; ++index) {
        if (m_killfeedSliders[index]->GetValue() != m_killfeedApplied[index]) {
            PostActionSignal(new KeyValues("ApplyButtonEnable"));
            return;
        }
    }
}

std::string COptionsSubInterface::GetSelectedLanguage() const {
    KeyValues* item = m_languageCombo->GetActiveItemUserData();
    return item ? item->GetString(LanguageItemKey, "") : "";
}

int COptionsSubInterface::GetSelectedUIStyle() const {
    KeyValues* item = m_uiStyleCombo->GetActiveItemUserData();
    return item ? item->GetInt(UIStyleItemKey, cse::ui::SmokedTacticalGlassVGuiStyle)
        : cse::ui::SmokedTacticalGlassVGuiStyle;
}

int COptionsSubInterface::GetSelectedNightVision() const {
    KeyValues* item = m_nightVisionCombo->GetActiveItemUserData();
    return item ? item->GetInt(NightVisionItemKey, ClassicNightVision) : ClassicNightVision;
}

void COptionsSubInterface::OnApplyChanges() {
    const int selected = GetSelectedUIStyle();
    if (selected != m_originalUIStyle) {
        engine->Cvar_SetValue(const_cast<char*>(cse::ui::VGuiStyleCvar), static_cast<float>(selected));
        m_originalUIStyle = selected;
    }
    if (m_chatWindow->IsEnabled() && m_chatWindow->HasBeenModified()) {
        m_chatWindow->ApplyChanges();
    }
    if (m_smoothInterpolation->IsEnabled() && m_smoothInterpolation->HasBeenModified()) {
        m_smoothInterpolation->ApplyChanges();
    }
    for (CCvarToggleCheckButton* toggle : m_matchHud) {
        if (toggle->IsEnabled() && toggle->HasBeenModified()) {
            toggle->ApplyChanges();
        }
    }
    for (int index = 0; index < KillfeedSettingCount; ++index) {
        const int value = m_killfeedSliders[index]->GetValue();
        if (m_killfeedSliders[index]->IsEnabled() && value != m_killfeedApplied[index]) {
            engine->Cvar_SetValue(const_cast<char*>(KillfeedSettings[index].cvar), static_cast<float>(value));
            m_killfeedApplied[index] = value;
        }
    }
    const int nightVision = GetSelectedNightVision();
    if (m_nightVisionCombo->IsEnabled() && nightVision != m_originalNightVision) {
        engine->Cvar_SetValue(const_cast<char*>(cse::nightvision::StyleCvar), static_cast<float>(nightVision));
        m_originalNightVision = nightVision;
    }
}

void COptionsSubInterface::OnControlModified() {
    PostActionSignal(new KeyValues("ApplyButtonEnable"));
}

void COptionsSubInterface::OnResetData() {
    const auto* localization = cse::localization::ControlsEngine();
    m_originalLanguage = localization ? localization->Preference() : cse::interface_language::ReadSavedPreference();
    m_languageRequest = cse::localization::InvalidRequest;
    vgui2::ISystem* system = vgui2::system();
    m_originalUIStyle = engine->pfnGetCvarFloat(const_cast<char*>(cse::ui::VGuiStyleCvar)) > 0.0f
        ? cse::ui::SmokedTacticalGlassVGuiStyle : cse::ui::OriginalVGuiStyle;
    for (const int itemId : m_uiStyleItemIds) {
        KeyValues* item = m_uiStyleCombo->GetItemUserData(itemId);
        if (item && item->GetInt(UIStyleItemKey) == m_originalUIStyle) {
            m_uiStyleCombo->ActivateItem(itemId);
            break;
        }
    }

    for (const int itemId : m_languageItemIds) {
        KeyValues* item = m_languageCombo->GetItemUserData(itemId);
        if (item && m_originalLanguage == item->GetString(LanguageItemKey, "")) {
            m_languageCombo->ActivateItem(itemId);
            break;
        }
    }
    m_chatWindow->Reset();
    m_smoothInterpolation->Reset();
    for (CCvarToggleCheckButton* toggle : m_matchHud) {
        toggle->Reset();
    }
    for (int index = 0; index < KillfeedSettingCount; ++index) {
        const float value = engine->pfnGetCvarFloat(const_cast<char*>(KillfeedSettings[index].cvar));
        // SetValue clamps into the slider range, the same way the HUD clamps the cvar.
        m_killfeedSliders[index]->SetValue(static_cast<int>(std::lround(value)), false);
        m_killfeedApplied[index] = m_killfeedSliders[index]->GetValue();
    }
    UpdateKillfeedValues();
    m_originalNightVision = static_cast<int>(cse::nightvision::StyleFromCvar(
        engine->pfnGetCvarFloat(const_cast<char*>(cse::nightvision::StyleCvar))));
    for (const int itemId : m_nightVisionItemIds) {
        KeyValues* item = m_nightVisionCombo->GetItemUserData(itemId);
        if (item && item->GetInt(NightVisionItemKey, ClassicNightVision) == m_originalNightVision) {
            m_nightVisionCombo->ActivateItem(itemId);
            break;
        }
    }
    m_saveFailed->SetVisible(false);
    m_launchOverride->SetVisible(system && system->CommandLineParamExists("-language"));
    InvalidateLayout(false, false);
}

void COptionsSubInterface::OnTextChanged() {
    m_saveFailed->SetVisible(false);
    // ComboBox reset notifications are queued, so compare stable item data at delivery time.
    if (GetSelectedLanguage() != m_originalLanguage || GetSelectedUIStyle() != m_originalUIStyle
        || GetSelectedNightVision() != m_originalNightVision) {
        PostActionSignal(new KeyValues("ApplyButtonEnable"));
    }
}

bool COptionsSubInterface::HasLanguageChange() const {
    return GetSelectedLanguage() != m_originalLanguage;
}

bool COptionsSubInterface::ApplyLanguage() {
    if (IsLanguagePending()) {
        return true;
    }
    const std::string selected = GetSelectedLanguage();
    if (selected == m_originalLanguage) {
        return true;
    }
    const auto* localization = cse::localization::ControlsEngine();
    m_languageRequest = localization ? localization->RequestLanguage(selected.c_str(), true)
        : cse::localization::InvalidRequest;
    const bool accepted = IsLanguagePending();
    m_saveFailed->SetVisible(!accepted);
    InvalidateLayout(false, false);
    return accepted;
}

bool COptionsSubInterface::IsLanguagePending() const {
    return m_languageRequest != cse::localization::InvalidRequest;
}

bool COptionsSubInterface::CompleteLanguageRequest(bool& applied) {
    if (!IsLanguagePending()) {
        return false;
    }
    const auto* localization = cse::localization::ControlsEngine();
    cse::localization::RequestResult result{sizeof(result), cse::localization::RequestState::Failed, 0};
    const bool found = localization && localization->GetRequestResult(m_languageRequest, &result);
    if (found && result.state == cse::localization::RequestState::Pending) {
        return false;
    }
    m_languageRequest = cse::localization::InvalidRequest;
    applied = found && result.state == cse::localization::RequestState::Applied;
    if (applied) {
        m_originalLanguage = localization->Preference();
    }
    m_saveFailed->SetVisible(!applied);
    InvalidateLayout(false, false);
    return true;
}

void COptionsSubInterface::OnCommand(const char* command) {
    if (std::string(command) == "RadarSettings") {
        if (m_radarSettings->IsEnabled()) {
            auto* dialog = new CHudRadarDialog(this);
            dialog->DoModal();
        }
        return;
    }
    BaseClass::OnCommand(command);
}

void COptionsSubInterface::PerformLayout() {
    BaseClass::PerformLayout();
    const bool smoked = cse::ui::ControlsSmokedGlass();
    m_uiStyleCombo->SetVisible(!smoked);
    m_originalStyle->SetVisible(smoked);
    m_smokedStyle->SetVisible(smoked);
    if (smoked) {
        using vgui2::smoked::Pixels;
        constexpr int SmokedContentInset = 12;
        const int inset = Pixels(SmokedContentInset);
        const int gap = Pixels(cse::ui::ContentGap);
        const int width = (std::max)(0, GetWide() - inset - inset);
        const int rowHeight = Pixels(cse::ui::ControlHeight);
        int contentWidth = 0;
        int contentHeight = 0;
        m_uiStyleLabel->GetContentSize(contentWidth, contentHeight);
        const int labelWidth = (std::min)(width * 2 / 5, (std::max)(width / 3, contentWidth + gap));
        const int fieldX = inset + labelWidth + gap;
        const int fieldWidth = (std::max)(0, width - labelWidth - gap);
        int top = inset;
        m_languageLabel->SetBounds(inset, top, labelWidth, rowHeight);
        m_languageCombo->SetBounds(fieldX, top, fieldWidth, rowHeight);
        top += rowHeight + gap;
        for (vgui2::Label* notice : {m_launchOverride, m_saveFailed}) {
            if (notice->IsVisible()) {
                notice->SetFgColor(vgui2::smoked::ColorOf(cse::ui::SecondaryText));
                constexpr int NoticeMinimumHeight = 24;
                top += LayoutNotice(notice, inset, top, width, Pixels(NoticeMinimumHeight)) + gap;
            }
        }
        m_uiStyleLabel->SetBounds(inset, top, labelWidth, rowHeight);
        // The hidden combo remains the single selection owner for both presentations.
        m_originalStyle->Button::SetSelected(GetSelectedUIStyle() == cse::ui::OriginalVGuiStyle);
        m_smokedStyle->Button::SetSelected(GetSelectedUIStyle() == cse::ui::SmokedTacticalGlassVGuiStyle);
        m_originalStyle->GetContentSize(contentWidth, contentHeight);
        m_originalStyle->SetFont(vgui2::smoked::TextFont(m_originalStyle,
            vgui2::scheme()->GetIScheme(GetScheme()), m_originalStyle->GetFont()));
        wchar_t originalText[256]{};
        m_originalStyle->GetText(originalText, 256);
        vgui2::surface()->GetTextSize(m_originalStyle->GetFont(), originalText, contentWidth, contentHeight);
        contentWidth += Pixels(cse::ui::RadioDiameter + cse::ui::RadioTextGap);
        const int originalWidth = (std::min)(fieldWidth, contentWidth + gap);
        m_originalStyle->SetBounds(fieldX, top, originalWidth, rowHeight);
        m_smokedStyle->GetContentSize(contentWidth, contentHeight);
        m_smokedStyle->SetFont(vgui2::smoked::TextFont(m_smokedStyle,
            vgui2::scheme()->GetIScheme(GetScheme()), m_smokedStyle->GetFont()));
        wchar_t smokedText[256]{};
        m_smokedStyle->GetText(smokedText, 256);
        vgui2::surface()->GetTextSize(m_smokedStyle->GetFont(), smokedText, contentWidth, contentHeight);
        contentWidth += Pixels(cse::ui::RadioDiameter + cse::ui::RadioTextGap);
        const bool stacked = originalWidth + gap + contentWidth > fieldWidth;
        m_smokedStyle->SetBounds(stacked ? fieldX : fieldX + originalWidth + gap,
            stacked ? top + rowHeight : top,
            stacked ? fieldWidth : (std::max)(0, fieldWidth - originalWidth - gap), rowHeight);
        const int radarTop = top + (stacked ? rowHeight * 2 : rowHeight) + gap;
        m_radarSettings->SetBounds(fieldX, radarTop, fieldWidth, rowHeight);
        const int chatTop = radarTop + rowHeight + gap;
        m_chatWindow->SetBounds(fieldX, chatTop, fieldWidth, rowHeight);
        constexpr int KillfeedValueWidth = 56;
        const int valueWidth = Pixels(KillfeedValueWidth);
        const int sliderWidth = (std::max)(0, fieldWidth - valueWidth - gap);
        for (int index = 0; index < KillfeedSettingCount; ++index) {
            const int rowTop = chatTop + (rowHeight + gap) * (index + 1);
            m_killfeedLabels[index]->SetBounds(inset, rowTop, labelWidth, rowHeight);
            m_killfeedSliders[index]->SetBounds(fieldX, rowTop, sliderWidth, rowHeight);
            m_killfeedValues[index]->SetBounds(fieldX + sliderWidth + gap, rowTop, valueWidth, rowHeight);
        }
        const int nightVisionTop = chatTop + (rowHeight + gap) * (KillfeedSettingCount + 1);
        m_nightVisionLabel->SetBounds(inset, nightVisionTop, labelWidth, rowHeight);
        m_nightVisionCombo->SetBounds(fieldX, nightVisionTop, fieldWidth, rowHeight);
        const int smoothTop = nightVisionTop + rowHeight + gap;
        m_smoothInterpolation->SetBounds(fieldX, smoothTop, fieldWidth, rowHeight);
        LayoutMatchHud(fieldX, smoothTop + rowHeight + gap, fieldWidth, rowHeight, gap);
        return;
    }
    const int inset = GetProportionalScaledValue(ContentInset);
    const int width = (std::max)(0, GetWide() - inset - inset);
    const int comboHeight = GetProportionalScaledValue(LanguageComboHeight);
    const int controlGap = GetProportionalScaledValue(ControlGap);
    const int noticeGap = GetProportionalScaledValue(NoticeGap);
    const int minimumNoticeHeight = GetProportionalScaledValue(MinimumNoticeHeight);
    // The classic dialog keeps its original height, so each setting shares one row with its label, leaving room for
    // both notices below the language row.
    const int labelWidth = width * 2 / 5;
    const int fieldX = inset + labelWidth + controlGap;
    const int fieldWidth = (std::max)(0, width - labelWidth - controlGap);
    int top = inset;
    m_languageLabel->SetBounds(inset, top, labelWidth, comboHeight);
    m_languageCombo->SetBounds(fieldX, top, fieldWidth, comboHeight);
    top += comboHeight + noticeGap;
    if (m_launchOverride->IsVisible()) {
        top += LayoutNotice(m_launchOverride, inset, top, width, minimumNoticeHeight) + noticeGap;
    }
    if (m_saveFailed->IsVisible()) {
        top += LayoutNotice(m_saveFailed, inset, top, width, minimumNoticeHeight) + noticeGap;
    }
    m_uiStyleLabel->SetBounds(inset, top, labelWidth, comboHeight);
    m_uiStyleCombo->SetBounds(fieldX, top, fieldWidth, comboHeight);
    top += comboHeight + noticeGap;
    m_radarSettings->SetBounds(inset, top, width, comboHeight);
    top += comboHeight + controlGap;
    m_chatWindow->SetBounds(inset, top, width, comboHeight);
    top += comboHeight + noticeGap;
    // Each killfeed field splits into a slider and its value.
    constexpr int KillfeedValueWidth = 56;
    const int valueWidth = GetProportionalScaledValue(KillfeedValueWidth);
    const int sliderWidth = (std::max)(0, fieldWidth - valueWidth - controlGap);
    for (int index = 0; index < KillfeedSettingCount; ++index) {
        m_killfeedLabels[index]->SetBounds(inset, top, labelWidth, comboHeight);
        m_killfeedSliders[index]->SetBounds(fieldX, top, sliderWidth, comboHeight);
        m_killfeedValues[index]->SetBounds(fieldX + sliderWidth + controlGap, top, valueWidth, comboHeight);
        top += comboHeight + controlGap;
    }
    m_nightVisionLabel->SetBounds(inset, top, labelWidth, comboHeight);
    m_nightVisionCombo->SetBounds(fieldX, top, fieldWidth, comboHeight);
    top += comboHeight + controlGap;
    m_smoothInterpolation->SetBounds(inset, top, width, comboHeight);
    top += comboHeight + controlGap;
    LayoutMatchHud(inset, top, width, comboHeight, controlGap);
}

void COptionsSubInterface::LayoutMatchHud(int x, int top, int width, int rowHeight, int gap) {
    const int half = (std::max)(0, (width - gap) / 2);
    // Smoked captions keep their full size, so the paired toggles share a row only when both captions fit.
    bool paired = true;
    if (cse::ui::ControlsSmokedGlass()) {
        using vgui2::smoked::Pixels;
        constexpr int CaptionCells = 256;
        constexpr int CaptionPadding = 8;
        for (int index = 0; index < MatchHudPairedSettings; ++index) {
            CCvarToggleCheckButton* toggle = m_matchHud[static_cast<std::size_t>(index)];
            const vgui2::HFont font = vgui2::smoked::TextFont(toggle, vgui2::scheme()->GetIScheme(GetScheme()),
                toggle->GetFont());
            wchar_t caption[CaptionCells]{};
            toggle->GetText(caption, CaptionCells);
            int textWidth = 0;
            int textHeight = 0;
            vgui2::surface()->GetTextSize(font, caption, textWidth, textHeight);
            const int needed = textWidth + Pixels(cse::ui::CheckBoxSize + cse::ui::RadioTextGap + CaptionPadding) +
                toggle->GetProportionalScaledValue(ButtonTextInset);
            paired = paired && needed <= half;
        }
    }
    if (!paired) {
        for (CCvarToggleCheckButton* toggle : m_matchHud) {
            toggle->SetBounds(x, top, width, rowHeight);
            top += rowHeight + gap;
        }
        return;
    }
    for (int index = 0; index < MatchHudPairedSettings; ++index) {
        m_matchHud[static_cast<std::size_t>(index)]->SetBounds(x + index * (half + gap), top, half, rowHeight);
    }
    for (std::size_t index = MatchHudPairedSettings; index < m_matchHud.size(); ++index) {
        top += rowHeight + gap;
        m_matchHud[index]->SetBounds(x, top, width, rowHeight);
    }
}
