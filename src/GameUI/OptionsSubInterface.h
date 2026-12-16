#pragma once

#include "PropertyPage.h"
#include "localization_service.h"

#include <array>
#include <string>
#include <vector>

namespace vgui2 {
class Button;
class ComboBox;
class Label;
class RadioButton;
class Slider;
}

class CCvarToggleCheckButton;

class COptionsSubInterface : public vgui2::PropertyPage {
    DECLARE_CLASS_SIMPLE_NAMED(COptionsSubInterface, vgui2::PropertyPage, "PropertyPage");

public:
    explicit COptionsSubInterface(vgui2::Panel* parent);

    bool ApplyLanguage();
    bool HasLanguageChange() const;
    bool IsLanguagePending() const;
    bool CompleteLanguageRequest(bool& applied);

protected:
    void OnResetData() override;
    void OnApplyChanges() override;
    void PerformLayout() override;
    void LayoutMatchHud(int x, int top, int width, int rowHeight, int gap);
    MESSAGE_FUNC(OnTextChanged, "TextChanged");
    MESSAGE_FUNC(OnControlModified, "ControlModified");
    MESSAGE_FUNC(OnSliderMoved, "SliderMoved");
    void OnCommand(const char* command) override;

private:
    std::string GetSelectedLanguage() const;
    int GetSelectedUIStyle() const;
    int GetSelectedNightVision() const;
    void UpdateKillfeedValues();

    static constexpr int KillfeedSettingCount = 2;

    vgui2::Button* m_radarSettings;
    CCvarToggleCheckButton* m_chatWindow;
    CCvarToggleCheckButton* m_smoothInterpolation;
    // The CS match bar, its bomb timer and server HUD elements; Half-Life shows them disabled.
    std::array<CCvarToggleCheckButton*, 3> m_matchHud{};
    vgui2::ComboBox* m_languageCombo;
    vgui2::Label* m_languageLabel;
    vgui2::Label* m_saveFailed;
    vgui2::Label* m_launchOverride;
    vgui2::ComboBox* m_uiStyleCombo;
    vgui2::Label* m_uiStyleLabel;
    vgui2::RadioButton* m_originalStyle;
    vgui2::RadioButton* m_smokedStyle;
    std::array<vgui2::Label*, KillfeedSettingCount> m_killfeedLabels{};
    std::array<vgui2::Slider*, KillfeedSettingCount> m_killfeedSliders{};
    std::array<vgui2::Label*, KillfeedSettingCount> m_killfeedValues{};
    // Slider positions when the page was last reset or applied; only a moved slider writes its cvar.
    std::array<int, KillfeedSettingCount> m_killfeedApplied{};
    vgui2::Label* m_nightVisionLabel;
    vgui2::ComboBox* m_nightVisionCombo;
    std::vector<int> m_nightVisionItemIds;
    // cl_nvgstyle as a Style value when the page was last reset or applied; only a changed selection writes it.
    int m_originalNightVision = 0;
    int m_originalUIStyle = 0;
    std::vector<int> m_languageItemIds;
    std::vector<int> m_uiStyleItemIds;
    std::string m_originalLanguage;
    std::uint64_t m_languageRequest = cse::localization::InvalidRequest;
};
