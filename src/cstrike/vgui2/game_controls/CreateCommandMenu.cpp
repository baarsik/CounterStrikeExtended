#include "vgui/KeyValues.h"
#include "CreateCommandMenu.h"
#include "../../../common/resource_text.h"
#include "iviewport.h"
#include "vgui_controls/ComboBox.h"
#include "Menu.h"
#include "MenuItem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH( L"vgui2\\game_controls\\CreateCommandMenu.cpp" )

using namespace vgui2;

void CCreateCommandComboMenu::CreateCommandComboMenu( char* menuFile, ComboBox* parent, int playerTeam )
{
	m_iIgnoreDepth = 0;
	m_iIgnoring = 0;
	m_iDepth = 0;
	Menu* menu = CreateCommandMenu( menuFile, playerTeam, parent );
	if ( menu )
	{
		parent->SetMenu( menu );
		menu->AddActionSignalTarget( parent );
	}
}

Menu* CCreateCommandComboMenu::CreateCustomButton( Panel* parent, Menu* menu, char*, char* text,
	char* command, bool )
{
	if ( !strcmp( command, "!CHANGETEAM" ) )
	{
		Menu* submenu = new Menu( parent, "SubMenu" );
		menu->AddCascadingMenuItem( text, parent, submenu, NULL );
		int teams = gViewPortInterface->GetNumberOfTeams();
		for ( int team = 0; team < 4; team++ )
		{
			if ( teams >= team && gViewPortInterface->GetClientDllInterface()->TeamNumber() != team )
			{
				char teamCommand[256];
				sprintf( teamCommand, "jointeam %d", team + 1 );
				submenu->AddMenuItem( gViewPortInterface->GetTeamName( team ), teamCommand, parent, NULL );
			}
		}
		submenu->AddMenuItem( "#Team_AutoAssign", "jointeam 5", parent, NULL );
		submenu->AddMenuItem( "#Menu_Spectate", "spectate", parent, NULL );
	}
	else if ( !strcmp( command, "!CHANGECLASS" ) )
	{
		if ( gViewPortInterface->GetValidClasses( gViewPortInterface->GetClientDllInterface()->TeamNumber() ) != -1 )
		{
			Menu* submenu = new Menu( parent, "SubMenu" );
			menu->AddCascadingMenuItem( text, parent, submenu, NULL );
		}
	}
	else if ( !strcmp( command, "!MAPBRIEFING" ) || !strcmp( command, "!CLASSDESC" ) ||
		!strcmp( command, "!SERVERINFO" ) )
	{
		menu->AddMenuItem( text, command + 1, parent, NULL );
	}
	return menu;
}

Menu* CCreateCommandComboMenu::CreateCommandMenu( char* menuFile, int playerTeam, Panel* parent )
{
	Menu* root = new Menu( parent, menuFile );
	root->SetVisible( false );
	Menu* currentMenu = root;

    int fileBytes = 0;
    void* loaded = gViewPortInterface->GetClientDllInterface()->COM_LoadFile(menuFile, 5, &fileBytes);
    std::string menuText;
    const bool decoded = loaded && fileBytes >= 0
        && cse::resource_text::Decode(loaded, static_cast<std::size_t>(fileBytes), menuText);
    if (loaded) {
        gViewPortInterface->GetClientDllInterface()->COM_FreeFile(loaded);
    }
    if (!decoded || menuText.empty()) {
        delete root;
        return NULL;
    }
    char* file = &menuText[0];

	char lastButtonText[32] = "file start";
	char token[1024];
	char* data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( file, token );
	while ( strlen( token ) > 0 )
	{
		while ( token[0] != '}' && strlen( token ) > 0 )
		{
			char text[32] = {};
			char boundKey[32] = {};
			char custom[32] = {};
			char command[128] = {};
			char map[256] = {};
			bool isCustom = false;
			bool toggle = false;
			bool toggleState = false;
			int teamOnly = -1;
			strncpy( custom, token, sizeof( custom ) );
			custom[sizeof( custom ) - 1] = 0;
			if ( !strcmp( custom, "CUSTOM" ) )
			{
				isCustom = true;
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
			}
			else if ( !strcmp( custom, "MAP" ) )
			{
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
				strncpy( map, token, sizeof( map ) );
				map[sizeof( map ) - 1] = 0;
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
			}
			else if ( !strncmp( custom, "TEAM", 4 ) )
			{
				teamOnly = atoi( custom + 4 );
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
			}
			else if ( !strncmp( custom, "TOGGLE", 6 ) )
			{
				toggle = true;
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
				toggleState = _strnicmp( token, "true", 4 ) == 0;
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
			}
			else if ( IsCustomToken( token ) )
			{
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
				break;
			}

			strncpy( boundKey, token, sizeof( boundKey ) );
            boundKey[sizeof( boundKey ) - 1] = 0;
			data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
			strncpy( text, token, sizeof( text ) );
			text[sizeof( text ) - 1] = 0;
			strcpy( lastButtonText, text );
			data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
			strncpy( command, token, sizeof( command ) );
			command[sizeof( command ) - 1] = 0;

			if ( isCustom )
			{
				data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
				Menu* customMenu = CreateCustomButton( parent, currentMenu, boundKey, text, command, token[0] == '{' );
				if ( customMenu )
				{
					currentMenu = customMenu;
				}
				else
				{
					m_iIgnoreDepth++;
					while ( m_iIgnoreDepth )
					{
						data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
                        if ( !data )
                        {
                            // The file ends inside the block.
                            m_iIgnoreDepth = 0;
                            break;
                        }
						if ( token[0] == '{' )
							m_iIgnoreDepth++;
						else if ( token[0] == '}' )
							m_iIgnoreDepth--;
					}
				}
				if ( token[0] == '{' )
					data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
				continue;
			}

			if ( command[0] == '{' )
			{
				bool createSubmenu = true;
				if ( map[0] )
				{
					const char* level = gViewPortInterface->GetClientDllInterface()->GetLevelName();
					if ( level )
					{
						char mapName[256];
						_snprintf( mapName, sizeof( mapName ) - 1, "maps/%s.bsp", map );
						mapName[sizeof( mapName ) - 1] = 0;
						if ( strcmp( mapName, level ) )
						{
							createSubmenu = false;
							m_iIgnoreDepth++;
							while ( m_iIgnoreDepth )
							{
								data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
                                if ( !data )
                                {
                                    // The file ends inside the block.
                                    m_iIgnoreDepth = 0;
                                    break;
                                }
								if ( token[0] == '{' )
									m_iIgnoreDepth++;
								else if ( token[0] == '}' )
									m_iIgnoreDepth--;
							}
						}
					}
				}
				if ( createSubmenu )
				{
					Menu* submenu = new Menu( parent, "SubMenu" );
					currentMenu->AddCascadingMenuItem( text, parent, submenu, NULL );
					m_pMenuStack.Push( currentMenu );
					currentMenu = submenu;
					m_iDepth++;
				}
			}
			else if ( teamOnly == -1 )
			{
				if ( toggle )
				{
					currentMenu->AddCheckableMenuItem( text, command, parent, NULL );
					currentMenu->GetMenuItem( currentMenu->GetMenuID( currentMenu->GetItemCount() - 1 ) )->SetChecked( toggleState );
				}
				else
				{
					currentMenu->AddMenuItem( text, command, parent, NULL );
				}
			}
			else if ( teamOnly == playerTeam )
			{
				currentMenu->AddMenuItem( text, command, parent, NULL );
			}


			data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
		}

		if ( currentMenu != root )
		{
			if ( m_iDepth > 0 )
			{
				currentMenu = m_pMenuStack.Top();
				m_pMenuStack.Pop();
				m_iDepth--;
				ASSERT_AT( currentMenu != NULL, 269 );
			}
			else
			{
				currentMenu = root;
			}
		}

		data = gViewPortInterface->GetClientDllInterface()->COM_ParseFile( data, token );
	}

	return root;
}

bool CCreateCommandComboMenu::IsCustomToken( const char* )
{
	return false;
}

void RefreshCommandMenuText(vgui2::Menu* destination, vgui2::Menu* source) {
    if (!destination || !source || destination->GetItemCount() != source->GetItemCount()) {
        return;
    }
    for (int row = 0; row < destination->GetItemCount(); ++row) {
        vgui2::MenuItem* target = destination->GetMenuItem(destination->GetMenuID(row));
        vgui2::MenuItem* replacement = source->GetMenuItem(source->GetMenuID(row));
        if (!target || !replacement) {
            continue;
        }
        wchar_t text[1024]{};
        replacement->GetText(text, static_cast<int>(sizeof(text) / sizeof(text[0])));
        target->SetText(text);
        RefreshCommandMenuText(target->GetMenu(), replacement->GetMenu());
    }
    destination->InvalidateLayout(false, false);
}
