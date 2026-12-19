//=========== (C) Copyright 1999 Valve, L.L.C. All rights reserved. ===========
//
// The copyright to the contents herein is the property of Valve, L.L.C.
// The contents may be used and/or copied only with the written permission of
// Valve, L.L.C., or in accordance with the terms and conditions stipulated in
// the agreement/contract under which the contents have been supplied.
//
// Purpose: Client DLL VGUI2 Msgs for viewport, ENGINE DEPENDANT!!!!
//
// $Workfile:     $
// $Date:         $
//
//-----------------------------------------------------------------------------
// $Log: $
//
// $NoKeywords: $
//=============================================================================

#include "vgui_TeamFortressViewport.h"
#include "ClientScoreBoardDialog.h"
#include "SpectatorGUI.h"
#include "classmenu.h"
#include "teammenu.h"
#include "hud.h"
#include "parsemsg.h"
#include "vgui_controls/Controls.h"
#include "vgui/ILocalize.h"
#include "../../../common/legacy_text_encoding.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <wchar.h>

#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH( L"vgui2\\game_controls\\vgui_TeamFortressViewport_msgs.cpp" )

//-----------------------------------------------------------------------------
// Purpose: copies UTF-8 text into a fixed buffer, cut before a character that
//			does not fit whole, so a long name never ends in a broken character
//-----------------------------------------------------------------------------
static void CopyUtf8Text( char* destination, size_t capacity, const char* source )
{
	if ( capacity == 0 )
	{
		return;
	}

	constexpr unsigned char ContinuationMask = 0xC0;
	constexpr unsigned char ContinuationBits = 0x80;
	size_t length = source ? strlen( source ) : 0;
	if ( length >= capacity )
	{
		length = capacity - 1;
		// the first byte left out continues a character; drop that character's leading bytes as well
		if ( ( (unsigned char)source[length] & ContinuationMask ) == ContinuationBits )
		{
			while ( length > 0 && ( (unsigned char)source[length] & ContinuationMask ) == ContinuationBits )
			{
				length--;
			}
		}
	}

	if ( length > 0 )
	{
		memcpy( destination, source, length );
	}
	destination[length] = 0;
}

void DuckMessage( const char* text )
{
	static char tempString[128];
	static client_textmessage_t tst;

	strncpy( tempString, text, sizeof( tempString ) );
	tempString[sizeof( tempString ) - 1] = 0;
	tst.pName = "Spec_Duck";
	tst.effect = 2;
	tst.r1 = 40;
	tst.g1 = 255;
	tst.b1 = 40;
	tst.a1 = 200;
	tst.r2 = 0;
	tst.g2 = 255;
	tst.b2 = 0;
	tst.a2 = 200;
	tst.x = -1.0f;
	tst.y = 0.7f;
	tst.fadein = 0.01f;
	tst.fadeout = 0.7f;
	tst.fxtime = 0.07f;
	tst.holdtime = 6.0f;
	tst.pMessage = tempString;
	gViewPortInterface->GetClientDllInterface()->MessageAdd( &tst );
}

//================================================================
// Message Handlers
int TeamFortressViewport::MsgFunc_ValClass( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	for ( int i = 0; i < 5; i++ )
		m_iValidClasses[i] = READ_SHORT();

	m_pClassMenu->Update( m_iValidClasses, 5 );
	return 1;
}

int TeamFortressViewport::MsgFunc_TeamNames( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	int teams = READ_BYTE();
    // An empty message reads -1, which would index before the array.
    if (teams < 0 || teams > static_cast<int>(ARRAYSIZE(m_sTeamNames)) - 2) {
        return 1;
    }
	m_iNumTeams = teams;

	for ( int teamNum = 0; teamNum < m_iNumTeams; teamNum++ )
	{
		const char* name = READ_STRING();
		if ( m_sTeamNames[teamNum] && strlen( m_sTeamNames[teamNum] ) < strlen( name ) + 1 )
		{
			free( m_sTeamNames[teamNum] );
			m_sTeamNames[teamNum] = NULL;
		}
		if ( !m_sTeamNames[teamNum] )
		{
			m_sTeamNames[teamNum] = (char*)malloc( strlen( name ) + 1 );
			ASSERT_AT( m_sTeamNames[teamNum], 132 );
			memset( m_sTeamNames[teamNum], 0, strlen( name ) + 1 );
		}
		strcpy( m_sTeamNames[teamNum], name );
		m_pClientScoreBoard->SetTeamName( teamNum + 1, m_sTeamNames[teamNum] );
	}

	if ( m_sTeamNames[m_iNumTeams] && strlen( m_sTeamNames[m_iNumTeams] ) < strlen( "#Team_AutoAssign" ) )
	{
		free( m_sTeamNames[m_iNumTeams] );
		m_sTeamNames[m_iNumTeams] = NULL;
	}

	// now add on the two special teams
	if ( !m_sTeamNames[m_iNumTeams] )
	{
		m_sTeamNames[m_iNumTeams] = (char*)malloc( strlen( "#Team_AutoAssign" ) + 1 );
		ASSERT_AT( m_sTeamNames[m_iNumTeams], 145 );
	}
	strcpy( m_sTeamNames[m_iNumTeams], "#Team_AutoAssign" );

	if ( m_sTeamNames[m_iNumTeams + 1] && strlen( m_sTeamNames[m_iNumTeams + 1] ) < strlen( "#Menu_Spectate" ) )
	{
		free( m_sTeamNames[m_iNumTeams + 1] );
		m_sTeamNames[m_iNumTeams + 1] = NULL;
	}
	if ( !m_sTeamNames[m_iNumTeams + 1] )
	{
		m_sTeamNames[m_iNumTeams + 1] = (char*)malloc( strlen( "#Menu_Spectate" ) + 1 );
		ASSERT_AT( m_sTeamNames[m_iNumTeams + 1], 151 );
	}
	strcpy( m_sTeamNames[m_iNumTeams + 1], "#Menu_Spectate" );

	if ( m_pTeamMenu )
		m_pTeamMenu->Update( m_sMapName, m_iAllowSpectators != 0, (const char**)m_sTeamNames, m_iNumTeams );
	return 1;
}

int TeamFortressViewport::MsgFunc_Feign( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	m_bIsFeigning = READ_BYTE() != 0;
	return 1;
}

int TeamFortressViewport::MsgFunc_Detpack( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	m_iIsSettingDetpack = READ_BYTE();
	return 1;
}

int TeamFortressViewport::MsgFunc_VGUIMenu( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	int menu = READ_BYTE();
	if ( menu == MENU_MAPBRIEFING )
	{
		strncpy( m_sMapName, READ_STRING(), sizeof( m_sMapName ) );
		m_sMapName[sizeof( m_sMapName ) - 1] = 0;
	}
	ShowVGUIMenu( menu );
	return 1;
}

int TeamFortressViewport::MsgFunc_TutorText( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
    const char* token = READ_STRING();
    m_tutorToken = token ? token : "";
    m_tutorArguments.clear();
    const int arguments = READ_BYTE();
    constexpr size_t MaximumArgumentBytes = 1023;
    for (int index = 0; index < arguments; ++index) {
        // Arguments such as player names are UTF-8: decode the whole string, not each byte.
        std::string bytes;
        int character = READ_BYTE();
        while (character > 0) {
            if (bytes.size() < MaximumArgumentBytes) {
                bytes.push_back(static_cast<char>(character));
            }
            character = READ_BYTE();
        }
        if (character < 0) {
            return 1;
        }
        std::wstring argument(bytes.size() + 1, L'\0');
        cse::legacy_text::Utf8ToWideCells(bytes.c_str(), argument.data(),
            static_cast<int>(argument.size() * sizeof(wchar_t)));
        argument.resize(wcslen(argument.c_str()));
        m_tutorArguments.push_back(argument);
    }
    std::wstring rendered = RenderTutorText(m_tutorToken, m_tutorArguments);
    wchar_t text[1024]{};
    wcsncpy(text, rendered.c_str(), ARRAYSIZE(text) - 1);

	int id = READ_SHORT();
	int spectator = READ_SHORT();
	int messageClass = READ_SHORT();
	ShowTutorTextWindow( text, id, messageClass, spectator );
	return 1;
}

int TeamFortressViewport::MsgFunc_TutorLine( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	int entity = READ_SHORT();
	int id = READ_SHORT();
	ShowTutorLine( entity, id );
	return 1;
}

int TeamFortressViewport::MsgFunc_TutorState( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
    const char* token = READ_STRING();
    m_tutorStateToken = token ? token : "";
    const std::wstring rendered = RenderTutorText(m_tutorStateToken, {});
    ShowTutorState(rendered.c_str());
	return 1;
}

int TeamFortressViewport::MsgFunc_TutorClose( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	CloseTutorTextWindow();
	return 1;
}

int TeamFortressViewport::MsgFunc_MOTD( const char*, int size, void* buffer )
{
	if ( m_iGotAllMOTD )
		m_szMOTD[0] = 0;

	BEGIN_READ( buffer, size );
	m_iGotAllMOTD = READ_BYTE();
    const size_t used = strlen(m_szMOTD);
    const size_t remaining = used < sizeof(m_szMOTD) ? sizeof(m_szMOTD) - used - 1 : 0;
	strncat( m_szMOTD, READ_STRING(), remaining );
	m_szMOTD[sizeof( m_szMOTD ) - 1] = 0;
	if ( m_iGotAllMOTD && !gEngfuncs.IsSpectateOnly() )
		ShowVGUIMenu( MENU_INTRO );
	return 1;
}

int TeamFortressViewport::MsgFunc_BuildSt( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	m_iBuildState = READ_SHORT();
	return 1;
}

int TeamFortressViewport::MsgFunc_RandomPC( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	m_iRandomPC = READ_BYTE();
	return 1;
}

int TeamFortressViewport::MsgFunc_ServerName( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	CopyUtf8Text( m_szServerName, sizeof( m_szServerName ), READ_STRING() );
	return 1;
}

int TeamFortressViewport::MsgFunc_ScoreInfo( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	int player = (short)READ_BYTE();
	short frags = (short)READ_SHORT();
	short deaths = (short)READ_SHORT();
	short playerclass = (short)READ_SHORT();
	short team = (short)READ_SHORT();
	if ( (unsigned short)( player - 1 ) > 63 )
		return 1;

	g_PlayerExtraInfo[player].frags = frags;
	g_PlayerExtraInfo[player].deaths = deaths;
	g_PlayerExtraInfo[player].playerclass = playerclass;
	g_PlayerExtraInfo[player].teamnumber = team;
	if ( team < 0 )
		g_PlayerExtraInfo[player].teamnumber = 0;

	if ( m_pTeamMenu )
		m_pTeamMenu->Update( m_sMapName, m_iAllowSpectators != 0,
			(const char**)m_sTeamNames, m_iNumTeams );
	GetAllPlayersInfo();
	bool spectator = m_pSpectatorGUI->IsVisible();
	bool teamplay = m_pClientDllInterface->TeamPlay() != 0;
	m_pClientScoreBoard->Update( m_szServerName, teamplay, spectator );
	m_pSpectatorGUI->UpdateSpectatorPlayerList();
	return 1;
}

int TeamFortressViewport::MsgFunc_TeamScore( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	const char* name = READ_STRING();
	int team;
	for ( team = 1; team <= m_iNumTeams; team++ )
	{
		// match the whole team name, so a name that is a prefix of another team's does not take its score
		const char* teamName = m_pClientScoreBoard->GetTeamName( team );
		if ( teamName && !_stricmp( name, teamName ) )
		{
			break;
		}
	}
	if ( team > m_iNumTeams && team <= (int)ARRAYSIZE( m_sTeamNames ) - 2 )
	{
		if ( m_sTeamNames[team] && strlen( m_sTeamNames[team] ) < strlen( name ) + 1 )
		{
			char* replacement = (char*)malloc( strlen( name ) + 1 );
			if ( !replacement )
				return 1;
			free( m_sTeamNames[team] );
			m_sTeamNames[team] = replacement;
		}
		if ( !m_sTeamNames[team] )
			m_sTeamNames[team] = (char*)malloc( strlen( name ) + 1 );
		if ( !m_sTeamNames[team] )
			return 1;
		strcpy( m_sTeamNames[team], name );
		m_iNumTeams++;
		m_pClientScoreBoard->SetTeamName( team, name );
	}

	int firstScore = READ_SHORT();
	int secondScore = READ_SHORT();
	m_pClientScoreBoard->SetTeamDetails( team, secondScore, firstScore );
	return 1;
}

int TeamFortressViewport::MsgFunc_TeamInfo( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	short player = (short)READ_BYTE();
	if ( (unsigned short)( player - 1 ) <= 63 )
	{
		strncpy( g_PlayerExtraInfo[player].teamname, READ_STRING(), sizeof( g_PlayerExtraInfo[player].teamname ) - 1 );
		g_PlayerExtraInfo[player].teamname[sizeof( g_PlayerExtraInfo[player].teamname ) - 1] = 0;
	}
	GetAllPlayersInfo();
	bool spectator = m_pSpectatorGUI->IsVisible();
	bool teamplay = m_pClientDllInterface->TeamPlay() != 0;
	m_pClientScoreBoard->RebuildTeams( m_szServerName, teamplay, spectator );
	return 1;
}

int TeamFortressViewport::MsgFunc_Spectator( const char*, int, void* )
{
/*	BEGIN_READ( pbuf, iSize );

	short cl = (short)READ_BYTE();
	if ( cl > 0 && cl <= MAX_PLAYERS )
	{
		g_IsSpectator[cl] = READ_BYTE();
	}
*/
	return 1;
}

int TeamFortressViewport::MsgFunc_AllowSpec( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	m_iAllowSpectators = READ_BYTE();
	if ( m_pTeamMenu )
		m_pTeamMenu->Update( m_sMapName, m_iAllowSpectators != 0,
			(const char**)m_sTeamNames, m_iNumTeams );
	return 1;
}

int TeamFortressViewport::MsgFunc_ResetFade( const char*, int, void* )
{
	return 1;
}

// used to fade a player's screen out/in when they're spectating someone who is teleported
int TeamFortressViewport::MsgFunc_SpecFade( const char*, int, void* )
{
	return 1;
}
