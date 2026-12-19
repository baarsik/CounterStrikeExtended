//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "ChangeGameDialog.h"

#include "ConsoleCommandText.h"
#include "GameUI_Interface.h"
#include "ModInfo.h"

#include "ListPanel.h"
#include "wrect.h"
#include "cl_dll.h"
#include "filesystem.h"
#include "vgui/KeyValues.h"
#include "vgui_controls/Controls.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <set>
#include <string>
#include <vector>

#ifndef _WIN32
#include <strings.h>
#define stricmp strcasecmp
#endif

CChangeGameDialog::CChangeGameDialog( vgui2::Panel* parent ) : Frame( parent, "ChangeGameDialog", true, false )
{
	SetSize( GetProportionalScaledValue( 400 ), GetProportionalScaledValue( 340 ) );
	SetMinimumSize( GetProportionalScaledValue( 400 ), GetProportionalScaledValue( 340 ) );
	SetTitle( "#GameUI_ChangeGame", true );

	m_pModList = new vgui2::ListPanel( this, "ModList" );
	m_pModList->SetEmptyListText( "#GameUI_NoOtherGamesAvailable" );
	m_pModList->AddColumnHeader( 0, "ModName", "#GameUI_Game", GetProportionalScaledValue( 128 ), 0 );

	SetCloseSound( "sound/UI/launch_dnmenu1.wav" );
	LoadModList();
	LoadControlSettings( "Resource/ChangeGameDialog.res", NULL );

	// if there's a mod in the list, select the first one
	if ( m_pModList->GetItemCount() > 0 )
		m_pModList->SetSingleSelectedItem( m_pModList->GetItemIDFromRow( 0 ) );
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CChangeGameDialog::~CChangeGameDialog()
{
}

// Game directories are searched in the base directory, which the engine mounts as "BASE"
static constexpr char CHANGE_GAME_SEARCH_PATH_ID[] = "BASE";
// Room for a directory name of the base directory and the liblist.gam inside it
static constexpr size_t CHANGE_GAME_PATH_BYTES = 512;

//-----------------------------------------------------------------------------
// Purpose: Returns whether suffix names a directory the engine mounts over a
//          game: high definition content, add-ons, low violence, downloads or
//          a Steam language
//-----------------------------------------------------------------------------
static bool IsGameDirOverlaySuffix( const char* suffix )
{
    static const char* const overlaySuffixes[] = {
        "hd", "addon", "lv", "downloads",
        "arabic", "brazilian", "bulgarian", "czech", "danish", "dutch", "english", "finnish", "french", "german",
        "greek", "hungarian", "indonesian", "italian", "japanese", "korean", "koreana", "latam", "norwegian",
        "polish", "portuguese", "romanian", "russian", "schinese", "spanish", "swedish", "tchinese", "thai",
        "turkish", "ukrainian", "vietnamese",
    };
    for ( const char* overlaySuffix : overlaySuffixes )
    {
        if ( !stricmp( suffix, overlaySuffix ) )
        {
            return true;
        }
    }
    return false;
}

//-----------------------------------------------------------------------------
// Purpose: Returns whether dirName is <game>_<suffix> for a game in the same
//          directory, such as <game>_hd or <game>_downloads. The engine mounts
//          these over <game>; they are not games of their own even when they
//          carry a liblist.gam
//-----------------------------------------------------------------------------
static bool IsGameDirOverlay( const char* dirName )
{
    const char* separator = strrchr( dirName, '_' );
    if ( !separator || separator == dirName || !IsGameDirOverlaySuffix( separator + 1 ) )
    {
        return false;
    }

    char baseLiblist[CHANGE_GAME_PATH_BYTES];
    if ( !UTIL_FormatString( baseLiblist, sizeof( baseLiblist ), "%.*s/liblist.gam",
        static_cast<int>( separator - dirName ), dirName ) )
    {
        return false;
    }

    FileHandle_t file = vgui2::filesystem()->Open( baseLiblist, "rb", CHANGE_GAME_SEARCH_PATH_ID );
    if ( !file )
    {
        return false;
    }
    vgui2::filesystem()->Close( file );
    return true;
}

//-----------------------------------------------------------------------------
// Purpose: Fills the mod list
//-----------------------------------------------------------------------------
void CChangeGameDialog::LoadModList()
{
    // Look for third party games through the base filesystem. Collect the names first: AddMod opens files
    // through the same filesystem, and the user data and runtime directories can both hold a game directory.
    std::vector<std::string> directories;
    FileFindHandle_t handle;
    for ( const char* name = vgui2::filesystem()->FindFirst( "*", &handle, CHANGE_GAME_SEARCH_PATH_ID ); name;
        name = vgui2::filesystem()->FindNext( handle ) )
    {
        // The directory name goes into _setgamedir unquoted, so names that could add commands are not listed
        if ( name[0] != '.' && vgui2::filesystem()->FindIsDirectory( handle ) &&
            UTIL_IsUnquotedCommandArgument( name ) )
        {
            directories.push_back( name );
        }
    }
    vgui2::filesystem()->FindClose( handle );

    std::set<std::string> listed;
    for ( std::string& directory : directories )
    {
#ifdef _WIN32
        // Directory names are case-insensitive only on Windows
        strlwr( &directory[0] );
#endif
        if ( listed.insert( directory ).second && !IsGameDirOverlay( directory.c_str() ) )
        {
            AddMod( directory.c_str() );
        }
    }
}

//-----------------------------------------------------------------------------
// Purpose: Adds the game in dirName when its liblist.gam names a game other
//          than the running one
//-----------------------------------------------------------------------------
void CChangeGameDialog::AddMod( const char* dirName )
{
    char liblist[CHANGE_GAME_PATH_BYTES];
    if ( !UTIL_FormatString( liblist, sizeof( liblist ), "%s/liblist.gam", dirName ) )
    {
        return;
    }

    FileHandle_t file = vgui2::filesystem()->Open( liblist, "rb", CHANGE_GAME_SEARCH_PATH_ID );
    if ( !file )
    {
        return;
    }

    const unsigned int size = vgui2::filesystem()->Size( file );
    std::vector<char> buffer;
    if ( size < INT_MAX )
    {
        buffer.resize( static_cast<size_t>( size ) + 1 );
    }
    if ( !buffer.empty() &&
        vgui2::filesystem()->Read( buffer.data(), static_cast<int>( size ), file ) == static_cast<int>( size ) )
    {
        buffer[size] = '\0';

        CModInfo modInfo;
        modInfo.LoadGameInfoFromBuffer( buffer.data(), static_cast<int>( size ) );

        if ( stricmp( modInfo.GetGameDescription(), ModInfo()->GetGameDescription() ) )
        {
            // Add the game directory; the list keeps its own copy of the data
            KeyValues* itemData = new KeyValues( "Mod" );
            itemData->SetString( "ModName", modInfo.GetGameDescription() );
            itemData->SetString( "ModDir", dirName );
            m_pModList->AddItem( itemData, 0, false, false );
            itemData->deleteThis();
        }
    }
    vgui2::filesystem()->Close( file );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CChangeGameDialog::OnCommand( const char* command )
{
	if ( !stricmp( command, "OK" ) )
	{
		if ( m_pModList->GetSelectedItemsCount() > 0 )
		{
			KeyValues* kv = m_pModList->GetItem( m_pModList->GetSelectedItem( 0 ) );
			if ( kv )
			{
				// change the game dir and restart the engine
				// The directory goes into the command unquoted; a name that could add commands or
				// does not fit is not used
				char szCmd[256];
				const char* modDir = kv->GetString( "ModDir", "" );
				if ( !UTIL_IsUnquotedCommandArgument( modDir ) ||
					!UTIL_FormatString( szCmd, sizeof( szCmd ), "_setgamedir %s\n", modDir ) )
				{
					return;
				}
				engine->pfnClientCmd( szCmd );

				// Force restart of entire engine
				engine->pfnClientCmd( "_restart\n" );
			}
		}
	}
	else if ( !stricmp( command, "Cancel" ) )
	{
		Close();
	}
	else
	{
		BaseClass::OnCommand( command );
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CChangeGameDialog::OnClose()
{
	BaseClass::OnClose();
	MarkForDeletion();
}
