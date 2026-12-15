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
	// A copy of the font with every face at scale times its size, made on first use, or 0 when one cannot be
	// made. The copy has its own handle, and a new one once the source font changes.
	vgui2::HFont GetScaledFont( vgui2::HFont font, int scale );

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
