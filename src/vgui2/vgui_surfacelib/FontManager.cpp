//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "FontManager.h"
#include "LinuxFont.h"

#if !defined( _WIN32 )
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

#include <clocale>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <utility>

#if defined( _WIN32 )
#define strcasecmp _stricmp
#endif

namespace {
struct FontPlan {
    bool preparing = false;
    std::string previousLanguage;
    std::map<vgui2::HFont, std::unique_ptr<CFontAmalgam>> ranges;
};
std::map<const CFontManager*, FontPlan>& FontPlans() {
    static std::map<const CFontManager*, FontPlan> plans;
    return plans;
}
std::map<const CFontManager*, std::set<vgui2::HFont>>& FontResetIntents() {
    static std::map<const CFontManager*, std::set<vgui2::HFont>> intents;
    return intents;
}

// Canvas fonts have no faces of their own: they measure with their source font's metrics divided by the scale.
struct CanvasFonts {
    std::map<std::pair<vgui2::HFont, int>, vgui2::HFont> copies;
    std::map<vgui2::HFont, std::pair<vgui2::HFont, int>> sources;
};
std::map<const CFontManager*, CanvasFonts>& CanvasFontTable() {
    static std::map<const CFontManager*, CanvasFonts> table;
    return table;
}

// Pixels in canvas units, rounded half to even so the widths of a string do not all round the same way.
int CanvasRound(int pixels, int scale) {
    return static_cast<int>(std::nearbyint(static_cast<double>(pixels) / scale));
}
} // namespace

struct FallbackFont_t
{
	const char* font;
	const char* fallbackFont;
};

#if defined( _WIN32 )
FallbackFont_t g_ForceReplaceFonts[] = {
	{ "Marlett", nullptr },
	{ "Times New Roman", "Courier New" },
	{ "Courier New", "Courier" },
	{ "Verdana", "Arial" },
	{ "Trebuchet MS", "Arial" },
	{ "Tahoma", nullptr },
	{ nullptr, nullptr },
};
FallbackFont_t g_FallbackFonts[] = {
	{ "Times New Roman", "Courier New" },
	{ "Courier New", "Courier" },
	{ "Verdana", "Arial" },
	{ "Trebuchet MS", "Arial" },
	{ "Tahoma", nullptr },
	{ nullptr, "Tahoma" },
};
#elif defined(__APPLE__)
// CoreText resolves installed macOS families directly; Linux package names do not apply.
FallbackFont_t g_ForceReplaceFonts[] = {
    { nullptr, nullptr },
};
FallbackFont_t g_FallbackFonts[] = {
    { nullptr, nullptr },
};
#else
FallbackFont_t g_ForceReplaceFonts[] = {
	{ "Trebuchet MS", "Fira Sans" },
	{ "Verdana", "DejaVu Sans" },
	{ "Verdana Bold Italic", "DejaVu Sans" },
	{ "Verdana Bold", "DejaVu Sans" },
	{ "Verdana Italic", "DejaVu Sans" },
	{ "Tahoma", "Liberation Sans" },
	{ "Arial", "Liberation Sans" },
	{ "Arial Bold", "Liberation Sans" },
	{ "Courier", "Liberation Mono" },
	{ "Courier New", "Liberation Mono" },
	{ "Lucida Console", "Liberation Mono" },
	{ nullptr, nullptr },
};

FallbackFont_t g_FallbackFonts[] = {
	{ "DejaVu Sans", nullptr },
	{ nullptr, "DejaVu Sans" },
};
#endif

static const char* g_szValidAsianFonts[] = {
	"Marlett",
#if !defined( _WIN32 ) && !defined(__APPLE__)
	"WenQuanYi Zen Hei",
	"unifont",
#endif
	nullptr,
};

//-----------------------------------------------------------------------------
// Purpose: returns the pixel width of a single character
//-----------------------------------------------------------------------------
int CFontManager::GetCharacterWidth( vgui2::HFont font, int ch )
{
	if ( !std::iswprint( static_cast<std::wint_t>( ch ) ) )
		return 0;

	int a, b, c;
	GetCharABCwide( font, ch, a, b, c );
	return c + a + b;
}

int CFontManager::GetFontBlur( vgui2::HFont font )
{
	return m_FontAmalgams[CanvasSource( font )].GetFontBlur();
}

CLinuxFont* CFontManager::GetFontForChar( vgui2::HFont font, wchar_t ch )
{
	return m_FontAmalgams[CanvasSource( font )].GetFontForChar( ch );
}

//-----------------------------------------------------------------------------
// Purpose: returns the max height of a font
//-----------------------------------------------------------------------------
int CFontManager::GetFontTall(vgui2::HFont font) {
    int scale = 1;
    const int tall = m_FontAmalgams[CanvasSource(font, &scale)].GetFontHeight();
    // Rounded up, so lines spaced by the canvas height never overlap on the screen.
    return (tall + scale - 1) / scale;
}

bool CFontManager::GetFontUnderlined( vgui2::HFont font )
{
	return m_FontAmalgams[CanvasSource( font )].GetUnderlined();
}

//-----------------------------------------------------------------------------
// Purpose: returns the area of a text string, including newlines
//-----------------------------------------------------------------------------
void CFontManager::GetTextSize( vgui2::HFont font, const wchar_t* text, int& width, int& height )
{
	width = 0;
	height = 0;
	if ( !text )
		return;

	height = GetFontTall( font );
	int lineWidth = 0;
	for ( wchar_t ch = *text; ch; ch = *++text )
	{
		if ( ch == L'\n' )
		{
			height += GetFontTall( font );
			lineWidth = 0;
		}
		else if ( ch != L'&' )
		{
			lineWidth += GetCharacterWidth( font, ch );
			if ( lineWidth > width )
				width = lineWidth;
		}
	}
}

static CFontManager g_FontManager;

#ifdef _MSC_VER
#pragma warning( suppress : 26495 )
#endif
CFontManager::CFontManager()
{
    // Build the side tables before this manager, so they outlive its destructor.
    FontResetIntents();
    FontPlans();
    CanvasFontTable();
    std::strcpy(m_szLanguage, "english");
	// add a single empty font, to act as an invalid font handle 0
	constexpr int INITIAL_FONT_CAPACITY = 100;
	m_FontAmalgams.EnsureCapacity( INITIAL_FONT_CAPACITY );
	m_FontAmalgams.AddToTail();
	m_Win32Fonts.EnsureCapacity( INITIAL_FONT_CAPACITY );
	std::setlocale( LC_CTYPE, "" );
	std::setlocale( LC_TIME, "" );
	std::setlocale( LC_COLLATE, "" );
	std::setlocale( LC_MONETARY, "" );
#if !defined( _WIN32 )
	FT_Init_FreeType( &m_Library );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: singleton accessor
//-----------------------------------------------------------------------------
CFontManager& FontManager()
{
	return g_FontManager;
}

CFontManager::~CFontManager()
{
    DiscardLanguageFonts();
    FontResetIntents().erase(this);
    CanvasFontTable().erase(this);
	int index = 0;
	int count = m_Win32Fonts.Count();
	if ( count > 0 )
	{
		do
		{
			CLinuxFont* font = m_Win32Fonts[index];
			if ( font != nullptr )
			{
				delete font;
				count = m_Win32Fonts.Count();
			}
			++index;
		} while ( index < count );
	}

	m_Win32Fonts.RemoveAll();

	for ( int amalgam = 0; amalgam < m_FontAmalgams.Count(); ++amalgam )
		m_FontAmalgams[amalgam].RemoveAll();

#if !defined( _WIN32 )
	FT_Done_FreeType( m_Library );
#endif
	m_Win32Fonts.Purge();
	m_FontAmalgams.Purge();
}

void CFontManager::SetLanguage( const char* language )
{
	std::strncpy( m_szLanguage, language, sizeof( m_szLanguage ) );
}

void CFontManager::ClearAllFonts()
{
    DiscardLanguageFonts();
    FontResetIntents().erase(this);
	int index = 0;
	int count = m_Win32Fonts.Count();
	if ( count > 0 )
	{
		do
		{
			CLinuxFont* font = m_Win32Fonts[index];
			if ( font != nullptr )
			{
				delete font;
				count = m_Win32Fonts.Count();
			}
			++index;
		} while ( index < count );
	}

	m_Win32Fonts.RemoveAll();

	for ( int amalgam = 0; amalgam < m_FontAmalgams.Count(); ++amalgam )
		m_FontAmalgams[amalgam].RemoveAll();
}

void CFontManager::ResetFont(vgui2::HFont font) {
    // Zero is the reserved invalid font. Compare unsigned bounds before the
    // conversion to the legacy container's signed index.
    if (font == 0 || font >= static_cast<vgui2::HFont>(m_FontAmalgams.Count())) {
        return;
    }
    FontResetIntents()[this].insert(font);
}

bool CFontManager::BeginLanguageFonts(const char* language) {
    DiscardLanguageFonts();
    if (!language || std::strlen(language) >= sizeof(m_szLanguage)) {
        return false;
    }
    auto& plan = FontPlans()[this];
    plan.previousLanguage = m_szLanguage;
    plan.preparing = true;
    SetLanguage(language);
    return true;
}

bool CFontManager::StageLanguageFont(vgui2::HFont font, const char* name, int tall,
    int weight, int blur, int scanlines, int flags) {
    const auto found = FontPlans().find(this);
    if (found == FontPlans().end() || !found->second.preparing || font == 0
        || font >= static_cast<vgui2::HFont>(m_FontAmalgams.Count())) {
        return false;
    }
    auto prepared = std::make_unique<CFontAmalgam>();
    if (!ConfigureGlyphRanges(*prepared, name, tall, weight, blur, scanlines, flags)) {
        return false;
    }
    m_FontAmalgams[static_cast<int>(font)].ReserveReplacement(*prepared);
    found->second.ranges[font] = std::move(prepared);
    return true;
}

void CFontManager::FinishLanguageFonts() {
    const auto found = FontPlans().find(this);
    if (found != FontPlans().end() && found->second.preparing) {
        SetLanguage(found->second.previousLanguage.c_str());
        found->second.preparing = false;
    }
}

void CFontManager::CommitLanguageFonts() {
    const auto found = FontPlans().find(this);
    if (found == FontPlans().end()) {
        return;
    }
    for (const auto& item : found->second.ranges) {
        m_FontAmalgams[static_cast<int>(item.first)].ReplaceRangesFrom(*item.second);
    }
    FontPlans().erase(found);
}

void CFontManager::DiscardLanguageFonts() {
    FinishLanguageFonts();
    FontPlans().erase(this);
}

vgui2::HFont CFontManager::CreateFont()
{
	return static_cast<vgui2::HFont>( m_FontAmalgams.AddToTail() );
}

CLinuxFont* CFontManager::CreateOrFindWin32Font(
	const char* name, int tall, int weight, int blur, int scanlines, int flags )
{
	if ( m_Win32Fonts.Count() > 0 )
	{
		int index = 0;
		while ( !m_Win32Fonts[index]->IsEqualTo( name, tall, weight, blur, scanlines, flags ) )
		{
			++index;
			if ( index >= m_Win32Fonts.Count() )
				break;
		}

		if ( index < m_Win32Fonts.Count() )
		{
			CLinuxFont* found = m_Win32Fonts[index];
			if ( found != nullptr )
				return found;
		}
	}

#if defined( _WIN32 )
	const int createdIndex = m_Win32Fonts.AddToTail();
	m_Win32Fonts[createdIndex] = new CLinuxFont;
	CLinuxFont* created = m_Win32Fonts[createdIndex];
#else
	CLinuxFont* created = new CLinuxFont;
	const int createdIndex = m_Win32Fonts.AddToTail( created );
#endif
	if ( !created->Create( name, tall, weight, blur, scanlines, flags ) )
	{
		CLinuxFont* failed = m_Win32Fonts[createdIndex];
		if ( failed != nullptr )
			delete failed;
		m_Win32Fonts.Remove( createdIndex );
		return nullptr;
	}

	return m_Win32Fonts[createdIndex];
}

bool CFontManager::AddGlyphSetToFont(vgui2::HFont font, const char* name, int tall,
    int weight, int blur, int scanlines, int flags) {
    if (font == 0 || font >= static_cast<vgui2::HFont>(m_FontAmalgams.Count())) {
        return false;
    }
    const bool replacing = FontResetIntents()[this].erase(font) != 0;
    CFontAmalgam& current = m_FontAmalgams[static_cast<int>(font)];
    if (!replacing && current.GetCount() > 0) {
        return false;
    }
    CFontAmalgam prepared;
    CFontAmalgam& target = replacing ? prepared : current;
    if (!ConfigureGlyphRanges(target, name, tall, weight, blur, scanlines, flags)) {
        return false;
    }
    if (replacing) {
        current.ReplaceRangesFrom(prepared);
    }
    return true;
}

bool CFontManager::ConfigureGlyphRanges(CFontAmalgam& target, const char* name, int tall,
    int weight, int blur, int scanlines, int flags) {
#if defined(__APPLE__)
    CLinuxFont* primary = CreateOrFindWin32Font(name, tall, weight, blur, scanlines, flags);
    if (!primary) {
        return false;
    }
    constexpr int maxUnicodeScalar = 0x10ffff;
    target.AddFont(primary, 0, maxUnicodeScalar);
    return true;
#else
	const char* fontName = name;
#if !defined( _WIN32 )
	for ( int index = 0; g_ForceReplaceFonts[index].font != nullptr; ++index )
	{
		if ( strcasecmp( g_ForceReplaceFonts[index].font, name ) == 0 )
		{
			fontName = g_ForceReplaceFonts[index].fallbackFont;
			break;
		}
	}
#endif

	CLinuxFont* primary = CreateOrFindWin32Font( fontName, tall, weight, blur, scanlines, flags );
	const char* foreignFallback = GetForeignFallbackFontName();
	do
	{
		if ( IsFontForeignLanguageCapable( fontName ) )
		{
			if ( primary != nullptr )
			{
				target.AddFont( primary, 0, 0xFFFF );
				return true;
			}
		}
		else if ( primary == nullptr )
		{
			CLinuxFont* fallback = CreateOrFindWin32Font( foreignFallback, tall, weight, blur, scanlines, flags );
			if ( fallback != nullptr )
			{
				target.AddFont( fallback, 0, 0xFFFF );
				return true;
			}
		}
		else if ( strcasecmp( foreignFallback, fontName ) == 0 )
		{
			target.AddFont( primary, 0, 0xFFFF );
			return true;
		}
		else
		{
			CLinuxFont* fallback = CreateOrFindWin32Font( foreignFallback, tall, weight, blur, scanlines, flags );
			if ( fallback != nullptr )
			{
				target.AddFont( primary, 0, 255 );
				target.AddFont( fallback, 256, 0xFFFF );
				return true;
			}
		}

		fontName = GetFallbackFontName( fontName );
	} while ( fontName != nullptr );

	return false;
#endif
}

vgui2::HFont CFontManager::GetFontByName( const char* name )
{
	if ( m_FontAmalgams.Count() <= 1 )
		return 0;

	int index = 1;
	while ( strcasecmp( name, m_FontAmalgams[index].Name() ) != 0 )
	{
		++index;
		if ( index >= m_FontAmalgams.Count() )
			return 0;
	}

	return static_cast<vgui2::HFont>( index );
}

//-----------------------------------------------------------------------------
// Purpose: returns the abc widths of a single character
//-----------------------------------------------------------------------------
void CFontManager::GetCharABCwide(vgui2::HFont font, int ch, int& a, int& b, int& c) {
    int scale = 1;
    const vgui2::HFont source = CanvasSource(font, &scale);
    CLinuxFont* fontForChar = m_FontAmalgams[source].GetFontForChar(ch);
    if (fontForChar != nullptr) {
        fontForChar->GetCharABCWidths(ch, a, b, c);
    } else {
        c = 0;
        a = 0;
        b = m_FontAmalgams[source].GetFontMaxWidth();
    }
    if (scale > 1) {
        // The advance is rounded as a whole, so a, b and c still add up to it.
        const int advance = CanvasRound(a + b + c, scale);
        a = CanvasRound(a, scale);
        c = CanvasRound(c, scale);
        b = advance - a - c;
    }
}

bool CFontManager::IsAdditive( vgui2::HFont font )
{
	return m_FontAmalgams[CanvasSource( font )].IsAdditive();
}

int CFontManager::GetFontAscent(vgui2::HFont font, wchar_t ch) {
    int scale = 1;
    CLinuxFont* fontForChar = m_FontAmalgams[CanvasSource(font, &scale)].GetFontForChar(ch);
    if (fontForChar == nullptr) {
        return 0;
    }
    return CanvasRound(fontForChar->GetAscent(), scale);
}

vgui2::HFont CFontManager::GetCanvasFont(vgui2::HFont font, int scale) {
    if (scale < 1 || font == 0 || font >= static_cast<vgui2::HFont>(m_FontAmalgams.Count())) {
        return 0;
    }
    font = CanvasSource(font);
    if (scale == 1) {
        return font;
    }
    CanvasFonts& table = CanvasFontTable()[this];
    vgui2::HFont& canvasFont = table.copies[{font, scale}];
    if (canvasFont == 0) {
        canvasFont = CreateFont();
        table.sources[canvasFont] = {font, scale};
    }
    return canvasFont;
}

vgui2::HFont CFontManager::CanvasSource(vgui2::HFont font, int* scale) {
    if (scale) {
        *scale = 1;
    }
    const CanvasFonts& table = CanvasFontTable()[this];
    const auto found = table.sources.find(font);
    if (found == table.sources.end()) {
        return font;
    }
    if (scale) {
        *scale = found->second.second;
    }
    return found->second.first;
}

bool CFontManager::IsFontForeignLanguageCapable( const char* name )
{
	const char* asianName = "Marlett";
	const char** asianFonts = g_szValidAsianFonts;
	while ( strcasecmp( asianName, name ) != 0 )
	{
		asianName = *++asianFonts;
		if ( *asianFonts == nullptr )
			return false;
	}

	return true;
}

const char* GetReplacementFont( const char* windowsFontName )
{
	const char* font = g_ForceReplaceFonts[0].font;
	if ( font == nullptr )
		return windowsFontName;

	int index = 0;
	while ( strcasecmp( font, windowsFontName ) != 0 )
	{
		font = g_ForceReplaceFonts[++index].font;
		if ( font == nullptr )
			return windowsFontName;
	}

	return g_ForceReplaceFonts[index].fallbackFont;
}

const char* CFontManager::GetFallbackFontName( const char* name )
{
	int index = 0;
	while ( g_FallbackFonts[index].font != nullptr )
	{
		if ( strcasecmp( g_FallbackFonts[index].font, name ) == 0 )
			break;
		++index;
	}
	return g_FallbackFonts[index].fallbackFont;
}

const char* CFontManager::GetForeignFallbackFontName()
{
#if defined( _WIN32 )
	return "Tahoma";
#elif defined(__APPLE__)
    return "Helvetica";
#else
	return "Noto Sans";
#endif
}
