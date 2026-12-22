//========= Copyright © 1996-2003, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
//=============================================================================

#include "OptionsSubAudio.h"
#include "ObsoleteSoundCredit.h"
#include "CvarSlider.h"
#include "LabeledCommandComboBox.h"
#include "GameUI_Interface.h"
#include "ModInfo.h"
#include "../common/command_safe_text.h"

#include "ComboBox.h"
#include "Label.h"
#include "vgui/KeyValues.h"
#include "wrect.h"
#include "cl_dll.h"

#include <cwchar>
#include <iterator>

namespace {

// The engine's mixer quality cvar: 0 keeps the original mixer, 1 and above select the filtered one.
constexpr char MixQualityCvar[] = "snd_mixquality";
constexpr float HighMixQuality = 1.0f;
constexpr int MixQualityHighRow = 0;
constexpr int MixQualityClassicRow = 1;
constexpr char DeviceCvar[] = "snd_device";
constexpr int VisibleDeviceRows = 8;

// The sliders run in hundredths of the cvar, so their value reads directly as a percentage.
void ShowPercent(vgui2::Label* label, int hundredths) {
    wchar_t text[16]{};
    std::swprintf(text, std::size(text), L"%d%%", hundredths);
    label->SetText(text);
}

const char* CvarString(const char* name) {
    const char* value = engine->pfnGetCvarString ? engine->pfnGetCvarString(const_cast<char*>(name)) : nullptr;
    return value ? value : "";
}

} // namespace

COptionsSubAudio::COptionsSubAudio(vgui2::Panel* parent)
    : BaseClass(parent, nullptr),
      m_pDeviceCombo(new vgui2::ComboBox(this, "OutputDevice", VisibleDeviceRows, false)),
      m_devices(m_pDeviceCombo, false) {
    m_pSFXSlider = new CCvarSlider(this, "SFX Slider", "#GameUI_SoundEffectVolume", 0.0f, 2.0f, "volume", false);
    m_pHEVSlider = new CCvarSlider(this, "Suit Slider", "#GameUI_HEVSuitVolume", 0.0f, 2.0f, "suitvolume", false);
    m_pMP3Slider = new CCvarSlider(this, "MP3 Volume", "#CSEAudio_MusicVolume", 0.0f, 1.0f, "mp3volume", false);
    for (CCvarSlider* slider : {m_pSFXSlider, m_pHEVSlider, m_pMP3Slider}) {
        // The value is shown next to the slider instead of the range under it.
        slider->SetTickCaptions("", "");
    }
    m_pSFXValue = CreateValueLabel("SFXValue");
    m_pHEVValue = CreateValueLabel("SuitValue");
    m_pMP3Value = CreateValueLabel("MP3Value");
    m_pSoundQualityCombo = new CLabeledCommandComboBox(this, "Sound Quality");
    m_pSoundQualityCombo->AddItem("#GameUI_High", "hisound 1");
    m_pSoundQualityCombo->AddItem("#GameUI_Low", "hisound 0");
    m_pSoundQualityCombo->SetInitialItem(engine->pfnGetCvarFloat(const_cast<char*>("hisound")) == 0.0f ? 1 : 0);
    m_pMixQualityCombo = new CLabeledCommandComboBox(this, "Mix Quality");
    m_pMixQualityCombo->AddItem("#CSEAudio_MixQualityHigh", "snd_mixquality 1");
    m_pMixQualityCombo->AddItem("#CSEAudio_MixQualityClassic", "snd_mixquality 0");
    m_pMixQualityCombo->SetInitialItem(engine->pfnGetCvarFloat(const_cast<char*>(MixQualityCvar)) >= HighMixQuality ?
        MixQualityHighRow : MixQualityClassicRow);
    // The stock resource still defines the retired Miles credit; this control keeps consuming its settings.
    new cse::gameui::ObsoleteSoundCredit(this, "MilesAudioLabel");

    AddSection("OutputSection", "#CSEAudio_SectionOutput");
    AddRow("#CSEAudio_OutputDevice", m_pDeviceCombo);
    m_pDeviceMissingNote = AddNote("DeviceMissingNote", "#CSEAudio_DeviceMissing");
    AddSection("VolumeSection", "#CSEAudio_SectionVolume");
    AddRow("#GameUI_SoundEffectVolume", m_pSFXSlider, m_pSFXValue);
    AddRow("#GameUI_HEVSuitVolume", m_pHEVSlider, m_pHEVValue);
    AddRow("#CSEAudio_MusicVolume", m_pMP3Slider, m_pMP3Value);
    AddSection("QualitySection", "#CSEAudio_SectionQuality");
    AddRow("#GameUI_SoundQuality", m_pSoundQualityCombo);
    AddRow("#CSEAudio_MixQuality", m_pMixQualityCombo);
    AddNote("MixQualityNote", "#CSEAudio_MixQualityNote");

    for (vgui2::Panel* control : std::initializer_list<vgui2::Panel*>{m_pDeviceCombo, m_pSFXSlider, m_pHEVSlider,
             m_pMP3Slider, m_pSoundQualityCombo, m_pMixQualityCombo}) {
        control->AddActionSignalTarget(this);
    }
    // The HEV suit only speaks in Half-Life's single-player game.
    SetRowShown(m_pHEVSlider, !ModInfo()->IsMultiplayerOnly());

    OnResetData();
}

COptionsSubAudio::~COptionsSubAudio() {
}

void COptionsSubAudio::UpdateValues() {
    // A saved device that is gone plays through the system default until it is connected again.
    SetRowShown(m_pDeviceMissingNote, m_devices.SelectedMissing());
    ShowPercent(m_pSFXValue, m_pSFXSlider->GetValue());
    ShowPercent(m_pHEVValue, m_pHEVSlider->GetValue());
    ShowPercent(m_pMP3Value, m_pMP3Slider->GetValue());
}

void COptionsSubAudio::OnResetData() {
    m_pSFXSlider->Reset();
    m_pHEVSlider->Reset();
    m_pMP3Slider->Reset();
    m_pSoundQualityCombo->Reset();
    m_pMixQualityCombo->Reset();
    m_startDevice = CvarString(DeviceCvar);
    m_devices.Prepare(m_startDevice);
    UpdateValues();
}

// Devices come and go while the game runs, so the list is read again each time the page opens.
void COptionsSubAudio::OnPageShow() {
    m_devices.Prepare(m_devices.Selected());
    BaseClass::OnPageShow();
}

void COptionsSubAudio::OnApplyChanges() {
    m_pSFXSlider->ApplyChanges();
    m_pHEVSlider->ApplyChanges();
    m_pMP3Slider->ApplyChanges();
    m_pSoundQualityCombo->ApplyChanges();
    m_pMixQualityCombo->ApplyChanges();
    const std::string device = m_devices.Selected();
    if (device != m_startDevice) {
        const std::string command = std::string(DeviceCvar) + " \"" + cse::CommandSafeText(device) + "\"\n";
        engine->pfnClientCmd(const_cast<char*>(command.c_str()));
        m_startDevice = device;
    }
}

void COptionsSubAudio::OnControlModified() {
    PostActionSignal(new KeyValues("ApplyButtonEnable"));
}

void COptionsSubAudio::OnTextChanged(vgui2::Panel* panel) {
    if (panel != m_pDeviceCombo) {
        return;
    }
    UpdateValues();
    if (m_devices.Selected() != m_startDevice) {
        OnControlModified();
    }
}

void COptionsSubAudio::OnSliderMoved() {
    UpdateValues();
}
