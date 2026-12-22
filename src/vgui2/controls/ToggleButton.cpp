//========= Copyright © 1996-2003, Valve LLC, All rights reserved. ============
//
// The copyright to the contents herein is the property of Valve, L.L.C.
// The contents may be used and/or copied only with the written permission of
// Valve, L.L.C., or in accordance with the terms and conditions stipulated in
// the agreement/contract under which the contents have been supplied.
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "ToggleButton.h"

#include "vgui/KeyValues.h"
#include "AutomationInfo.h"

namespace vgui2
{
//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
ToggleButton::ToggleButton( Panel* parent, const char* panelName, const char* text )
	: Button( parent, panelName, text ), _selectedColor()
{
	SetButtonActivationType( ACTIVATE_ONPRESSED );
}

ToggleButton::~ToggleButton()
{
}

bool ToggleButton::RequestInfo(KeyValues* outputData) {
    if (!automation::IsRequest(outputData->GetName())) {
        return BaseClass::RequestInfo(outputData);
    }
    BaseClass::RequestInfo(outputData);
    outputData->SetString(automation::RoleField, "toggle");
    outputData->SetInt(automation::CheckedField, IsSelected() ? 1 : 0);
    return true;
}

//-----------------------------------------------------------------------------
// Purpose: Toggles the state of the button
//-----------------------------------------------------------------------------
void ToggleButton::DoClick()
{
	if ( IsSelected() )
		ForceDepressed( false );
	else if ( !IsSelected() )
		ForceDepressed( true );

	SetSelected( !IsSelected() );
	FireActionSignal();

	// post a button toggled message
	KeyValues* msg = new KeyValues( "ButtonToggled" );
	msg->SetInt( "state", (int)IsSelected() );
	PostActionSignal( msg );
	Repaint();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
bool ToggleButton::CanBeDefaultButton()
{
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
Color ToggleButton::GetButtonFgColor()
{
	if ( IsSelected() )
		return _selectedColor;
	return Button::GetButtonFgColor();
}

//-----------------------------------------------------------------------------
// Purpose: Turns double-click into normal click
//-----------------------------------------------------------------------------
void ToggleButton::OnMouseDoublePressed( MouseCode code )
{
	OnMousePressed( code );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ToggleButton::ApplySchemeSettings( IScheme* pScheme )
{
	Button::ApplySchemeSettings( pScheme );
	_selectedColor = GetSchemeColor( "BrightControlText", pScheme );
}

void ToggleButton::OnKeyCodePressed(KeyCode code) {
    if (code != KEY_SPACE) {
        Button::OnKeyCodePressed(code);
        return;
    }
    // A button that is disabled while it has the focus still gets keys.
    if (IsEnabled()) {
        DoClick();
    }
}

void ToggleButton::OnKeyCodeTyped( KeyCode code )
{
	if ( code == KEY_ENTER || code == KEY_SPACE )
		return;
	Panel::OnKeyCodeTyped( code );
}
}
