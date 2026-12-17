//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "smoked_game_layout.h"
#include "hud.h"
#include "buysubmenu.h"
#include "buymenu.h"
#include "buymouseoverpanelbutton.h"
#include "buypreset_mainmenu.h"
#include "game_controls/iviewport.h"
#include "vgui_controls/Controls.h"
#include "vgui/KeyValues.h"
#include "FileSystem.h"
#include <algorithm>
#include <vector>
#include <stdio.h>
#include <string.h>

#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH( L"cstrike\\cl_dll\\VGUI\\buysubmenu.cpp" )

bool IsASMapType()
{
	return !strnicmp( gEngfuncs.pfnGetLevelName(), "maps/as_", 8 );
}

bool IsDEMapType()
{
	return !strnicmp( gEngfuncs.pfnGetLevelName(), "maps/de_", 8 );
}

CBuySubMenu::CBuySubMenu( vgui2::Panel* parent, const char* name ) : vgui2::WizardSubPanel( parent, name )
{
	_nextPanel = NULL;
	m_pFirstButton = NULL;
	m_pPanel = new vgui2::Panel( this, "ItemInfo" ); // info window about these items
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CBuySubMenu::~CBuySubMenu()
{
}

//-----------------------------------------------------------------------------
// Purpose: Causes the panel to delete itself when it closes
//-----------------------------------------------------------------------------
void CBuySubMenu::DeleteSubPanels()
{
	if ( _nextPanel )
	{
		_nextPanel->SetVisible( false );
		_nextPanel = NULL;
	}
}

//-----------------------------------------------------------------------------
// Purpose: return the next panel to show
//-----------------------------------------------------------------------------
vgui2::WizardSubPanel* CBuySubMenu::GetNextSubPanel()
{
	return _nextPanel;
}

void CBuySubMenu::OnDisplay()
{
	FitToFullScreen( this );
}

//-----------------------------------------------------------------------------
// Purpose: Make the first buttons page get displayed when the menu becomes visible
//-----------------------------------------------------------------------------
void CBuySubMenu::SetVisible( bool state )
{
	vgui2::Panel::SetVisible( state );
	for ( int i = 0; i < GetChildCount(); ++i )
	{
		BuyMouseOverPanelButton* button = dynamic_cast<BuyMouseOverPanelButton*>( GetChild( i ) );
		if ( button )
		{
			button->InvalidateLayout( false, false );
			button->HidePage();
		}
	}
	if ( state && m_pFirstButton )
	{
		m_pFirstButton->ShowPage();
	}
}

vgui2::Panel* CBuySubMenu::CreateControlByName( const char* controlName )
{
	if ( stricmp( "MouseOverPanelButton", controlName ) )
	{
		return vgui2::EditablePanel::CreateControlByName( controlName );
	}
	ClassHelperPanel* panel = new ClassHelperPanel( this, NULL );
	panel->SetVisible( false );
	int x, y, wide, tall;
	m_pPanel->GetBounds( x, y, wide, tall );
	panel->SetBounds( x, y, wide, tall );
	BuyMouseOverPanelButton* button = new BuyMouseOverPanelButton( this, NULL, panel );
	panel->SetAssociatedButton( button );
	if ( !m_pFirstButton )
	{
		m_pFirstButton = button;
	}
	return button;
}

//-----------------------------------------------------------------------------
// Purpose: Called when the user picks a class
//-----------------------------------------------------------------------------
void CBuySubMenu::OnCommand( const char* command )
{
	if ( strstr( command, ".res" ) ) // if its a .res file then its a new menu
	{
		char fileName[256];
		if ( (size_t)( strstr( command, ".res" ) - command ) + strlen( g_iTeamNumber == 1 ? "_TER.res" : "_CT.res" ) >= sizeof( fileName ) )
			return;
		strncpy( fileName, command, sizeof( fileName ) );
		*strstr( fileName, ".res" ) = 0;
		if ( g_iTeamNumber == 1 )
			strcat( fileName, "_TER.res" );
		else
			strcat( fileName, "_CT.res" );

		int i;
		// check the cache
		for ( i = 0; i < m_SubMenus.Count(); ++i )
		{
			if ( !stricmp( m_SubMenus[i].filename, fileName ) )
			{
				_nextPanel = m_SubMenus[i].panel;
				ASSERT_AT( _nextPanel, 147 );
				_nextPanel->InvalidateLayout( false, false );
				break;
			}
		}

		if ( i == m_SubMenus.Count() )
		{
			// not there, add a new entry
			SubMenuEntry_t newEntry;
			memset( &newEntry, 0, sizeof( newEntry ) );

			CBuySubMenu* newMenu = new CBuySubMenu( this, "BuySubMenu" );
			newMenu->LoadControlSettings(fileName, nullptr);
			_nextPanel = newMenu;

			strncpy( newEntry.filename, fileName, sizeof( newEntry.filename ) );
			newEntry.panel = newMenu;
			m_SubMenus.AddToTail( newEntry );
		}

		GetWizardPanel()->OnNextButton();
	}
	else // otherwise it must be a client command
	{
		MaintainBuyPresetInputFocus();
		gEngfuncs.pfnServerCmd( "client_buy_close\n" );
		GetWizardPanel()->Close();
		gViewPortInterface->HideBackGround();
		vgui2::Panel::OnCommand( command );
		if ( !stricmp( command, "buy_preset_edit" ) && gHUD.IsGame( "czero" ) )
		{
			ShowBuyPresetMainMenu( true, 0 );
		}
		else if ( stricmp( command, "vguicancel" ) )
		{
			gEngfuncs.pfnClientCmd( (char*)command );
		}
	}
}

CBuySubMenu::ClassHelperPanel::ClassHelperPanel( vgui2::Panel* parent, const char* name ) :
	vgui2::EditablePanel( parent, name )
{
	m_pAssociatedButton = NULL;
}

void CBuySubMenu::ClassHelperPanel::SetAssociatedButton( BuyMouseOverPanelButton* button )
{
	m_pAssociatedButton = button;
}

BuyMouseOverPanelButton* CBuySubMenu::ClassHelperPanel::GetAssociatedButton()
{
	return m_pAssociatedButton;
}


//-----------------------------------------------------------------------------
// Purpose: returns the filename of the class file for this class
//-----------------------------------------------------------------------------
const char* CBuySubMenu::ClassHelperPanel::GetClassPage( const char* className )
{
	static char classPanel[MAX_PATH];
	_snprintf( classPanel, sizeof( classPanel ), "classes/%s.res", className );
	if ( vgui2::filesystem()->FileExists( classPanel ) )
	{
		return classPanel;
	}
	if ( vgui2::filesystem()->FileExists( "classes/default.res" ) )
	{
		_snprintf( classPanel, sizeof( classPanel ), "classes/default.res" );
		return classPanel;
	}
	return NULL;
}

void CBuySubMenu::ClassHelperPanel::ApplySchemeSettings( vgui2::IScheme* scheme )
{
	ASSERT_AT( GetAssociatedButton(), 216 );
	const char* name;
	if ( ( IsASMapType() && GetAssociatedButton()->GetASRestrict() ) ||
		( !IsDEMapType() && GetAssociatedButton()->GetDEUseOnly() ) )
	{
		name = "not_available";
	}
	else
	{
		name = GetAssociatedButton()->GetName();
	}
	LoadControlSettings( GetClassPage( name ), NULL );
	vgui2::Panel::ApplySchemeSettings( scheme );
    if (auto* background = FindChildByName("imageBG", false)) {
        vgui2::smoked::Decorations({background});
    }
}

BuyMouseOverPanelButton::BuyMouseOverPanelButton( vgui2::Panel* parent, const char* name,
	vgui2::Panel* panel ) : MouseOverPanelButton( parent, name, panel )
{
	m_iPrice = 0;
	m_iASRestrict = 0;
	m_iDEUseOnly = 0;
}

void BuyMouseOverPanelButton::SetPriceState()
{
	if ( m_iPrice && m_iPrice > gHUD.m_accountBalance.GetBalance() )
		SetEnabled( false );
	else
		SetEnabled( true );
}

void BuyMouseOverPanelButton::SetMapTypeState()
{
	if ( IsASMapType() && m_iASRestrict )
	{
		SetEnabled( false );
	}
	if ( !IsDEMapType() && m_iDEUseOnly )
	{
		SetEnabled( false );
	}
}

void BuyMouseOverPanelButton::PerformLayout()
{
	vgui2::Button::PerformLayout();
	SetPriceState();
	SetMapTypeState();
}

void BuyMouseOverPanelButton::ApplySettings( KeyValues* settings )
{
	vgui2::Button::ApplySettings( settings );
	KeyValues* value = settings->FindKey( "cost" );
	if ( value )
	{
		m_iPrice = value->GetInt();
	}
	value = settings->FindKey( "as_restrict" );
	if ( value )
	{
		m_iASRestrict = value->GetInt();
	}
	value = settings->FindKey( "de_useonly" );
	if ( value )
	{
		m_iDEUseOnly = value->GetInt();
	}
	SetPriceState();
	SetMapTypeState();
}

void CBuySubMenu::RestoreOriginalLayout() {
    // Panel::Init starts a new wizard page at 64x24. Its resource contains a named canvas
    // child rather than bounds for the owner. Recreate that resize origin before applying
    // the Original bottom/right pinning and letterbox transform, retaining all live controls.
    constexpr int InitialPageWidth = 64;
    constexpr int InitialPageHeight = 24;
    SetBounds(0, 0, InitialPageWidth, InitialPageHeight);
    const auto restore = [](auto&& self, vgui2::Panel* panel) -> void {
        for (int index = 0; index < panel->GetChildCount(); ++index) {
            auto* child = panel->GetChild(index);
            vgui2::smoked::RefreshResourceBounds(child);
            self(self, child);
        }
    };
    restore(restore, this);
    if (auto* section = dynamic_cast<vgui2::Label*>(FindChildByName("selectCategory", false))) {
        // The stock resource aligns the category header west; Smoked rests it on the first row.
        section->SetContentAlignment(vgui2::Label::a_west);
    }
    for (int index = 0; index < GetChildCount(); ++index) {
        if (auto* detail = dynamic_cast<ClassHelperPanel*>(GetChild(index))) {
            int x = 0;
            int y = 0;
            m_pPanel->GetPos(x, y);
            detail->SetBounds(x, y, m_pPanel->GetWide(), m_pPanel->GetTall());
        }
    }
    FitToFullScreen(this);
}

void CBuySubMenu::ApplySchemeSettings(vgui2::IScheme* scheme) {
    vgui2::WizardSubPanel::ApplySchemeSettings(scheme);
    if (cse::ui::ControlsStyleChanged(this) && !cse::ui::ControlsSmokedGlass()) {
        RestoreOriginalLayout();
    }
}

void CBuySubMenu::PerformLayout() {
    vgui2::WizardSubPanel::PerformLayout();
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    const int inset = vgui2::smoked::Pixels(cse::ui::WindowInset);
    const int gap = vgui2::smoked::Pixels(cse::gameui::ControlGap);
    const int rowHeight = vgui2::smoked::Pixels(cse::gameui::ActionRowHeight);
    const int rowGap = vgui2::smoked::Pixels(cse::gameui::ActionRowGap);
    const int columnWidth = (std::min)(vgui2::smoked::Pixels(cse::gameui::ActionColumnWidth),
        static_cast<int>(GetWide() * cse::gameui::MaximumActionWidthFraction));
    constexpr int SectionLabelGap = 8;
    const int sectionTop = vgui2::smoked::Pixels(cse::ui::WindowHeaderHeight + SectionLabelGap);
    const int contentTop = sectionTop + rowHeight;
    cse::gameui::Title(FindChildByName("Title", false), GetWide());
    if (auto* section = dynamic_cast<vgui2::Label*>(FindChildByName("selectCategory", false))) {
        // A grouped-list section header: small secondary capitals resting just above the first row.
        constexpr int SectionLabelBottomGap = 4;
        section->InvalidateLayout(false, true);
        section->SetBounds(inset, sectionTop, columnWidth,
            rowHeight - vgui2::smoked::Pixels(SectionLabelBottomGap));
        section->SetContentAlignment(vgui2::Label::a_southwest);
        section->SetFgColor(vgui2::smoked::ColorOf(cse::ui::SecondaryText));
        section->SetFont(vgui2::smoked::TextFont(section, vgui2::scheme()->GetIScheme(section->GetScheme()),
            section->GetFont(), true, vgui2::smoked::Pixels(cse::ui::SmallTextHeight)));
    }
    // Resources determine ordering and shortcuts. Layout only the direct action controls;
    // the item pages and nested wizard panels have their own local coordinates.
    std::vector<vgui2::Panel*> actions;
    for (int index = 0; index < GetChildCount(); ++index) {
        auto* child = GetChild(index);
        if (dynamic_cast<vgui2::Button*>(child)) {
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
    int auxiliaryY = contentTop;
    const int detailX = inset + columnWidth + gap;
    const int detailWidth = GetWide() - detailX - inset;
    m_pPanel->SetBounds(detailX, contentTop, detailWidth, GetTall() - contentTop - inset);
    for (auto* action : actions) {
        const char* name = action->GetName();
        const bool auxiliary = !stricmp(name, "AutobuyButton") || !stricmp(name, "RebuyButton") ||
            !strnicmp(name, "BuyPresetButton", strlen("BuyPresetButton"));
        if (!action->IsVisible()) {
            continue;
        }
        const int y = !stricmp(name, "CancelButton") ? GetTall() - inset - rowHeight :
            (auxiliary ? auxiliaryY : actionY);
        // Auto-buy and rebuy form a second column as wide as the categories, as in the stock menu.
        action->SetBounds(auxiliary ? detailX : inset, y, columnWidth, rowHeight);
        (auxiliary ? auxiliaryY : actionY) += rowHeight + rowGap;
    }
    const bool mainPage = !stricmp(GetName(), "mainmenu");
    for (int index = 0; index < GetChildCount(); ++index) {
        if (auto* detail = dynamic_cast<ClassHelperPanel*>(GetChild(index))) {
            detail->SetBounds(detailX, contentTop, detailWidth, GetTall() - contentTop - inset);
            if (mainPage) {
                detail->SetVisible(false);
            }
        }
    }
    cse::gameui::Bounds(this, "money", detailX, GetTall() - inset - rowHeight, detailWidth, rowHeight);
    for (const char* name : {"Divider1", "mainBackground"}) {
        if (auto* decoration = FindChildByName(name, false)) {
            vgui2::smoked::Decorations({decoration});
        }
    }
}

void CBuySubMenu::ClassHelperPanel::PerformLayout() {
    vgui2::EditablePanel::PerformLayout();
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    // Stock item pages use a 300-unit canvas, with the preview above paired fact columns.
    // Rebuild from saved resource coordinates, never from already transformed bounds.
    constexpr float ItemCanvasWidth = 300.0f;
    constexpr int DetailFontHeight = 16;
    constexpr float MaximumItemScale = 1.5f;
    const float scale = (std::min)(GetWide() / ItemCanvasWidth, MaximumItemScale);
    for (int index = 0; index < GetChildCount(); ++index) {
        auto* child = GetChild(index);
        const auto found = cse::ui::ControlsResourceGeometry().find(child);
        if (found == cse::ui::ControlsResourceGeometry().end()) {
            continue;
        }
        const auto& source = found->second;
        const auto pixels = [scale](int value) { return static_cast<int>(std::lround(value * scale)); };
        child->SetBounds(pixels(std::atoi(source.x.c_str())), pixels(std::atoi(source.y.c_str())),
            pixels(source.width), pixels(source.height));
        if (auto* label = dynamic_cast<vgui2::Label*>(child)) {
            // Layout runs parent first: apply the label's scheme now so its scheme font cannot replace this one.
            label->InvalidateLayout(false, true);
            label->SetFont(vgui2::smoked::TextFont(label, vgui2::scheme()->GetIScheme(label->GetScheme()),
                label->GetFont(), true, vgui2::smoked::Pixels(DetailFontHeight)));
        }
    }
    LayoutFacts();
}

// The facts under the preview form a table: names in a secondary column sized to the longest name, values beside
// them in the body colour, and rows spaced for reading. Rows follow the resource order; a wrapped value such as an
// equipment description makes its row taller.
void CBuySubMenu::ClassHelperPanel::LayoutFacts() {
    constexpr int ValueColumnX = 100;
    constexpr int ColumnGap = 16;
    constexpr int RowGap = 6;
    struct Fact {
        vgui2::Label* label;
        int x;
        int y;
    };
    std::vector<Fact> facts;
    for (int index = 0; index < GetChildCount(); ++index) {
        auto* label = dynamic_cast<vgui2::Label*>(GetChild(index));
        const auto found = cse::ui::ControlsResourceGeometry().find(label);
        if (label && label->IsVisible() && found != cse::ui::ControlsResourceGeometry().end()) {
            facts.push_back({label, std::atoi(found->second.x.c_str()), std::atoi(found->second.y.c_str())});
        }
    }
    if (facts.empty()) {
        return;
    }
    std::stable_sort(facts.begin(), facts.end(), [](const Fact& left, const Fact& right) {
        return left.y < right.y;
    });
    int nameWidth = 0;
    for (const Fact& fact : facts) {
        if (fact.x < ValueColumnX) {
            int width = 0;
            int height = 0;
            fact.label->GetContentSize(width, height);
            nameWidth = (std::max)(nameWidth, width);
        }
    }
    const int valueX = nameWidth + vgui2::smoked::Pixels(ColumnGap);
    const int valueWidth = (std::max)(0, GetWide() - valueX);
    int firstX = 0;
    int top = 0;
    facts.front().label->GetPos(firstX, top);
    // Measure every row first: on short screens the gaps shrink so the last row stays inside the panel.
    struct Row {
        size_t first;
        size_t last;
        int height;
    };
    std::vector<Row> rows;
    int contentHeight = 0;
    for (size_t first = 0; first < facts.size();) {
        Row row{first, first, 0};
        for (; row.last < facts.size() && facts[row.last].y == facts[first].y; ++row.last) {
            Fact& fact = facts[row.last];
            const bool name = fact.x < ValueColumnX;
            // Size the column first so a wrapping value measures the lines it will show.
            fact.label->SetSize(name ? nameWidth : valueWidth, fact.label->GetTall());
            fact.label->InvalidateLayout(true, false);
            int width = 0;
            int height = 0;
            fact.label->GetContentSize(width, height);
            fact.label->SetSize(name ? nameWidth : valueWidth, height);
            fact.label->SetFgColor(vgui2::smoked::ColorOf(name ? cse::ui::SecondaryText : cse::ui::Text));
            row.height = (std::max)(row.height, height);
        }
        contentHeight += row.height;
        rows.push_back(row);
        first = row.last;
    }
    int rowGap = vgui2::smoked::Pixels(RowGap);
    if (rows.size() > 1) {
        const int gaps = static_cast<int>(rows.size()) - 1;
        const int spare = GetTall() - top - contentHeight;
        rowGap = (std::clamp)(spare / gaps, 0, rowGap);
    }
    for (const Row& row : rows) {
        for (size_t index = row.first; index < row.last; ++index) {
            Fact& fact = facts[index];
            fact.label->SetPos(fact.x < ValueColumnX ? 0 : valueX, top);
        }
        top += row.height + rowGap;
    }
}
