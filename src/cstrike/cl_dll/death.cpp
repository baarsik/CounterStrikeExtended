/***
*
*	Copyright (c) 1999, Valve LLC. All rights reserved.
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
// death notice
//

#include "hud.h"
#include "cl_util.h"
#include "parsemsg.h"
#include "death_message_extra.h"
#include "nextclient/hud/radar/integration/RadarHooks.h"
#include "../../public/hud_scale_api.h"
#include "../public/game_controls/iviewport.h"
#include "vgui/IScheme.h"
#include "../../vgui2/controls/controls.h"
#include "../../vgui2/controls/SmokedGlass.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

// hud_deathnotice_max picks how many of these rows show; 16 rows still end above the middle of a 4:3 screen.
constexpr int kDeathNoticeCapacity = 16;
constexpr int kDefaultDeathNotices = 4;
constexpr char kDefaultDeathNoticesValue[] = "4";

struct DeathNoticeItem
{
	char szKiller[64];
	char szVictim[64];
    char szAssistant[64];
    std::uint32_t rarity;
	int iId;	// the index number of the associated sprite
	int iSuicide;
	int iTeamKill;
	int iNonPlayerKill;
	float flDisplayTime;
	float* KillerColor;
	float* VictimColor;
    float* AssistantColor;
	int iHeadShotId;
    cse::ui::KillfeedInvolvement involvement;
};

// One status badge of a row: its icon at the chosen size, or its bracketed label when no icon loaded.
struct KillfeedBadge
{
    // Fits the longest bracketed label, "[SMOKE]", and its terminator.
    static constexpr int kLabelCapacity = 8;
    int texture;
    int wide;
    int tall;
    char label[kLabelCapacity];
};

static int DEATHNOTICE_DISPLAY_TIME = 6;
// One more than the rows, always empty, so removing a row can shift the empty end along.
DeathNoticeItem rgDeathNoticeList[kDeathNoticeCapacity + 1];
static cvar_t* hudDeathNoticeMax = nullptr;

// How many rows show: hud_deathnotice_max within 1 and the capacity.
static int DeathNoticeLimit()
{
    if (!hudDeathNoticeMax) {
        return kDefaultDeathNotices;
    }
    const int limit = static_cast<int>(hudDeathNoticeMax->value);
    return (std::clamp)(limit, 1, kDeathNoticeCapacity);
}

// Drops the oldest rows past the limit, which a lower hud_deathnotice_max leaves behind, and returns the limit.
static int TrimDeathNotices()
{
    const int limit = DeathNoticeLimit();
    int count = 0;
    while (count < kDeathNoticeCapacity && rgDeathNoticeList[count].iId) {
        ++count;
    }
    if (count > limit) {
        const int dropped = count - limit;
        constexpr int kSlots = static_cast<int>(std::size(rgDeathNoticeList));
        memmove(rgDeathNoticeList, rgDeathNoticeList + dropped, sizeof(DeathNoticeItem) * (kSlots - dropped));
        memset(rgDeathNoticeList + kSlots - dropped, 0, sizeof(DeathNoticeItem) * dropped);
    }
    return limit;
}
float g_ColorBlue[3] = { 0.6, 0.8, 1 };
float g_ColorRed[3] = { 1, 0.25, 0.25 };
float g_ColorGreen[3] = { 0.6, 1, 0.6 };
float g_ColorYellow[3] = { 1, 0.7, 0 };
float g_ColorGrey[3] = { 0.8, 0.8, 0.8 };

DECLARE_MESSAGE( m_DeathNotice, DeathMsg );

float* GetClientColor( int client )
{
	switch ( g_PlayerExtraInfo[client].teamnumber )
	{
	case 1: return g_ColorRed;
	case 2: return g_ColorBlue;
	case 3: return g_ColorYellow;
	case 4: return g_ColorGreen;
	default: return g_ColorGrey;
	}
}

namespace {
// The radar's text zone replays buffered HUD text on the HUD canvas at the end of the redraw. The kill feed draws
// at its own scale, so its text bypasses the zone while it draws.
class KillfeedTextPassthrough {
public:
    KillfeedTextPassthrough() : previous_(RadarHooks_SetTextPassthrough(true)) {
    }

    ~KillfeedTextPassthrough() {
        RadarHooks_SetTextPassthrough(previous_);
    }

    KillfeedTextPassthrough(const KillfeedTextPassthrough&) = delete;
    KillfeedTextPassthrough& operator=(const KillfeedTextPassthrough&) = delete;

private:
    bool previous_;
};

// Kill feed rows are laid out on a canvas of the screen divided by the kill feed's scale; the style service and
// Smoked metrics use VGUI surface pixels. Everything drawn on the canvas is magnified by that scale, so metrics
// convert through the canvas-sized surface and only the backdrop is placed in whole surface pixels.
void DrawKillfeedGlass(cse::ui::KillfeedInvolvement involvement, int left, int top, int right, int height,
    int pitch) {
    const auto* style = cse::ui::ControlsStyle();
    if (involvement == cse::ui::KillfeedInvolvement::None || !cse::ui::ControlsSmokedGlass() || !style ||
        ScreenWidth <= 0 || ScreenHeight <= 0) {
        return;
    }
    int surfaceWide = 0;
    int surfaceTall = 0;
    vgui2::surface()->GetScreenSize(surfaceWide, surfaceTall);
    if (surfaceWide <= 0 || surfaceTall <= 0) {
        return;
    }
    const int canvasWide = surfaceWide / gHUD.m_iCanvasScale;
    const int canvasTall = surfaceTall / gHUD.m_iCanvasScale;
    const auto toHudX = [canvasWide](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * ScreenWidth / canvasWide));
    };
    const auto toHudY = [canvasTall](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * ScreenHeight / canvasTall));
    };
    const auto pill = cse::ui::KillfeedPill(left, top, right, height, pitch,
        toHudX(vgui2::smoked::Pixels(cse::ui::KillfeedPaddingX)),
        toHudY(vgui2::smoked::Pixels(cse::ui::KillfeedPaddingY)));
    if (pill.width <= 0 || pill.height <= 0) {
        return;
    }
    const int surfaceLeft = static_cast<int>(std::lround(static_cast<double>(pill.x) * surfaceWide / ScreenWidth));
    const int surfaceTop = static_cast<int>(std::lround(static_cast<double>(pill.y) * surfaceTall / ScreenHeight));
    const int surfaceRight = static_cast<int>(std::lround(
        static_cast<double>(pill.x + pill.width) * surfaceWide / ScreenWidth));
    const int surfaceBottom = static_cast<int>(std::lround(
        static_cast<double>(pill.y + pill.height) * surfaceTall / ScreenHeight));
    const cse::ui::BackdropRect bounds{surfaceLeft, surfaceTop, surfaceRight - surfaceLeft, surfaceBottom - surfaceTop};
    const cse::ui::BackdropRect clip{0, 0, surfaceWide, surfaceTall};
    const int surfaceRadius = vgui2::smoked::Pixels(cse::ui::ControlRadius);
    // Until the shared scene has been captured, the row keeps its Original look instead of an opaque fill.
    const float backdropRadius = static_cast<float>(surfaceRadius * gHUD.m_iCanvasScale);
    if (!style->DrawSurface(&bounds, &clip, &cse::ui::SmokedBackdrop, backdropRadius)) {
        return;
    }
    const float radius = static_cast<float>(toHudX(surfaceRadius));
    const auto fill = [&pill](cse::ui::Rgba color) {
        return [&pill, color](int x0, int y0, int x1, int y1) {
            gEngfuncs.pfnFillRGBABlend(pill.x + x0, pill.y + y0, x1 - x0, y1 - y0, color.r, color.g, color.b, color.a);
        };
    };
    cse::ui::VisitRoundedFill(pill.width, pill.height, radius, fill(cse::ui::Glaze));
    const auto edge = involvement == cse::ui::KillfeedInvolvement::Credit ? cse::ui::KillfeedCreditEdge
        : cse::ui::Edge;
    cse::ui::VisitRoundedOutline(pill.width, pill.height, radius, fill(edge));
}

// Reports the size of a loaded status icon; a file that failed to load has no size.
bool GetKillfeedIconSize(int texture, int& wide, int& tall) {
    wide = 0;
    tall = 0;
    vgui2::surface()->DrawGetTextureSize(texture, wide, tall);
    return wide > 0 && tall > 0;
}

// Status icons are white with coverage in alpha, so an additive draw in the weapon tint matches the stock
// palette sprites drawn by SPR_DrawAdditive. Surface draws during the HUD redraw land on the current canvas, so
// coordinates convert from canvas units to the canvas-sized surface as above.
void DrawKillfeedIcon(int texture, int x, int y, int wide, int tall, int r, int g, int b) {
    int surfaceWide = 0;
    int surfaceTall = 0;
    vgui2::surface()->GetScreenSize(surfaceWide, surfaceTall);
    const int canvasWide = surfaceWide / gHUD.m_iCanvasScale;
    const int canvasTall = surfaceTall / gHUD.m_iCanvasScale;
    if (canvasWide <= 0 || canvasTall <= 0 || ScreenWidth <= 0 || ScreenHeight <= 0) {
        return;
    }
    const auto toSurfaceX = [canvasWide](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * canvasWide / ScreenWidth));
    };
    const auto toSurfaceY = [canvasTall](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * canvasTall / ScreenHeight));
    };
    constexpr int opaque = 255;
    vgui2::surface()->DrawSetTexture(texture);
    vgui2::surface()->DrawSetColor(r, g, b, opaque);
    vgui2::surface()->DrawTexturedRectAdd(toSurfaceX(x), toSurfaceY(y), toSurfaceX(x + wide), toSurfaceY(y + tall));
}
} // namespace

int CHudDeathNotice::Init()
{
	gHUD.AddHudElem( this );
	HOOK_MESSAGE( DeathMsg );
	CVAR_CREATE( "hud_deathnotice_time", "6", FCVAR_ARCHIVE );
    hudDeathNoticeMax = CVAR_CREATE("hud_deathnotice_max", kDefaultDeathNoticesValue, FCVAR_ARCHIVE);
	m_iDeathNoticeGap = vgui2::scheme()->GetProportionalScaledValue( 16 );
	m_iDeathNoticeGapRight = vgui2::scheme()->GetProportionalScaledValue( 12 );
	m_iDeathNoticeTop = vgui2::scheme()->GetProportionalScaledValue( 32 );
	m_iDeathTextGap = vgui2::scheme()->GetProportionalScaledValue( 5 );
	return 1;
}

int CHudDeathNotice::VidInit()
{
	m_HUD_d_skull = gHUD.GetSpriteIndex( "d_skull" );
    // Listed smallest first; each row uses the largest that fits its weapon sprite.
    constexpr const char* iconFolders[] = {"sprites/killfeed", "sprites/killfeed/2x"};
    static_assert(std::size(iconFolders) == kRarityIconSizes, "one folder per icon size");
    for (std::size_t badge = 0; badge < kDeathRarityBadgeCount; ++badge) {
        for (std::size_t size = 0; size < std::size(iconFolders); ++size) {
            int& texture = m_iRarityIcons[badge][size];
            if (!texture) {
                texture = vgui2::surface()->CreateNewTextureID(false);
            }
            constexpr int kPathCapacity = 64;
            char path[kPathCapacity];
            snprintf(path, sizeof(path), "%s/%s", iconFolders[size], kDeathRarityBadges[badge].icon);
            // The engine loads the .webp beside this extensionless name; a missing file leaves no size.
            vgui2::surface()->DrawSetTextureFile(texture, path, true, true);
        }
    }
	return 1;
}

void CHudDeathNotice::InitHUDData()
{
	memset( rgDeathNoticeList, 0, sizeof( rgDeathNoticeList ) );
}

int CHudDeathNotice::GetDeathNoticeY()
{
	// Both are in screen pixels; the notices are drawn on the kill feed's canvas.
	if ( g_iUser1 || gEngfuncs.IsSpectateOnly() )
	{
		return gViewPortInterface->GetSpectatorTopBarHeight() / gHUD.m_iCanvasScale;
	}
	return m_iDeathNoticeTop / gHUD.m_iCanvasScale;
}

int CHudDeathNotice::IconScale() {
    int lineWidth = 0;
    int lineHeight = 0;
    {
        const CHudScreenPixels screenPixels;
        GetConsoleStringSize("|", &lineWidth, &lineHeight);
    }
    const int skullHeight = gHUD.GetSpriteHeight(m_HUD_d_skull);
    if (skullHeight <= 0) {
        return 1;
    }
    // The whole number that brings the sprites nearest the height of a line of text, so they stay sharp and
    // match it.
    const int nearest = (lineHeight + skullHeight / 2) / skullHeight;
    return (std::max)(1, (std::min)(nearest, cse::hudscale::MaximumScale));
}

int CHudDeathNotice::Draw( float time )
{
	if ( gViewPortInterface->IsTutorTextWindowOpen() )
		return 1;
    const CHudDrawScale killfeedScale(IconScale());
    const KillfeedTextPassthrough textPassthrough;
    const int scale = gHUD.m_iCanvasScale;
    int top = GetDeathNoticeY();
    // The gaps are proportional to the screen, so on a scaled canvas they keep their size on screen; rows only
    // move apart as far as the text and the magnified sprites need.
    const int gapRight = m_iDeathNoticeGapRight / scale;
    const int textGap = m_iDeathTextGap / scale;
    int rowPitch = m_iDeathNoticeGap / scale;
    if (scale > 1) {
        int lineWidth = 0;
        int lineHeight = 0;
        GetConsoleStringSize("|", &lineWidth, &lineHeight);
        rowPitch = (std::max)(rowPitch, (std::max)(lineHeight, gHUD.GetSpriteHeight(m_HUD_d_skull)) + textGap);
    }
    const int limit = TrimDeathNotices();
	for ( int i = 0; i < limit; i++ )
	{
		DeathNoticeItem& notice = rgDeathNoticeList[i];
		if ( !notice.iId )
			break;
		if ( time > notice.flDisplayTime )
		{
			// remove the current item from the list
			memmove( &notice, &rgDeathNoticeList[i + 1], sizeof( notice ) * ( kDeathNoticeCapacity - i ) );
			i--;  // continue on the next item;  stop the counter getting incremented
			continue;
		}
		float end = gHUD.m_flTime + DEATHNOTICE_DISPLAY_TIME;
		if ( notice.flDisplayTime > end )
			notice.flDisplayTime = end;
		if ( !gViewPortInterface || !gViewPortInterface->AllowedToPrintText() )
			continue;
		int y = top + i * rowPitch;
		int id = notice.iId == -1 ? m_HUD_d_skull : notice.iId;
        int victimWidth = 0;
        int textHeight = 0;
        GetConsoleStringSize(notice.szVictim, &victimWidth, &textHeight);
        int x = ScreenWidth - victimWidth - gHUD.GetSpriteWidth(id)
            - gapRight - textGap;
		if ( notice.iHeadShotId >= 0 )
			x -= gHUD.GetSpriteWidth( notice.iHeadShotId ) + textGap;
        // Status badges follow the weapon and headshot sprites. Each uses the largest icon no taller than the
        // weapon sprite (the smallest when none fits), or its label when no icon loaded.
        const int weaponHeight = gHUD.GetSpriteHeight(id);
        KillfeedBadge badges[kDeathRarityBadgeCount];
        int badgeCount = 0;
        int rarityWidth = 0;
        // ReGameDLL sets the continuing-domination flag with the one that starts it; one crowned skull is enough.
        std::uint32_t shownRarity = notice.rarity;
        if (shownRarity & regamedll_death::kDominationBegan) {
            shownRarity &= ~regamedll_death::kDomination;
        }
        for (std::size_t index = 0; index < kDeathRarityBadgeCount; ++index) {
            if (!(shownRarity & kDeathRarityBadges[index].bit)) {
                continue;
            }
            KillfeedBadge& badge = badges[badgeCount++];
            badge.texture = 0;
            badge.wide = 0;
            badge.tall = 0;
            snprintf(badge.label, sizeof(badge.label), "[%s]", kDeathRarityBadges[index].label);
            for (const int texture : m_iRarityIcons[index]) {
                int wide = 0;
                int tall = 0;
                if (texture && GetKillfeedIconSize(texture, wide, tall) && (!badge.texture || tall <= weaponHeight)) {
                    badge.texture = texture;
                    badge.wide = wide;
                    badge.tall = tall;
                }
            }
            if (!badge.texture) {
                badge.wide = ConsoleStringLen(badge.label);
            }
            rarityWidth += badge.wide + textGap;
        }
        char visibleAssistant[sizeof(notice.szAssistant)];
        strcpy(visibleAssistant, notice.szAssistant);
        const int killerWidth = notice.iSuicide ? 0 : ConsoleStringLen(notice.szKiller) + textGap;
        int optionalWidth = x - killerWidth;
        if (optionalWidth < 0) {
            optionalWidth = 0;
        }
        if (ConsoleStringLen(visibleAssistant) + rarityWidth > optionalWidth) {
            const int rarityBudget = visibleAssistant[0] ? optionalWidth / 2 : optionalWidth;
            while (badgeCount > 0 && rarityWidth > rarityBudget) {
                --badgeCount;
                rarityWidth -= badges[badgeCount].wide + textGap;
            }
            const int assistantBudget = optionalWidth - rarityWidth;
            constexpr unsigned char kUtf8ContinuationMask = 0xc0;
            constexpr unsigned char kUtf8ContinuationValue = 0x80;
            while (visibleAssistant[0] && ConsoleStringLen(visibleAssistant) > assistantBudget) {
                size_t lastCharacter = strlen(visibleAssistant) - 1;
                while (lastCharacter > 0 &&
                       (static_cast<unsigned char>(visibleAssistant[lastCharacter]) & kUtf8ContinuationMask) ==
                           kUtf8ContinuationValue) {
                    --lastCharacter;
                }
                visibleAssistant[lastCharacter] = 0;
            }
            if (strlen(visibleAssistant) <= 3) {
                visibleAssistant[0] = 0;
            }
        }
        x -= rarityWidth;
        if (!notice.iSuicide) {
            x -= ConsoleStringLen(notice.szKiller) + textGap;
            x -= ConsoleStringLen(visibleAssistant);
        }
        // The pill covers the whole row, from the killer (or weapon for a suicide) to the victim's last glyph.
        int rowHeight = (std::max)(textHeight, gHUD.GetSpriteHeight(id));
        if (notice.iHeadShotId >= 0) {
            rowHeight = (std::max)(rowHeight, gHUD.GetSpriteHeight(notice.iHeadShotId));
        }
        for (int index = 0; index < badgeCount; ++index) {
            if (badges[index].texture) {
                rowHeight = (std::max)(rowHeight, badges[index].tall);
            }
        }
        DrawKillfeedGlass(notice.involvement, x, y, ScreenWidth - gapRight, rowHeight,
            rowPitch);
        // Text and sprites are centered in the row; on a scaled HUD the sprites can be the taller ones.
        constexpr int rowCenterDivisor = 2;
        const auto rowCenteredY = [y, rowHeight](int height) {
            return y + (std::max)(0, rowHeight - height) / rowCenterDivisor;
        };
        const int textY = rowCenteredY(textHeight);
		if ( !notice.iSuicide )
		{
			if ( notice.KillerColor )
				gEngfuncs.pfnDrawSetTextColor( notice.KillerColor[0], notice.KillerColor[1], notice.KillerColor[2] );
            x = DrawConsoleString(x, textY, notice.szKiller);
            if (visibleAssistant[0]) {
                if (notice.AssistantColor) {
                    gEngfuncs.pfnDrawSetTextColor(notice.AssistantColor[0], notice.AssistantColor[1],
                                                  notice.AssistantColor[2]);
                }
                x = DrawConsoleString(x, textY, visibleAssistant);
            }
            x += textGap;
		}
		int r = notice.iTeamKill ? 10 : 255;
		int g = notice.iTeamKill ? 240 : 80;
		int b = notice.iTeamKill ? 10 : 0;

		// Draw death weapon
		SPR_Set( gHUD.GetSprite( id ), r, g, b );
        SPR_DrawAdditive(0, x, rowCenteredY(weaponHeight), &gHUD.GetSpriteRect(id));
		x += gHUD.GetSpriteWidth( id ) + textGap;
		if ( notice.iHeadShotId >= 0 )
		{
			SPR_Set( gHUD.GetSprite( notice.iHeadShotId ), r, g, b );
            const int headshotY = rowCenteredY(gHUD.GetSpriteHeight(notice.iHeadShotId));
            SPR_DrawAdditive(0, x, headshotY, &gHUD.GetSpriteRect(notice.iHeadShotId));
			x += gHUD.GetSpriteWidth( notice.iHeadShotId ) + textGap;
		}
        for (int index = 0; index < badgeCount; ++index) {
            const KillfeedBadge& badge = badges[index];
            if (badge.texture) {
                DrawKillfeedIcon(badge.texture, x, rowCenteredY(badge.tall), badge.wide, badge.tall, r, g, b);
            } else {
                gEngfuncs.pfnDrawSetTextColor(g_ColorYellow[0], g_ColorYellow[1], g_ColorYellow[2]);
                DrawConsoleString(x, textY, badge.label);
            }
            x += badge.wide + textGap;
        }
		if ( !notice.iNonPlayerKill )
		{
			if ( notice.VictimColor )
				gEngfuncs.pfnDrawSetTextColor( notice.VictimColor[0], notice.VictimColor[1], notice.VictimColor[2] );
			DrawConsoleString( x, textY, notice.szVictim );
		}
	}
	return 1;
}

int CHudDeathNotice::MsgFunc_DeathMsg( const char*, int size, void* buffer )
{
	m_iFlags |= HUD_ACTIVE;
	BEGIN_READ( buffer, size );
	int killer = READ_BYTE();
	int victim = READ_BYTE();
    // Both index the player arrays; a victim byte of 255 is a non-player object
    constexpr int NON_PLAYER_VICTIM = 255;
    if ( killer > MAX_PLAYERS || ( victim > MAX_PLAYERS && victim != NON_PLAYER_VICTIM ) )
    {
        return 0;
    }
	char killedwith[32] = "d_";
	int headshot = READ_BYTE();
    strncat( killedwith, READ_STRING(), sizeof( killedwith ) - strlen( killedwith ) - 1 );
    killedwith[sizeof( killedwith ) - 1] = 0;
    const DeathMessageExtra extra = ParseDeathMessageExtra(buffer, size > 0 ? static_cast<std::size_t>(size) : 0);
    if (extra.has_position && victim > 0 && victim <= gEngfuncs.GetMaxClients()) {
        RadarHooks_OnPlayerDeath(victim, extra.position);
    }
	if ( gViewPortInterface )
		gViewPortInterface->DeathMsg( killer, victim );
	gHUD.m_Spectator.DeathMessage( victim );
    const int limit = TrimDeathNotices();
    int index = 0;
    while (index < limit && rgDeathNoticeList[index].iId) {
        ++index;
    }
    if (index == limit) {
        // Full: the oldest row goes, and the empty row after the last one becomes the new slot.
        memmove(rgDeathNoticeList, rgDeathNoticeList + 1, sizeof(DeathNoticeItem) * limit);
        index = limit - 1;
    }
	if ( gViewPortInterface )
		gViewPortInterface->GetAllPlayersInfo();
	DeathNoticeItem& notice = rgDeathNoticeList[index];
    const cl_entity_t* local = gEngfuncs.GetLocalPlayer();
    notice.involvement = cse::ui::KillfeedRole(local ? local->index : 0, killer, victim,
        extra.present ? extra.assistant : 0);
    // A slot compacted from an older row may still contain optional labels.
    notice.szAssistant[0] = 0;
    notice.rarity = extra.present ? extra.rarity : 0;
    notice.AssistantColor = nullptr;
    if (extra.present && extra.assistant > 0 && extra.assistant <= gEngfuncs.GetMaxClients() &&
        extra.assistant <= MAX_PLAYERS) {
        const char* assistant_name = g_PlayerInfoList[extra.assistant].name;
        if (assistant_name && assistant_name[0]) {
            strcpy(notice.szAssistant, " + ");
            strncat(notice.szAssistant, assistant_name, sizeof(notice.szAssistant) - strlen(notice.szAssistant) - 1);
            notice.AssistantColor = GetClientColor(extra.assistant);
        }
    }
	const char* name = g_PlayerInfoList[killer].name;
	if ( name )
	{
		notice.KillerColor = GetClientColor( killer );
		strncpy( notice.szKiller, name, 32 );
		notice.szKiller[31] = 0;
	}
	else
		notice.szKiller[0] = 0;
	if ( (unsigned char)victim == 255 )
	{
		notice.iNonPlayerKill = 1;
		strcpy( notice.szVictim, killedwith + 2 );
	}
	else
	{
		name = g_PlayerInfoList[victim].name;
		if ( name )
		{
			notice.VictimColor = GetClientColor( victim );
			strncpy( notice.szVictim, name, 32 );
			notice.szVictim[31] = 0;
		}
		else
			notice.szVictim[0] = 0;
		if ( killer == victim || !killer )
			notice.iSuicide = 1;
		if ( !strcmp( killedwith, "d_teammate" ) )
			notice.iTeamKill = 1;
	}
	notice.iId = gHUD.GetSpriteIndex( killedwith );
	notice.iHeadShotId = headshot ? gHUD.GetSpriteIndex( "d_headshot" ) : -1;
	DEATHNOTICE_DISPLAY_TIME = (int)CVAR_GET_FLOAT( "hud_deathnotice_time" );
	notice.flDisplayTime = DEATHNOTICE_DISPLAY_TIME + gHUD.m_flTime;
	if ( notice.iNonPlayerKill )
	{
		ConsolePrint( notice.szKiller );
		ConsolePrint( " killed a " );
		ConsolePrint( notice.szVictim );
		ConsolePrint( "\n" );
		return 1;
	}
	if ( notice.iSuicide )
	{
		ConsolePrint( notice.szVictim );
		ConsolePrint( !strcmp( killedwith, "d_world" ) ? " died" : " killed self" );
	}
	else if ( notice.iTeamKill )
	{
		ConsolePrint( notice.szKiller );
		ConsolePrint( notice.szAssistant );
		ConsolePrint( " killed his teammate " );
		ConsolePrint( notice.szVictim );
	}
	else
	{
		if ( headshot )
			ConsolePrint( "*** " );
		ConsolePrint( notice.szKiller );
		ConsolePrint( notice.szAssistant );
		ConsolePrint( " killed " );
		ConsolePrint( notice.szVictim );
	}
	if ( killedwith[0] > 13 && strcmp( killedwith, "d_world" ) && !notice.iTeamKill )
	{
		ConsolePrint( headshot ? " with a headshot from " : " with " );

		// replace the code names with the 'real' names
		if ( !strcmp( killedwith + 2, "egon" ) )
			strcpy( killedwith, "d_gluon gun" );
		if ( !strcmp( killedwith + 2, "gauss" ) )
			strcpy( killedwith, "d_tau cannon" );
		ConsolePrint( killedwith + 2 ); // skip over the "d_" part
	}
	if ( headshot )
		ConsolePrint( " ***" );
    char rarity[64];
    FormatDeathRarity(notice.rarity, rarity, sizeof(rarity));
    if (rarity[0]) {
        ConsolePrint(rarity);
    }
	ConsolePrint( "\n" );
	return 1;
}
