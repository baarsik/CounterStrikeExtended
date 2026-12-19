#include "SmokedGlass.h"
#include "../../public/localization_controls.h"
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

#include "ComboBox.h"
#include "Menu.h"
#include "MenuItem.h"
#include "TextImage.h"
#include "controls.h"

#include "../../engine/controls.h"
#include "vgui/Cursor.h"
#include "vgui/IInput.h"
#include "vgui/IScheme.h"
#include "vgui/KeyValues.h"
#include "AutomationInfo.h"

#include <climits>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <memory>

namespace vgui2
{
ComboBoxButton::ComboBoxButton( ComboBox* parent, const char* panelName, const char* text )
	: Button( parent, panelName, "" )
{
	m_DisabledBgColor = Color( 0, 0, 0, 0 );
	SetButtonActivationType( ACTIVATE_ONPRESSED );
	m_pImage = scheme()->GetImage( text, false );
}

void ComboBoxButton::Paint() {
    if (cse::ui::ControlsSmokedGlass()) {
        smoked::Chevron(GetWide(), GetTall(), 1, smoked::ColorOf(
            IsEnabled() ? cse::ui::Text : cse::ui::DisabledText), true);
        return;
    }
    Button::Paint();
}

ComboBoxButton::~ComboBoxButton()
{
}

void ComboBoxButton::ApplySchemeSettings( IScheme* pScheme )
{
	Button::ApplySchemeSettings( pScheme );

	SetDefaultBorder( pScheme->GetBorder( "ScrollBarButtonBorder" ) );

	// arrow changes color but the background doesnt.
	SetArmedColor( GetSchemeColor( "MenuButton/ArmedArrowColor", pScheme ),
		GetSchemeColor( "MenuButton/ButtonBgColor", pScheme ) );
	SetDepressedColor( GetSchemeColor( "MenuButton/ArmedArrowColor", pScheme ),
		GetSchemeColor( "MenuButton/ButtonBgColor", pScheme ) );
	SetDefaultColor( GetSchemeColor( "MenuButton/ButtonArrowColor", pScheme ),
		GetSchemeColor( "MenuButton/ButtonBgColor", pScheme ) );
	m_DisabledBgColor = GetSchemeColor( "ControlBG", pScheme );

	if ( m_pImage )
		AddImage( m_pImage, 0 );
}

//-----------------------------------------------------------------------------
// Purpose: Dim the arrow on the button when exiting the box
//			only if the menu is closed, so let the parent handle this.
//-----------------------------------------------------------------------------
void ComboBoxButton::OnCursorExited()
{
	CallParentFunction( new KeyValues( "CursorExited" ) );
}

Color ComboBoxButton::GetButtonBgColor()
{
	if ( IsEnabled() )
		return Button::GetButtonBgColor();

	return m_DisabledBgColor;
}

IBorder* ComboBoxButton::GetBorder( bool, bool, bool, bool )
{
	return NULL;
}

//-----------------------------------------------------------------------------
// Purpose: Constructor
// Input  : parent - parent class
//			panelName
//			numLines - number of lines in dropdown menu
//			allowEdit - whether combobox is editable or not
//-----------------------------------------------------------------------------
#pragma warning( suppress : 26495 )
ComboBox::ComboBox( Panel* parent, const char* panelName, int numLines, bool allowEdit )
	: TextEntry( parent, panelName )
{
	SetEditable( allowEdit );
	SetHorizontalScrolling( false ); // do not scroll, always Start at the beginning of the text.

	// create the drop-down menu
	m_pDropDown = new Menu( this, NULL );
	m_pDropDown->AddActionSignalTarget( this );

	// button to Activate menu
	m_pButton = new ComboBoxButton( this, NULL, "resource/icon_down" );
	m_pButton->SetCommand( "ButtonClicked" );
	m_pButton->AddActionSignalTarget( this );
	m_pDropDown->SetNumberOfVisibleItems( numLines );

	m_bHighlight = false;
	m_iDirection = DOWN;
	m_iOpenOffsetY = 0;
    cse::localization::RememberControl(this);
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
ComboBox::~ComboBox()
{
    cse::localization::ForgetControl(this);
	delete m_pDropDown;
	delete m_pButton;
}

bool ComboBox::RequestInfo(KeyValues* outputData) {
    if (!automation::IsRequest(outputData->GetName())) {
        return BaseClass::RequestInfo(outputData);
    }
    BaseClass::RequestInfo(outputData);
    outputData->SetString(automation::RoleField, "combobox");
    if (!m_pDropDown) {
        return true;
    }
    // The choices live in the closed drop-down menu, so they are reported without rectangles.
    const int activeItem = m_pDropDown->GetActiveItem();
    const int itemCount = m_pDropDown->GetItemCount();
    outputData->SetInt(automation::ItemCountField, itemCount);
    KeyValues* items = outputData->FindKey(automation::ItemsField, true);
    for (int row = 0; row < itemCount && row < automation::MaxItems; ++row) {
        const int itemID = m_pDropDown->GetMenuID(row);
        MenuItem* item = m_pDropDown->GetMenuItem(itemID);
        if (!item) {
            continue;
        }
        wchar_t text[automation::MaxTextLength];
        item->GetText(text, automation::MaxTextLength);
        KeyValues* entry = items->FindKey(automation::ItemKey(row).name, true);
        entry->SetWString(automation::TextField, text);
        entry->SetInt(automation::ItemRowField, row);
        entry->SetInt(automation::SelectedField, itemID == activeItem ? 1 : 0);
    }
    return true;
}

//-----------------------------------------------------------------------------
// Purpose: Set the number of items in the dropdown menu.
// Input  : numLines -  number of items in dropdown menu
//-----------------------------------------------------------------------------
void ComboBox::SetNumberOfEditLines( int numLines )
{
	m_pDropDown->SetNumberOfVisibleItems( numLines );
}

//-----------------------------------------------------------------------------
// Purpose: Updates a current item to the drop down
// Input  : wchar_t *itemText - name of dropdown menu item
//-----------------------------------------------------------------------------
bool ComboBox::IsItemIDValid( int itemID )
{
	return m_pDropDown->IsValidMenuID( itemID );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ComboBox::SetItemEnabled( const char* itemText, bool state )
{
	m_pDropDown->SetItemEnabled( itemText, state );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ComboBox::SetItemEnabled( int itemID, bool state )
{
	m_pDropDown->SetItemEnabled( itemID, state );
}

//-----------------------------------------------------------------------------
// Purpose: Remove all items from the drop down menu
//-----------------------------------------------------------------------------
void ComboBox::DeleteAllItems()
{
	m_pDropDown->DeleteAllItems();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
int ComboBox::GetItemCount()
{
	return m_pDropDown->GetItemCount();
}

//-----------------------------------------------------------------------------
// Purpose: Activate the item in the menu list, as if that menu item had been selected by the user
// Input  : itemID - itemID from AddItem in list of dropdown items
//-----------------------------------------------------------------------------
void ComboBox::ActivateItem( int itemID )
{
	m_pDropDown->ActivateItem( itemID );
}

//-----------------------------------------------------------------------------
// Purpose: Activate the item in the menu list, as if that menu item had been selected by the user
// Input  : itemID - itemID from AddItem in list of dropdown items
//-----------------------------------------------------------------------------
void ComboBox::ActivateItemByRow( int row )
{
	m_pDropDown->ActivateItemByRow( row );
}

//-----------------------------------------------------------------------------
// Purpose: Allows a custom menu to be used with the combo box
//-----------------------------------------------------------------------------
void ComboBox::SetMenu( Menu* menu )
{
	if ( m_pDropDown )
		m_pDropDown->MarkForDeletion();

	m_pDropDown = menu;
}

//-----------------------------------------------------------------------------
// Purpose: Sorts the items in the list
//-----------------------------------------------------------------------------
void ComboBox::SortItems()
{
}

//-----------------------------------------------------------------------------
// Purpose: return the index of the last selected item
//-----------------------------------------------------------------------------
int ComboBox::GetActiveItem()
{
	return m_pDropDown->GetActiveItem();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
KeyValues* ComboBox::GetItemUserData( int itemID )
{
	return m_pDropDown->GetItemUserData( itemID );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool ComboBox::IsDropdownVisible()
{
	return m_pDropDown->IsVisible();
}

//-----------------------------------------------------------------------------
// Purpose: Set the visiblity of the drop down menu button.
//-----------------------------------------------------------------------------
void ComboBox::SetDropdownButtonVisible( bool state )
{
	m_pButton->SetVisible( state );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ComboBox::OnMenuItemSelected()
{
	m_bHighlight = true;
	Repaint();
}

//-----------------------------------------------------------------------------
// Purpose: Sets the direction from the menu button the menu should open
//-----------------------------------------------------------------------------
void ComboBox::SetOpenDirection( MenuDirection_e direction )
{
	m_iDirection = direction;
}

//-----------------------------------------------------------------------------
// Purpose: Add an item to the drop down
// Input  : char *itemText - name of dropdown menu item
//-----------------------------------------------------------------------------
int ComboBox::AddItem( const char* itemText, const KeyValues* userData )
{
	// when the menu item is selected it will send the custom message "SetText"
	return m_pDropDown->AddMenuItem( itemText, new KeyValues( "SetText", "text", itemText ), this, userData );
}

//-----------------------------------------------------------------------------
// Purpose: Updates a current item to the drop down
// Input  : char *itemText - name of dropdown menu item
//-----------------------------------------------------------------------------
bool ComboBox::UpdateItem( int itemID, const char* itemText, const KeyValues* userData )
{
	if ( !m_pDropDown->IsValidMenuID( itemID ) )
		return false;

	// when the menu item is selected it will send the custom message "SetText"
	m_pDropDown->UpdateMenuItem( itemID, itemText, new KeyValues( "SetText", "text", itemText ), userData );
	InvalidateLayout( false, false );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Updates a current item to the drop down
// Input  : wchar_t *itemText - name of dropdown menu item
//-----------------------------------------------------------------------------
bool ComboBox::UpdateItem(int itemID, const wchar_t* itemText, const KeyValues* userData) {
    if (!m_pDropDown->IsValidMenuID(itemID)) {
        return false;
    }

    const std::size_t length = wcslen(itemText);
    if (length >= INT_MAX) {
        return false;
    }

    // Keep both the visible label and the selection command in their original Unicode form.
    m_pDropDown->UpdateMenuItem(itemID, itemText, new KeyValues("SetText", "text", itemText), userData);
    InvalidateLayout(false, false);
    return true;
}

int ComboBox::AddItem(const wchar_t* itemText, const KeyValues* userData) {
    // UTF-8 needs at most four bytes per wide character, plus the string terminator.
    constexpr std::size_t MaximumUtf8BytesPerWideCharacter = 4;
    constexpr std::size_t StringTerminatorBytes = 1;
    constexpr std::size_t MaximumWideCharacters =
        (INT_MAX - StringTerminatorBytes) / MaximumUtf8BytesPerWideCharacter;
    const std::size_t length = wcslen(itemText);
    if (length > MaximumWideCharacters) {
        return m_pDropDown->GetInvalidMenuID();
    }

    const int bufferBytes = static_cast<int>(length * MaximumUtf8BytesPerWideCharacter + StringTerminatorBytes);
    std::unique_ptr<char[]> panelName(new char[bufferBytes]{});
    localize()->ConvertUnicodeToANSI(itemText, panelName.get(), bufferBytes);

    // The converted name identifies the panel; rendering and selection retain the wide text.
    return m_pDropDown->AddMenuItem(
        panelName.get(), itemText, new KeyValues("SetText", "text", itemText), this, userData);
}

//-----------------------------------------------------------------------------
// Purpose: Called when a command is received from the menu
//			Changes the label text to be that of the command
// Input  : char *command - 
//-----------------------------------------------------------------------------
void ComboBox::OnCommand( const char* command )
{
	if ( !_stricmp( command, "ButtonClicked" ) )
		DoClick();

	TextEntry::OnCommand( command );
}

//-----------------------------------------------------------------------------
// Purpose: Called when the window loses focus; hides the menu
//-----------------------------------------------------------------------------
void ComboBox::OnKillFocus()
{
	SelectNoText();
}

void ComboBox::SetUseFallbackFont( bool bState, HFont hFallback )
{
	TextEntry::SetUseFallbackFont( bState, hFallback );
	m_pDropDown->SetUseFallbackFont( bState, hFallback );
}

//-----------------------------------------------------------------------------
// Purpose: hides the menu
//-----------------------------------------------------------------------------
void ComboBox::HideMenu()
{
	if ( !m_pDropDown )
		return;

	// hide the menu
	m_pDropDown->SetVisible( false );
	Repaint();
	OnHideMenu( m_pDropDown );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
KeyValues* ComboBox::GetActiveItemUserData()
{
	return m_pDropDown->GetItemUserData( GetActiveItem() );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : char *newtext - 
//-----------------------------------------------------------------------------
void ComboBox::OnSetText( const wchar_t* newtext )
{
	// see if the combobox text has changed, and if so, post a message detailing the new text
	const wchar_t* text = newtext;

	// check if the new text is a localized string, if so undo it
	if ( text[0] == L'#' )
	{
		char cbuf[255];
		localize()->ConvertUnicodeToANSI( text, cbuf, 255 );

		// try lookup in localization tables
		StringIndex_t unlocalizedTextSymbol = localize()->FindIndex( cbuf + 1 );
		if ( unlocalizedTextSymbol != (StringIndex_t)-1 )
			text = localize()->GetValueByIndex( unlocalizedTextSymbol );
	}

	wchar_t wbuf[255];
	GetText( wbuf, 254 );

	if ( wcscmp( wbuf, text ) )
	{
		// text has changed
		SetText( text );

		// fire off that things have changed
		PostActionSignal( new KeyValues( "TextChanged", "text", text ) );
		Repaint();
	}

	// close the box
	HideMenu();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ComboBox::DoMenuLayout()
{
    if (cse::ui::ControlsSmokedGlass()) {
        // The list continues the field: its font in compact rows, with item text over the field's text, as a
        // macOS pop-up menu opens.
        smoked::UseMenuMetrics(m_pDropDown, cse::ui::ComboMenuMetrics);
        smoked::UseMenuFieldFont(m_pDropDown, GetFont());
        const int textShift = (std::max)(0, smoked::Pixels(cse::ui::MenuPadding + cse::ui::ComboMenuMetrics.textInset) -
            smoked::Pixels(cse::ui::FieldTextInset));
        // A narrow field must not force long command or translated captions into ellipses.
        m_pDropDown->SetFixedWidth(0);
        m_pDropDown->SetMinimumWidth(GetWide() + textShift);
        m_pDropDown->MakeReadyForUse();
        m_pDropDown->PerformLayout();
        int x = 0;
        int y = GetTall();
        if (m_iDirection == CURSOR) {
            input()->GetCursorPos(x, y);
        } else if (m_iDirection == ALIGN_WITH_PARENT && GetVParent()) {
            ParentLocalToScreen(x, y);
            y += m_iOpenOffsetY;
        } else {
            LocalToScreen(x, y);
        }
        if (m_iDirection != CURSOR) {
            x -= textShift;
        }
        const int gap = smoked::Pixels(cse::ui::ComboDropDownGap);
        if (m_iDirection == UP) {
            y -= GetTall() + m_pDropDown->GetTall() + gap;
        } else {
            y += gap;
        }
        int screenWide = 0;
        int screenTall = 0;
        surface()->GetScreenSize(screenWide, screenTall);
        x = (std::clamp)(x, gap, (std::max)(gap, screenWide - m_pDropDown->GetWide() - gap));
        y = (std::clamp)(y, gap, (std::max)(gap, screenTall - m_pDropDown->GetTall() - gap));
        m_pDropDown->SetPos(x, y);
        return;
    }
	// move the menu to the correct place below the button
	int x, y, wide, tall;
	GetSize( wide, tall );

	if ( m_iDirection == CURSOR )
	{
		// force the menu to appear where the mouse button was pressed
		input()->GetCursorPos( x, y );
	}
	else if ( m_iDirection == ALIGN_WITH_PARENT && GetVParent() )
	{
		x = 0;
		y = tall;
		ParentLocalToScreen( x, y );
		x -= GetProportionalScaledValue( 1 );
		y += m_iOpenOffsetY;
	}
	else
	{
		x = 0;
		y = tall;
		LocalToScreen( x, y );
	}

	int menuWide, menuTall;
	m_pDropDown->GetSize( menuWide, menuTall );

	int boxWide, boxTall;
	GetSize( boxWide, boxTall );

	if ( m_iDirection == UP )
		m_pDropDown->SetPos( x, y - menuTall - boxTall - GetProportionalScaledValue( 1 ) );
	else if ( m_iDirection == DOWN )
		m_pDropDown->SetPos( x, y + GetProportionalScaledValue( 1 ) );
	else
		m_pDropDown->SetPos( x + GetProportionalScaledValue( 1 ), y + GetProportionalScaledValue( 1 ) );

	// reset the width of the drop down menu to be the width of the combo box
	m_pDropDown->SetFixedWidth( GetWide() );
}

//-----------------------------------------------------------------------------
// Purpose: Handles hotkey accesses
// FIXME: make this open different directions as necessary see menubutton.
//-----------------------------------------------------------------------------
void ComboBox::DoClick()
{
	// menu is already visible, hide the menu
	if ( m_pDropDown->IsVisible() )
	{
		HideMenu();
		return;
	}

	// do nothing if menu is not enabled
	if ( !m_pDropDown->IsEnabled() )
		return;

	// force the menu to Think
	m_pDropDown->PerformLayout();

	wchar_t name[255];
	GetText( name, 255 );

	for ( int i = 0; i < m_pDropDown->GetItemCount(); i++ )
	{
		wchar_t menuItemName[255];
		m_pDropDown->GetMenuItem( m_pDropDown->GetMenuID( i ) )->GetText( menuItemName, 255 );

		if ( !wcscmp( menuItemName, name ) )
		{
			m_pDropDown->SetCurrentlyHighlightedItem( m_pDropDown->GetMenuID( i ) );
			break;
		}
	}

	// reset the dropdown's position
	DoMenuLayout();

	// make sure we're at the top of the draw order (and therefore our children as well)
	// this important to make sure the menu will be drawn in the foreground
	MoveToFront();

	// notify
	OnShowMenu( m_pDropDown );
	// show the menu
	m_pDropDown->SetVisible( true );
	// bring to focus
	m_pDropDown->RequestFocus( 0 );

	// no text is highlighted when the menu is opened
	SelectNoText();

	// highlight the arrow while menu is open
	m_pButton->SetArmed( true );

	Repaint();
}

//-----------------------------------------------------------------------------
// Purpose: shows the menu
//-----------------------------------------------------------------------------
void ComboBox::ShowMenu()
{
	if ( !m_pDropDown )
		return;

	// hide the menu
	m_pDropDown->SetVisible( false );
	DoClick();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ComboBox::MoveAlongMenuItemList( int direction )
{
	wchar_t name[255];
	GetText( name, 254 );

	int itemToSelect = -1;
	for ( int i = 0; i < m_pDropDown->GetItemCount(); i++ )
	{
		wchar_t menuItemName[255];
		m_pDropDown->GetMenuItem( m_pDropDown->GetMenuID( i ) )->GetText( menuItemName, 254 );

		if ( !wcscmp( menuItemName, name ) )
		{
			itemToSelect = i;
			break;
		}
	}

	if ( itemToSelect < 0 )
		return;

	int newItem = itemToSelect + direction;
	if ( newItem < 0 )
		newItem = 0;
	else if ( newItem >= m_pDropDown->GetItemCount() )
		newItem = m_pDropDown->GetItemCount() - 1;

	wchar_t menuItemName[255];
	m_pDropDown->GetMenuItem( m_pDropDown->GetMenuID( newItem ) )->GetText( menuItemName, 255 );
	OnSetText( menuItemName );
	SelectAllText( false );
	m_pDropDown->ActivateItemByRow( newItem );
}

//-----------------------------------------------------------------------------
// Purpose: Layout the format of the combo box for drawing on screen
//-----------------------------------------------------------------------------
bool ComboBox::GetSelectedRange(int& start, int& end) {
    if (cse::ui::ControlsSmokedGlass() && !IsEditable()) {
        start = -1;
        end = -1;
        return false;
    }
    return TextEntry::GetSelectedRange(start, end);
}

void ComboBox::PaintBackground() {
    if (cse::ui::ControlsSmokedGlass() && !IsEditable()) {
        Panel::PaintBackground();
    } else {
        TextEntry::PaintBackground();
    }
}

void ComboBox::Paint() {
    if (!cse::ui::ControlsSmokedGlass() || IsEditable()) {
        TextEntry::Paint();
        return;
    }
    CUtlVector<wchar_t> value;
    value.AddMultipleToTail(GetTextLength() + 1);
    GetText(value.Base(), value.Count());
    CUtlVector<wchar_t> display;
    for (int index = 0; index < value.Count() - 1; ++index) {
        if (value[index] == L'&') {
            display.AddToTail(L'&');
        }
        display.AddToTail(value[index]);
    }
    display.AddToTail(L'\0');
    TextImage label(display.Base());
    label.SetFont(GetFont());
    label.SetColor(IsEnabled() ? GetFgColor() : smoked::ColorOf(cse::ui::DisabledText));
    const int inset = smoked::Pixels(cse::ui::FieldTextInset);
    const int arrow = m_pButton->IsVisible()
        ? smoked::Pixels(cse::ui::ComboButtonSize + cse::ui::ComboButtonInset + cse::ui::ComboButtonInset) : inset;
    const int tall = surface()->GetFontTall(GetFont());
    label.SetPos(inset, (GetTall() - tall) / 2);
    label.SetSize((std::max)(0, GetWide() - inset - arrow), tall);
    label.Paint();
}

void ComboBox::PerformLayout()
{
	int wide, tall;
	GetPaintSize( wide, tall );

	TextEntry::PerformLayout();

	int buttonTall = tall - GetProportionalScaledValue( 2 );
	int buttonWide = GetProportionalScaledValue( 16 );
	int buttonY = GetProportionalScaledValue( 2 );
	int buttonX = wide - GetProportionalScaledValue( 20 );
	m_pButton->SetBounds( buttonX, buttonY, buttonWide, buttonTall );

	if ( IsEditable() )
		SetCursor( dc_ibeam );
	else
		SetCursor( dc_arrow );

	m_pButton->SetEnabled( IsEnabled() );
    if (cse::ui::ControlsSmokedGlass()) {
        const int inset = smoked::Pixels(cse::ui::ComboButtonInset);
        const int side = smoked::Pixels(cse::ui::ComboButtonSize);
        m_pButton->SetBounds(GetWide() - side - inset, inset, side, (std::max)(0, GetTall() - inset - inset));
    }

	DoMenuLayout();
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *inResourceData - 
//-----------------------------------------------------------------------------
void ComboBox::ApplySchemeSettings( IScheme* pScheme )
{
	TextEntry::ApplySchemeSettings( pScheme );

	SetBorder( pScheme->GetBorder( "ComboBoxBorder" ) );
}

//-----------------------------------------------------------------------------
// Purpose: overloads TextEntry MousePressed
//-----------------------------------------------------------------------------
void ComboBox::OnMousePressed( MouseCode code )
{
	if ( !m_pDropDown )
		return;

	if ( !IsEnabled() )
		return;

	// make sure it's getting pressed over us (it may not be due to mouse capture)
	if ( !IsCursorOver() )
	{
		HideMenu();
		return;
	}

	if ( IsEditable() )
	{
		TextEntry::OnMousePressed( code );
		HideMenu();
	}
	else
	{
		// clicking on a non-editable text box just activates the drop down menu
		RequestFocus( 0 );
		DoClick();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Double-click acts the same as a single-click
//-----------------------------------------------------------------------------
void ComboBox::OnMouseDoublePressed( MouseCode code )
{
	if ( IsEditable() )
		TextEntry::OnMouseDoublePressed( code );
	else
		OnMousePressed( code );
}

//-----------------------------------------------------------------------------
// Purpose: Brighten the arrow on the button when entering the box
//-----------------------------------------------------------------------------
void ComboBox::OnCursorEntered()
{
	// want the arrow to go white when we enter the box 
	m_pButton->OnCursorEntered();
	TextEntry::OnCursorEntered();
}

//-----------------------------------------------------------------------------
// Purpose: Called when the menu is closed
//-----------------------------------------------------------------------------
void ComboBox::OnMenuClose()
{
	HideMenu();

	if ( HasFocus() )
	{
		SelectAllText( false );
	}
	else if ( m_bHighlight )
	{
		m_bHighlight = false;
		// we want the text to be highlighted when we request the focus
//		SelectAllOnFirstFocus(true);
		RequestFocus( 0 );
	}
	// if cursor is in this box or the arrow box
	else if ( IsCursorOver() )// make sure it's getting pressed over us (it may not be due to mouse capture)
	{
		SelectAllText( false );
		OnCursorEntered();
		// Get focus so the box will unhighlight if we click somewhere else.
		RequestFocus( 0 );
	}
	else
	{
		m_pButton->SetArmed( false );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Dim the arrow on the button when exiting the box
//-----------------------------------------------------------------------------
void ComboBox::OnCursorExited()
{
	// want the arrow to go grey when we exit the box if the menu is not open
	if ( m_pDropDown->IsVisible() )
		return;

	m_pButton->SetArmed( false );
	TextEntry::OnCursorExited();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ComboBox::OnSizeChanged( int wide, int tall )
{
	TextEntry::OnSizeChanged( wide, tall );

	// set the drawwidth.
	PerformLayout();

	int buttonWide, buttonTall;
	m_pButton->GetSize( buttonWide, buttonTall );
	SetDrawWidth( wide - buttonWide );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ComboBox::OnSetFocus()
{
	TextEntry::OnSetFocus();

	GotoTextEnd();
	SelectAllText( false );
}

void ComboBox::OnKeyCodeTyped( KeyCode code )
{
	switch ( code )
	{
	case KEY_ENTER:
	case KEY_SPACE:
		DoClick();
		break;

	case KEY_UP:
		if ( m_pDropDown->IsVisible() )
			MoveAlongMenuItemList( -1 );
		else
			TextEntry::OnKeyCodeTyped( code );
		break;

	case KEY_DOWN:
		if ( m_pDropDown->IsVisible() )
			MoveAlongMenuItemList( 1 );
		else
			TextEntry::OnKeyCodeTyped( code );
		break;

	default:
		TextEntry::OnKeyCodeTyped( code );
		break;
	}
}

void ComboBox::OnKeyTyped( wchar_t unichar )
{
	// don't play with key presses in edit mode
	if ( IsEditable() )
	{
		TextEntry::OnKeyTyped( unichar );
		return;
	}

	const int count = m_pDropDown->GetItemCount();
	if ( count <= 0 )
	{
		TextEntry::OnKeyTyped( unichar );
		return;
	}

	// The active item is an item ID while the search walks rows.
	const int activeItemID = m_pDropDown->GetActiveItem();
	int activeRow = -1;
	for ( int row = 0; row < count; row++ )
	{
		if ( m_pDropDown->GetMenuID( row ) == activeItemID )
		{
			activeRow = row;
			break;
		}
	}

	// Start after the active row and check it last, so each row is visited once.
	wchar_t menuItemName[255];
	for ( int step = 1; step <= count; step++ )
	{
		const int row = ( activeRow + step ) % count;
		MenuItem* item = m_pDropDown->GetMenuItem( m_pDropDown->GetMenuID( row ) );
		if ( !item )
		{
			continue;
		}

		item->GetText( menuItemName, 254 );
		if ( towlower( menuItemName[0] ) == towlower( unichar ) )
		{
			OnSetText( menuItemName );
			SelectAllText( false );
			m_pDropDown->ActivateItemByRow( row );
			return;
		}
	}
}

}

namespace vgui2 {
void ComboBox::RefreshLanguageText() {
    if (!cse::localization::ControlChanged(this) || IsEditable() || !m_pDropDown) {
        return;
    }
    const int selected = m_pDropDown->GetActiveItem();
    if (!m_pDropDown->IsValidMenuID(selected)) {
        return;
    }
    MenuItem* item = m_pDropDown->GetMenuItem(selected);
    if (!item) {
        return;
    }
    constexpr int DisplayTextCells = 32767;
    std::vector<wchar_t> rendered(DisplayTextCells, L'\0');
    item->GetText(rendered.data(), DisplayTextCells);
    // This setter is quiet. Activating the row or OnSetText would send
    // TextChanged and make an unchanged selection look like a user edit.
    TextEntry::SetText(rendered.data());
    InvalidateLayout(false, false);
    Repaint();
}

void ComboBox::OnThink() {
    BaseClass::OnThink();
    RefreshLanguageText();
}
} // namespace vgui2
