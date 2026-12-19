#include "SmokedGlass.h"
#include <vector>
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

#include "PropertySheet.h"

#include "Button.h"
#include "ComboBox.h"
#include "vgui/IInput.h"
#include "vgui/IScheme.h"
#include "vgui/IVGui.h"
#include "vgui/KeyValues.h"
#include "AutomationInfo.h"
#include "vgui_controls/Controls.h"

#include <string.h>
#include <wchar.h>

#ifndef _WIN32
#include <strings.h>
#define stricmp strcasecmp
#define strnicmp strncasecmp
#endif

namespace {
// Smoked tabs form a segmented control: a quiet track per row with a raised pill on the selected page.
// Options wraps the segments into balanced rows that fill the sheet's width.
constexpr int SmokedTabPadding = 24;
constexpr int SmokedTabGap = 8;
constexpr int SmokedTabRowHeight = 32;
constexpr int SmokedTrackInset = 3;
// The stock tab row height in proportional units.
constexpr int OriginalTabHeight = 28;
} // namespace

namespace vgui2
{
class PageTab : public Button
{
public:
	PageTab( Panel* parent, const char* panelName, const char* text, int maxTabWidth )
		: Button( parent, panelName, text )
	{
		SetCommand( new KeyValues( "TabPressed" ) );
		_active = false;
		requestingPrevTab = false;
		requestingNextTab = false;
		m_bMaxTabWidth = maxTabWidth;
	}

	~PageTab() override
	{
	}

    Color GetButtonFgColor() override;
    Color GetButtonBgColor() override {
        return cse::ui::ControlsSmokedGlass() ? Color(0, 0, 0, 0) : Button::GetButtonBgColor();
    }
    void PaintBackground() override;
    void PaintBorder() override;
    bool IsActive() const {
        return _active;
    }
	virtual void SetActive( bool state );
	bool CanBeDefaultButton() override;

    bool RequestInfo(KeyValues* outputData) override {
        if (!automation::IsRequest(outputData->GetName())) {
            return Button::RequestInfo(outputData);
        }
        Button::RequestInfo(outputData);
        outputData->SetString(automation::RoleField, "tab");
        outputData->SetInt(automation::SelectedField, _active ? 1 : 0);
        return true;
    }

	bool requestingPrevTab;
	bool requestingNextTab;

protected:
	IBorder* GetBorder( bool depressed, bool armed, bool selected, bool keyFocus ) override;
    void DrawFocusBorder(int x0, int y0, int x1, int y1) override;
	void OnMouseReleased( MouseCode code ) override;
	void OnMousePressed( MouseCode code ) override;
	void OnKeyCodeTyped( KeyCode code ) override;
	void ApplySchemeSettings( IScheme* scheme ) override;

private:
	bool	_active;
	Color	_textColor;
	Color	_dimTextColor;
	int		m_bMaxTabWidth;
};

Color PageTab::GetButtonFgColor()
{
    if (cse::ui::ControlsSmokedGlass()) {
        if (!IsEnabled()) {
            return smoked::ColorOf(cse::ui::DisabledText);
        }
        return smoked::ColorOf(_active || IsArmed() ? cse::ui::Text : cse::ui::SecondaryText);
    }
	return _active ? _textColor : _dimTextColor;
}

void PageTab::PaintBackground() {
    if (!cse::ui::ControlsSmokedGlass()) {
        Button::PaintBackground();
        return;
    }
    const float radius = static_cast<float>((std::max)(0, smoked::Pixels(cse::ui::ControlRadius) -
        smoked::Pixels(SmokedTrackInset)));
    if (_active) {
        smoked::Fill(0, 0, GetWide(), GetTall(), radius, smoked::ColorOf(cse::ui::SegmentSelected));
        // A one-pixel top highlight gives the pill a raised edge, like the selected segment of a system control.
        constexpr int HighlightHeight = 1;
        const int inset = static_cast<int>(radius);
        smoked::Fill(inset, 0, GetWide() - inset - inset, HighlightHeight, 0.0f,
            smoked::ColorOf(cse::ui::SegmentHighlight));
    } else if (IsArmed() && IsEnabled()) {
        smoked::Fill(0, 0, GetWide(), GetTall(), radius, smoked::ColorOf(cse::ui::Control));
    }
}

void PageTab::PaintBorder() {
    // The selected pill already marks the page; Smoked tabs draw no border or focus ring.
    if (!cse::ui::ControlsSmokedGlass()) {
        Button::PaintBorder();
    }
}

void PageTab::DrawFocusBorder(int x0, int y0, int x1, int y1) {
    if (!cse::ui::ControlsSmokedGlass()) {
        Button::DrawFocusBorder(x0, y0, x1, y1);
    }
}

void PageTab::SetActive( bool state )
{
	_active = state;
	InvalidateLayout( false, false );
	Repaint();
}

bool PageTab::CanBeDefaultButton()
{
	return false;
}

IBorder* PageTab::GetBorder( bool, bool, bool, bool )
{
	return scheme()->GetIScheme( GetScheme() )->GetBorder( _active ? "TabActiveBorder" : "TabBorder" );
}

void PageTab::OnMouseReleased( MouseCode )
{
	if ( IsUseCaptureMouseEnabled() )
		input()->SetMouseCapture( 0 );

	SetSelected( false );
	Repaint();
}

void PageTab::OnMousePressed( MouseCode code )
{
	if ( code == MOUSE_RIGHT )
	{
		PostActionSignal( new KeyValues( "OpenContextMenu", "itemID", -1 ) );
		return;
	}

	if ( IsEnabled() && IsMouseClickEnabled( code ) && IsUseCaptureMouseEnabled() )
	{
		RequestFocus( 0 );
		FireActionSignal();
		SetSelected( true );
		Repaint();
		input()->SetMouseCapture( GetVPanel() );
	}
}

void PageTab::OnKeyCodeTyped( KeyCode code )
{
	if ( code == KEY_LEFT )
		requestingPrevTab = true;
	else if ( code == KEY_RIGHT )
		requestingNextTab = true;

	Panel::OnKeyCodeTyped( code );
}

void PageTab::ApplySchemeSettings( IScheme* scheme )
{
	Button::ApplySchemeSettings( scheme );
	_textColor = GetSchemeColor( "BrightControlText", GetFgColor(), scheme );
	_dimTextColor = GetSchemeColor( "FgColorDim", GetFgColor(), scheme );

	// draw the border underneath the buttons, with a break
	int wide, tall;
	GetSize( wide, tall );
	int contentWide, contentTall;
	GetContentSize( contentWide, contentTall );
	wide = contentWide + (cse::ui::ControlsSmokedGlass() ? smoked::Pixels(SmokedTabPadding)
        : GetProportionalScaledValue(10));
	if ( wide < m_bMaxTabWidth )
		wide = m_bMaxTabWidth;

	SetSize( wide, tall );
}

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
PropertySheet::PropertySheet( Panel* parent, const char* panelName ) : BaseClass( parent, panelName )
{
	_activePage = NULL;
	_activeTab = NULL;
	_tabWidth = GetProportionalScaledValue( 64 );
	_tabHeight = GetProportionalScaledValue( OriginalTabHeight );
	_activeTabIndex = 0;
	_showTabs = true;
	_combo = NULL;
	_tabFocus = false;
}

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
PropertySheet::PropertySheet( Panel* parent, const char* panelName, ComboBox* combo ) : BaseClass( parent, panelName )
{
	_activePage = NULL;
	_activeTab = NULL;
	_tabWidth = GetProportionalScaledValue( 64 );
	_tabHeight = GetProportionalScaledValue( OriginalTabHeight );
	_activeTabIndex = 0;
	_combo = combo;
	_combo->AddActionSignalTarget( this );
	_showTabs = false;
	_tabFocus = false;
}

// The tab row height is a proportional value, and the styles scale proportional values differently. A sheet
// built in one style would keep that style's row height after a change, so the first scheme pass after a change
// scales it again.
void PropertySheet::ApplySchemeSettings(IScheme* scheme) {
    if (cse::ui::ControlsStyleChanged(this)) {
        _tabHeight = GetProportionalScaledValue(OriginalTabHeight);
    }
    BaseClass::ApplySchemeSettings(scheme);
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
PropertySheet::~PropertySheet()
{
}

//-----------------------------------------------------------------------------
// Purpose: adds a page to the sheet
// Input  : *page - 
//			*title - 
//-----------------------------------------------------------------------------
void PropertySheet::AddPage( Panel* page, const char* title )
{
	if ( !page || _pages.HasElement( page ) )
		return;

	PageTab* tab = new PageTab( this, "tab", title, _tabWidth );
	if ( _showTabs )
	{
		tab->AddActionSignalTarget( this );
	}
	else if ( _combo )
	{
		_combo->AddItem( title, NULL );
	}

	_pageTabs.AddElement( tab );
	_pages.AddElement( page );
	page->SetParent( this );
	page->AddActionSignalTarget( this );
	PostMessage( page, new KeyValues( "ResetData" ), 0.0f );
	page->SetVisible( false );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *page - 
//-----------------------------------------------------------------------------
void PropertySheet::SetActivePage( Panel* page )
{
	// walk the list looking for this page
	int index = _pages.FindElement( page );
	if ( index >= 0 )
		ChangeActiveTab( index );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : pixels - 
//-----------------------------------------------------------------------------
void PropertySheet::SetTabWidth( int pixels )
{
	_tabWidth = pixels;
	InvalidateLayout( false, false );
}

//-----------------------------------------------------------------------------
// Purpose: returns the width the tabs take as PerformLayout places them, 1 pixel apart
//-----------------------------------------------------------------------------
int PropertySheet::GetTabsWide()
{
	if ( !_showTabs )
	{
		return 0;
	}

	constexpr int TabGap = 1;
	int tabsWide = 0;
	const int count = _pageTabs.GetCount();
	for ( int i = 0; i < count; i++ )
	{
		tabsWide += _pageTabs[i]->GetWide() + TabGap;
	}
	return count > 0 ? tabsWide - TabGap : 0;
}

//-----------------------------------------------------------------------------
// Purpose: gets a pointer to the currently active page
// Output : Panel
//-----------------------------------------------------------------------------
Panel* PropertySheet::GetActivePage()
{
	return _activePage;
}

//-----------------------------------------------------------------------------
// Purpose: gets a pointer to the currently active tab
// Output : Panel
//-----------------------------------------------------------------------------
Panel* PropertySheet::GetActiveTab()
{
	return _activeTab;
}

//-----------------------------------------------------------------------------
// Purpose: returns the number of panels in the sheet
// Output : Panel
//-----------------------------------------------------------------------------
int PropertySheet::GetNumPages()
{
	return _pages.GetCount();
}

//-----------------------------------------------------------------------------
// Purpose: returns the name contained in the active tab
// Input  : a text buffer to contain the output 
//-----------------------------------------------------------------------------
void PropertySheet::GetActiveTabTitle( char* textOut, int bufferLen )
{
	if ( _activeTab )
		_activeTab->GetText( textOut, bufferLen );
}

//-----------------------------------------------------------------------------
// Purpose: returns the name contained in the active tab
// Input  : a text buffer to contain the output 
//-----------------------------------------------------------------------------
bool PropertySheet::GetTabTitle( int tabIndex, char* textOut, int bufferLen )
{
	if ( tabIndex < 0 || tabIndex >= _pageTabs.GetCount() )
		return false;

	_pageTabs[tabIndex]->GetText( textOut, bufferLen );
	return true;
}

int PropertySheet::GetActivePageNum()
{
	return _pages.FindElement( _activePage );
}

//-----------------------------------------------------------------------------
// Purpose: Switches the active panel
// Input  : *panel - 
//-----------------------------------------------------------------------------
void PropertySheet::OnTabPressed( Panel* panel )
{
	// look for the tab in the list
	for ( int i = 0; i < _pageTabs.GetCount(); i++ )
	{
		if ( _pageTabs[i] == panel )
		{
			// flip to the new tab
			ChangeActiveTab( i );
			return;
		}
	}
}

Panel* PropertySheet::GetPage( int pageIndex )
{
	return _pages[pageIndex];
}

//-----------------------------------------------------------------------------
// Purpose: disables page "i"
// Input  : the tab title of the page to disable
//-----------------------------------------------------------------------------
void PropertySheet::DisablePage( const char* title )
{
	EnDisPage( title, false );
}

//-----------------------------------------------------------------------------
// Purpose: enables page "i"
// Input  : the tab title of the page to enabled
//-----------------------------------------------------------------------------
void PropertySheet::EnablePage( const char* title )
{
	EnDisPage( title, true );
}

//-----------------------------------------------------------------------------
// Purpose: disables page "i"
// Input  : the tab title of the page to disable
//-----------------------------------------------------------------------------
void PropertySheet::EnDisPage( const char* title, bool state )
{
	for ( int i = 0; i < _pageTabs.GetCount(); i++ )
	{
		if ( _showTabs )
		{
			char text[50];
			_pageTabs[i]->GetText( text, sizeof( text ) );
			if ( strnicmp( title, text, strlen( text ) ) == 0 )
				_pageTabs[i]->SetEnabled( state );
		}
		else
		{
			_combo->SetItemEnabled( title, state );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: catches the opencontextmenu event
//-----------------------------------------------------------------------------
void PropertySheet::OnOpenContextMenu()
{
	// tell parent
	PostActionSignal( new KeyValues( "OpenContextMenu" ) );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void PropertySheet::OnApplyButtonEnable()
{
	// tell parent
	PostActionSignal( new KeyValues( "ApplyButtonEnable" ) );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void PropertySheet::OnFindDefaultButton()
{
	if ( GetVParent() )
		PostMessage( GetVParent(), new KeyValues( "FindDefaultButton" ), 0.0f );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
bool PropertySheet::RequestFocusPrev( VPANEL panel )
{
	if ( _showTabs && _activeTab )
	{
		if ( !_tabFocus )
		{
			if ( GetVParent() )
				PostMessage( GetVParent(), new KeyValues( "FindDefaultButton" ), 0.0f );

			_activeTab->RequestFocus( -1 );
			_tabFocus = true;
			return true;
		}

		if ( _activeTab->requestingPrevTab )
		{
			_activeTab->requestingPrevTab = false;
			ChangeActiveTab( _activeTabIndex - 1 );
			return true;
		}
	}

	_tabFocus = false;
	return BaseClass::RequestFocusPrev( panel );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
bool PropertySheet::RequestFocusNext( VPANEL panel )
{
	if ( !_tabFocus || !_activePage || !_activeTab )
		return BaseClass::RequestFocusNext( panel );

	if ( _activeTab->requestingNextTab )
	{
		_activeTab->requestingNextTab = false;
		ChangeActiveTab( _activeTabIndex + 1 );
		return true;
	}

	_activePage->RequestFocus( 1 );
	_tabFocus = false;
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Gets the panel with the specified hotkey, from the current page
//-----------------------------------------------------------------------------
Panel* PropertySheet::HasHotkey( wchar_t key )
{
	if ( _activePage )
	{
		for ( int i = 0; i < _activePage->GetChildCount(); i++ )
		{
			// A child from another controls module does not resolve to a Panel here.
			Panel* child = _activePage->GetChild( i );
			if ( !child )
			{
				continue;
			}
			Panel* panel = child->HasHotkey( key );
			if ( panel )
				return panel;
		}
	}

	return NULL;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void PropertySheet::OnCommand( const char* command )
{
	if ( stricmp( command, "Close" ) == 0 && GetVParent() )
		CallParentFunction( new KeyValues( "Command", "command", command ) );
}

//-----------------------------------------------------------------------------
// Purpose: Called by the associated combo box (if in that mode), changes the current panel
//-----------------------------------------------------------------------------
void PropertySheet::OnTextChanged( Panel* panel, const wchar_t* text )
{
	if ( panel != _combo )
		return;

	wchar_t tabText[30];
	for ( int i = 0; i < _pageTabs.GetCount(); i++ )
	{
		tabText[0] = 0;
		_pageTabs[i]->GetText( tabText, 30 );
#ifdef _WIN32
		if ( !_wcsicmp( text, tabText ) )
#else
		if ( !wcscasecmp( text, tabText ) )
#endif
			ChangeActiveTab( i );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Forwards focus requests to current active page
// Input  : direction - 
//-----------------------------------------------------------------------------
void PropertySheet::RequestFocus( int direction )
{
	if ( direction != -1 && direction != 0 && _showTabs && _activeTab )
	{
		_activeTab->RequestFocus( direction );
		_tabFocus = true;
	}
	else if ( _activePage )
	{
		_activePage->RequestFocus( direction );
		_tabFocus = false;
	}
}

//-----------------------------------------------------------------------------
// Purpose: reloads the data in all the property page
//-----------------------------------------------------------------------------
void PropertySheet::ResetAllData()
{
	for ( int i = 0; i < _pages.GetCount(); i++ )
		ivgui()->PostMessage( _pages[i]->GetVPanel(), new KeyValues( "ResetData" ), GetVPanel(), 0.0f );
}

//-----------------------------------------------------------------------------
// Purpose: Applies any changes made by the dialog
//-----------------------------------------------------------------------------
void PropertySheet::ApplyChanges()
{
	for ( int i = 0; i < _pages.GetCount(); i++ )
		ivgui()->PostMessage( _pages[i]->GetVPanel(), new KeyValues( "ApplyChanges" ), GetVPanel(), 0.0f );
}

//-----------------------------------------------------------------------------
// Purpose: deletes the page associated with panel
// Input  : *panel - the panel of the page to remove
//-----------------------------------------------------------------------------
void PropertySheet::DeletePage( Panel* page )
{
	if ( !_pages.HasElement( page ) )
		return;

	int index = _pages.FindElement( page );
	if ( page == _activePage )
		ChangeActiveTab( index - 1 );

	// now remove the panels
	PageTab* tab = _pageTabs[index];
	if ( _showTabs )
		tab->RemoveActionSignalTarget( this );

	_pageTabs.RemoveElement( tab );
	tab->MarkForDeletion();
	_pages.RemoveElement( page );
	page->MarkForDeletion();
	PerformLayout();
}

void PropertySheet::RemoveAllPages()
{
	for ( int i = _pages.GetCount() - 1; i >= 0; i-- )
	{
		Panel* page = _pages[i];
		PageTab* tab = _pageTabs[i];
		if ( _showTabs )
			tab->RemoveActionSignalTarget( this );

		if ( tab == _activeTab )
			_activeTab = NULL;

		_pageTabs.RemoveElementAt( i );
		tab->MarkForDeletion();
		_pages.RemoveElementAt( i );
		page->SetParent( (Panel*)NULL );
		if ( page == _activePage )
		{
			_activePage = NULL;
			ChangeActiveTab( i > 0 ? i - 1 : 0 );
		}
	}

	PerformLayout();
}

void PropertySheet::OnKeyCodeTyped( KeyCode code )
{
	if ( input()->IsKeyDown( KEY_LCONTROL ) || input()->IsKeyDown( KEY_RCONTROL ) )
	{
		if ( code == KEY_LBRACKET )
		{
			ChangeActiveTab( _activeTabIndex - 1 );
			return;
		}
		if ( code == KEY_RBRACKET )
		{
			ChangeActiveTab( _activeTabIndex + 1 );
			return;
		}
	}
	else if ( code == KEY_LBRACKET || code == KEY_RBRACKET )
	{
		return;
	}

	BaseClass::OnKeyCodeTyped( code );
}

//-----------------------------------------------------------------------------
// Purpose: Lays the tabs out as segmented rows. Options balances its segments over rows that fill the sheet;
//			other sheets keep one row of natural-width segments above the page.
//-----------------------------------------------------------------------------
void PropertySheet::LayoutSmokedTabs( bool fillRows ) {
    const int count = _pageTabs.GetCount();
    const int width = GetWide();
    const int inset = smoked::Pixels(SmokedTrackInset);
    const int rowHeight = fillRows ? smoked::Pixels(SmokedTabRowHeight)
        : (std::min)(smoked::Pixels(SmokedTabRowHeight), _tabHeight);
    const int gap = smoked::Pixels(SmokedTabGap);
    std::vector<int> natural(static_cast<size_t>(count));
    for (int index = 0; index < count; ++index) {
        PageTab* tab = _pageTabs[index];
        constexpr int CaptionCells = 256;
        wchar_t text[CaptionCells]{};
        tab->GetText(text, CaptionCells);
        int textWidth = 0;
        int textHeight = 0;
        surface()->GetTextSize(tab->GetFont(), text, textWidth, textHeight);
        natural[static_cast<size_t>(index)] = textWidth + smoked::Pixels(SmokedTabPadding);
        tab->SetVisible(true);
    }
    const int available = (std::max)(1, width - inset - inset);
    const auto fits = [&](int perRow) {
        for (int first = 0; first < count; first += perRow) {
            int sum = 0;
            for (int index = first; index < (std::min)(count, first + perRow); ++index) {
                sum += natural[static_cast<size_t>(index)];
            }
            if (sum > available && perRow > 1) {
                return false;
            }
        }
        return true;
    };
    int perRow = (std::max)(1, count);
    if (fillRows) {
        while (perRow > 1 && !fits(perRow)) {
            --perRow;
        }
        const int rows = (count + perRow - 1) / perRow;
        const int balanced = rows > 0 ? (count + rows - 1) / rows : perRow;
        if (fits(balanced)) {
            perRow = balanced;
        }
    }
    // Options rows sit below the window header divider; leave the same gap above them as between them.
    int top = fillRows ? gap : 0;
    for (int first = 0; first < count; first += perRow) {
        const int last = (std::min)(count, first + perRow);
        int sum = 0;
        for (int index = first; index < last; ++index) {
            sum += natural[static_cast<size_t>(index)];
        }
        const int segments = last - first;
        // Options rows fill the sheet; other rows keep their natural widths unless they would overflow it.
        const int extra = fillRows || sum > available ? available - sum : 0;
        int x = inset;
        for (int index = first; index < last; ++index) {
            int segmentWidth = natural[static_cast<size_t>(index)];
            if (extra >= 0) {
                segmentWidth += extra / segments + (index - first < extra % segments ? 1 : 0);
            } else {
                segmentWidth = segmentWidth * available / (std::max)(1, sum);
            }
            _pageTabs[index]->SetBounds(x, top + inset, segmentWidth, (std::max)(0, rowHeight - inset - inset));
            x += segmentWidth;
        }
        top += rowHeight + gap;
    }
    const int pageTop = fillRows ? top : _tabHeight;
    if (_activePage) {
        _activePage->SetBounds(0, pageTop, width, (std::max)(0, GetTall() - pageTop));
        _activePage->InvalidateLayout(false, false);
        _activePage->MoveToFront();
    }
    Repaint();
}

//-----------------------------------------------------------------------------
// Purpose: Paints the segmented tab tracks under the tabs
//-----------------------------------------------------------------------------
void PropertySheet::PaintBackground() {
    BaseClass::PaintBackground();
    if (!cse::ui::ControlsSmokedGlass() || !_showTabs) {
        return;
    }
    const int inset = smoked::Pixels(SmokedTrackInset);
    const float radius = static_cast<float>(smoked::Pixels(cse::ui::ControlRadius));
    const int count = _pageTabs.GetCount();
    for (int first = 0; first < count;) {
        int x = 0;
        int y = 0;
        int tall = 0;
        int right = 0;
        _pageTabs[first]->GetBounds(x, y, right, tall);
        right += x;
        int last = first + 1;
        while (last < count) {
            int nextX = 0;
            int nextY = 0;
            int nextWide = 0;
            int nextTall = 0;
            _pageTabs[last]->GetBounds(nextX, nextY, nextWide, nextTall);
            if (nextY != y) {
                break;
            }
            right = nextX + nextWide;
            ++last;
        }
        smoked::Fill(x - inset, y - inset, right - x + inset + inset, tall + inset + inset, radius,
            smoked::ColorOf(cse::ui::Control));
        // Separators sit between neighbouring segments, except beside the raised selected pill.
        const int separatorInset = tall / 4;
        for (int index = first + 1; index < last; ++index) {
            PageTab* previous = _pageTabs[index - 1];
            PageTab* next = _pageTabs[index];
            if (previous->IsActive() || next->IsActive()) {
                continue;
            }
            int separatorX = 0;
            int separatorY = 0;
            next->GetPos(separatorX, separatorY);
            smoked::Fill(separatorX, separatorY + separatorInset, 1, tall - separatorInset - separatorInset, 0.0f,
                smoked::ColorOf(cse::ui::SegmentSeparator));
        }
        first = last;
    }
}

//-----------------------------------------------------------------------------
// Purpose: Lays out the dialog
//-----------------------------------------------------------------------------
void PropertySheet::PerformLayout()
{
	BaseClass::PerformLayout();
    if (!_activePage) {
        ChangeActiveTab(0);
        if (_activePage) {
            _activePage->RequestFocus(0);
        }
    }
    if (cse::ui::ControlsSmokedGlass() && _showTabs) {
        LayoutSmokedTabs(GetParent() && smoked::OptionsLayout(GetParent()));
        return;
    }

	int x, y, wide, tall;
	GetBounds( x, y, wide, tall );
	if ( _activePage )
	{
		if ( _showTabs )
			_activePage->SetBounds( 0, _tabHeight, wide, tall - _tabHeight );
		else
			_activePage->SetBounds( 0, 0, wide, tall );

		_activePage->InvalidateLayout( false, false );
	}

	int count = _pageTabs.GetCount();
	// draw the visible tabs
	if ( _showTabs )
	{
		int tabX = 0;
		for ( int i = 0; i < count; i++ )
		{
			PageTab* tab = _pageTabs[i];
			int tabWide, tabTall;
			tab->GetSize( tabWide, tabTall );
			if ( tab == _activeTab )
				tab->SetBounds( tabX, GetProportionalScaledValue( 2 ), tabWide, GetProportionalScaledValue( 27 ) );
			else
				tab->SetBounds( tabX, GetProportionalScaledValue( 4 ), tabWide, GetProportionalScaledValue( 25 ) );

			tab->SetVisible( true );
			tabX += tabWide + 1;
		}
	}
	else
	{
		for ( int i = 0; i < count; i++ )
			_pageTabs[i]->SetVisible( false );
	}

	if ( _activePage )
	{
		_activePage->MoveToFront();
		_activePage->Repaint();
	}
	if ( _activeTab )
	{
		_activeTab->MoveToFront();
		_activeTab->Repaint();
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *defaultButton - 
//-----------------------------------------------------------------------------
void PropertySheet::OnCurrentDefaultButtonSet( Panel* button )
{
	// forward the message up
	if ( GetVParent() )
	{
		KeyValues* message = new KeyValues( "CurrentDefaultButtonSet" );
		message->SetPtr( "button", button );
		PostMessage( GetVParent(), message, 0.0f );
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *defaultButton - 
//-----------------------------------------------------------------------------
void PropertySheet::OnDefaultButtonSet( Panel* button )
{
	// forward the message up
	if ( GetVParent() )
	{
		KeyValues* message = new KeyValues( "DefaultButtonSet" );
		message->SetPtr( "button", button );
		PostMessage( GetVParent(), message, 0.0f );
	}
}

//-----------------------------------------------------------------------------
// Purpose: flips to the new tab, sending out all the right notifications
//  flipping to a tab activates the tab.
// Input  : index - 
//-----------------------------------------------------------------------------
void PropertySheet::ChangeActiveTab( int index )
{
	if ( index < 0 || index >= _pages.GetCount() || !_pages[index] )
		return;

	if ( _activePage == _pages[index] )
	{
		_activeTab->RequestFocus( 0 );
		_tabFocus = true;
		return;
	}

	// notify old page
	if ( _activePage )
	{
		ivgui()->PostMessage( _activePage->GetVPanel(), new KeyValues( "PageHide" ), GetVPanel(), 0.0f );
		KeyValues* message = new KeyValues( "PageTabActivated" );
		message->SetPtr( "panel", NULL );
		ivgui()->PostMessage( _activePage->GetVPanel(), message, GetVPanel(), 0.0f );
		_activePage->SetVisible( false );
	}

	if ( _activeTab )
	{
		//_activeTabIndex=index;
		_activeTab->SetActive( false );
		// does the old tab have the focus?
		_tabFocus = _activeTab->HasFocus();
	}
	else
	{
		_tabFocus = false;
	}

	// flip page
	_activePage = _pages[index];
	_activeTab = _pageTabs[index];
	_activeTabIndex = index;
	_activePage->SetVisible( true );
	_activePage->MoveToFront();
	_activeTab->SetVisible( true );
	_activeTab->MoveToFront();
	_activeTab->SetActive( true );
	if ( _tabFocus )
		_activeTab->RequestFocus( 0 );
	else
		_activePage->RequestFocus( 0 );

	if ( !_showTabs )
		_combo->ActivateItemByRow( index );

	// notify
	ivgui()->PostMessage( _activePage->GetVPanel(), new KeyValues( "PageShow" ), GetVPanel(), 0.0f );
	KeyValues* message = new KeyValues( "PageTabActivated" );
	message->SetPtr( "panel", _activeTab );
	ivgui()->PostMessage( _activePage->GetVPanel(), message, GetVPanel(), 0.0f );
	// tell parent
	PostActionSignal( new KeyValues( "PageChanged" ) );
	InvalidateLayout( false, false );
	Repaint();
}
}
