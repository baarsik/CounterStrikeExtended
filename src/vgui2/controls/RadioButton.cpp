#include "SmokedGlass.h"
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

#include "RadioButton.h"

#include "Image.h"
#include "controls.h"
#include "vgui/IPanel.h"
#include "vgui/IScheme.h"
#include "vgui/IVGui.h"
#include "vgui/KeyValues.h"
#include "AutomationInfo.h"
#include "vgui/MessageMap.h"

#include <cstdio>
#include <algorithm>

#if !defined( _WIN32 )
#define _snprintf snprintf
#endif

class RadioImage : public vgui2::Image
{
public:
	RadioImage( vgui2::RadioButton* radioButton );
	~RadioImage() override;
	void Paint() override;
	virtual void ApplySchemeSettings( vgui2::IScheme* scheme, bool proportional );

private:
    void UpdateSize();

	vgui2::RadioButton* _radioButton;
	Color _borderColor1;
	Color _borderColor2;
	Color _checkColor;
	Color _bgColor;
	vgui2::IImage* m_pSelected;
	vgui2::IImage* m_pDefault;
};

RadioImage::RadioImage( vgui2::RadioButton* radioButton ) : _radioButton( radioButton )
{
	m_pSelected = vgui2::scheme()->GetImage( "resource/icon_radiosel", true );
	m_pDefault = vgui2::scheme()->GetImage( "resource/icon_radiounsel", true );

    UpdateSize();
}

RadioImage::~RadioImage()
{
}

void RadioImage::ApplySchemeSettings( vgui2::IScheme* scheme, bool )
{
	_bgColor = _radioButton->GetSchemeColor( "CheckBgColor", Color( 150, 150, 150, 0 ), scheme );
	_borderColor1 = _radioButton->GetSchemeColor( "CheckButtonBorder1", Color( 20, 20, 20, 0 ), scheme );
	_borderColor2 = _radioButton->GetSchemeColor( "CheckButtonBorder2", Color( 90, 90, 90, 0 ), scheme );
	_checkColor = _radioButton->GetSchemeColor( "CheckButtonCheck", Color( 20, 20, 20, 0 ), scheme );
    UpdateSize();
}

void RadioImage::UpdateSize() {
    constexpr int IconTextGap = 4;
    int width = 0;
    int height = 0;
    vgui2::IImage* images[] = {m_pDefault, m_pSelected};
    for (vgui2::IImage* image : images) {
        if (image) {
            int imageWidth = 0;
            int imageHeight = 0;
            image->GetSize(imageWidth, imageHeight);
            width = std::max(width, imageWidth);
            height = std::max(height, imageHeight);
        }
    }
    if (cse::ui::ControlsSmokedGlass()) {
        const int side = vgui2::smoked::Pixels(cse::ui::RadioDiameter);
        SetSize(side + vgui2::smoked::Pixels(cse::ui::RadioTextGap), side);
        return;
    }
    width += IconTextGap;
    if (_radioButton) {
        width = _radioButton->GetProportionalScaledValue(width);
        height = _radioButton->GetProportionalScaledValue(height);
    }
    SetSize(width, height);
}

void RadioImage::Paint() {
    if (!_radioButton) {
        return;
    }
    if (cse::ui::ControlsSmokedGlass()) {
        int x = 0;
        int y = 0;
        GetPos(x, y);
        const int side = vgui2::smoked::Pixels(cse::ui::RadioDiameter);
        const bool enabled = _radioButton->IsEnabled();
        if (_radioButton->IsSelected()) {
            // Selected: a filled accent disc with a dark centre dot, like the check box's filled state.
            const auto fill = vgui2::smoked::ColorOf(enabled ? cse::ui::Accent : cse::ui::DisabledText);
            vgui2::smoked::Circle(x, y, side, fill);
            const int dot = vgui2::smoked::Pixels(cse::ui::RadioDotDiameter);
            const int inset = (side - dot) / 2;
            vgui2::smoked::Circle(x + inset, y + inset, dot, vgui2::smoked::ColorOf(cse::ui::OnAccentText));
            return;
        }
        constexpr float RingStroke = 1.0f;
        const bool highlighted = enabled && (_radioButton->IsArmed() || _radioButton->HasFocus());
        vgui2::smoked::Circle(x, y, side, vgui2::smoked::ColorOf(cse::ui::Field));
        vgui2::smoked::Circle(x, y, side, vgui2::smoked::ColorOf(!enabled ? cse::ui::Edge
            : (highlighted ? cse::ui::Accent : cse::ui::CheckBoxEdge)), RingStroke * vgui2::smoked::PixelScale());
        return;
    }
    vgui2::IImage* image = _radioButton->IsSelected() ? m_pSelected : m_pDefault;
    if (!image) {
        return;
    }
    int width = 0;
    int height = 0;
    image->GetSize(width, height);
    int x = 0;
    int y = 0;
    GetPos(x, y);
    image->SetPos(x, y);
    image->SetSize(_radioButton->GetProportionalScaledValue(width),
                   _radioButton->GetProportionalScaledValue(height));
    image->Paint();
    image->SetSize(width, height);
}

namespace vgui2
{
//-----------------------------------------------------------------------------
// Purpose: Create a radio button.
//-----------------------------------------------------------------------------
RadioButton::RadioButton( Panel* parent, const char* name, const char* text ) : ToggleButton( parent, name, text )
{
	SetContentAlignment( a_west );
	SetProportionalScaleImages( false );

	// create the image
	_radioBoxImage = new RadioImage( this );
	_oldTabPosition = 0;
	_subTabPosition = 0;

	SetTextImageIndex( 1 );
	SetImageAtIndex( 0, _radioBoxImage, 0 );
	SetButtonActivationType( ACTIVATE_ONPRESSED );
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
RadioButton::~RadioButton()
{
	delete _radioBoxImage;
}

bool RadioButton::RequestInfo(KeyValues* outputData) {
    if (!automation::IsRequest(outputData->GetName())) {
        return BaseClass::RequestInfo(outputData);
    }
    BaseClass::RequestInfo(outputData);
    outputData->SetString(automation::RoleField, "radio");
    return true;
}

//-----------------------------------------------------------------------------
// Purpose: Set the radio button checked. When a radio button is checked, a 
//			message is sent to all other radio buttons in the same group so
//			they will become unchecked.
//-----------------------------------------------------------------------------
void RadioButton::SetSelected( bool state )
{
	if ( state )
	{
		if ( !IsEnabled() )
			return;

		// restore our tab position
		SetTabPosition( _oldTabPosition );

		// send a message saying we've signed on
		KeyValues* msg = new KeyValues( "RadioButtonChecked" );
		msg->SetPtr( "panel", this );
		msg->SetInt( "tabposition", _oldTabPosition );

		VPANEL radioParent = GetVParent();
		if ( radioParent )
		{
			for ( int i = 0; i < ipanel()->GetChildCount( radioParent ); i++ )
			{
				VPANEL child = ipanel()->GetChild( radioParent, i );
				if ( child != GetVPanel() )
					ivgui()->PostMessage( child, msg->MakeCopy(), GetVPanel(), 0.0f );
			}
		}

		RequestFocus( 0 );
		PostActionSignal( msg );
	}
	else
	{
		// commented out...this is only going to work if you are using the mouse...
		// ensure we're not turning off the only radio button
		//int x, y;
		//input()->GetCursorPos(x, y);
		//if (IsWithin(x, y))
		//{
		//	state = true;
		//}
		// remove ourselves from the tab order
		if ( GetTabPosition() )
			_oldTabPosition = GetTabPosition();
		SetTabPosition( 0 );
	}

	InvalidateLayout( false, false );
	Repaint();
	Button::SetSelected( state );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void RadioButton::DoClick()
{
	SetSelected( true );
}

//-----------------------------------------------------------------------------
// Purpose: Draws the selection rectangle
//-----------------------------------------------------------------------------
void RadioButton::Paint()
{
	Button::Paint();
/*
	if (HasFocus())
	{
		int tx0, ty0, tx1, ty1;
		_textImage->GetPos(tx0, ty0);
		_textImage->GetSize(tx1, ty1);
		DrawFocusBorder(tx0, ty0, tx0 + tx1, ty0 + ty1);
	}
	*/
}

//-----------------------------------------------------------------------------
// Purpose: Set up the text color before doing normal layout
//-----------------------------------------------------------------------------
void RadioButton::PerformLayout()
{
	if ( IsSelected() )
		SetFgColor( _selectedFgColor );
	else
		SetFgColor( GetButtonFgColor() );
	Button::PerformLayout();
}

//-----------------------------------------------------------------------------
// Purpose: Apply resource file scheme.
//-----------------------------------------------------------------------------
void RadioButton::ApplySchemeSettings( IScheme* scheme )
{
	ToggleButton::ApplySchemeSettings( scheme );
	_radioBoxImage->ApplySchemeSettings( scheme, IsProportional() );

	SetFgColor( GetSchemeColor( "FgColor", scheme ) );
	_selectedFgColor = GetSchemeColor( "BrightControlText", GetSchemeColor( "ControlText", scheme ), scheme );

	SetContentAlignment( a_west );
	SetImageAtIndex( 0, _radioBoxImage, 0 );
	SetPaintBackgroundEnabled( false );
}

//-----------------------------------------------------------------------------
// Purpose: Apply resouce settings including button state and text color.
//-----------------------------------------------------------------------------
void RadioButton::ApplySettings( KeyValues* settings )
{
	Button::ApplySettings( settings );
	SetTextColorState( CS_NORMAL );

	_subTabPosition = settings->GetInt( "SubTabPosition", 0 );
	_oldTabPosition = GetTabPosition();
	SetImageAtIndex( 0, _radioBoxImage, 0 );
}

void RadioButton::GetSettings( KeyValues* settings )
{
	Button::GetSettings( settings );
	settings->SetInt( "SubTabPosition", _subTabPosition );
	settings->SetInt( "TabPosition", GetRadioTabPosition() );
}

//-----------------------------------------------------------------------------
// Purpose: Describe editing details
//-----------------------------------------------------------------------------
const char* RadioButton::GetDescription()
{
	static char buf[1024];
	_snprintf( buf, sizeof( buf ), "%s, int SubTabPosition", Button::GetDescription() );
	return buf;
}

//-----------------------------------------------------------------------------
// Purpose: Handle arrow key movement
//-----------------------------------------------------------------------------
void RadioButton::OnKeyCodeTyped( KeyCode code )
{
	switch ( code )
	{
	case KEY_ENTER:
	case KEY_SPACE:
		if ( IsSelected() )
			Panel::OnKeyCodeTyped( code );
		else
			SetSelected( true );
		break;

	case KEY_TAB: // just moves focus, doesn't select the item.
		FindBestRadioButton( 1 );
		break;

	case KEY_UP:
	case KEY_LEFT:
		{
			RadioButton* bestRadio = FindBestRadioButton( -1 );
			if ( bestRadio )
				bestRadio->SetSelected( true );
		}
		break;

	case KEY_DOWN:
	case KEY_RIGHT:
		{
			RadioButton* bestRadio = FindBestRadioButton( 1 );
			if ( bestRadio )
				bestRadio->SetSelected( true );
		}
		break;

	default:
		ToggleButton::OnKeyCodeTyped( code );
		break;
	}
}

IBorder* RadioButton::GetBorder( bool, bool, bool, bool )
{
	return NULL;
}

int RadioButton::GetSubTabPosition()
{
	return _subTabPosition;
}

void RadioButton::SetSubTabPosition( int position )
{
	_subTabPosition = position;
}

//-----------------------------------------------------------------------------
// Purpose: Return the RadioButton's real tab position (its Panel one changes)
//-----------------------------------------------------------------------------
int RadioButton::GetRadioTabPosition()
{
	return _oldTabPosition;
}

void RadioButton::OnRadioButtonChecked( int tabPosition )
{
	if ( _oldTabPosition == tabPosition )
		SetSelected( false );
}

//-----------------------------------------------------------------------------
// Purpose: Find the correct radio button to move to.
// Input  : direction - the direction we are moving, up or down. 
//-----------------------------------------------------------------------------
RadioButton* RadioButton::FindBestRadioButton( int direction )
{
	// Walk the siblings by VPANEL, since the parent may belong to another controls module.
	VPANEL parent = GetVParent();
	if ( !parent )
		return NULL;

	RadioButton* bestRadio = NULL;
	int highestRadio = 0;

	// find the radio button to go to next
	for ( int i = 0; i < ipanel()->GetChildCount( parent ); i++ )
	{
		Panel* childPanel = ipanel()->GetPanel( ipanel()->GetChild( parent, i ), GetModuleName() );
		if ( !childPanel )
			continue;

		RadioButton* child = dynamic_cast<RadioButton*>( childPanel );
		if ( !child || child->GetRadioTabPosition() != _oldTabPosition )
			continue;

		if ( child->GetSubTabPosition() == _subTabPosition + direction )
		{
			bestRadio = child;
			break;
		}

		if ( child->GetSubTabPosition() == 0 && direction == 1 )
		{
			bestRadio = child;
		}
		else if ( child->GetSubTabPosition() > highestRadio && direction == -1 )
		{
			bestRadio = child;
			highestRadio = child->GetSubTabPosition();
		}
		else if ( !bestRadio )
		{
			bestRadio = child;
		}
	}

	if ( bestRadio )
		bestRadio->RequestFocus( 0 );

	InvalidateLayout( false, false );
	Repaint();
	return bestRadio;
}
}
