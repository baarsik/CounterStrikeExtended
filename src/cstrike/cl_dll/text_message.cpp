/***
*
*	Copyright (c) 1996-2002, Valve LLC. All rights reserved.
*	
*	This product contains software technology licensed from Id 
*	Software, Inc. ("Id Technology").  Id Technology (c) 1996 Id Software, Inc. 
*	All Rights Reserved.
*
*   Use, distribution, and modification of this source code and/or resulting
*   object code is restricted to non-commercial enhancements to products from
*   Valve LLC.  All other use, distribution, or modification is prohibited
*   without written permission from Valve LLC.
*
****/
//
// text_message.cpp
//
// implementation of CHudTextMessage class
//
// this class routes messages through titles.txt for localisation
//

#include "hud.h"
#include "cl_util.h"
#include "parsemsg.h"
#include "message_format.h"
#include "../public/game_controls/iviewport.h"
#include <stdlib.h>

DECLARE_MESSAGE( m_TextMessage, TextMsg );

int CHudTextMessage::Init()
{
	HOOK_MESSAGE( TextMsg );
	gHUD.AddHudElem( this );
	Reset();
	return 1;
}

char* CHudTextMessage::LocaliseTextString(const char* message, char* buffer, int size) {
    if (!buffer || size <= 0) {
        return buffer;
    }
    buffer[0] = 0;
    if (!message) {
        return buffer;
    }
    int written = 0;
    const char* source = message;
    while (*source && written < size - 1) {
        if (*source == '#') {
            constexpr std::size_t TokenBytes = 255;
            char token[TokenBytes]{};
            const char* end = source + 1;
            std::size_t length = 0;
            while ((*end >= 'A' && *end <= 'z') || (*end >= '0' && *end <= '9')) {
                if (length < sizeof(token) - 1) {
                    token[length++] = *end;
                }
                ++end;
            }
            client_textmessage_t* text = TextMessageGet(token);
            if (text && text->pMessage) {
                for (const char* translated = text->pMessage; *translated && written < size - 1; ++translated) {
                    buffer[written++] = *translated;
                }
                source = end;
                continue;
            }
        }
        buffer[written++] = *source++;
    }
    buffer[written] = 0;
    return buffer;
}

char* CHudTextMessage::BufferedLocaliseTextString( const char* message )
{
	static char dst_buffer[1024];
	LocaliseTextString( message, dst_buffer, sizeof( dst_buffer ) );
	return dst_buffer;
}

// Simplified version of LocaliseTextString;  assumes string is only one word
char* CHudTextMessage::LookupString( const char* message, int* destination )
{
	if ( !message )
		return "";
	if ( *message == '#' )
	{
		client_textmessage_t* text = TextMessageGet( message + 1 );
		if ( text && text->pMessage )
		{
			if ( destination && text->effect < 0 )
				*destination = -text->effect;
			return (char*)text->pMessage;
		}
	}
	return (char*)message;
}

void StripEndNewlineFromString( char* text )
{
	if ( text && *text )
	{
		const size_t last = strlen(text) - 1;
		if ( text[last] == '\r' || text[last] == '\n' )
			text[last] = 0;
	}
}

// converts all '\r' characters to '\n', so that the engine can deal with the properly
// returns a pointer to str
char* ConvertCRtoNL( char* text )
{
	for ( char* scan = text; *scan; scan++ )
	{
		if ( *scan == '\r' )
			*scan = '\n';
	}
	return text;
}

int CHudTextMessage::MsgFunc_TextMsg( const char*, int size, void* buffer )
{
	BEGIN_READ( buffer, size );
	int destination = READ_BYTE();
	int client = -1;
	if ( destination == 5 )
	{
		const char* index = READ_STRING();
		if ( index )
			client = atoi( index );
	}
	static char szMsg[1024];
	strncpy( szMsg, READ_STRING(), sizeof( szMsg ) );
	szMsg[sizeof( szMsg ) - 1] = 0;
	gHUD.m_matchBar.OnTextMessage( szMsg );
	int arguments = 0;
	for ( char* scan = szMsg; *scan; scan++ )
	{
		if ( *scan != '%' )
			continue;
		if ( scan[1] == '%' )
			scan++;
		else if ( arguments < 4 && scan[1] == 's' )
		{
			arguments++;
			scan++;
		}
		else
			*scan = ' ';
	}
	static char szBuf[6][128];
	safe_strcpy( szBuf[0], LookupString( szMsg, &destination ), sizeof( szBuf[0] ) );
	std::string rawArguments[4];
    for (int i = 1; i <= 4; i++) {
        const char* raw = READ_STRING();
        rawArguments[i - 1] = raw ? raw : "";
        safe_strcpy(szBuf[i], LookupString(raw), sizeof(szBuf[i]));
		StripEndNewlineFromString( szBuf[i] );
	}
	if ( gViewPortInterface && !gViewPortInterface->AllowedToPrintText() )
		return 1;
	char* output = szBuf[5];
	const char* const formatArguments[cse::messageformat::kMaxArguments] = { szBuf[1], szBuf[2], szBuf[3], szBuf[4] };
	switch ( destination )
	{
	case HUD_PRINTNOTIFY:
		output[0] = 1;
		// The looked up text can hold any specifier: it can come from TE_TEXTMESSAGE
		safe_strcpy( output + 1, cse::messageformat::Expand( szBuf[0], formatArguments,
			cse::messageformat::Style::Printf ).c_str(), sizeof( szBuf[5] ) - 1 );
		ConsolePrint( ConvertCRtoNL( output ) );
		break;
	case HUD_PRINTCONSOLE:
		safe_strcpy( output, cse::messageformat::Expand( szBuf[0], formatArguments,
			cse::messageformat::Style::Printf ).c_str(), sizeof( szBuf[5] ) );
		ConsolePrint( ConvertCRtoNL( output ) );
		break;
	case HUD_PRINTTALK:
	case 5:
		gHUD.m_SayText.SayTextPrint( szBuf[0], 128, destination == 5 ? client : -1,
			szBuf[1], szBuf[2], szBuf[3], szBuf[4] );
        gHUD.m_SayText.CaptureTextMessageSources(szMsg, rawArguments);
        break;
	case HUD_PRINTCENTER:
		StripEndNewlineFromString( szBuf[0] );
		gHUD.m_VGUI2Print.VGUI2HudPrintArgs( szBuf[0], szBuf[1], szBuf[2], szBuf[3], szBuf[4],
			-1, (int)( ScreenHeight * 0.35 ), 1, 0.706, 0.118 );
        gHUD.m_VGUI2Print.CaptureTextMessageSources(szMsg, rawArguments);
        break;
	}
	return 1;
}
