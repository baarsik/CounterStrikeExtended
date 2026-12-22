#include "OptionsSubVoice.h"
#include "ObsoleteSoundCredit.h"
#include "CvarSlider.h"
#include "CvarToggleCheckButton.h"
#include "GameUI_Interface.h"
#include "../common/command_safe_text.h"

#include "Button.h"
#include "CheckButton.h"
#include "ComboBox.h"
#include "ImagePanel.h"
#include "Label.h"
#include "Slider.h"
#include "vgui/IScheme.h"
#include "vgui/KeyValues.h"
#include "vgui_controls/Controls.h"
#include "wrect.h"
#include "cl_dll.h"
#include "../vgui2/controls/SmokedGlass.h"

#include <algorithm>
#include <cwchar>
#include <iterator>

#include <string.h>

#ifndef _WIN32
#include <strings.h>
#define stricmp strcasecmp
#endif

namespace {

constexpr char DeviceCvar[] = "voice_device";
// 1 while Steam records the microphone, which then ignores voice_device.
constexpr char SteamCaptureCvar[] = "_voice_steamcapture";
constexpr int VisibleDeviceRows = 8;
// The microphone volume slider runs in percent of the voice tweak control's 0-1 range.
constexpr int MicrophoneVolumePercent = 100;
constexpr float PercentScale = 100.0f;
// GetSpeakingVolume reports a 16-bit sample peak.
constexpr float FullScaleVolume = 32768.0f;
// The stock meter bitmaps: an unlit and a lit bar of 19 segments, 158 x 32 at the 640 x 480 reference.
constexpr char MeterUnlitImage[] = "resource/mic_meter_dead";
constexpr char MeterLitImage[] = "resource/mic_meter_live";
constexpr int MeterWidth = 158;
constexpr int MeterSegments = 19;

void ShowPercent(vgui2::Label* label, int percent) {
    wchar_t text[16]{};
    std::swprintf(text, std::size(text), L"%d%%", percent);
    label->SetText(text);
}

const char* CvarString(const char* name) {
    const char* value = engine->pfnGetCvarString ? engine->pfnGetCvarString(const_cast<char*>(name)) : nullptr;
    return value ? value : "";
}

} // namespace

#ifdef _MSC_VER
#pragma warning( suppress: 26495 )
#endif
COptionsSubVoice::COptionsSubVoice(vgui2::Panel* parent)
    : BaseClass(parent, nullptr),
      m_pDeviceCombo(new vgui2::ComboBox(this, "Microphone", VisibleDeviceRows, false)),
      m_devices(m_pDeviceCombo, true) {
    m_pVoiceTweak = engine->pVoiceTweak;
    m_pVoiceEnableCheckButton = new CCvarToggleCheckButton(this, "voice_modenable", "#CSEVoice_Enable",
        "voice_modenable");
    m_pReceiveVolume = new CCvarSlider(this, "VoiceReceive", "#GameUI_ReceiveVolume", 0.0f, 1.0f, "voice_scale",
        false);
    m_pReceiveVolume->SetTickCaptions("", "");
    m_pReceiveValue = CreateValueLabel("ReceiveValue");
    m_pMicrophoneVolume = new vgui2::Slider(this, "VoiceVolume");
    m_pMicrophoneVolume->SetRange(0, MicrophoneVolumePercent);
    m_pMicrophoneValue = CreateValueLabel("VoiceVolumeValue");
    m_pMicBoost = new vgui2::CheckButton(this, "MicBoost", "#GameUI_BoostMicrophone");
    m_pTestMicrophoneButton = new vgui2::Button(this, "TestMicrophone", "#GameUI_TestMicrophone");
    m_pTestMicrophoneButton->SetCommand("TestMicrophone");
    m_pMicMeter = new vgui2::ImagePanel(this, "MicMeter");
    m_pMicMeter2 = new vgui2::ImagePanel(this, "MicMeter2");
    m_pMicMeter2->SetVisible(false);
    // The stock resource still defines the retired Miles credit; this control keeps consuming its settings.
    new cse::gameui::ObsoleteSoundCredit(this, "MilesVoiceLabel");

    AddSection("VoiceChatSection", "#CSEVoice_SectionChat");
    AddRow(nullptr, m_pVoiceEnableCheckButton);
    AddRow("#CSEVoice_ReceiveVolume", m_pReceiveVolume, m_pReceiveValue);
    AddSection("MicrophoneSection", "#CSEVoice_SectionMicrophone");
    AddRow("#CSEVoice_Microphone", m_pDeviceCombo);
    m_pDeviceMissingNote = AddNote("DeviceMissingNote", "#CSEVoice_DeviceMissing");
    m_pSteamDeviceNote = AddNote("SteamDeviceNote", "#CSEVoice_SteamMicrophone");
    AddRow("#CSEVoice_MicrophoneVolume", m_pMicrophoneVolume, m_pMicrophoneValue);
    AddRow(nullptr, m_pMicBoost);
    AddRow(nullptr, m_pTestMicrophoneButton);
    AddRow("#CSEVoice_InputLevel", m_pMicMeter);

    for (vgui2::Panel* control : std::initializer_list<vgui2::Panel*>{m_pVoiceEnableCheckButton, m_pReceiveVolume,
             m_pDeviceCombo, m_pMicrophoneVolume, m_pMicBoost, m_pTestMicrophoneButton}) {
        control->AddActionSignalTarget(this);
    }

    // no voice tweak - then disable all buttons
    OnResetData();
    if (!m_pVoiceTweak) {
        SetControlsEnabled(false);
        m_pTestMicrophoneButton->SetEnabled(false);
    }
    UpdateValues();
}

COptionsSubVoice::~COptionsSubVoice() {
    if (m_bVoiceOn) {
        EndTestMicrophone();
    }
}

void COptionsSubVoice::ApplySchemeSettings(vgui2::IScheme* scheme) {
    BaseClass::ApplySchemeSettings(scheme);
    // Both bars are sized to the meter in PerformLayout; the lit one is cut to the level in OnThink.
    m_pMicMeter->SetImage(vgui2::scheme()->GetImage(MeterUnlitImage, true));
    m_pMicMeter2->SetImage(vgui2::scheme()->GetImage(MeterLitImage, false));
}

// Steam picks its own microphone, so the list only shows when the game records the voice itself.
void COptionsSubVoice::UpdateDeviceRows() {
    const bool steam = engine->pfnGetCvarFloat(const_cast<char*>(SteamCaptureCvar)) > 0.0f;
    SetRowShown(m_pDeviceCombo, !steam);
    SetRowShown(m_pSteamDeviceNote, steam);
    // A saved microphone that is gone records through the system default until it is connected again.
    SetRowShown(m_pDeviceMissingNote, !steam && m_devices.SelectedMissing());
}

void COptionsSubVoice::UpdateValues() {
    ShowPercent(m_pReceiveValue, m_pReceiveVolume->GetValue());
    ShowPercent(m_pMicrophoneValue, m_pMicrophoneVolume->GetValue());
}

void COptionsSubVoice::SetControlsEnabled(bool enabled) {
    for (vgui2::Panel* control : std::initializer_list<vgui2::Panel*>{m_pReceiveVolume, m_pMicrophoneVolume,
             m_pVoiceEnableCheckButton, m_pMicBoost, m_pDeviceCombo}) {
        control->SetEnabled(enabled);
    }
}

void COptionsSubVoice::OnResetData() {
    m_startDevice = CvarString(DeviceCvar);
    m_devices.Prepare(m_startDevice);
    UpdateDeviceRows();
    if (!m_pVoiceTweak) {
        return;
    }
    const float volume = m_pVoiceTweak->GetControlFloat(MicrophoneVolume) * PercentScale;
    m_pMicrophoneVolume->SetValue(static_cast<int>(volume), true);
    m_nMicVolumeValue = m_pMicrophoneVolume->GetValue();
    m_pMicBoost->SetSelected(m_pVoiceTweak->GetControlFloat(MicBoost) != 0.0f);
    m_bMicBoostSelected = m_pMicBoost->IsSelected();
    m_pReceiveVolume->Reset();
    m_fReceiveVolume = m_pReceiveVolume->GetSliderValue();
    m_pVoiceEnableCheckButton->Reset();
    UpdateValues();
}

// Microphones come and go while the game runs, so the list is read again each time the page opens.
void COptionsSubVoice::OnPageShow() {
    m_devices.Prepare(m_devices.Selected());
    UpdateDeviceRows();
    BaseClass::OnPageShow();
}

void COptionsSubVoice::OnSliderMoved(int) {
    UpdateValues();
    if (m_pVoiceTweak && m_pMicrophoneVolume->GetValue() != m_nMicVolumeValue) {
        PostActionSignal(new KeyValues("ApplyButtonEnable"));
    }
}

void COptionsSubVoice::OnCheckButtonChecked(int) {
    if (m_pVoiceTweak && m_pMicBoost->IsSelected() != m_bMicBoostSelected) {
        PostActionSignal(new KeyValues("ApplyButtonEnable"));
    }
}

void COptionsSubVoice::OnControlModified() {
    PostActionSignal(new KeyValues("ApplyButtonEnable"));
}

void COptionsSubVoice::OnTextChanged(vgui2::Panel* panel) {
    if (panel != m_pDeviceCombo) {
        return;
    }
    UpdateDeviceRows();
    if (m_devices.Selected() != m_startDevice) {
        OnControlModified();
    }
}

void COptionsSubVoice::OnApplyChanges() {
    const std::string device = m_devices.Selected();
    if (device != m_startDevice) {
        const std::string command = std::string(DeviceCvar) + " \"" + cse::CommandSafeText(device) + "\"\n";
        engine->pfnClientCmd(const_cast<char*>(command.c_str()));
        m_startDevice = device;
    }
    if (!m_pVoiceTweak) {
        return;
    }
    m_nMicVolumeValue = m_pMicrophoneVolume->GetValue();
    m_pVoiceTweak->SetControlFloat(MicrophoneVolume, m_nMicVolumeValue / PercentScale);
    m_bMicBoostSelected = m_pMicBoost->IsSelected();
    m_pVoiceTweak->SetControlFloat(MicBoost, m_bMicBoostSelected ? 1.0f : 0.0f);
    m_pReceiveVolume->ApplyChanges();
    m_fReceiveVolume = m_pReceiveVolume->GetSliderValue();
    m_pVoiceEnableCheckButton->ApplyChanges();
}

void COptionsSubVoice::UseCurrentVoiceParameters() {
    m_pVoiceTweak->SetControlFloat(MicrophoneVolume, m_pMicrophoneVolume->GetValue() / PercentScale);
    m_pVoiceTweak->SetControlFloat(MicBoost, m_pMicBoost->IsSelected() ? 1.0f : 0.0f);
    // get where the current slider is
    m_nReceiveSliderValue = m_pReceiveVolume->GetValue();
    m_pReceiveVolume->ApplyChanges();
}

void COptionsSubVoice::StartTestMicrophone() {
    if (!m_pVoiceTweak || m_bVoiceOn) {
        return;
    }
    m_bVoiceOn = true;
    UseCurrentVoiceParameters();
    if (m_pVoiceTweak->StartVoiceTweakMode()) {
        m_pTestMicrophoneButton->SetText("#GameUI_StopTestMicrophone");
        SetControlsEnabled(false);
        m_micLevel = 0.0f;
        m_pMicMeter2->SetVisible(!cse::ui::ControlsSmokedGlass());
        InvalidateLayout(false, false);
        Repaint();
    } else {
        ResetVoiceParameters();
        m_bVoiceOn = false;
    }
}

void COptionsSubVoice::ResetVoiceParameters() {
    m_pVoiceTweak->SetControlFloat(MicrophoneVolume, m_nMicVolumeValue / PercentScale);
    m_pVoiceTweak->SetControlFloat(MicBoost, m_bMicBoostSelected ? 1.0f : 0.0f);
    engine->Cvar_SetValue(const_cast<char*>("voice_scale"), m_fReceiveVolume);
    m_pReceiveVolume->Reset();
    m_pReceiveVolume->SetValue(m_nReceiveSliderValue, true);
}

void COptionsSubVoice::EndTestMicrophone() {
    if (!m_pVoiceTweak || !m_bVoiceOn) {
        return;
    }
    m_pVoiceTweak->EndVoiceTweakMode();
    ResetVoiceParameters();
    m_pTestMicrophoneButton->SetText("#GameUI_TestMicrophone");
    m_bVoiceOn = false;
    SetControlsEnabled(true);
    m_pMicMeter2->SetVisible(false);
    m_micLevel = 0.0f;
    Repaint();
}

void COptionsSubVoice::OnCommand(const char* command) {
    if (stricmp(command, "TestMicrophone")) {
        BaseClass::OnCommand(command);
        return;
    }
    if (m_bVoiceOn) {
        EndTestMicrophone();
    } else {
        StartTestMicrophone();
    }
}

void COptionsSubVoice::OnPageHide() {
    if (m_bVoiceOn) {
        EndTestMicrophone();
    }
    BaseClass::OnPageHide();
}

void COptionsSubVoice::OnThink() {
    BaseClass::OnThink();
    if (!m_bVoiceOn) {
        return;
    }
    m_micLevel = (std::clamp)(m_pVoiceTweak->GetSpeakingVolume() / FullScaleVolume, 0.0f, 1.0f);
    if (cse::ui::ControlsSmokedGlass()) {
        Repaint();
        return;
    }
    // The lit bar shows whole segments up to the level.
    const int wide = m_pMicMeter->GetWide();
    const int lit = static_cast<int>(m_micLevel * MeterSegments + 0.5f);
    m_pMicMeter2->SetWide(wide * lit / MeterSegments);
    m_pMicMeter2->Repaint();
}

void COptionsSubVoice::PerformLayout() {
    BaseClass::PerformLayout();
    // Smoked draws the level itself in Paint; the Original shows the stock bars at their own width.
    const bool smoked = cse::ui::ControlsSmokedGlass();
    m_pMicMeter->SetVisible(!smoked && IsRowShown(m_pMicMeter));
    m_pMicMeter2->SetVisible(!smoked && m_bVoiceOn);
    if (smoked) {
        return;
    }
    int x = 0;
    int y = 0;
    int wide = 0;
    int tall = 0;
    m_pMicMeter->GetBounds(x, y, wide, tall);
    wide = (std::min)(wide, GetProportionalScaledValue(MeterWidth));
    m_pMicMeter->SetWide(wide);
    // Both bars draw at the meter's size, so the lit segments cover the unlit ones at any screen scale.
    m_pMicMeter->SetImageSize(wide, tall);
    m_pMicMeter2->SetPos(x, y);
    m_pMicMeter2->SetTall(tall);
    m_pMicMeter2->SetImageSize(wide, tall);
}

// A row of capsules in the meter's place: quiet when idle, lit with the accent up to the speaking level.
void COptionsSubVoice::Paint() {
    BaseClass::Paint();
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    constexpr int SegmentWidth = 6;
    constexpr int SegmentGap = 4;
    constexpr int SegmentHeight = 10;
    int x = 0;
    int y = 0;
    int wide = 0;
    int tall = 0;
    m_pMicMeter->GetBounds(x, y, wide, tall);
    const int segmentWidth = vgui2::smoked::Pixels(SegmentWidth);
    const int pitch = segmentWidth + vgui2::smoked::Pixels(SegmentGap);
    const int segmentHeight = (std::min)(tall, vgui2::smoked::Pixels(SegmentHeight));
    const int segments = (std::max)(1, (wide + pitch - segmentWidth) / pitch);
    const int lit = m_bVoiceOn ? static_cast<int>(m_micLevel * segments + 0.5f) : 0;
    const int top = y + (tall - segmentHeight) / 2;
    for (int index = 0; index < segments; ++index) {
        const cse::ui::Rgba color = index < lit ? cse::ui::Accent : cse::ui::SliderTrack;
        vgui2::smoked::Fill(x + index * pitch, top, segmentWidth, segmentHeight, segmentWidth / 2.0f,
            vgui2::smoked::ColorOf(color));
    }
}
