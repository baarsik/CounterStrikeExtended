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
// Message.cpp
//
// implementation of CHudMessage class
//

#include "hud.h"
#include "cl_util.h"
#include "commonmacros.h"
#include <string.h>
#include <stdio.h>
#include "parsemsg.h"
#include "legacy_message_text.h"
#include "localization_client.h"

DECLARE_MESSAGE( m_Message, HudText )
DECLARE_MESSAGE( m_Message, GameTitle )

// 1 Global client_textmessage_t for custom messages that aren't in the titles.txt
client_textmessage_t	g_pCustomMessage;
char *g_pCustomName = "Custom";
char g_pCustomText[1024];

int CHudMessage::Init(void)
{
	HOOK_MESSAGE( HudText );
	HOOK_MESSAGE( GameTitle );

	gHUD.AddHudElem(this);

	Reset();

	return 1;
};

int CHudMessage::VidInit( void )
{
	m_HUD_title_half = gHUD.GetSpriteIndex( "title_half" );
	m_HUD_title_life = gHUD.GetSpriteIndex( "title_life" );

	return 1;
};


void CHudMessage::Reset(void) {
    m_parms.pMessage = nullptr;
    for (int index = 0; index < maxHUDMessages; ++index) {
        m_pMessages[index] = nullptr;
        m_startTime[index] = 0;
        m_messageEndTimes[index] = 0;
        m_ownedMessages[index].Clear();
    }
    m_ownedGameTitle.Clear();
    m_gameTitleTime = 0;
    m_pGameTitle = nullptr;
}


float CHudMessage::FadeBlend( float fadein, float fadeout, float hold, float localTime )
{
	float fadeTime = fadein + hold;
	float fadeBlend;

	if ( localTime < 0 )
		return 0;

	if ( localTime < fadein )
	{
		fadeBlend = 1 - ((fadein - localTime) / fadein);
	}
	else if ( localTime > fadeTime )
	{
		if ( fadeout > 0 )
			fadeBlend = 1 - ((localTime - fadeTime) / fadeout);
		else
			fadeBlend = 0;
	}
	else
		fadeBlend = 1;

	return fadeBlend;
}


int	CHudMessage::XPosition( float x, int width, int totalWidth )
{
	int xPos;

	if ( x == -1 )
	{
		xPos = (ScreenWidth - width) / 2;
	}
	else
	{
		if ( x < 0 )
			xPos = (1.0 + x) * ScreenWidth - totalWidth;	// Alight right
		else
			xPos = x * ScreenWidth;
	}

	if ( xPos + width > ScreenWidth )
		xPos = ScreenWidth - width;
	else if ( xPos < 0 )
		xPos = 0;

	return xPos;
}


int CHudMessage::YPosition( float y, int height )
{
	int yPos;

	if ( y == -1 )	// Centered?
		yPos = (ScreenHeight - height) * 0.5;
	else
	{
		// Alight bottom?
		if ( y < 0 )
			yPos = (1.0 + y) * ScreenHeight - height;	// Alight bottom
		else // align top
			yPos = y * ScreenHeight;
	}

	if ( yPos + height > ScreenHeight )
		yPos = ScreenHeight - height;
	else if ( yPos < 0 )
		yPos = 0;

	return yPos;
}


void CHudMessage::MessageScanNextChar( void )
{
	int srcRed, srcGreen, srcBlue, destRed, destGreen, destBlue;
	int blend;

	srcRed = m_parms.pMessage->r1;
	srcGreen = m_parms.pMessage->g1;
	srcBlue = m_parms.pMessage->b1;
	blend = 0;	// Pure source
	destRed = destGreen = destBlue = 0;

	switch( m_parms.pMessage->effect )
	{
	// Fade-in / Fade-out
	case 0:
	case 1:
		destRed = destGreen = destBlue = 0;
		blend = m_parms.fadeBlend;
		break;

	case 2:
		m_parms.charTime += m_parms.pMessage->fadein;
		if ( m_parms.charTime > m_parms.time )
		{
			srcRed = srcGreen = srcBlue = 0;
			blend = 0;	// pure source
		}
		else
		{
			float deltaTime = m_parms.time - m_parms.charTime;

			destRed = destGreen = destBlue = 0;
			if ( m_parms.time > m_parms.fadeTime )
			{
				blend = m_parms.fadeBlend;
			}
			else if ( deltaTime > m_parms.pMessage->fxtime )
				blend = 0;	// pure dest
			else
			{
				destRed = m_parms.pMessage->r2;
				destGreen = m_parms.pMessage->g2;
				destBlue = m_parms.pMessage->b2;
				blend = 255 - (deltaTime * (1.0/m_parms.pMessage->fxtime) * 255.0 + 0.5);
			}
		}
		break;
	}
	if ( blend > 255 )
		blend = 255;
	else if ( blend < 0 )
		blend = 0;

	m_parms.r = ((srcRed * (255-blend)) + (destRed * blend)) >> 8;
	m_parms.g = ((srcGreen * (255-blend)) + (destGreen * blend)) >> 8;
	m_parms.b = ((srcBlue * (255-blend)) + (destBlue * blend)) >> 8;
}


void CHudMessage::MessageScanStart( void )
{
	switch( m_parms.pMessage->effect )
	{
	// Fade-in / out with flicker
	case 1:
	case 0:
		m_parms.fadeTime = m_parms.pMessage->fadein + m_parms.pMessage->holdtime;
		

		if ( m_parms.time < m_parms.pMessage->fadein )
		{
			m_parms.fadeBlend = ((m_parms.pMessage->fadein - m_parms.time) * (1.0/m_parms.pMessage->fadein) * 255);
		}
		else if ( m_parms.time > m_parms.fadeTime )
		{
			if ( m_parms.pMessage->fadeout > 0 )
				m_parms.fadeBlend = (((m_parms.time - m_parms.fadeTime) / m_parms.pMessage->fadeout) * 255);
			else
				m_parms.fadeBlend = 255; // Pure dest (off)
		}
		else
			m_parms.fadeBlend = 0;	// Pure source (on)
		m_parms.charTime = 0;

		if ( m_parms.pMessage->effect == 1 && (rand()%100) < 10 )
			m_parms.charTime = 1;
		break;

	case 2:
		m_parms.fadeTime = (m_parms.pMessage->fadein * m_parms.length) + m_parms.pMessage->holdtime;
		
		if ( m_parms.time > m_parms.fadeTime && m_parms.pMessage->fadeout > 0 )
			m_parms.fadeBlend = (((m_parms.time - m_parms.fadeTime) / m_parms.pMessage->fadeout) * 255);
		else
			m_parms.fadeBlend = 0;
		break;
	}
}


void CHudMessage::MessageDrawScan(client_textmessage_t* pMessage, float time) {
    const auto metrics = cse::hud_message::BorrowCreditsMetrics(
        reinterpret_cast<const void*>(gEngfuncs.pfnDrawCharacter));
    const cse::hud_message::Text text(pMessage->pMessage, metrics);
    const int lineHeight = text.unicode ? metrics.height : gHUD.m_scrinfo.iCharHeight;
    const auto glyphWidth = [&](int character) {
        return text.unicode ? metrics.Width(character) : gHUD.m_scrinfo.charWidths[character];
    };

    m_parms.lines = 1;
    m_parms.time = time;
    m_parms.pMessage = pMessage;
    m_parms.totalWidth = 0;
    int width = 0;
    for (int character : text.cells) {
        if (character == '\n') {
            ++m_parms.lines;
            m_parms.totalWidth = (std::max)(m_parms.totalWidth, width);
            width = 0;
        } else {
            width += glyphWidth(character);
        }
    }
    m_parms.totalWidth = (std::max)(m_parms.totalWidth, width);
    m_parms.length = text.VisibleLength();
    m_parms.totalHeight = m_parms.lines * lineHeight;
    m_parms.y = YPosition(pMessage->y, m_parms.totalHeight);
    m_parms.charTime = 0;
    MessageScanStart();

    std::size_t lineStart = 0;
    for (int line = 0; line < m_parms.lines; ++line) {
        std::size_t lineEnd = lineStart;
        m_parms.width = 0;
        while (lineEnd < text.cells.size() && text.cells[lineEnd] != '\n') {
            m_parms.width += glyphWidth(text.cells[lineEnd]);
            ++lineEnd;
        }
        m_parms.lineLength = static_cast<int>(lineEnd - lineStart);
        m_parms.x = XPosition(pMessage->x, m_parms.width, m_parms.totalWidth);
        for (std::size_t index = lineStart; index < lineEnd; ++index) {
            m_parms.text = text.cells[index];
            const int next = m_parms.x + glyphWidth(m_parms.text);
            MessageScanNextChar();
            if (m_parms.x >= 0 && m_parms.y >= 0 && next <= ScreenWidth &&
                m_parms.y + lineHeight <= ScreenHeight) {
                if (pMessage->effect == 1 && m_parms.charTime != 0) {
                    TextMessageDrawChar(m_parms.x, m_parms.y, m_parms.text,
                        pMessage->r2, pMessage->g2, pMessage->b2);
                }
                TextMessageDrawChar(m_parms.x, m_parms.y, m_parms.text,
                    m_parms.r, m_parms.g, m_parms.b);
            }
            m_parms.x = next;
        }
        // An empty final line is valid. Never advance beyond its terminating NUL.
        lineStart = lineEnd < text.cells.size() ? lineEnd + 1 : lineEnd;
        m_parms.y += lineHeight;
    }
}


int CHudMessage::Draw( float fTime )
{
	int i, drawn;
	client_textmessage_t *pMessage;
	float endTime;

	drawn = 0;

	if ( m_gameTitleTime > 0 )
	{
		float localTime = gHUD.m_flTime - m_gameTitleTime;
		float brightness;

		// Maybe timer isn't set yet
		if ( m_gameTitleTime > gHUD.m_flTime )
			m_gameTitleTime = gHUD.m_flTime;

		if ( localTime > (m_pGameTitle->fadein + m_pGameTitle->holdtime + m_pGameTitle->fadeout) )
			m_gameTitleTime = 0;
		else
		{
			brightness = FadeBlend( m_pGameTitle->fadein, m_pGameTitle->fadeout, m_pGameTitle->holdtime, localTime );

			int halfWidth = gHUD.GetSpriteRect(m_HUD_title_half).right - gHUD.GetSpriteRect(m_HUD_title_half).left;
			int fullWidth = halfWidth + gHUD.GetSpriteRect(m_HUD_title_life).right - gHUD.GetSpriteRect(m_HUD_title_life).left;
			int fullHeight = gHUD.GetSpriteRect(m_HUD_title_half).bottom - gHUD.GetSpriteRect(m_HUD_title_half).top;

			int x = XPosition( m_pGameTitle->x, fullWidth, fullWidth );
			int y = YPosition( m_pGameTitle->y, fullHeight );


			SPR_Set( gHUD.GetSprite(m_HUD_title_half), brightness * m_pGameTitle->r1, brightness * m_pGameTitle->g1, brightness * m_pGameTitle->b1 );
			SPR_DrawAdditive( 0, x, y, &gHUD.GetSpriteRect(m_HUD_title_half) );

			SPR_Set( gHUD.GetSprite(m_HUD_title_life), brightness * m_pGameTitle->r1, brightness * m_pGameTitle->g1, brightness * m_pGameTitle->b1 );
			SPR_DrawAdditive( 0, x + halfWidth, y, &gHUD.GetSpriteRect(m_HUD_title_life) );

			drawn = 1;
		}
	}
    // Keep the accepted message lifetime when the client clock changes levels.
    constexpr double ServerSpawnDelaySeconds = 0.2;
    for (i = 0; i < maxHUDMessages; ++i) {
        if (m_pMessages[i] && m_startTime[i] > gHUD.m_flTime) {
            const float previousStart = m_startTime[i];
            m_startTime[i] = gHUD.m_flTime + m_parms.time - previousStart + ServerSpawnDelaySeconds;
            m_messageEndTimes[i] += m_startTime[i] - previousStart;
        }
    }

    for (i = 0; i < maxHUDMessages; ++i) {
        if (!m_pMessages[i]) {
            continue;
        }
        pMessage = m_pMessages[i];
        switch (pMessage->effect) {
        case 0:
        case 1:
        case 2:
            endTime = m_messageEndTimes[i];
            break;
        default:
            ReleaseMessage(i);
            continue;
        }
        if (fTime <= endTime) {
            const float messageTime = fTime - m_startTime[i];
            MessageDrawScan(pMessage, messageTime);
            ++drawn;
        } else {
            // END3 closes the Half-Life credits: leave the game once that message itself has faded out,
            // not when another message queued beside it expires first.
            constexpr const char *EndingMessageName = "END3";
            const bool endingMessage = pMessage->pName && !strcmp(pMessage->pName, EndingMessageName);
            ReleaseMessage(i);
            if (endingMessage) {
                gEngfuncs.pfnClientCmd("wait\nwait\nwait\nwait\nwait\nwait\nwait\ndisconnect\n");
            }
        }
    }

	// Remember the time -- to fix up level transitions
	m_parms.time = gHUD.m_flTime;
	// Don't call until we get another message
	if ( !drawn )
		m_iFlags &= ~HUD_ACTIVE;

	return 1;
}


void CHudMessage::MessageAdd( const char *pName, float time )
{
	int i,j;
	client_textmessage_t *tempMessage;

	for ( i = 0; i < maxHUDMessages; i++ )
	{
		if ( !m_pMessages[i] )
		{
			// Trim off a leading # if it's there
			if ( pName[0] == '#' ) 
				tempMessage = TextMessageGet( pName+1 );
			else
				tempMessage = TextMessageGet( pName );
			// If we couldnt find it in the titles.txt, just create it
			if ( !tempMessage )
			{
				g_pCustomMessage.effect = 2;
				g_pCustomMessage.r1 = g_pCustomMessage.g1 = g_pCustomMessage.b1 = g_pCustomMessage.a1 = 100;
				g_pCustomMessage.r2 = 240;
				g_pCustomMessage.g2 = 110;
				g_pCustomMessage.b2 = 0;
				g_pCustomMessage.a2 = 0;
				g_pCustomMessage.x = -1;		// Centered
				g_pCustomMessage.y = 0.7;
				g_pCustomMessage.fadein = 0.01;
				g_pCustomMessage.fadeout = 1.5;
				g_pCustomMessage.fxtime = 0.25;
				g_pCustomMessage.holdtime = 5;
				g_pCustomMessage.pName = g_pCustomName;
				strncpy(g_pCustomText, pName, sizeof(g_pCustomText) - 1);
                g_pCustomText[sizeof(g_pCustomText) - 1] = 0;
				g_pCustomMessage.pMessage = g_pCustomText;

				tempMessage = &g_pCustomMessage;
			}

			for ( j = 0; j < maxHUDMessages; j++ )
			{
				if ( m_pMessages[j] )
				{
					// is this message already in the list
					if ( !strcmp( tempMessage->pMessage, m_pMessages[j]->pMessage ) )
					{
						return;
					}

					// get rid of any other messages in same location (only one displays at a time)
					if ( fabs( tempMessage->y - m_pMessages[j]->y ) < 0.0001 )
					{
						if ( fabs( tempMessage->x - m_pMessages[j]->x ) < 0.0001 )
						{
                            ReleaseMessage(j);
						}
					}
				}
			}

			m_ownedMessages[i].Assign(tempMessage, IsCatalogueMessage(tempMessage));
            m_pMessages[i] = m_ownedMessages[i].Get();
            m_startTime[i] = time;
            m_messageEndTimes[i] = MessageEndTime(i);
            return;
		}
	}
}


int CHudMessage::MsgFunc_HudText( const char *pszName,  int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );

	char *pString = READ_STRING();

	MessageAdd( pString, gHUD.m_flTime );
	// Remember the time -- to fix up level transitions
	m_parms.time = gHUD.m_flTime;

	// Turn on drawing
	if ( !(m_iFlags & HUD_ACTIVE) )
		m_iFlags |= HUD_ACTIVE;

	return 1;
}


int CHudMessage::MsgFunc_GameTitle( const char *pszName,  int iSize, void *pbuf )
{
	client_textmessage_t* title = TextMessageGet("GAMETITLE");
    m_ownedGameTitle.Assign(title, IsCatalogueMessage(title));
    m_pGameTitle = m_ownedGameTitle.Get();
	if ( m_pGameTitle != NULL )
	{
		m_gameTitleTime = gHUD.m_flTime;

		// Turn on drawing
		if ( !(m_iFlags & HUD_ACTIVE) )
			m_iFlags |= HUD_ACTIVE;
	}

	return 1;
}

void CHudMessage::MessageAdd(client_textmessage_t * newMessage )
{
	m_parms.time = gHUD.m_flTime;

	// Turn on drawing
	if ( !(m_iFlags & HUD_ACTIVE) )
		m_iFlags |= HUD_ACTIVE;
	
	for ( int i = 0; i < maxHUDMessages; i++ )
	{
		if ( !m_pMessages[i] )
		{
			m_ownedMessages[i].Assign(newMessage, false);
            m_pMessages[i] = m_ownedMessages[i].Get();
            m_startTime[i] = gHUD.m_flTime;
            m_messageEndTimes[i] = MessageEndTime(i);
            return;
		}
	}

}

void CHudMessage::RefreshLanguage() {
    for (int index = 0; index < maxHUDMessages; ++index) {
        if (m_pMessages[index]) {
            m_ownedMessages[index].Relocalize(TextMessageGet);
            m_pMessages[index] = m_ownedMessages[index].Get();
        }
    }
    if (m_pGameTitle) {
        m_ownedGameTitle.Relocalize(TextMessageGet);
        m_pGameTitle = m_ownedGameTitle.Get();
    }
    m_parms.pMessage = nullptr;
}

float CHudMessage::MessageEndTime(int index) const {
    const client_textmessage_t* message = m_pMessages[index];
    if (!message) {
        return 0;
    }
    float revealTime = message->fadein;
    if (message->effect == 2) {
        const auto metrics = cse::hud_message::BorrowCreditsMetrics(
            reinterpret_cast<const void*>(gEngfuncs.pfnDrawCharacter));
        const cse::hud_message::Text text(message->pMessage, metrics);
        revealTime *= text.VisibleLength();
    }
    return m_startTime[index] + revealTime + message->fadeout + message->holdtime;
}

void CHudMessage::ReleaseMessage(int index) {
    if (m_parms.pMessage == m_pMessages[index]) {
        m_parms.pMessage = nullptr;
    }
    m_pMessages[index] = nullptr;
    m_ownedMessages[index].Clear();
    m_startTime[index] = 0;
    m_messageEndTimes[index] = 0;
}
