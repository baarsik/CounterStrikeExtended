#include "OptionsSubMouse.h"
#include "CvarNegateCheckButton.h"
#include "CvarToggleCheckButton.h"
#include "CvarSlider.h"
#include "GameUI_Interface.h"
#include "ModInfo.h"

#include "Label.h"
#include "TextEntry.h"
#include "vgui/KeyValues.h"
#include "wrect.h"
#include "cl_dll.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <cwchar>
#include <iterator>

namespace {

// The slider covers the usual range; the box beside it takes any positive value.
constexpr float MinimumSensitivitySlider = 0.2f;
constexpr float MaximumSensitivitySlider = 20.0f;
// Zoomed sensitivity is a multiplier of the normal sensitivity (zoom_sensitivity_ratio, 1.2 by default).
constexpr float MinimumZoomRatio = 0.1f;
constexpr float MaximumZoomRatio = 3.0f;
constexpr float SliderUnitsPerValue = 100.0f;

// Two decimals keep typed values such as 1.25 exact; trailing zeros are dropped.
std::string SensitivityText(float value) {
    char text[32]{};
    std::snprintf(text, sizeof(text), "%.2f", value);
    std::string result = text;
    while (result.size() > 1 && result.back() == '0') {
        result.pop_back();
    }
    if (result.size() > 1 && result.back() == '.') {
        result.pop_back();
    }
    return result;
}

} // namespace

COptionsSubMouse::COptionsSubMouse(vgui2::Panel* parent) : BaseClass(parent, nullptr) {
    m_pMouseSensitivitySlider = new CCvarSlider(this, "Slider", "#GameUI_MouseSensitivity",
        MinimumSensitivitySlider, MaximumSensitivitySlider, "sensitivity", true);
    m_pMouseSensitivityLabel = new vgui2::TextEntry(this, "SensitivityLabel");
    m_pZoomSensitivitySlider = new CCvarSlider(this, "ZoomSensitivity", "#CSEMouse_ZoomSensitivity",
        MinimumZoomRatio, MaximumZoomRatio, "zoom_sensitivity_ratio", false);
    m_pZoomSensitivityValue = CreateValueLabel("ZoomSensitivityValue");
    for (CCvarSlider* slider : {m_pMouseSensitivitySlider, m_pZoomSensitivitySlider}) {
        // The value is shown next to the slider instead of the range under it.
        slider->SetTickCaptions("", "");
    }
    m_pReverseMouseCheckBox = new CCvarNegateCheckButton(this, "ReverseMouse", "#GameUI_ReverseMouse", "m_pitch");
    m_pMouseRawInputCheckBox = new CCvarToggleCheckButton(this, "RawInput", "#GameUI_RawInput", "m_rawinput");
    m_pMouseFilterCheckBox = new CCvarToggleCheckButton(this, "MouseFilter", "#CSEMouse_Filter", "m_filter");
    m_pAutoAimCheckBox = new CCvarToggleCheckButton(this, "Auto-Aim", "#GameUI_AutoAim", "sv_aim");

    AddSection("SensitivitySection", "#CSEMouse_SectionSensitivity");
    AddRow("#GameUI_MouseSensitivity", m_pMouseSensitivitySlider, m_pMouseSensitivityLabel);
    AddRow("#CSEMouse_ZoomSensitivity", m_pZoomSensitivitySlider, m_pZoomSensitivityValue);
    AddNote("ZoomSensitivityNote", "#CSEMouse_ZoomSensitivityNote");
    AddSection("MovementSection", "#CSEMouse_SectionMovement");
    AddRow(nullptr, m_pReverseMouseCheckBox);
    AddRow(nullptr, m_pMouseRawInputCheckBox);
    AddNote("RawInputNote", "#CSEMouse_RawInputNote");
    AddRow(nullptr, m_pMouseFilterCheckBox);
    AddRow(nullptr, m_pAutoAimCheckBox);

    for (vgui2::Panel* control : std::initializer_list<vgui2::Panel*>{m_pMouseSensitivitySlider,
             m_pMouseSensitivityLabel, m_pZoomSensitivitySlider, m_pReverseMouseCheckBox, m_pMouseRawInputCheckBox,
             m_pMouseFilterCheckBox, m_pAutoAimCheckBox}) {
        control->AddActionSignalTarget(this);
    }
    // Auto-aim is a single-player setting; multiplayer servers decide it.
    SetRowShown(m_pAutoAimCheckBox, !ModInfo()->IsMultiplayerOnly());
    UpdateSensitivityLabel();
    UpdateZoomValue();
}

COptionsSubMouse::~COptionsSubMouse() {
}

void COptionsSubMouse::OnResetData() {
    m_pReverseMouseCheckBox->Reset();
    m_pMouseFilterCheckBox->Reset();
    m_pMouseSensitivitySlider->Reset();
    m_pZoomSensitivitySlider->Reset();
    m_pMouseRawInputCheckBox->Reset();
    m_pAutoAimCheckBox->Reset();
    UpdateSensitivityLabel();
    UpdateZoomValue();
}

void COptionsSubMouse::OnApplyChanges() {
    m_pReverseMouseCheckBox->ApplyChanges();
    m_pMouseFilterCheckBox->ApplyChanges();
    m_pMouseSensitivitySlider->ApplyChanges();
    m_pZoomSensitivitySlider->ApplyChanges();
    m_pAutoAimCheckBox->ApplyChanges();
    m_pMouseRawInputCheckBox->ApplyChanges();
}

void COptionsSubMouse::OnControlModified(vgui2::Panel* panel) {
    PostActionSignal(new KeyValues("ApplyButtonEnable"));
    if (panel == m_pMouseSensitivitySlider && m_pMouseSensitivitySlider->HasBeenModified()) {
        UpdateSensitivityLabel();
    }
}

void COptionsSubMouse::OnSliderMoved() {
    UpdateZoomValue();
}

// A typed sensitivity moves the slider, and may lie outside the slider's range.
void COptionsSubMouse::OnTextChanged(vgui2::Panel* panel) {
    if (panel != m_pMouseSensitivityLabel) {
        return;
    }
    char text[64]{};
    m_pMouseSensitivityLabel->GetText(text, sizeof(text));
    // The box shows the slider's value rounded; only a different number is an edit, so the exact saved value stays.
    if (SensitivityText(m_pMouseSensitivitySlider->GetSliderValue()) == text) {
        return;
    }
    const float value = static_cast<float>(std::atof(text));
    if (value > 0.0f) {
        m_pMouseSensitivitySlider->SetSliderValue(value);
        PostActionSignal(new KeyValues("ApplyButtonEnable"));
    }
}

void COptionsSubMouse::UpdateSensitivityLabel() {
    const std::string text = SensitivityText(m_pMouseSensitivitySlider->GetSliderValue());
    char current[32]{};
    m_pMouseSensitivityLabel->GetText(current, sizeof(current));
    if (text != current) {
        m_pMouseSensitivityLabel->SetText(text.c_str());
    }
}

void COptionsSubMouse::UpdateZoomValue() {
    wchar_t text[16]{};
    std::swprintf(text, std::size(text), L"%.2f", m_pZoomSensitivitySlider->GetValue() / SliderUnitsPerValue);
    m_pZoomSensitivityValue->SetText(text);
}
