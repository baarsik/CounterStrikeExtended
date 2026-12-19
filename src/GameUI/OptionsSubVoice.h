//========= Copyright © 1996-2001, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#pragma once

#include "AudioDeviceChoice.h"
#include "OptionsFormPage.h"
#include "ivoicetweak.h"

#include <string>

class CCvarSlider;
class CCvarToggleCheckButton;

namespace vgui2
{
class Button;
class CheckButton;
class ComboBox;
class ImagePanel;
class Label;
class Slider;
}

// Voice chat: whether it is on, how loud other players are, and the microphone with its volume, boost and test.
class COptionsSubVoice : public COptionsFormPage
{
    DECLARE_CLASS_SIMPLE(COptionsSubVoice, COptionsFormPage);

public:
    COptionsSubVoice(vgui2::Panel* parent);
    ~COptionsSubVoice() override;

    void OnResetData() override;
    void OnApplyChanges() override;
    void OnCommand(const char* command) override;
    void OnThink() override;
    void OnPageShow() override;
    void PerformLayout() override;
    void Paint() override;
    void ApplySchemeSettings(vgui2::IScheme* scheme) override;

    MESSAGE_FUNC(OnPageHide, "PageHide");
    MESSAGE_FUNC_INT(OnSliderMoved, "SliderMoved", position);
    MESSAGE_FUNC_INT(OnCheckButtonChecked, "CheckButtonChecked", state);
    MESSAGE_FUNC(OnControlModified, "ControlModified");
    MESSAGE_FUNC_PTR(OnTextChanged, "TextChanged", panel);

    void UseCurrentVoiceParameters();
    void StartTestMicrophone();
    void ResetVoiceParameters();
    void EndTestMicrophone();

private:
    void UpdateDeviceRows();
    void UpdateValues();
    void SetControlsEnabled(bool enabled);

    IVoiceTweak* m_pVoiceTweak; // Engine voice tweak API.
    vgui2::ComboBox* m_pDeviceCombo;
    vgui2::Label* m_pSteamDeviceNote;
    vgui2::Label* m_pDeviceMissingNote;
    CAudioDeviceChoice m_devices;
    std::string m_startDevice;
    vgui2::CheckButton* m_pMicBoost;
    vgui2::ImagePanel* m_pMicMeter;
    vgui2::ImagePanel* m_pMicMeter2;
    vgui2::Button* m_pTestMicrophoneButton;
    vgui2::Slider* m_pMicrophoneVolume;
    vgui2::Label* m_pMicrophoneValue;
    CCvarSlider* m_pReceiveVolume;
    vgui2::Label* m_pReceiveValue;
    CCvarToggleCheckButton* m_pVoiceEnableCheckButton;
    int m_nMicVolumeValue = 0;
    bool m_bMicBoostSelected = false;
    float m_fReceiveVolume = 0.0f;
    int m_nReceiveSliderValue = 0;
    bool m_bVoiceOn = false;
    // The meter level as a fraction of full scale.
    float m_micLevel = 0.0f;
};
