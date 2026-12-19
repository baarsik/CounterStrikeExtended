//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "CreateMultiplayerGameDialog.h"
#include "CreateMultiplayerGameServerPage.h"
#include "CreateMultiplayerGameGameplayPage.h"
#include "CreateMultiplayerGameBotPage.h"
#include "ConsoleCommandText.h"
#include "GameUI_Interface.h"
#include "ModInfo.h"
#include "Taskbar.h"

#include "RadioButton.h"
#include "vgui/ILocalize.h"
#include "vgui/KeyValues.h"
#include "vgui_controls/Controls.h"
#include "wrect.h"
#include "cl_dll.h"
#include "../vgui2/controls/SmokedGlass.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <strings.h>
#define stricmp strcasecmp
#endif

// Holds a gameplay page value, which CCreateMultiplayerGameGameplayPage::GetValue limits to 127 characters
static constexpr size_t SERVER_SETTING_TEXT_BYTES = 128;

// The stock dialog size in proportional units, scaled for the active style when it is applied.
static constexpr int OriginalDialogWidth = 448;
static constexpr int OriginalDialogHeight = 460;

//-----------------------------------------------------------------------------
// Purpose: copies a value that goes inside a quoted argument of the server
//          command, cutting it to the buffer at a whole UTF-8 character and
//          removing quotes and line breaks
//-----------------------------------------------------------------------------
static void CopyQuotedServerSetting( char* buffer, size_t bufferSize, const char* value )
{
    UTIL_CopyUtf8Prefix( buffer, bufferSize, value );
    UTIL_StripQuotedCommandBreaks( buffer );
}

CCreateMultiplayerGameDialog::CCreateMultiplayerGameDialog( vgui2::Panel* parent ) :
	BaseClass( parent, "CreateMultiplayerGameDialog" )
{
	SetHDProportional( true );
	SetSize( GetProportionalScaledValue( OriginalDialogWidth ), GetProportionalScaledValue( OriginalDialogHeight ) );
    m_bBotsEnabled = ModInfo()->SupportsBots();

	SetCloseSound( "sound/UI/launch_dnmenu1.wav" );
	g_pTaskbar->AddTask( GetVPanel() );
	SetTitle( "#GameUI_CreateServer", true );
	SetOKButtonText( "#GameUI_Start" );

	m_pServerPage = new CCreateMultiplayerGameServerPage( this, "ServerPage" );
	m_pGameplayPage = NULL;
	m_pBotPage = NULL;
	AddPage( m_pServerPage, "#GameUI_Server" );

	m_pGameplayPage = new CCreateMultiplayerGameGameplayPage( this, "GameplayPage" );
	AddPage( m_pGameplayPage, "#GameUI_Game" );

	// create KeyValues object to load/save bot options
	m_pBotSavedData = new KeyValues( "CSBotConfig" );
	if ( !m_pBotSavedData->LoadFromFile( vgui2::filesystem(), "CSBotConfig.vdf", "CONFIG" ) )
	{
		m_pBotSavedData->SetString( "bot_difficulty", "0" );
		m_pBotSavedData->SetString( "bot_join_after_player", "1" );
		m_pBotSavedData->SetString( "bot_allow_rogues", "1" );
		m_pBotSavedData->SetString( "bot_allow_pistols", "1" );
		m_pBotSavedData->SetString( "bot_allow_shotguns", "1" );
		m_pBotSavedData->SetString( "bot_allow_sub_machine_guns", "1" );
		m_pBotSavedData->SetString( "bot_allow_machine_guns", "1" );
		m_pBotSavedData->SetString( "bot_allow_rifles", "1" );
		m_pBotSavedData->SetString( "bot_allow_snipers", "1" );
		m_pBotSavedData->SetString( "bot_allow_grenades", "1" );
		m_pBotSavedData->SetString( "bot_allow_shield", "1" );
		m_pBotSavedData->SetString( "bot_join_team", "any" );
		m_pBotSavedData->SetString( "bot_quota", "9" );
		m_pBotSavedData->SetString( "bot_defer_to_human", "0" );
		m_pBotSavedData->SetString( "bot_chatter", "normal" );
	}

    if (m_bBotsEnabled) {
		// add a page of advanced bot controls
		// NOTE: These controls will use the bot keys to initialize their values
		m_pBotPage = new CCreateMultiplayerGameBotPage( this, "BotPage", m_pBotSavedData );
		AddPage( m_pBotPage, "#GameUI_CPUPlayerOptions" );
	}

	engine->pfnGetCvarFloat( "bot_difficulty" );
	int difficulty;
	if ( engine->pfnGetCvarPointer( "bot_difficulty" ) )
		difficulty = (int)engine->pfnGetCvarFloat( "bot_difficulty" );
	else
		difficulty = m_pBotSavedData->GetInt( "bot_difficulty", 0 );

	if ( engine->pfnGetCvarPointer( "bot_quota" ) )
		m_pServerPage->SetBotQuota( (int)engine->pfnGetCvarFloat( "bot_quota" ) );
	else
		m_pServerPage->SetBotQuota( atoi( m_pBotSavedData->GetString( "bot_quota", "" ) ) );

	if ( m_bBotsEnabled )
		m_pServerPage->SetBotsEnabled( difficulty >= 0 );
	else
	{
		m_pServerPage->SetBotsEnabled( false );
		difficulty = -1;
	}

	if ( engine->pfnGetCvarPointer( "sv_use_steam_networking" ) )
		m_pServerPage->SetSteamNetworkingEnabled( (int)engine->pfnGetCvarFloat( "sv_use_steam_networking" ) != 0 );

	const char* map = m_pBotSavedData->GetString( "map", "" );
	if ( *map )
		m_pServerPage->SetMap( map );

	if ( difficulty > 3 )
		difficulty = 3;
	if ( difficulty < 0 )
		difficulty = 0;

	// set bot difficulty radio buttons
	static const char* buttonName[] =
	{
		"SkillLevelEasy",
		"SkillLevelNormal",
		"SkillLevelHard",
		"SkillLevelExpert"
	};

	vgui2::RadioButton* button = (vgui2::RadioButton*)m_pServerPage->FindChildByName( buttonName[difficulty], false );
	if ( button )
		button->SetSelected( true );
}

// The stock size leaves the pages no room under the taller Smoked header and tab row: the bot page's last
// weapon rows would run into the actions. Smoked gives the dialog the height it needs, within the workspace, and
// restores the Original size when the style changes back, scaled as the Original scales it: the proportional
// scale differs between the styles, so the size it had before Smoked grew it would be too small.
void CCreateMultiplayerGameDialog::PerformLayout() {
    constexpr int SmokedMinimumWidth = 600;
    constexpr int SmokedMinimumHeight = 680;
    constexpr int SmokedScreenMargin = 4;
    const bool smoked = cse::ui::ControlsSmokedGlass();
    int workspaceX = 0;
    int workspaceY = 0;
    int workspaceWide = 0;
    int workspaceTall = 0;
    vgui2::surface()->GetWorkspaceBounds(workspaceX, workspaceY, workspaceWide, workspaceTall);
    int wide = GetWide();
    int tall = GetTall();
    if (smoked) {
        // Short screens, such as 640x480 where the Smoked scale stops at its floor, cap the growth.
        const int margin = vgui2::smoked::Pixels(SmokedScreenMargin);
        const int minimumWide = (std::min)(vgui2::smoked::Pixels(SmokedMinimumWidth),
            (std::max)(wide, workspaceWide - margin - margin));
        const int minimumTall = (std::min)(vgui2::smoked::Pixels(SmokedMinimumHeight),
            (std::max)(tall, workspaceTall - margin - margin));
        if (wide < minimumWide || tall < minimumTall) {
            m_smokedResized = true;
        }
        wide = (std::max)(wide, minimumWide);
        tall = (std::max)(tall, minimumTall);
    } else if (m_smokedResized) {
        wide = GetProportionalScaledValue(OriginalDialogWidth);
        tall = GetProportionalScaledValue(OriginalDialogHeight);
        m_smokedResized = false;
    }
    if (wide != GetWide() || tall != GetTall()) {
        int x = 0;
        int y = 0;
        GetPos(x, y);
        // Keep the centre, but never push the dialog past the workspace's top or left edge.
        x = (std::max)(workspaceX, (std::min)(x + (GetWide() - wide) / 2, workspaceX + workspaceWide - wide));
        y = (std::max)(workspaceY, (std::min)(y + (GetTall() - tall) / 2, workspaceY + workspaceTall - tall));
        SetBounds(x, y, wide, tall);
    }
    BaseClass::PerformLayout();
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CCreateMultiplayerGameDialog::~CCreateMultiplayerGameDialog()
{
	if ( m_pBotSavedData )
	{
		m_pBotSavedData->deleteThis();
		m_pBotSavedData = NULL;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Overrides the base class so it can setup the taskbar title properly
//-----------------------------------------------------------------------------
void CCreateMultiplayerGameDialog::SetTitle( const char* title, bool surfaceTitle )
{
	vgui2::Frame::SetTitle( title, surfaceTitle );
	if ( !g_pTaskbar )
		return;

	wchar_t w_szTitle[1024];
	wchar_t* localizedTitle = vgui2::localize()->Find( title );
	if ( !localizedTitle )
	{
		vgui2::localize()->ConvertANSIToUnicode( title, w_szTitle, sizeof( w_szTitle ) );
		localizedTitle = w_szTitle;
	}

	g_pTaskbar->SetTitle( GetVPanel(), localizedTitle );
}

//-----------------------------------------------------------------------------
// Purpose: keeps the dialog open when the server cannot be started
//-----------------------------------------------------------------------------
void CCreateMultiplayerGameDialog::OnCommand( const char* command )
{
    if ( !stricmp( command, "OK" ) )
    {
        if ( StartServer() )
        {
            BaseClass::OnCommand( "Close" );
        }
        return;
    }

    BaseClass::OnCommand( command );
}

//-----------------------------------------------------------------------------
// Purpose: runs the server when the OK button is pressed
//-----------------------------------------------------------------------------
void CCreateMultiplayerGameDialog::OnOK()
{
    StartServer();
}

//-----------------------------------------------------------------------------
// Purpose: applies the pages and runs the server; fails without applying when
//          the map name cannot go into the server command
//-----------------------------------------------------------------------------
bool CCreateMultiplayerGameDialog::StartServer()
{
	if ( !m_pGameplayPage )
		m_pGameplayPage = new CCreateMultiplayerGameGameplayPage( this, "GameplayPage" );

	char szMapName[64];
    char szHostName[SERVER_SETTING_TEXT_BYTES];
    char szPassword[SERVER_SETTING_TEXT_BYTES];
	char szMapCommand[1024];
    // The map goes into the command unquoted and must be a whole, safe name; the hostname and
    // password go inside quotes. GetHostName and GetPassword share one buffer, so copy each before
    // the next call
    const char* mapName = m_pServerPage->GetMapName();
    bool valid = UTIL_IsUnquotedCommandArgument( mapName )
        && UTIL_CopyString( szMapName, sizeof( szMapName ), mapName );
    CopyQuotedServerSetting( szHostName, sizeof( szHostName ), m_pGameplayPage->GetHostName() );
    CopyQuotedServerSetting( szPassword, sizeof( szPassword ), m_pGameplayPage->GetPassword() );

    bool steamNetworking = m_pServerPage->GetSteamNetworkingEnabled();
    if ( valid )
    {
        valid = UTIL_FormatString( szMapCommand, sizeof( szMapCommand ),
            "disconnect\nsv_lan %d\nsv_use_steam_networking %d\nsetmaster enable\nmaxplayers %i\n"
            "sv_password \"%s\"\nhostname \"%s\"\ncd fadeout\nmap %s\n",
            !steamNetworking, steamNetworking, m_pGameplayPage->GetMaxPlayers(), szPassword, szHostName, szMapName );
    }

    // The dialog stays open so that the values can be corrected
    if ( !valid )
    {
        return false;
    }

    BaseClass::OnOK();

	if ( m_bBotsEnabled )
	{
		float difficulty = -1.0f;
		if ( m_pServerPage->GetBotsEnabled() )
		{
			if ( m_pServerPage->GetControlInt( "SkillLevelEasy", 0 ) )
				difficulty = 0.0f;
			if ( m_pServerPage->GetControlInt( "SkillLevelNormal", 0 ) )
				difficulty = 1.0f;
			if ( m_pServerPage->GetControlInt( "SkillLevelHard", 0 ) )
				difficulty = 2.0f;
			if ( m_pServerPage->GetControlInt( "SkillLevelExpert", 0 ) )
				difficulty = 3.0f;
		}

		// update keys
		m_pBotSavedData->SetInt( "bot_difficulty", (int)difficulty );
		if ( m_pBotPage )
			m_pBotPage->UpdateKeys( m_pBotSavedData );

		m_pBotSavedData->SetInt( "bot_quota", m_pServerPage->GetBotQuota() );
		if ( m_pBotSavedData->GetInt( "bot_difficulty", 0 ) < 0 )
			m_pBotSavedData->SetInt( "bot_quota", 0 );

		if ( m_pServerPage->IsRandomMapSelected() )
			m_pBotSavedData->SetString( "map", "" );
		else
			m_pBotSavedData->SetString( "map", szMapName );

		// save bot config to a file
		m_pBotSavedData->SaveToFile( vgui2::filesystem(), "CSBotConfig.vdf", "CONFIG" );
	}

	// start loading the map
	engine->pfnClientCmd( szMapCommand );
	// wait a few frames after the map loads to make sure everything is "settled"
	engine->pfnClientCmd( "wait\nwait\n" );

	if ( m_bBotsEnabled )
	{
		// set all of the bot cvars
		for ( KeyValues* key = m_pBotSavedData->GetFirstSubKey(); key; key = key->GetNextKey() )
		{
			if ( !stricmp( key->GetName(), "map" ) )
				continue;
            // CSBotConfig.vdf can be edited by hand and the cvar name goes into the command unquoted,
            // so a name that could add commands is skipped
            if ( !UTIL_IsUnquotedCommandArgument( key->GetName() ) )
            {
                continue;
            }

			static char buffer[128];
            int written = 0;
            if (key->GetDataType() == KeyValues::TYPE_STRING) {
                // The value goes inside quotes: a quote or line break in it would start another command.
                char value[sizeof(buffer)]{};
                strncpy(value, key->GetString(), sizeof(value) - 1);
                UTIL_StripQuotedCommandBreaks(value);
                written = snprintf(buffer, sizeof(buffer), "%s \"%s\"\n", key->GetName(), value);
            } else {
                written = snprintf(buffer, sizeof(buffer), "%s %d\n", key->GetName(), key->GetInt());
            }
            if (written < 0 || written >= static_cast<int>(sizeof(buffer))) {
                continue;
            }

			engine->pfnClientCmd( buffer );
		}

		engine->pfnClientCmd( "mp_autoteambalance 0\n" );
		engine->pfnClientCmd( "mp_limitteams 0\n" );
	}

    return true;
}

//-----------------------------------------------------------------------------
// Purpose: deletes the dialog when it gets closed
//-----------------------------------------------------------------------------
void CCreateMultiplayerGameDialog::OnClose()
{
	MarkForDeletion();
	vgui2::Frame::OnClose();
}
