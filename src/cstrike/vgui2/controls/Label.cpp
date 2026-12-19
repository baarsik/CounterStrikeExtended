#include "../../../vgui2/controls/SmokedGlass.h"
#include "../../../public/localization_controls.h"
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

#include "Label.h"
#include "Button.h"
#include "TextImage.h"
#include "Controls.h"
#include "vgui/ISurface.h"
#include "vgui/IScheme.h"
#include "vgui/KeyValues.h"
#include "../../../vgui2/controls/AutomationInfo.h"
#include "vgui/IInput.h"
#include "vgui/IPanel.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <memory>

#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH( L"vgui2\\controls\\Label.cpp" )

namespace vgui2
{

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
Color Label::GetDisabledFgColor1()
{
	return _disabledFgColor1;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
Color Label::GetDisabledFgColor2()
{
	return _disabledFgColor2;
}

void Label::SetHotkey( wchar_t key )
{
	_hotkey = (wchar_t)towlower( key );
}

void Label::SetAssociatedControl( Panel* control )
{
	_associate = control == this ? NULL : control;
}

void Label::SetContentAlignment( Alignment alignment )
{
	_contentAlignment = alignment;
	Repaint();
}

//-----------------------------------------------------------------------------
// Purpose: Set the foreground color 1 color of the Label
//-----------------------------------------------------------------------------
void Label::SetDisabledFgColor1( Color color )
{
	_disabledFgColor1 = color;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void Label::SetDisabledFgColor2( Color color )
{
	_disabledFgColor2 = color;
}

wchar_t Label::CalculateHotkey( const char* text )
{
	while ( *text )
	{
		if ( *text == '&' )
		{
			++text;
			if ( *text != '&' )
			{
				if ( !*text )
					return 0;
				if ( isalnum( *text ) )
					return (wchar_t)tolower( *text );
			}
		}
		++text;
	}
	return 0;
}

wchar_t Label::CalculateHotkey( const wchar_t* text )
{
	if ( !text )
		return 0;
	while ( *text )
	{
		if ( *text == L'&' )
		{
			++text;
			if ( *text != L'&' )
			{
				if ( !*text )
					return 0;
				if ( iswalnum( *text ) )
					return (wchar_t)towlower( *text );
			}
		}
		++text;
	}
	return 0;
}

//-----------------------------------------------------------------------------
// Purpose: Get an IImage in the IImage array.
//-----------------------------------------------------------------------------
IImage* Label::GetImageAtIndex( int index )
{
	ASSERT_AT( _imageDar.IsValidIndex( index ), 845 );
//	Assert( _imageDar[index].image );
	return _imageDar[index].image;
}

//-----------------------------------------------------------------------------
// Purpose: removes all images from the list
//			user is responsible for the memory
//-----------------------------------------------------------------------------
void Label::ClearImages()
{
	_imageDar.RemoveAll();
	_textImageIndex = -1;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
TextImage* Label::GetTextImage()
{
	return _textImage;
}

//-----------------------------------------------------------------------------
// Purpose: Get the number of images in the array.
//-----------------------------------------------------------------------------
int Label::GetImageCount()
{
	return _imageDar.Count();
}

//-----------------------------------------------------------------------------
// Purpose: Check if this label has a hotkey that is the key passed in.
//-----------------------------------------------------------------------------
Panel* Label::HasHotkey( wchar_t key )
{
	if ( _hotkey == key )
		return this;
	return NULL;
}

void Label::SetImageBounds( int index, int xPosition, int width )
{
	_imageDar[index].xpos = (short)xPosition;
	_imageDar[index].width = (short)width;
}

void Label::SetImagePreOffset( int index, int offset )
{
	if ( !_imageDar.IsValidIndex( index ) )
		return;

	if ( _imageDar.Element( index ).offset != offset )
	{
		_imageDar.Element( index ).offset = (short)offset;
		InvalidateLayout( false, false );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Handle a hotkey by passing on focus to associate
//-----------------------------------------------------------------------------
void Label::OnHotkeyPressed()
{
	if ( _associate && !IsBuildModeActive() )
		_associate->RequestFocus( 0 );
}

//-----------------------------------------------------------------------------
// Purpose: Redirect mouse pressed to giving focus to associate
//-----------------------------------------------------------------------------
void Label::OnMousePressed( MouseCode )
{
	if ( _associate && !IsBuildModeActive() )
		_associate->RequestFocus( 0 );
}

void Label::DrawDashedLine( int x0, int y0, int x1, int y1, int dashLength, int gapLength )
{
	int wide = (int)( (unsigned int)x1 - (unsigned int)x0 );
	int tall = (int)( (unsigned int)y1 - (unsigned int)y0 );
	if ( wide <= tall )
	{
		int y = y0;
		do
		{
			int end = (int)( (unsigned int)y + (unsigned int)dashLength );
			int bottom = end <= y1 ? end : y1;
			surface()->DrawFilledRect( x0, y, x1, bottom );
			y = (int)( (unsigned int)end + (unsigned int)gapLength );
		} while ( y <= y1 );
	}
	else
	{
		int x = x0;
		do
		{
			int end = (int)( (unsigned int)x + (unsigned int)dashLength );
			int right = end <= x1 ? end : x1;
			surface()->DrawFilledRect( x, y0, right, y1 );
			x = (int)( (unsigned int)end + (unsigned int)gapLength );
		} while ( x <= x1 );
	}
}

void Label::GetText( char* buffer, int bufferSize )
{
	_textImage->GetText( buffer, bufferSize );
}

//-----------------------------------------------------------------------------
// Purpose: Return the text in the label
//-----------------------------------------------------------------------------
void Label::GetText( wchar_t* buffer, int bufferSize )
{
	_textImage->GetText( buffer, bufferSize );
}

//-----------------------------------------------------------------------------
// Purpose: Set the font the text is drawn in
//-----------------------------------------------------------------------------
void Label::SetFont( HFont font )
{
	_textImage->SetFont( font );
	Repaint();
}

//-----------------------------------------------------------------------------
// Purpose: Get the font the textImage is drawn in.
//-----------------------------------------------------------------------------
HFont Label::GetFont()
{
	return _textImage->GetFont();
}

void Label::SetTextInset( int xInset, int yInset )
{
	_textInset[0] = xInset;
	_textInset[1] = yInset;
	int width;
	int height;
	GetSize( width, height );
	int drawWidth = (int)( (unsigned int)width - (unsigned int)_textInset[0] );
	_textImage->SetDrawWidth( drawWidth );
}

//-----------------------------------------------------------------------------
// Purpose: Take the string and looks it up in the localization file 
//          to convert it to unicode
//			Setting the text will not set the size of the label.
//			Set the size explicitly or use setToContent()
//-----------------------------------------------------------------------------
void Label::SetText( const char* text )
{
	if ( text == NULL )
		text = "";
	_textImage->SetText( text );
	wchar_t hotkey;
	if ( *text == '#' )
	{
		const wchar_t* localized = localize()->Find( text );
		hotkey = CalculateHotkey( localized );
	}
	else
	{
		hotkey = CalculateHotkey( text );
	}
	SetHotkey( hotkey );
	InvalidateLayout( false, false );
	Repaint();
}

void Label::SetText( const wchar_t* text )
{
	_textImage->SetText( text );
	wchar_t hotkey = CalculateHotkey( text );
	SetHotkey( hotkey );
	InvalidateLayout( false, false );
	Repaint();
}

void Label::GetContentSize( int& width, int& height )
{
	if ( !GetFont() ) // we haven't loaded our font yet, so load it now
	{
		ISchemeManager* manager = scheme();
		HScheme schemeHandle = GetScheme();
		IScheme* currentScheme = manager->GetIScheme( schemeHandle );
		if ( currentScheme )
		{
			bool hdProportional = IsHDProportional();
			bool proportional = IsProportional();
			HFont font = currentScheme->GetFontEx( "Default", proportional, hdProportional );
			SetFont( font );
		}
	}
	int left, top, right, bottom;
	ComputeAlignment( left, top, right, bottom );
	width = (int)( (unsigned int)right + (unsigned int)_textInset[0] - (unsigned int)left );
	int imageWidth, imageHeight;
	_textImage->GetSize( imageWidth, imageHeight );
	width = (int)( (unsigned int)width - (unsigned int)imageWidth );
	_textImage->GetContentSize( imageWidth, imageHeight );
	width = (int)( (unsigned int)width + (unsigned int)imageWidth );
	for ( int index = 0; index < _imageDar.Count(); ++index )
	{
		int offset = _imageDar[index].offset;
		width = (int)( (unsigned int)width + (unsigned int)offset );
	}
	height = (int)( (unsigned int)bottom + (unsigned int)_textInset[1] - (unsigned int)top );
}

//-----------------------------------------------------------------------------
// Purpose: Set whether the text is displayed bright or dull
//-----------------------------------------------------------------------------
void Label::SetTextColorState( EColorState state )
{
	if ( _textColorState != state )
	{
		_textColorState = state;
		InvalidateLayout( false, false );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Set the enabled state
//-----------------------------------------------------------------------------
void Label::SetEnabled( bool state )
{
	Panel::SetEnabled( state );
}

//-----------------------------------------------------------------------------
// Purpose: Set the foreground color of the Label
//-----------------------------------------------------------------------------
void Label::SetFgColor( Color color )
{
	Color currentColor = GetFgColor();
	if ( currentColor.r() != color.r() || currentColor.g() != color.g() || currentColor.b() != color.b()
		 || currentColor.a() != color.a() )
	{
		Panel::SetFgColor( color );
		_textImage->SetColor( color );
		Repaint();
	}
}

Color Label::GetFgColor()
{
	return Panel::GetFgColor();
}

void Label::ComputeAlignment( int& x0, int& y0, int& x1, int& y1 )
{
	int paintWidth;
	int paintHeight;
	GetPaintSize( paintWidth, paintHeight );
	x0 = 0;
	y0 = 0;
	int totalWidth = 0;
	int maxHeight = 0;
    const Alignment alignment = smoked::CenterCaption<Button>(this) ? a_center : _contentAlignment;
    Alignment horizontalAlignment = alignment;
	for ( int index = 0; index < _imageDar.Count(); ++index )
	{
		TImageInfo& info = _imageDar[index];
		IImage* image = info.image;
		if ( image )
		{
			int imageWidth;
			int imageHeight;
			image->GetSize( imageWidth, imageHeight );
			if ( m_bProportionalScaleImages && image != _textImage )
			{
				imageWidth = Panel::GetProportionalScaledValue( imageWidth );
				imageHeight = Panel::GetProportionalScaledValue( imageHeight );
			}
			if ( imageWidth > paintWidth )
				horizontalAlignment = a_west;
			if ( imageHeight > maxHeight )
				maxHeight = imageHeight;
			totalWidth = (int)( (unsigned int)imageWidth + (unsigned int)info.offset + (unsigned int)totalWidth );
		}
	}

	switch ( horizontalAlignment )
	{
	case a_northwest:
	case a_west:
	case a_southwest:
		x0 = 0;
		break;
	case a_north:
	case a_center:
	case a_south:
		x0 = (int)( (unsigned int)paintWidth - (unsigned int)totalWidth ) / 2;
		break;
	case a_northeast:
	case a_east:
	case a_southeast:
		x0 = (int)( (unsigned int)paintWidth - (unsigned int)totalWidth );
		break;
	default:
		break;
	}

	// y align text
	switch ( alignment )
	{
	case a_northwest:
	case a_north:
	case a_northeast:
		y0 = 0;
		break;
	case a_west:
	case a_center:
	case a_east:
		y0 = (int)( (unsigned int)paintHeight - (unsigned int)maxHeight ) / 2;
		break;
	case a_southwest:
	case a_south:
	case a_southeast:
		y0 = (int)( (unsigned int)paintHeight - (unsigned int)maxHeight );
		break;
	default:
		break;
	}
	x1 = (int)( (unsigned int)totalWidth + (unsigned int)x0 );
	y1 = (int)( (unsigned int)maxHeight + (unsigned int)y0 );
}

void Label::OnThink() {
    Panel::OnThink();
    if (!cse::localization::ControlChanged(this)) {
        return;
    }
    // TextImage getters can already have consumed the token revision. The
    // Label independently owns layout and accelerator refresh for that revision.
    cse::localization::RefreshText(_textImage);
    if (!cse::localization::Binding(_textImage).token.empty()) {
        // TextImage stores at most 32766 characters plus its terminator.
        constexpr int LabelTextCells = 32767;
        std::vector<wchar_t> rendered(LabelTextCells, L'\0');
        _textImage->GetText(rendered.data(), LabelTextCells);
        SetHotkey(CalculateHotkey(rendered.data()));
    }
    InvalidateLayout(false, false);
    Repaint();
}

void Label::PerformLayout()
{
	int wide, tall;
	Panel::GetSize( wide, tall );
	wide = (int)( (unsigned int)wide - (unsigned int)_textInset[0] );
	int imageCount = _imageDar.Count();
	if ( imageCount == 1 && _textImageIndex == 0 )
	{
		int textWidth, textHeight;
		if ( m_bWrap )
		{
			_textImage->GetContentSize( textWidth, textHeight );
			_textImage->SetSize( wide, textHeight );
		}
		else
		{
			_textImage->GetContentSize( textWidth, textHeight );
			_textImage->SetSize( wide >= textWidth ? textWidth : wide, textHeight );
		}
		return;
	}

	// assume the images in the dar cannot be resized, and if
	// the images + the textimage are too wide we shring the textimage part
	if ( _textImageIndex < 0 )
		return;

	int usedWidth = 0;
	if ( imageCount > 0 )
	{
		int index = 0;
		do
		{
			IImage* image = _imageDar[index].image;
			if ( image && index != _textImageIndex )
			{
				int imageWidth, imageHeight;
				image->GetSize( imageWidth, imageHeight );
				if ( m_bProportionalScaleImages )
					imageWidth = GetProportionalScaledValue( imageWidth );
				usedWidth = (int)( (unsigned int)usedWidth + (unsigned int)imageWidth );
			}
			++index;
		} while ( index < _imageDar.Count() );
	}
	int textWidth = (int)( (unsigned int)wide - (unsigned int)usedWidth );
	if ( textWidth >= 0 )
	{
		int imageWidth, imageHeight;
		_textImage->GetSize( imageWidth, imageHeight );
		_textImage->SetSize( textWidth, imageHeight );
	}
}

void Label::EnsureImageCapacity( int count )
{
	while ( _imageDar.Count() <= count )
		AddImage( NULL, 0 );
}

void Label::SetImageAtIndex( int index, IImage* image, int offset )
{
	EnsureImageCapacity( index );
	if ( _imageDar.Element( index ).image != image || _imageDar.Element( index ).offset != offset )
	{
		_imageDar.Element( index ).image = image;
		_imageDar.Element( index ).offset = (short)offset;
		InvalidateLayout( false, false );
	}
}

int Label::AddImage( IImage* image, int offset )
{
	int index = _imageDar.AddToTail();
	_imageDar.Element( index ).image = image;
	_imageDar.Element( index ).offset = (short)offset;
	_imageDar.Element( index ).xpos = -1;
	_imageDar.Element( index ).width = -1;
	InvalidateLayout( false, false );
	return index;
}

int Label::SetTextImageIndex( int index )
{
	if ( index == _textImageIndex )
		return _textImageIndex;

	EnsureImageCapacity( index );
	int oldIndex = _textImageIndex;
	_imageDar[oldIndex].image = NULL;
	if ( index >= 0 )
		_imageDar[index].image = _textImage;
	_textImageIndex = index;
	return oldIndex;
}

void Label::SizeToContents()
{
	int width;
	int height;
	GetContentSize( width, height );
	Panel::SetSize( width, height );
}

//-----------------------------------------------------------------------------
// Purpose: Construct the label
//-----------------------------------------------------------------------------
void Label::Init()
{
    cse::localization::RememberControl(this);
	_textColorState = CS_NORMAL;
	_textInset[0] = 0;
	_textInset[1] = 0;
	_hotkey = 0;
	_associate = NULL;
	_contentAlignment = a_west;
	_associateName = NULL;
	_fontOverrideName = NULL;
	m_bWrap = false;
	m_bProportionalScaleImages = true;
}

void Label::SetProportionalScaleImages( bool bScale )
{
	m_bProportionalScaleImages = bScale;
}

void Label::SetWrap( bool bWrap )
{
	m_bWrap = bWrap;
	_textImage->SetWrap( bWrap );
}

Label::Label( Panel* parent, const char* name, const char* text ) : Panel( parent, name )
{
	Init();
	_textImage = new TextImage( text );
	_textImage->SetColor( Color( 0, 0, 0, 0 ) );
	const char* displayText = text ? text : "";
	_textImage->SetText( displayText );
	if ( displayText[0] == '#' )
		SetHotkey( CalculateHotkey( localize()->Find( displayText ) ) );
	else
		SetHotkey( CalculateHotkey( displayText ) );
	InvalidateLayout( false, false );
	Repaint();
	_textImageIndex = AddImage( _textImage, 0 );
}

Label::Label( Panel* parent, const char* name, const wchar_t* text ) : Panel( parent, name )
{
	Init();
	_textImage = new TextImage( text );
	_textImage->SetColor( Color( 0, 0, 0, 0 ) );
	_textImage->SetText( text );
	wchar_t hotkey = CalculateHotkey( text );
	SetHotkey( hotkey );
	InvalidateLayout( false, false );
	Repaint();
	_textImageIndex = Label::AddImage( _textImage, 0 );
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
Label::~Label()
{
    cse::localization::ForgetControl(this);
	delete _textImage;
	if ( _associateName != NULL )
	{
		delete[] _associateName;
		_associateName = NULL;
	}
	if ( _fontOverrideName != NULL )
	{
		delete[] _fontOverrideName;
		_fontOverrideName = NULL;
	}
}

void Label::OnSetText( KeyValues* params )
{
	KeyValues* text = params->FindKey( "text", false );
	if ( !text )
		return;
	if ( text->GetDataType( NULL ) == KeyValues::TYPE_STRING )
		SetText( text->GetString( NULL, "" ) );
	else if ( text->GetDataType( NULL ) == KeyValues::TYPE_WSTRING )
		SetText( text->GetWString( NULL, L"" ) );
}

void Label::OnDialogVariablesChanged( KeyValues* dialogVariables )
{
    cse::localization::BindVariables(_textImage, dialogVariables);
    cse::localization::PreserveTextBinding preserve(_textImage);
	StringIndex_t symbol = _textImage->GetUnlocalizedTextSymbol();
	if ( symbol == (StringIndex_t)-1 )
		return;
	wchar_t text[1024];
	localize()->ConstructString( text, sizeof( text ), symbol, dialogVariables );
	SetText( text );
}

void Label::ApplySchemeSettings( IScheme* scheme )
{
	Panel::ApplySchemeSettings( scheme );
	if ( _fontOverrideName != NULL )
	{
		bool hdProportional = IsHDProportional();
		bool proportional = IsProportional();
		HFont font = scheme->GetFontEx( _fontOverrideName, proportional, hdProportional );
		SetFont( font );
	}
	if ( GetFont() == 0 )
	{
		bool hdProportional = IsHDProportional();
		bool proportional = IsProportional();
		HFont font = scheme->GetFontEx( "Default", proportional, hdProportional );
		SetFont( font );
	}

    SetFont(smoked::TextFont(this, scheme, GetFont()));

	int wide;
	int tall;
	if ( m_bWrap )
	{
		GetSize( wide, tall );
		wide = (int)( (unsigned int)wide - (unsigned int)_textInset[0] );
		_textImage->SetSize( wide, tall );
		_textImage->RecalculateNewLinePositions();
	}
	else
	{
		_textImage->GetContentSize( wide, tall );
		_textImage->SetSize( wide, tall );
	}

	for ( int index = 0; index < _imageDar.Count(); ++index )
	{
		if ( _imageDar[index].image != NULL && index != _textImageIndex )
			_imageDar[index].image = NULL;
	}

	SetDisabledFgColor1( GetSchemeColor( "DisabledFgColor1", scheme ) );
	SetDisabledFgColor2( GetSchemeColor( "DisabledFgColor2", scheme ) );
	SetBgColor( GetSchemeColor( "LabelBgColor", scheme ) );
	const char* textColor;
	switch ( _textColorState )
	{
	case CS_DULL:
		textColor = "LabelDimText";
		break;
	case CS_BRIGHT:
		textColor = "BrightControlText";
		break;
	case CS_LIGHT:
		textColor = "BrightBaseText";
		break;
	default:
		textColor = "BaseText";
		break;
	}
	SetFgColor( GetSchemeColor( textColor, scheme ) );
	_associateColor = GetSchemeColor( "BrightControlText", scheme );
}

const char* Label::GetDescription()
{
	static char description[1024];
	const char* parentDescription = Panel::GetDescription();
	_snprintf( description, sizeof( description ),
		"%s, string labelText, string associate, alignment textAlignment, int wrap, int dulltext, int brighttext, string font",
		parentDescription );
	return description;
}

void Label::OnSizeChanged( int width, int height )
{
	InvalidateLayout( false, false );
	Panel::OnSizeChanged( width, height );
}

void Label::OnRequestFocus( VPANEL subFocus, VPANEL defaultPanel )
{
	if ( _associate != NULL && subFocus == GetVPanel() && !Panel::IsBuildModeActive() )
		_associate->RequestFocus( 0 );
	else
		Panel::OnRequestFocus( subFocus, defaultPanel );
}

static int LabelPaintAdd( int value, int offset )
{
	return (int)( (unsigned int)value + (unsigned int)offset );
}

static int LabelPaintSubtract( int value, int offset )
{
	return (int)( (unsigned int)value - (unsigned int)offset );
}

//-----------------------------------------------------------------------------
// Purpose: overridden main drawing function for the panel
//-----------------------------------------------------------------------------
void Label::Paint()
{
    const bool centerCaption = smoked::CenterCaption<Button>(this);
    const int textInsetX = centerCaption ? 0 : _textInset[0];
    const int textInsetY = centerCaption ? 0 : _textInset[1];

	int left, top, right, bottom;
	ComputeAlignment( left, top, right, bottom );

	// calculate who our associate is if we haven't already
	if ( _associateName )
	{
		Panel* associate = FindSiblingByName( _associateName );
		SetAssociatedControl( associate );
		delete[] _associateName;
		_associateName = NULL;
	}
	int labelWidth, labelHeight;
	Panel::GetSize( labelWidth, labelHeight );
	int x = left;
	int imageTop = LabelPaintAdd( top, textInsetY );
	for ( int index = 0; index < _imageDar.Count(); ++index )
	{
		TImageInfo& info = _imageDar[index];
		IImage* image = info.image;
		if ( !image )
			continue;

		int originalWidth, originalHeight;
		image->GetSize( originalWidth, originalHeight );
		int imageWidth, imageHeight;
		if ( image == _textImage || !m_bProportionalScaleImages )
		{
			imageWidth = originalWidth;
			imageHeight = originalHeight;
		}
		else
		{
			imageWidth = GetProportionalScaledValue( originalWidth );
			imageHeight = GetProportionalScaledValue( originalHeight );
			image->SetSize( imageWidth, imageHeight );
		}
		int imageX = LabelPaintAdd( x, info.offset );
		if ( index == _textImageIndex )
			imageX = LabelPaintAdd( imageX, textInsetX );
		if ( info.xpos >= 0 )
			imageX = info.xpos;
		int imageY = imageTop;
		image->SetPos( imageX, imageY );
		if ( ( centerCaption || _contentAlignment == a_west || _contentAlignment == a_center || _contentAlignment == a_east )
			 && imageHeight < LabelPaintSubtract( bottom, top ) )
		{
			int unusedHeight = LabelPaintSubtract( LabelPaintSubtract( bottom, imageHeight ), top );
			imageY = LabelPaintAdd( imageTop, unusedHeight / 2 );
			image->SetPos( imageX, imageY );
		}
		if ( info.width >= 0 && imageWidth > info.width )
			image->SetSize( info.width, imageHeight );

		// if it's the basic text image then draw specially
		if ( image == _textImage )
		{
			if ( IsEnabled() )
			{
				bool associateFocused = false;
				if ( _associate )
				{
					IInput* inputInterface = input();
					IPanel* panels = ipanel();
					VPANEL associate = _associate->GetVPanel();
					VPANEL focus = inputInterface->GetFocus();
					associateFocused = panels->HasParent( focus, associate );
				}
				if ( associateFocused )
					_textImage->SetColor( _associateColor );
				else
				{
					Color color = GetFgColor();
					_textImage->SetColor( color );
				}
				_textImage->Paint();
			}
			else
			{
				int yOffset = GetProportionalScaledValue( 1 );
				int xOffset = GetProportionalScaledValue( 1 );
				_textImage->SetPos( LabelPaintAdd( imageX, xOffset ), LabelPaintAdd( imageY, yOffset ) );
				_textImage->SetColor( _disabledFgColor1 );
				_textImage->Paint();
				surface()->DrawFlushText();

				// overlayed image
				_textImage->SetPos( imageX, imageY );
				_textImage->SetColor( _disabledFgColor2 );
				_textImage->Paint();
			}
		}
		else
		{
			image->Paint();
		}
		x = LabelPaintAdd( imageWidth, imageX );
		image->SetSize( originalWidth, originalHeight );
	}
}

void Label::ApplySettings( KeyValues* settings )
{
	Panel::ApplySettings( settings );
	const char* text = settings->GetString( "labelText", NULL );
	if ( text )
	{
		if ( text[0] == '%' && text[strlen( text ) - 1] == '%' )
		{
			char token[256];
            const int tokenLength = _snprintf( token, sizeof( token ), "#var_%s", text );
            if ( tokenLength >= 0 && tokenLength < (int)sizeof( token ) )
            {
                wchar_t unicodeVariable[256];
                localize()->ConvertANSIToUnicode( text, unicodeVariable, sizeof( unicodeVariable ) );
                localize()->AddString( token + 1, unicodeVariable, "" );
                SetText( token );
            }
            else
            {
                // too long for a variable token; show it as plain text instead of a truncated token that could collide
                SetText( text );
            }
		}
		else
		{
			SetText( text );
		}
	}

	const char* alignment = settings->GetString( "textAlignment", "" );
	if ( _stricmp( alignment, "north-west" ) == 0 )
		SetContentAlignment( a_northwest );
	else if ( _stricmp( alignment, "north" ) == 0 )
		SetContentAlignment( a_north );
	else if ( _stricmp( alignment, "north-east" ) == 0 )
		SetContentAlignment( a_northeast );
	else if ( _stricmp( alignment, "west" ) == 0 )
		SetContentAlignment( a_west );
	else if ( _stricmp( alignment, "center" ) == 0 )
		SetContentAlignment( a_center );
	else if ( _stricmp( alignment, "east" ) == 0 )
		SetContentAlignment( a_east );
	else if ( _stricmp( alignment, "south-west" ) == 0 )
		SetContentAlignment( a_southwest );
	else if ( _stricmp( alignment, "south" ) == 0 )
		SetContentAlignment( a_south );
	else if ( _stricmp( alignment, "south-east" ) == 0 )
		SetContentAlignment( a_southeast );

	const char* associate = settings->GetString( "associate", "" );
	if ( associate[0] )
	{
		_associateName = new char[strlen( associate ) + 1];
		strcpy( _associateName, associate );
	}
	if ( settings->GetInt( "dulltext", 0 ) == 1 )
		SetTextColorState( CS_DULL );
	else if ( settings->GetInt( "brighttext", 0 ) == 1 )
		SetTextColorState( CS_BRIGHT );
	else
		SetTextColorState( CS_NORMAL );

	const char* fontName = settings->GetString( "font", "" );
	ISchemeManager* schemes = scheme();
	HScheme schemeHandle = GetScheme();
	IScheme* fonts = schemes->GetIScheme( schemeHandle );
	if ( fontName[0] )
	{
		delete[] _fontOverrideName;
		_fontOverrideName = new char[strlen( fontName ) + 1];
		strcpy( _fontOverrideName, fontName );
		bool hdProportional = IsHDProportional();
		bool proportional = IsProportional();
		SetFont( fonts->GetFontEx( _fontOverrideName, proportional, hdProportional ) );
	}
	else if ( _fontOverrideName )
	{
		delete[] _fontOverrideName;
		_fontOverrideName = NULL;
		bool hdProportional = IsHDProportional();
		bool proportional = IsProportional();
		SetFont( fonts->GetFontEx( "Default", proportional, hdProportional ) );
	}
	m_bWrap = settings->GetInt( "wrap", 0 ) > 0;
	_textImage->SetWrap( m_bWrap );
	InvalidateLayout( true, false );
}

void Label::GetSettings( KeyValues* settings )
{
	Panel::GetSettings( settings );
	// Holds any labelText TextImage keeps: up to 32766 wide characters, each at most 4 UTF-8 bytes.
	constexpr int LabelTextWideCharacters = 32766;
	constexpr int Utf8BytesPerWideCharacter = 4;
	constexpr int LabelTextBytes = LabelTextWideCharacters * Utf8BytesPerWideCharacter + 1;
	std::unique_ptr<char[]> labelText( new char[LabelTextBytes] );
	char* buffer = labelText.get();
	buffer[0] = '\0';
	_textImage->GetUnlocalizedText( buffer, LabelTextBytes );
	const char* text = _strnicmp( buffer, "#var_", 5 ) == 0 ? buffer + 5 : buffer;
	settings->SetString( "labelText", text );
	const char* alignment;
	switch ( _contentAlignment )
	{
	case a_northwest:
		alignment = "north-west";
		break;
	case a_north:
		alignment = "north";
		break;
	case a_northeast:
		alignment = "north-east";
		break;
	case a_center:
		alignment = "center";
		break;
	case a_east:
		alignment = "east";
		break;
	case a_southwest:
		alignment = "south-west";
		break;
	case a_south:
		alignment = "south";
		break;
	case a_southeast:
		alignment = "south-east";
		break;
	default:
		alignment = "west";
		break;
	}
	settings->SetString( "textAlignment", alignment );
	if ( _associate )
		settings->SetString( "associate", _associate->GetName() );
	settings->SetInt( "dulltext", _textColorState == CS_DULL );
	settings->SetInt( "brighttext", _textColorState == CS_BRIGHT );
	if ( _fontOverrideName )
		settings->SetString( "font", _fontOverrideName );
	settings->SetInt( "wrap", m_bWrap );
}

bool Label::RequestInfo( KeyValues* output )
{
    if (automation::IsRequest(output->GetName())) {
        Panel::RequestInfo(output);
        wchar_t text[automation::MaxTextLength];
        GetText(text, automation::MaxTextLength);
        output->SetString(automation::RoleField, "label");
        output->SetWString(automation::TextField, text);
        return true;
    }
	if ( _stricmp( output->GetName(), "GetText" ) != 0 )
		return Panel::RequestInfo( output );

	wchar_t text[256];
	_textImage->GetText( text, 255 );
	output->SetWString( "text", text );
	return true;
}

}
