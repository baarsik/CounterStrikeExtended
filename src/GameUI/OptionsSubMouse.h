//========= Copyright © 1996-2001, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#pragma once

#include "OptionsFormPage.h"

class CCvarNegateCheckButton;
class CCvarToggleCheckButton;
class CCvarSlider;

namespace vgui2
{
class Label;
class TextEntry;
}

// Aim: mouse sensitivity, typed or dragged, the sensitivity while zoomed, and how mouse movement is read.
class COptionsSubMouse : public COptionsFormPage
{
    DECLARE_CLASS_SIMPLE(COptionsSubMouse, COptionsFormPage);

public:
    COptionsSubMouse(vgui2::Panel* parent);
    ~COptionsSubMouse() override;

    void OnResetData() override;
    void OnApplyChanges() override;

private:
    MESSAGE_FUNC_PTR(OnControlModified, "ControlModified", panel);
    MESSAGE_FUNC_PTR(OnTextChanged, "TextChanged", panel);
    MESSAGE_FUNC(OnSliderMoved, "SliderMoved");
    void UpdateSensitivityLabel();
    void UpdateZoomValue();

    CCvarSlider* m_pMouseSensitivitySlider;
    vgui2::TextEntry* m_pMouseSensitivityLabel;
    CCvarSlider* m_pZoomSensitivitySlider;
    vgui2::Label* m_pZoomSensitivityValue;
    CCvarNegateCheckButton* m_pReverseMouseCheckBox;
    CCvarToggleCheckButton* m_pMouseRawInputCheckBox;
    CCvarToggleCheckButton* m_pMouseFilterCheckBox;
    CCvarToggleCheckButton* m_pAutoAimCheckBox;
};
