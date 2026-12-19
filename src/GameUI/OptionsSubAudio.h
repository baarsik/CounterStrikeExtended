//========= Copyright © 1996-2001, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#pragma once

#include "AudioDeviceChoice.h"
#include "OptionsFormPage.h"

#include <string>

class CCvarSlider;
class CLabeledCommandComboBox;

namespace vgui2 {
class ComboBox;
class Label;
}

// The output device, volumes and sound quality. Everything applies without a restart; a new output device takes
// over the sound that is already playing.
class COptionsSubAudio : public COptionsFormPage
{
    DECLARE_CLASS_SIMPLE(COptionsSubAudio, COptionsFormPage);

public:
    COptionsSubAudio(vgui2::Panel* parent);
    ~COptionsSubAudio() override;

protected:
    void OnResetData() override;
    void OnApplyChanges() override;
    void OnPageShow() override;
    MESSAGE_FUNC(OnControlModified, "ControlModified");
    MESSAGE_FUNC_PTR(OnTextChanged, "TextChanged", panel);
    MESSAGE_FUNC(OnSliderMoved, "SliderMoved");

private:
    void UpdateValues();

    vgui2::ComboBox* m_pDeviceCombo;
    vgui2::Label* m_pDeviceMissingNote;
    CAudioDeviceChoice m_devices;
    std::string m_startDevice;
    CCvarSlider* m_pSFXSlider;
    vgui2::Label* m_pSFXValue;
    CCvarSlider* m_pHEVSlider;
    vgui2::Label* m_pHEVValue;
    CCvarSlider* m_pMP3Slider;
    vgui2::Label* m_pMP3Value;
    CLabeledCommandComboBox* m_pSoundQualityCombo;
    CLabeledCommandComboBox* m_pMixQualityCombo;
};
