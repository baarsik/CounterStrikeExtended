//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "smoked_game_layout.h"
#include "counterstrikeviewport.h"
#include "hud.h" // for gEngfuncs
#include "cstrikeclassmenu.h"
#include "GameUI_Interfaces.h"
#include "GameUI/ICareerUI.h"
#include "game_controls/mouseoverpanelbutton.h"
#include "vgui_controls/Controls.h"
#include "Button.h"
#include "FileSystem.h"
#include <cwctype>
#include <vector>
#include <stdio.h>
#include <string.h>

#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH( L"cstrike\\cl_dll\\VGUI\\cstrikeclassmenu.cpp" )

const char* GetResourceFile( int team )
{
	return team == 1 ? "Resource/UI/ClassMenu_TER.res" : "Resource/UI/ClassMenu_CT.res";
}


//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CCSClassMenu::CCSClassMenu( vgui2::Panel* parent ) : CClassMenu( parent, false )
{
	m_iFirst = 1;
	if ( g_pCareerUI && g_pCareerUI->IsPlayingMatch() )
		SetScheme( "CareerClientScheme" );
	else
		SetScheme( "ClientScheme" );
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CCSClassMenu::~CCSClassMenu()
{
}

void CCSClassMenu::SetVisibleButton( const char* name, bool state )
{
	vgui2::Button* button = dynamic_cast<vgui2::Button*>( FindChildByName( name, false ) );
	if ( button )
	{
		button->SetVisible( state );
	}
}

void CCSClassMenu::Update( int*, int team )
{
	LoadControlSettings( GetResourceFile( team ), NULL );
	if ( g_iPlayerClass )
		SetVisibleButton( "CancelButton", true );
	else
		SetVisibleButton( "CancelButton", false );
	if ( !gHUD.IsGame( "czero" ) )
	{

		// if we don't have the new models installed,
		// turn off the militia and spetsnaz buttons
		SetVisibleButton( "militia", false );
		SetVisibleButton( "spetsnaz", false );
	}
}

//-----------------------------------------------------------------------------
// Purpose: magic override to allow vgui to create mouse over buttons for us, and to use our class res files, not TFC's one
//-----------------------------------------------------------------------------
vgui2::Panel* CCSClassMenu::CreateControlByName( const char* controlName )
{
	if ( stricmp( "MouseOverPanelButton", controlName ) )
	{
		return CClassMenu::CreateControlByName( controlName );
	}
	ClassHelperPanel* panel = new ClassHelperPanel( this, NULL );
	panel->SetVisible( false );
	int x, y, wide, tall;
	m_pPanel->GetBounds( x, y, wide, tall );
	panel->SetBounds( x, y, wide, tall );
	MouseOverPanelButton* button = new MouseOverPanelButton( this, NULL, panel );
	panel->SetAssociatedButton( button );
	if ( m_iFirst )
	{
		m_iFirst = 0;
		m_pFirstButton = button; // this first button's page is triggered when the panel is set visible
	}
	return button;
}

CCSClassMenu::ClassHelperPanel::ClassHelperPanel( vgui2::Panel* parent, const char* name ) :
	vgui2::EditablePanel( parent, name )
{
	m_pAssociatedButton = NULL;
}

void CCSClassMenu::ClassHelperPanel::SetAssociatedButton( vgui2::Panel* button )
{
	m_pAssociatedButton = button;
}

vgui2::Panel* CCSClassMenu::ClassHelperPanel::GetAssociatedButton()
{
	return m_pAssociatedButton;
}


//-----------------------------------------------------------------------------
// Purpose: returns the filename of the class file for this class
//-----------------------------------------------------------------------------
const char* CCSClassMenu::ClassHelperPanel::GetClassPage( const char* className )
{
	static char classPanel[MAX_PATH];
	_snprintf( classPanel, sizeof( classPanel ), "classes/%s.res", className );
	if ( !vgui2::filesystem()->FileExists( classPanel ) )
	{
		if ( vgui2::filesystem()->FileExists( "classes/default.res" ) )
			_snprintf( classPanel, sizeof( classPanel ), "classes/default.res" );
		else
			return NULL;
	}
	return classPanel;
}

void CCSClassMenu::ClassHelperPanel::ApplySchemeSettings(vgui2::IScheme* scheme) {
    ASSERT_AT(GetAssociatedButton(), 135);
    const bool visible = IsVisible();
    LoadControlSettings(GetClassPage(GetAssociatedButton()->GetName()), nullptr);
    SetVisible(visible);
    vgui2::Panel::ApplySchemeSettings(scheme);
    for (const char* name : {"imageBG", "imageBorder"}) {
        if (auto* decoration = FindChildByName(name, false)) {
            vgui2::smoked::Decorations({decoration});
        }
    }
}

void CCSClassMenu::ApplySchemeSettings(vgui2::IScheme* scheme) {
    const bool restoreLayout = cse::ui::ControlsStyleChanged(this) && !cse::ui::ControlsSmokedGlass();
    CClassMenu::ApplySchemeSettings(scheme);
    if (!restoreLayout) {
        return;
    }
    // Resource replay restores the original canvas (and the viewport's letterbox offset).
    // The hover pages have no resources of their own: anchor them to ClassInfo again.
    int x = 0;
    int y = 0;
    m_pPanel->GetPos(x, y);
    for (int index = 0; index < GetChildCount(); ++index) {
        if (auto* detail = dynamic_cast<ClassHelperPanel*>(GetChild(index))) {
            detail->SetBounds(x, y, m_pPanel->GetWide(), m_pPanel->GetTall());
        }
    }
}

void CCSClassMenu::PerformLayout() {
    CClassMenu::PerformLayout();
    if (!cse::ui::ControlsSmokedGlass()) {
        // The shell resize can arrive after scheme replay. Keep every hover page on the
        // original ClassInfo anchor after the deferred autoresize has been processed.
        vgui2::smoked::RefreshResourceBounds(m_pPanel);
        int x = 0;
        int y = 0;
        m_pPanel->GetPos(x, y);
        for (int index = 0; index < GetChildCount(); ++index) {
            if (auto* detail = dynamic_cast<ClassHelperPanel*>(GetChild(index))) {
                detail->SetBounds(x, y, m_pPanel->GetWide(), m_pPanel->GetTall());
            }
        }
        return;
    }
    constexpr int MenuWidth = 920;
    constexpr int MenuHeight = 568;
    cse::gameui::Center(this, MenuWidth, MenuHeight);
    const int inset = vgui2::smoked::Pixels(cse::ui::WindowInset);
    const int contentTop = vgui2::smoked::Pixels(cse::ui::WindowHeaderHeight + cse::ui::WindowInset);
    const int gap = vgui2::smoked::Pixels(cse::gameui::ControlGap);
    const int columnWidth = (std::min)(vgui2::smoked::Pixels(cse::gameui::ActionColumnWidth),
        static_cast<int>(GetWide() * cse::gameui::MaximumActionWidthFraction));
    const int rowHeight = vgui2::smoked::Pixels(cse::gameui::ActionRowHeight);
    const int rowGap = vgui2::smoked::Pixels(cse::gameui::ActionRowGap);
    cse::gameui::Title(FindChildByName("joinClass", false), GetWide());
    std::vector<vgui2::Panel*> actions;
    for (int index = 0; index < GetChildCount(); ++index) {
        auto* child = GetChild(index);
        if (dynamic_cast<vgui2::Button*>(child) && child->IsVisible()) {
            actions.push_back(child);
        }
    }
    const auto resourcePosition = [](vgui2::Panel* panel) {
        const auto found = cse::ui::ControlsResourceGeometry().find(panel);
        return found == cse::ui::ControlsResourceGeometry().end() ? 0 : std::atoi(found->second.y.c_str());
    };
    std::stable_sort(actions.begin(), actions.end(), [&](auto* left, auto* right) {
        return resourcePosition(left) < resourcePosition(right);
    });
    int actionY = contentTop;
    for (auto* action : actions) {
        const int y = !stricmp(action->GetName(), "CancelButton") ? GetTall() - inset - rowHeight : actionY;
        action->SetBounds(inset, y, columnWidth, rowHeight);
        actionY += rowHeight + rowGap;
    }
    const int detailX = inset + columnWidth + gap;
    const int detailWidth = GetWide() - detailX - inset;
    const int detailHeight = GetTall() - contentTop - inset;
    m_pPanel->SetBounds(detailX, contentTop, detailWidth, detailHeight);
    for (int index = 0; index < GetChildCount(); ++index) {
        if (auto* detail = dynamic_cast<ClassHelperPanel*>(GetChild(index))) {
            detail->SetBounds(detailX, contentTop, detailWidth, detailHeight);
        }
    }
}

void CCSClassMenu::PaintBackground() {
    if (cse::ui::ControlsSmokedGlass()) {
        vgui2::smoked::Surface(this);
        return;
    }
    CClassMenu::PaintBackground();
}

void CCSClassMenu::ClassHelperPanel::Paint() {
    vgui2::EditablePanel::Paint();
    if (!cse::ui::ControlsSmokedGlass() || m_title.empty() || !m_titleFont) {
        return;
    }
    vgui2::surface()->DrawSetTextFont(m_titleFont);
    vgui2::surface()->DrawSetTextColor(vgui2::smoked::ColorOf(cse::ui::Text));
    vgui2::surface()->DrawSetTextPos(m_titleX, m_titleY);
    vgui2::surface()->DrawPrintText(m_title.c_str(), static_cast<int>(m_title.size()));
}

void CCSClassMenu::ClassHelperPanel::PerformLayout() {
    vgui2::EditablePanel::PerformLayout();
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    // The page is composed as one centred block: the class picture, then its name and description. The
    // description keeps its own line breaks, so the text block is as wide as its longest line.
    constexpr float ImageCanvasWidth = 256.0f;
    constexpr float ImageCanvasHeight = 196.0f;
    constexpr float MaximumImageWidthFraction = 0.8f;
    constexpr float MaximumImageHeightFraction = 0.6f;
    constexpr float MaximumPreviewScale = 1.6f;
    constexpr int TextGap = 6;
    const int inset = vgui2::smoked::Pixels(cse::ui::WindowInset);
    const int gap = vgui2::smoked::Pixels(cse::gameui::ControlGap);
    const float scale = (std::min)({GetWide() * MaximumImageWidthFraction / ImageCanvasWidth,
        GetTall() * MaximumImageHeightFraction / ImageCanvasHeight, MaximumPreviewScale});
    vgui2::Panel* image = FindChildByName("classimage", false);
    std::vector<vgui2::Label*> labels;
    for (int index = 0; index < GetChildCount(); ++index) {
        auto* label = dynamic_cast<vgui2::Label*>(GetChild(index));
        if (label && label->IsVisible()) {
            labels.push_back(label);
        }
    }
    const auto resourceY = [](vgui2::Panel* panel) {
        const auto found = cse::ui::ControlsResourceGeometry().find(panel);
        return found == cse::ui::ControlsResourceGeometry().end() ? 0 : std::atoi(found->second.y.c_str());
    };
    std::stable_sort(labels.begin(), labels.end(), [&](auto* left, auto* right) {
        return resourceY(left) < resourceY(right);
    });
    const int imageWidth = image ? static_cast<int>(std::lround(ImageCanvasWidth * scale)) : 0;
    const int imageHeight = image ? static_cast<int>(std::lround(ImageCanvasHeight * scale)) : 0;
    const int textGap = vgui2::smoked::Pixels(TextGap);
    int blockHeight = imageHeight;
    int textHeight = 0;
    int titleWide = 0;
    int titleTall = 0;
    m_title.clear();
    if (m_pAssociatedButton) {
        // "&1 PHOENIX" -> "PHOENIX": the hotkey number belongs to the action row.
        constexpr int CaptionCharacters = 64;
        wchar_t caption[CaptionCharacters]{};
        static_cast<vgui2::Label*>(m_pAssociatedButton)->GetText(caption, CaptionCharacters);
        const wchar_t* text = caption;
        while (*text == L'&' || std::iswdigit(*text) || std::iswspace(*text)) {
            ++text;
        }
        m_title = text;
    }
    if (!m_title.empty()) {
        vgui2::IScheme* scheme = vgui2::scheme()->GetIScheme(GetScheme());
        vgui2::HFont candidate = scheme->GetFont("DefaultBold", IsProportional());
        if (!candidate) {
            candidate = scheme->GetFont("Default", IsProportional());
        }
        m_titleFont =
            vgui2::smoked::TextFont(this, scheme, candidate, true, vgui2::smoked::Pixels(cse::ui::FormTextHeight));
        vgui2::surface()->GetTextSize(m_titleFont, m_title.c_str(), titleWide, titleTall);
        textHeight = titleTall;
    }
    std::vector<std::pair<int, int>> textSizes;
    for (vgui2::Label* label : labels) {
        // Layout runs parent first, before a freshly loaded label has its scheme font; measure the final text.
        label->InvalidateLayout(false, true);
        int width = 0;
        int height = 0;
        label->GetContentSize(width, height);
        width = (std::min)(width + 1, GetWide() - inset - inset);
        textSizes.emplace_back(width, height);
        if (height > 0 && width > 1) {
            textHeight += (textHeight > 0 ? textGap : 0) + height;
        }
    }
    if (textHeight > 0) {
        blockHeight += (blockHeight > 0 ? gap : 0) + textHeight;
    }
    int y = (std::max)(0, (GetTall() - blockHeight) / 2);
    if (image) {
        image->SetBounds((GetWide() - imageWidth) / 2, y, imageWidth, imageHeight);
        y += imageHeight + gap;
    }
    if (titleTall > 0) {
        m_titleX = (GetWide() - titleWide) / 2;
        m_titleY = y;
        y += titleTall + textGap;
    }
    for (size_t index = 0; index < labels.size(); ++index) {
        const auto [width, height] = textSizes[index];
        labels[index]->SetBounds((GetWide() - width) / 2, y, width, height);
        if (height > 0 && width > 1) {
            y += height + textGap;
        }
    }
}
