//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "smoked_game_layout.h"
#include "hud.h" // for gEngfuncs
#include "buy_presets.h"
#include "cstriketeammenu.h"
#include "counterstrikeviewport.h"
#include "game_controls/iviewport.h"
#include "Button.h"
#include "cl_entity.h"
#include <string.h>
#include <utility>

extern int g_iFreezeTimeOver;

#ifdef _MSC_VER
#pragma warning( suppress : 26495 )
#endif
CCSTeamMenu::CCSTeamMenu( vgui2::Panel* parent ) : CTeamMenu( parent )
{
    // Smoked marks the team rows above their plates.
    SetPostChildPaintEnabled(true);
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CCSTeamMenu::~CCSTeamMenu()
{
}

void CCSTeamMenu::SetVisibleButton( const char* name, bool state )
{
	vgui2::Button* button = dynamic_cast<vgui2::Button*>( FindChildByName( name, false ) );
	if ( button )
	{
		button->SetVisible( state );
	}
}

void CCSTeamMenu::Update( const char* mapName, bool allowSpectators, const char**, int )
{
	CTeamMenu::Update( mapName, allowSpectators, NULL, 0 );

	if ( gViewPortInterface->GetAllowSpectators() )
	{
		cl_entity_t* player = gEngfuncs.GetLocalPlayer();
		if ( g_iTeamNumber == 0 || !g_iFreezeTimeOver || ( player && g_PlayerExtraInfo[player->index].dead == true ) )
			SetVisibleButton( "specbutton", true );
		else
			SetVisibleButton( "specbutton", false );
	}
	else
	{
		SetVisibleButton( "specbutton", false );
	}

	m_bVIPMap = IsASMapType();
	if ( m_bVIPMap && g_iTeamNumber == 2 )
		SetVisibleButton( "vipbutton", true );
	else
		SetVisibleButton( "vipbutton", false );

	if ( g_iTeamNumber )
		SetVisibleButton( "CancelButton", true );
	else
		SetVisibleButton( "CancelButton", false );
}

//-----------------------------------------------------------------------------
// Purpose: When a team button is pressed it triggers this function to 
//			cause the player to join a team
//-----------------------------------------------------------------------------
void CCSTeamMenu::OnCommand( const char* command )
{
	if ( stricmp( command, "vguicancel" ) )
	{
		gEngfuncs.pfnClientCmd( (char*)command );
	}
	if ( !stricmp( command, "jointeam 6" ) )
	{
		gViewPortInterface->HideBackGround();
		gViewPortInterface->ShowSpectatorGUI();
	}
	else if ( !stricmp( command, "vguicancel" ) )
	{
		gViewPortInterface->HideBackGround();
	}
	OnClose();
	vgui2::Frame::OnCommand( command );
}

void CCSTeamMenu::PerformLayout() {
    CTeamMenu::PerformLayout();
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    constexpr int MenuWidth = 920;
    constexpr int MenuHeight = 472;
    cse::gameui::Center(this, MenuWidth, MenuHeight);
    const int inset = vgui2::smoked::Pixels(cse::ui::WindowInset);
    const int contentTop = vgui2::smoked::Pixels(cse::ui::WindowHeaderHeight + cse::ui::WindowInset);
    const int gap = vgui2::smoked::Pixels(cse::gameui::ControlGap);
    const int columnWidth = (std::min)(vgui2::smoked::Pixels(cse::gameui::ActionColumnWidth),
        static_cast<int>(GetWide() * cse::gameui::MaximumActionWidthFraction));
    const int rowHeight = vgui2::smoked::Pixels(cse::gameui::ActionRowHeight);
    const int rowGap = vgui2::smoked::Pixels(cse::gameui::ActionRowGap);
    cse::gameui::Title(FindChildByName("joinTeam", false), GetWide());
    int y = contentTop;
    constexpr const char* Actions[]{"terbutton", "ctbutton", "vipbutton", "autobutton", "specbutton",
        "CancelButton"};
    for (const char* name : Actions) {
        auto* button = FindChildByName(name, false);
        if (button && button->IsVisible()) {
            button->SetBounds(inset, y, columnWidth, rowHeight);
            y += rowHeight + rowGap;
        }
    }
    const int documentX = inset + columnWidth + gap;
    cse::gameui::Bounds(this, "MapInfo", documentX, contentTop, GetWide() - documentX - inset,
        GetTall() - contentTop - inset);
}

// Smoked tags the two team rows with the match bar's team colours, at the trailing end of the row.
void CCSTeamMenu::PostChildPaint() {
    CTeamMenu::PostChildPaint();
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    constexpr int MarkerDiameter = 10;
    constexpr int MarkerInset = 14;
    constexpr cse::ui::Rgba TerroristColor{255, 63, 63, 255};
    constexpr cse::ui::Rgba CounterTerroristColor{153, 204, 255, 255};
    constexpr int DisabledAlphaDivisor = 2;
    const int diameter = vgui2::smoked::Pixels(MarkerDiameter);
    const int inset = vgui2::smoked::Pixels(MarkerInset);
    for (const auto& [name, color] : {std::pair{"terbutton", TerroristColor},
             std::pair{"ctbutton", CounterTerroristColor}}) {
        vgui2::Panel* button = FindChildByName(name, false);
        if (!button || !button->IsVisible()) {
            continue;
        }
        int x = 0;
        int y = 0;
        int wide = 0;
        int tall = 0;
        button->GetBounds(x, y, wide, tall);
        cse::ui::Rgba shown = color;
        if (!button->IsEnabled()) {
            shown.a /= DisabledAlphaDivisor;
        }
        vgui2::smoked::Circle(x + wide - inset - diameter, y + (tall - diameter) / 2, diameter,
            vgui2::smoked::ColorOf(shown));
    }
}

void CCSTeamMenu::PaintBackground() {
    if (cse::ui::ControlsSmokedGlass()) {
        vgui2::smoked::Surface(this);
        return;
    }
    CTeamMenu::PaintBackground();
}
