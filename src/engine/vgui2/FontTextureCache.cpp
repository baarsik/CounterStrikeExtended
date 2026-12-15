//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#define UTLRBTREE_SOURCE_PATH	L"c:\\buildslave\\goldsrc_win32\\build\\GoldSrc\\public\\UtlRBTree.h"

#include "../../vgui2/vgui_surfacelib/FontTextureCache.h"
#include "../../vgui2/vgui_surfacelib/FontManager.h"
#include "../../vgui2/vgui_surfacelib/LinuxFont.h"
#include "BaseUISurface.h"

#include <cstdint>
#include <cstring>
#if defined(_WIN32)
#include <malloc.h>
#else
#include <alloca.h>
#endif
#include <vector>

extern BaseUISurface* staticSurface;

namespace
{
constexpr int FONT_TEXTURE_PAGE_SIZE = 256;
}

//-----------------------------------------------------------------------------
// Purpose: comparison function for cache entries
//-----------------------------------------------------------------------------
bool CFontTextureCache::CacheEntryLessFunc( const cacheentry_t& lhs, const cacheentry_t& rhs )
{
	if ( lhs.font < rhs.font )
		return true;
	if ( lhs.font > rhs.font )
		return false;
	return lhs.wch < rhs.wch;
}

std::size_t CFontTextureCache::RecentSlot(vgui2::HFont font, wchar_t ch) {
    // Fibonacci hashing spreads nearby characters of the few HUD fonts across the slots.
    constexpr std::uint32_t kGoldenRatio = 0x9e3779b9u;
    constexpr int kSlotBits = 8;
    static_assert(kRecentEntries == std::size_t{1} << kSlotBits);
    const auto key = static_cast<std::uint32_t>(ch) ^ (static_cast<std::uint32_t>(font) << kSlotBits);
    return (key * kGoldenRatio) >> (32 - kSlotBits);
}

CFontTextureCache::CFontTextureCache() : m_CharCache( 0, 256, CacheEntryLessFunc )
{
	cacheentry_t listHead = {};
	m_LRUListHeadIndex = m_CharCache.Insert( listHead );
	m_CharCache.Element( m_LRUListHeadIndex ).nextEntry = m_LRUListHeadIndex;
	m_CharCache.Element( m_LRUListHeadIndex ).prevEntry = m_LRUListHeadIndex;
}

CFontTextureCache::~CFontTextureCache()
{
}

#ifdef _MSC_VER
#pragma warning( suppress : 6262 )
#endif
bool CFontTextureCache::AllocatePageForChar(
	int charWide, int charTall, int& pageIndex, int& drawX, int& drawY, int& textureWide, int& textureTall )
{
	int fontHeight;
	if ( charTall <= 16 )
	{
		fontHeight = 16;
	}
	else
	{
		int shift = 4;
		do
		{
			fontHeight = static_cast<int>( 1u << shift );
			++shift;
		} while ( charTall > fontHeight && shift <= 31 );

		if ( fontHeight > FONT_TEXTURE_PAGE_SIZE )
			return false;
	}

	// Glyphs share a page with others of the same row height. Look past pages of other heights: the scaled HUD's
	// larger text and menu text cache their glyphs in turn, and each switch would otherwise start a new page.
	int page = m_PageList.Count() - 1;
	while ( page >= 0 && m_PageList[page].fontHeight != fontHeight )
	{
		--page;
	}
	pageIndex = page;

	bool newPage = page < 0;
	if ( !newPage )
	{
		const page_t& current = m_PageList[page];
		if ( current.nextY + fontHeight >= current.tall && current.nextX + charWide >= current.wide )
			newPage = true;
	}

	if ( newPage )
	{
		page = m_PageList.AddToTail();
		pageIndex = page;

        page_t& allocated = m_PageList[page];
        allocated.textureID = staticSurface->CreateNewTextureID(false);
		page_t& created = m_PageList[pageIndex];
		created.fontHeight = static_cast<short>( fontHeight );
		created.wide = static_cast<short>( FONT_TEXTURE_PAGE_SIZE );
		created.tall = static_cast<short>( FONT_TEXTURE_PAGE_SIZE );
		created.nextX = 0;
		created.nextY = 0;

		// upload a purely black page (only need to do this once since they share textures)
		unsigned char rgba[FONT_TEXTURE_PAGE_SIZE * FONT_TEXTURE_PAGE_SIZE * 4];
		memset( rgba, 0, sizeof( rgba ) );
		staticSurface->DrawSetTextureRGBAWithAlphaChannel(
			created.textureID, rgba, created.wide, created.tall, 0, true );
	}

	page_t& slot = m_PageList[pageIndex];
	if ( slot.nextX + charWide >= slot.tall )
	{
		slot.nextX = 0;
		slot.nextY = static_cast<short>( slot.nextY + slot.fontHeight );
	}

	drawX = slot.nextX;
	drawY = slot.nextY;
	textureWide = slot.wide;
	textureTall = slot.tall;
	slot.nextX = static_cast<short>( slot.nextX + charWide );
	return true;
}

bool CFontTextureCache::GetTextureForChar( vgui2::HFont font, wchar_t ch, int* textureID, float* texCoords )
{
    auto& recent = m_Recent[RecentSlot(font, ch)];
    if (recent.valid && recent.font == font && recent.wch == ch) {
        const auto& cached = m_CharCache[recent.entry];
        *textureID = m_PageList[cached.page].textureID;
        std::memcpy(texCoords, cached.texCoords, sizeof(cached.texCoords));
        return true;
    }

	cacheentry_t cacheItem = {};
	cacheItem.font = font;
	cacheItem.wch = ch;

    HCacheEntry entry = m_CharCache.Find(cacheItem);
	if ( !m_CharCache.IsValidIndex( entry ) )
	{
		CLinuxFont* fontForChar = FontManager().GetFontForChar( font, ch );
		if ( fontForChar == nullptr )
			return false;

		const int fontTall = fontForChar->GetHeight();
		int a = 0;
		int b = 0;
		int c = 0;
		fontForChar->GetCharABCWidths( ch, a, b, c );
		int fontWide = b;
		if ( fontForChar->GetUnderlined() )
			fontWide = a + c + b;

		int page;
		int drawX;
		int drawY;
		int textureWide;
		int textureTall;
		if ( !AllocatePageForChar( fontWide, fontTall, page, drawX, drawY, textureWide, textureTall ) )
			return false;

		const int rgbaSize = fontWide * 4 * fontTall;
#if defined(_WIN32)
		unsigned char* rgba = static_cast<unsigned char*>( _alloca( rgbaSize ) );
#else
        unsigned char* rgba = static_cast<unsigned char*>(alloca(rgbaSize));
#endif
		memset( rgba, 0, rgbaSize );
		fontForChar->GetCharRGBA( ch, 0, 0, fontWide, fontTall, rgba );

		staticSurface->DrawSetTexture( m_PageList[page].textureID );
		staticSurface->DrawSetSubTextureRGBA( m_PageList[page].textureID, drawX, drawY, rgba, fontWide, fontTall );

		cacheItem.page = static_cast<short>( page );
		cacheItem.texCoords[0] = static_cast<float>( drawX ) / static_cast<float>( textureWide );
		cacheItem.texCoords[1] = static_cast<float>( drawY ) / static_cast<float>( textureTall );
		cacheItem.texCoords[2] = static_cast<float>( fontWide + drawX ) / static_cast<float>( textureWide );
		cacheItem.texCoords[3] = static_cast<float>( fontTall + drawY ) / static_cast<float>( textureTall );
        entry = m_CharCache.Insert(cacheItem);
        if (m_CharCache.IsValidIndex(entry)) {
            recent = {font, ch, entry, true};
        }

		*textureID = m_PageList[page].textureID;
		texCoords[0] = cacheItem.texCoords[0];
		texCoords[1] = cacheItem.texCoords[1];
		texCoords[2] = cacheItem.texCoords[2];
		texCoords[3] = cacheItem.texCoords[3];
		return true;
	}

    recent = {font, ch, entry, true};
	*textureID = m_PageList[m_CharCache[entry].page].textureID;
	memcpy( texCoords, m_CharCache[entry].texCoords, sizeof( m_CharCache[entry].texCoords ) );
	return true;
}

CFontTextureCache g_FontTextureCache;

void CFontTextureCache::ClearForLanguage() {
    for (int index = 0; index < m_PageList.Count(); ++index) {
        if (staticSurface) {
            staticSurface->DeleteTextureByID(m_PageList[index].textureID);
        }
    }
    m_PageList.RemoveAll();
    m_CharCache.RemoveAll();
    m_Recent = {};
    cacheentry_t listHead{};
    m_LRUListHeadIndex = m_CharCache.Insert(listHead);
    m_CharCache[m_LRUListHeadIndex].nextEntry = m_LRUListHeadIndex;
    m_CharCache[m_LRUListHeadIndex].prevEntry = m_LRUListHeadIndex;
}
