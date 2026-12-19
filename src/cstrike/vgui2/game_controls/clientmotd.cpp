//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "clientmotd.h"
#include <vector>
#include "vgui_controls/HTML.h"
#include "../../../vgui2/controls/Label.h"
#include "../../../vgui2/controls/SmokedGlass.h"
#include "vgui_controls/Controls.h"
#include "../../../public/FileSystem.h"
#include "iviewport.h"
#include "igameuifuncs.h"
#include "vgui/ILocalize.h"
#include <string.h>
#include <wchar.h>

extern IGameUIFuncs* gameuifuncs; // for key binding details

class ClientMOTDHTML : public vgui2::HTML
{
public:
	ClientMOTDHTML( vgui2::Panel* parent, const char* name ) : vgui2::HTML( parent, name, false, false )
	{
	}

	bool OnStartRequest( const char* url, const char* target, const char* pchPostData, bool bIsRedirect ) override
	{
		// Server-supplied MOTD pages must not launch Steam client commands.
		static constexpr char SteamScheme[] = "steam://";
		if ( url && !_strnicmp( url, SteamScheme, sizeof( SteamScheme ) - 1 ) )
		{
			return false;
		}
		return vgui2::HTML::OnStartRequest( url, target, pchPostData, bIsRedirect );
	}
};

CClientMOTD::CClientMOTD(vgui2::Panel* parent) : vgui2::Frame(parent, "ClientMOTD", true, false) {
    strcpy(m_szTempFileName, "motd_temp.html");
    m_bFileWritten = false;
    m_iScoreBoardKey = 0;

    // initialize dialog
    SetTitle("", true);

    // load the new scheme early!!
    SetScheme("ClientScheme");
    SetMoveable(false);
    SetSizeable(false);
    SetProportional(true);
    m_pMessage = new ClientMOTDHTML(this, "Message");
    m_pServerName = new vgui2::Label(this, "serverName", "");
    LoadControlSettings("Resource/UI/MOTD.res", NULL);
    InvalidateLayout(false, false);
}

void CClientMOTD::PerformLayout() {
    vgui2::Frame::PerformLayout();
    // The Smoked document header already displays the server title.
    vgui2::smoked::Decorations({m_pServerName});
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CClientMOTD::~CClientMOTD()
{
	if ( vgui2::filesystem()->FileExists( m_szTempFileName ) )
		vgui2::filesystem()->RemoveFile( m_szTempFileName, "GAMECONFIG" );
}

bool CClientMOTD::IsURL( const char* text )
{
	// a web address starts with http:// or https:// in any letter case and names something after the scheme
	static constexpr const char* WebSchemes[] = { "http://", "https://" };
	for ( const char* scheme : WebSchemes )
	{
		size_t index = 0;
		for ( ; scheme[index]; index++ )
		{
			char character = text[index];
			if ( character >= 'A' && character <= 'Z' )
			{
				character = static_cast<char>( character - 'A' + 'a' );
			}
			if ( character != scheme[index] )
			{
				break;
			}
		}
		if ( !scheme[index] && text[index] )
		{
			return true;
		}
	}
	return false;
}

void CClientMOTD::Activate( const char* title, const char* message )
{
	vgui2::Frame::Activate();
	std::vector<wchar_t> literalTitle(strlen(title ? title : "") + 1);
    vgui2::localize()->ConvertANSIToUnicode(title ? title : "", literalTitle.data(),
        static_cast<int>(literalTitle.size() * sizeof(wchar_t)));
    SetTitle(literalTitle.data(), false);
    m_pServerName->SetText(literalTitle.data());
	if ( IsURL( message ) )
		m_pMessage->OpenURL( message, NULL, false );
	else
	{
		if ( vgui2::filesystem()->FileExists( m_szTempFileName ) )
			vgui2::filesystem()->RemoveFile( m_szTempFileName, "GAMECONFIG" );
		if ( strstr( message, "img src=\"view-source:" ) || strstr( message, "<style>;@/*" ) )
			return;

		FileHandle_t file = vgui2::filesystem()->Open( m_szTempFileName, "w+", "GAMECONFIG" );
		if ( file )
		{
			vgui2::filesystem()->Write( message, (int)strlen( message ), file );
			vgui2::filesystem()->Close( file );
			char localURL[4103] = "file:///";
			size_t length = strlen( localURL );
			vgui2::filesystem()->GetLocalPath( m_szTempFileName, localURL + length,
				(int)( sizeof( localURL ) - length ) );
			m_pMessage->OpenURL( localURL, NULL, false );
		}
	}
	if ( !m_iScoreBoardKey )
		m_iScoreBoardKey = gameuifuncs->GetVGUI2KeyCodeForBind( "showscores" );
}

void CClientMOTD::Activate( const wchar_t* title, const wchar_t* message )
{
	vgui2::Frame::Activate();
	SetTitle(title, false);
    m_pServerName->SetText(title);
	char ansiURL[256];
	vgui2::localize()->ConvertUnicodeToANSI( message, ansiURL, sizeof( ansiURL ) );
	if ( IsURL( ansiURL ) )
		m_pMessage->OpenURL( ansiURL, NULL, false );
	else
	{
		if ( vgui2::filesystem()->FileExists( m_szTempFileName ) )
			vgui2::filesystem()->RemoveFile( m_szTempFileName, "GAMECONFIG" );
		FileHandle_t file = vgui2::filesystem()->Open( m_szTempFileName, "w+", "GAMECONFIG" );
		if ( file )
		{
            // Write the page as text, not the first wcslen() bytes of the wide string.
            constexpr size_t MaximumBytesPerCharacter = 4;
            std::vector<char> text(wcslen(message) * MaximumBytesPerCharacter + 1);
            vgui2::localize()->ConvertUnicodeToANSI(message, text.data(), static_cast<int>(text.size()));
            vgui2::filesystem()->Write(text.data(), static_cast<int>(strlen(text.data())), file);
			vgui2::filesystem()->Close( file );
			char localURL[4103] = "file:///";
			size_t length = strlen( localURL );
            // The path goes after the scheme: only the rest of the buffer is available.
			vgui2::filesystem()->GetLocalPath( m_szTempFileName, localURL + length,
				(int)( sizeof( localURL ) - length ) );
			m_pMessage->OpenURL( localURL, NULL, false );
		}
	}
	SetVisible( true );
}

//-----------------------------------------------------------------------------
// Purpose: called when a button is pressed
//-----------------------------------------------------------------------------
void CClientMOTD::OnCommand( const char* command )
{
	if ( !_stricmp( command, "okay" ) )
	{
		if ( vgui2::filesystem()->FileExists( m_szTempFileName ) )
			vgui2::filesystem()->RemoveFile( m_szTempFileName, "GAMECONFIG" );
		Close();
	}
	vgui2::Frame::OnCommand( command );
}

void CClientMOTD::OnKeyCodeTyped( vgui2::KeyCode key )
{
	if ( key == vgui2::KEY_SPACE || key == vgui2::KEY_PAD_ENTER )
		OnCommand( "okay" );
	else if ( m_iScoreBoardKey && m_iScoreBoardKey == key )
	{
		if ( !gViewPortInterface->IsScoreBoardVisible() )
		{
			gViewPortInterface->HideBackGround();
			gViewPortInterface->ShowScoreBoard();
			SetVisible( false );
		}
	}
	else
		vgui2::Frame::OnKeyCodeTyped( key );
}

void CClientMOTD::SetLabelText( const char* name, const wchar_t* text )
{
	vgui2::Label* label = dynamic_cast<vgui2::Label*>( FindChildByName( name, false ) );
	if ( label )
		label->SetText( text );
}
