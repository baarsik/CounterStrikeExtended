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

#include "FocusNavGroup.h"
#include "Panel.h"
#include "controls.h"

#include "vgui/IPanel.h"
#include "vgui/ISurface.h"
#include "vgui/IVGui.h"
#include "vgui/KeyValues.h"

#if defined( _WIN32 ) && !defined( NDEBUG )
#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH( L"vgui2\\controls\\FocusNavGroup.cpp" )
#else
#include <assert.h>
#define ASSERT_AT( expression, line )	assert( expression )
#endif

namespace vgui2
{
FocusNavGroup::FocusNavGroup( Panel* mainPanel )
{
	_mainPanel = mainPanel;
	_currentFocus.Set( 0 );
	_topLevelFocus = false;
	_defaultButton.Set( 0 );
	_currentDefaultButton.Set( 0 );
}

FocusNavGroup::~FocusNavGroup()
{
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : Panel
//-----------------------------------------------------------------------------
Panel* FocusNavGroup::GetDefaultPanel()
{
	for ( int i = 0; i < _mainPanel->GetChildCount(); i++ )
	{
		Panel* child = _mainPanel->GetChild( i );
		if ( child && child->GetTabPosition() == 1 )
			return child;
	}

	return NULL;	// no specific panel set
}

VPANEL FocusNavGroup::GetDefaultButton()
{
	return _defaultButton.Get();
}

VPANEL FocusNavGroup::GetCurrentDefaultButton()
{
	return _currentDefaultButton.Get();
}

//-----------------------------------------------------------------------------
// Purpose: Returns the tab position of a visible, enabled child, or 0 if it can't take the focus.
//			A child of another controls module has no Panel here, so it is read through IPanel.
//-----------------------------------------------------------------------------
static int GetTabbableChildPosition( VPANEL child )
{
	Panel* panel = ipanel()->GetPanel( child, GetControlsModuleName() );
	if ( panel )
	{
		return panel->IsVisible() && panel->IsEnabled() ? panel->GetTabPosition() : 0;
	}
	IPanel* panels = ipanel();
	return panels->IsVisible( child ) && panels->IsEnabled( child ) ? panels->GetTabPosition( child ) : 0;
}

VPANEL FocusNavGroup::GetCurrentFocusVPanel()
{
	return _currentFocus.Get();
}

Panel* FocusNavGroup::GetCurrentFocus()
{
	if ( !_currentFocus.Get() )
		return NULL;

	return ipanel()->GetPanel( _currentFocus.Get(), GetControlsModuleName() );
}

void FocusNavGroup::SetDefaultButton( Panel* panel )
{
	// a NULL panel clears the default button
	const VPANEL vpanel = panel ? panel->GetVPanel() : 0;
	if ( vpanel == _defaultButton.Get() )
	{
		return;
	}

#if defined( _WIN32 )
	ASSERT_AT( !vpanel || CanButtonBeDefault(vpanel), 297 );
#endif

	_defaultButton.Set( vpanel );
	SetCurrentDefaultButton( _defaultButton.Get(), true );
}

//-----------------------------------------------------------------------------
// Purpose: Returns true if the specified panel can be the default
//-----------------------------------------------------------------------------
bool FocusNavGroup::CanButtonBeDefault( VPANEL panel )
{
	KeyValues* data = new KeyValues( "CanBeDefaultButton" );

	bool result = false;
	if ( ipanel()->RequestInfo( panel, data ) )
		result = data->GetInt( "result", 0 ) == 1;

	data->deleteThis();
	return result;
}

VPANEL FocusNavGroup::SetCurrentFocus( VPANEL focus, VPANEL defaultPanel )
{
	_currentFocus.Set( focus );

	// if we haven't found a default panel yet, let's see if we know of one
	if ( !defaultPanel )
	{
		if ( CanButtonBeDefault( focus ) )
			defaultPanel = focus;
		else if ( _defaultButton.Get() )
			defaultPanel = _defaultButton.Get();
	}

	SetCurrentDefaultButton( defaultPanel, true );
	return defaultPanel;
}

//-----------------------------------------------------------------------------
// Purpose: sets the panel that owns this FocusNavGroup to be the root in the focus traversal heirarchy
//-----------------------------------------------------------------------------
void FocusNavGroup::SetFocusTopLevel( bool state )
{
	_topLevelFocus = state;
}

void FocusNavGroup::SetCurrentDefaultButton( VPANEL panel, bool sendMessage )
{
	if ( panel == _currentDefaultButton.Get() )
		return;

	if ( sendMessage && _currentDefaultButton.Get() )
	{
		KeyValues* msg = new KeyValues( "SetAsCurrentDefaultButton", "state", 0 );
		ivgui()->PostMessage( _currentDefaultButton.Get(), msg, 0, 0.0f );
	}

	_currentDefaultButton.Set( panel );

	if ( sendMessage && _currentDefaultButton.Get() )
	{
		KeyValues* msg = new KeyValues( "SetAsCurrentDefaultButton", "state", 1 );
		ivgui()->PostMessage( _currentDefaultButton.Get(), msg, 0, 0.0f );
	}
}

bool FocusNavGroup::RequestFocusPrev( VPANEL panel )
{
	_currentFocus.Set( 0 );

	int newPosition = 9999999;
	if ( panel )
		newPosition = ipanel()->GetTabPosition( panel );

	bool found = false;
	bool repeat = true;
	VPANEL best = 0;
	while ( 1 )
	{
		newPosition--;
		if ( newPosition > 0 )
		{
			int bestPosition = 0;

			// look for the next tab position
			for ( int i = 0; i < _mainPanel->GetChildCount(); i++ )
			{
				VPANEL child = ipanel()->GetChild( _mainPanel->GetVPanel(), i );
				const int tabPosition = GetTabbableChildPosition( child );
				if ( !tabPosition )
				{
					continue;
				}
				if ( tabPosition == newPosition )
				{
					best = child;
					// don't loop anymore since we've found the correct panel
					break;
				}

				if ( tabPosition < newPosition && tabPosition > bestPosition )
				{
					// record the match since this is the closest so far
					bestPosition = tabPosition;
					best = child;
				}
			}
		}

		if ( !repeat || best )
			break;

		if ( !_topLevelFocus && _mainPanel->GetVParent()
			 && _mainPanel->GetVParent() != surface()->GetEmbeddedPanel() )
		{
			// we're not a top level panel, so forward up the request instead of looping
			if ( ipanel()->RequestFocusPrev( _mainPanel->GetVParent(), _mainPanel->GetVPanel() ) )
			{
				found = true;
				SetCurrentDefaultButton( 0, true );
				break;
			}
		}

		// not found an item, loop back
		newPosition = 9999999;
		repeat = false;
	}

	if ( best )
	{
		_currentFocus.Set( best );
		ipanel()->RequestFocus( best, -1 );
		found = true;

		if ( CanButtonBeDefault( best ) )
		{
			SetCurrentDefaultButton( best, true );
		}
		else if ( _defaultButton.Get() )
		{
			SetCurrentDefaultButton( _defaultButton.Get(), true );
		}
		else
		{
			SetCurrentDefaultButton( 0, true );

			if ( _mainPanel->GetVParent() )
				ivgui()->PostMessage( _mainPanel->GetVParent(), new KeyValues( "FindDefaultButton" ), 0, 0.0f );
		}
	}

	return found;
}

//-----------------------------------------------------------------------------
// Purpose: Sets the focus to the previous panel in the tab order
// Input  : *panel - panel currently with focus
//-----------------------------------------------------------------------------
bool FocusNavGroup::RequestFocusNext( VPANEL panel )
{
	static int stackDepth = 0;
	stackDepth++;

	_currentFocus.Set( 0 );

	int newPosition = 0;
	if ( panel )
		newPosition = ipanel()->GetTabPosition( panel );

	bool found = false;
	bool repeat = true;
	VPANEL best = 0;
	while ( 1 )
	{
		newPosition++;
		int bestPosition = 999999;

		// look for the next tab position
		for ( int i = 0; i < _mainPanel->GetChildCount(); i++ )
		{
			VPANEL child = ipanel()->GetChild( _mainPanel->GetVPanel(), i );
			const int tabPosition = GetTabbableChildPosition( child );
			if ( !tabPosition )
			{
				continue;
			}
			if ( tabPosition == newPosition )
			{
				best = child;
				// don't loop anymore since we've found the correct panel
				break;
			}

			if ( tabPosition > newPosition && tabPosition < bestPosition )
			{
				// record the match since this is the closest so far
				bestPosition = tabPosition;
				best = child;
			}
		}

		if ( !repeat || best )
			break;

		if ( !_topLevelFocus && _mainPanel->GetVParent()
			 && _mainPanel->GetVParent() != surface()->GetEmbeddedPanel() && stackDepth < 15 )
		{
			if ( ipanel()->RequestFocusNext( _mainPanel->GetVParent(), _mainPanel->GetVPanel() ) )
			{
				found = true;
				SetCurrentDefaultButton( 0, true );
				break;
			}
		// if we find one then we break, otherwise we loop
		}

		// loop back
		newPosition = 0;
		repeat = false;
	}

	if ( best )
	{
		_currentFocus.Set( best );
		ipanel()->RequestFocus( best, 1 );
		found = true;

		if ( CanButtonBeDefault( best ) )
		{
			SetCurrentDefaultButton( best, true );
		}
		else if ( _defaultButton.Get() )
		{
			SetCurrentDefaultButton( _defaultButton.Get(), true );
		}
		else
		{
			SetCurrentDefaultButton( 0, true );

			if ( _mainPanel->GetVParent() )
				ivgui()->PostMessage( _mainPanel->GetVParent(), new KeyValues( "FindDefaultButton" ), 0, 0.0f );
		}
	}

	stackDepth--;
	return found;
}

//-----------------------------------------------------------------------------
// Purpose: finds the panel which is activated by the specified key
// Input  : code - the keycode of the hotkey
// Output : Panel * - NULL if no panel found
//-----------------------------------------------------------------------------
Panel* FocusNavGroup::FindPanelByHotkey( wchar_t key )
{
	for ( int i = 0; i < _mainPanel->GetChildCount(); i++ )
	{
		Panel* child = _mainPanel->GetChild( i );
		if ( !child )
			continue;

		Panel* hot = child->HasHotkey( key );
		if ( hot && hot->IsVisible() && hot->IsEnabled() )
			return hot;
	}

	return NULL;
}
}
