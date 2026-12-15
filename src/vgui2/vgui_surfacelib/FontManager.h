//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#pragma once

#include "FontAmalgam.h"

#if !defined( _WIN32 )
struct FT_LibraryRec_;
#endif

//-----------------------------------------------------------------------------
// Purpose: Creates and maintains list of actively used fonts
//-----------------------------------------------------------------------------
class CFontManager
{
public:
	CFontManager();
	~CFontManager();

	void SetLanguage( const char* language );
	void ClearAllFonts();
    void ResetFont(vgui2::HFont font);
    bool BeginLanguageFonts(const char* language);
    bool StageLanguageFont(vgui2::HFont font, const char* name, int tall, int weight,
        int blur, int scanlines, int flags);
    void FinishLanguageFonts();
    void CommitLanguageFonts();
    void DiscardLanguageFonts();

	vgui2::HFont CreateFont();
	bool AddGlyphSetToFont( vgui2::HFont font, const char* name, int tall, int weight, int blur, int scanlines,
		int flags );
	vgui2::HFont GetFontByName( const char* name );
	// A font that measures text in units of scale pixels, for a HUD canvas drawn scale times enlarged: its metrics
	// are the source font's divided by scale. It has no glyphs of its own; anything else asked of it answers for
	// the source. Made on first use and kept; given a canvas font, answers for its source. 0 for an invalid font.
	vgui2::HFont GetCanvasFont( vgui2::HFont font, int scale );
	// The font a canvas font measures, and its scale; any other font is its own source at scale 1.
	vgui2::HFont CanvasSource( vgui2::HFont font, int* scale = nullptr );

	void GetCharABCwide( vgui2::HFont font, int ch, int& a, int& b, int& c );
	int GetFontTall( vgui2::HFont font );
	int GetFontAscent( vgui2::HFont font, wchar_t ch );
	int GetCharacterWidth( vgui2::HFont font, int ch );
	bool GetFontUnderlined( vgui2::HFont font );
	void GetTextSize( vgui2::HFont font, const wchar_t* text, int& width, int& height );
	int GetFontBlur( vgui2::HFont font );
	bool IsAdditive( vgui2::HFont font );

	CLinuxFont* GetFontForChar( vgui2::HFont font, wchar_t ch );
	bool IsFontForeignLanguageCapable( const char* name );
	CLinuxFont* CreateOrFindWin32Font( const char* name, int tall, int weight, int blur, int scanlines, int flags );

	const char* GetFallbackFontName( const char* name );
	const char* GetForeignFallbackFontName();

private:
    bool ConfigureGlyphRanges(CFontAmalgam& target, const char* name, int tall, int weight,
        int blur, int scanlines, int flags);
	CUtlVector<CFontAmalgam>	m_FontAmalgams;
	CUtlVector<CLinuxFont*>		m_Win32Fonts;
	char						m_szLanguage[64];

#if !defined( _WIN32 )
public:
	FT_LibraryRec_*				m_Library;
#endif
};

CFontManager& FontManager();
