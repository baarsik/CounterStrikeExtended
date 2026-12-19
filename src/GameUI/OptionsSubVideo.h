//========= Copyright © 1996-2001, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================


#pragma once

#include "OptionsFormPage.h"

#include <cstdint>
#include <string>
#include <vector>

class CCvarSlider;
class CCvarToggleCheckButton;

namespace vgui2
{
class ComboBox;
class Label;
}

// Display, performance and picture settings. Monitor, display mode, resolution and renderer take effect when the
// game restarts; the rest apply at once.
class COptionsSubVideo : public COptionsFormPage
{
    DECLARE_CLASS_SIMPLE(COptionsSubVideo, COptionsFormPage);

public:
    COptionsSubVideo(vgui2::Panel* parent);
    ~COptionsSubVideo() override;
    void OnResetData() override;
    void OnApplyChanges() override;

private:
    static constexpr int kOpenGLRendererRow = 0;
    static constexpr int kMetalRendererRow = 1;
    static constexpr int kFullscreenRow = 0;
    static constexpr int kWindowedRow = 1;

    struct CVidSettings
    {
        int w;
        int h;
        int bpp;
        int windowed;
        char renderer[128];
    };

    struct DisplayInfo {
        std::uint32_t id;
        std::string name;
        // The desktop size, in the same units as the display's modes (points on macOS).
        int nativeWidth;
        int nativeHeight;
        // The panel's size in pixels, which is larger on a high-density display.
        int pixelWidth;
        int pixelHeight;
        int refreshRate;
    };

    CVidSettings m_OrigSettings;
    CVidSettings m_CurrentSettings;

    void GetVidSettings();
    void RevertVidSettings();
    void ApplyVidSettings( bool forceRefresh );
    void SetCurrentRendererComboItem();

    void LoadDisplays();
    const DisplayInfo* SelectedDisplay() const;
    void PrepareResolutionList(int preferredWidth, int preferredHeight);
    void PrepareFrameRateList();
    bool ApplyDisplaySelection(bool restarting);
    void ApplyFrameRateLimit();
    bool SelectedResolution(int& width, int& height) const;
    bool RestartPending() const;
    bool GammaChanged() const;
    void UpdateRows();
    void UpdatePictureValues();

    MESSAGE_FUNC(OnDataChanged, "ControlModified");
    MESSAGE_FUNC_PARAMS(OnButtonChecked, "CheckButtonChecked", data);
    MESSAGE_FUNC_PTR(OnTextChanged, "TextChanged", panel);
    MESSAGE_FUNC(OnSliderMoved, "SliderMoved");

    std::vector<DisplayInfo> m_displays;
    int m_startDisplay = 0;
    int m_startScaling = 0;
    int m_startFrameRate = 0;
    int m_iStartRenderer = kOpenGLRendererRow;

    vgui2::ComboBox* m_pDisplay;
    vgui2::ComboBox* m_pDisplayMode;
    vgui2::ComboBox* m_pMode;
    vgui2::ComboBox* m_pScaling;
    vgui2::Label* m_pScalingNote;
    vgui2::ComboBox* m_pRenderer;
    vgui2::Label* m_pRestartNote;
    CCvarToggleCheckButton* m_pVsync;
    vgui2::ComboBox* m_pFrameRate;
    CCvarToggleCheckButton* m_pLowLatency;
    CCvarToggleCheckButton* m_pShowFrameRate;
    CCvarSlider* m_pBrightnessSlider;
    vgui2::Label* m_pBrightnessValue;
    CCvarSlider* m_pGammaSlider;
    vgui2::Label* m_pGammaValue;
    CCvarToggleCheckButton* m_pWidescreenFOV;
    CCvarToggleCheckButton* m_pTextureFiltering;
    CCvarToggleCheckButton* m_pUseShaders;
};
