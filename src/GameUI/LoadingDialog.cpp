//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include "LoadingDialog.h"
#include "localization_controls.h"
#include "BitmapImagePanel.h"
#include "CareerGame.h"
#include "CareerMapFrame.h"
#include "GameUI_Interface.h"
#include "ModInfo.h"

#include "Button.h"
#include "Label.h"
#include "ProgressBar.h"
#include "RichText.h"
#include "igameuifuncs.h"
#include "vgui/ILocalize.h"
#include "vgui/IScheme.h"
#include "vgui/ISurface.h"
#include "vgui/ISystem.h"
#include "vgui_controls/Controls.h"
#include "wrect.h"
#include "cl_dll.h"
#include "../vgui2/controls/SmokedGlass.h"

#include <algorithm>

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifdef GetCurrentTime
#undef GetCurrentTime
#endif

#ifndef _WIN32
#include <strings.h>
#define stricmp strcasecmp
#endif

namespace {

// The engine's HTTP download status puts the totals before this separator and the speed and time left after it.
constexpr char kHttpStatusLineSeparator = '\n';

}

class CareerRichText : public vgui2::RichText
{
public:
	CareerRichText( vgui2::Panel* parent, const char* name ) : vgui2::RichText( parent, name, true )
	{
		m_fontHeight = 0;
		m_addedScrollbar = false;
	}
	~CareerRichText() override;

protected:
	void PerformLayout() override;
	void ApplySchemeSettings( vgui2::IScheme* scheme ) override;

private:
	int		m_fontHeight;
	bool	m_addedScrollbar;
};

CareerRichText::~CareerRichText()
{
}

void CareerRichText::PerformLayout()
{
	vgui2::RichText::PerformLayout();
	int wide, tall;
	GetSize( wide, tall );
	if ( ( m_fontHeight + 1 ) * GetNumLines() + 3 > tall && !m_addedScrollbar )
	{
		SetVerticalScrollbar( true );
		m_addedScrollbar = true;
		InsertString( L"" );
	}
}

void CareerRichText::ApplySchemeSettings( vgui2::IScheme* scheme )
{
	vgui2::RichText::ApplySchemeSettings( scheme );
	vgui2::HFont font = scheme->GetFontEx( "Default", IsProportional(), IsHDProportional() );
	m_fontHeight = vgui2::surface()->GetFontTall( font );
	m_addedScrollbar = false;
}

#ifdef _MSC_VER
#pragma warning( suppress: 26495 )
#endif
CLoadingDialog::CLoadingDialog( vgui2::Panel* parent )
	: vgui2::Frame( parent, "LoadingDialog", true, true )
{
	SetHDProportional( true );
	SetSize( GetProportionalScaledValue( 416 ), GetProportionalScaledValue( 100 ) );
	SetTitle( "#GameUI_Loading", true );
	m_bShowingSecondaryProgress = false;
	m_flSecondaryProgress = 0;
	m_flLastSecondaryProgressUpdateTime = 0;
	m_flSecondaryProgressStartTime = 0;
	m_isCareerLoadingDialog = false;
	m_switchTime = 0;
	m_flProgress = 0;
	m_isHttpDownloadDialog = false;
	m_bShowingVACInfo = false;
	m_bShowingVACError = false;
	m_szUserName[0] = 0;
	m_pCareerMapImagePanel = NULL;
	m_pProgress = new vgui2::ProgressBar( this, "Progress" );
	m_pProgress2 = new vgui2::ProgressBar( this, "Progress2" );
	m_pInfoLabel = new vgui2::Label( this, "InfoLabel", "" );
	m_pCancelButton = new vgui2::Button( this, "CancelButton", "#GameUI_Cancel" );
	m_pTimeRemainingLabel = new vgui2::Label( this, "TimeRemainingLabel", "" );
	m_pCancelButton->SetCommand( "Cancel" );
	m_pCareerMapDescLabel = NULL;
	m_pInfoLabel->SetBounds( GetProportionalScaledValue( 20 ), GetProportionalScaledValue( 32 ),
			GetProportionalScaledValue( 392 ), GetProportionalScaledValue( 24 ) );
	m_pProgress->SetBounds( GetProportionalScaledValue( 20 ), GetProportionalScaledValue( 64 ),
			GetProportionalScaledValue( 300 ), GetProportionalScaledValue( 24 ) );
	m_pCancelButton->SetBounds( GetProportionalScaledValue( 330 ), GetProportionalScaledValue( 64 ),
			GetProportionalScaledValue( 72 ), GetProportionalScaledValue( 24 ) );
	m_pInfoLabel->SetContentAlignment( vgui2::Label::a_north );
	SetMinimizeButtonVisible( false );
	SetMaximizeButtonVisible( false );
	SetCloseButtonVisible( false );
	SetSizeable( false );
	SetMoveable( false );
	m_pProgress2->SetVisible( false );
	if ( TheCareerGame && TheCareerGame->IsPlayingMatch() )
	{
		m_pCareerMapDescLabel = new CareerRichText( this, "CareerInfo" );
		m_isCareerLoadingDialog = true;
		char filename[128];
		filename[sizeof( filename ) - 1] = 0;
		sprintf( filename, "gfx/thumbnails/maps/%s", TheCareerGame->GetLastMap() );
		m_pCareerMapImagePanel = new CBitmapImagePanel( this, "CareerMapImage", NULL );
		m_pCareerMapImagePanel->AddActionSignalTarget( this );
		m_pCareerMapImagePanel->setTexture( filename );
		m_pCareerMapLabel = new vgui2::Label( this, "CareerMapTitle", "" );
#ifdef _WIN32
		_snprintf( filename, sizeof( filename ), "#Career_Map_%s", TheCareerGame->GetLastMap() );
#else
		snprintf( filename, sizeof( filename ), "#Career_Map_%s", TheCareerGame->GetLastMap() );
#endif
		filename[sizeof( filename ) - 1] = 0;
		if ( !vgui2::localize()->Find( filename ) )
		{
#ifdef _WIN32
			_snprintf( filename, sizeof( filename ), "%s", TheCareerGame->GetLastMap() );
#else
			snprintf( filename, sizeof( filename ), "%s", TheCareerGame->GetLastMap() );
#endif
		}
		m_pCareerMapLabel->SetText( filename );
		m_pCareerScenarioInfo = new vgui2::Label( this, "CareerScenarioInfo", "" );
		if ( TheCareerGame->PlayAsCT() )
		{
			m_pCareerScenarioInfo->SetText( !strncmp( "de_", TheCareerGame->GetLastMap(), 3 ) ?
					"#Career_BombDefusalCT" : "#Career_HostageRescueCT" );
		}
		else
		{
			m_pCareerScenarioInfo->SetText( !strncmp( "de_", TheCareerGame->GetLastMap(), 3 ) ?
					"#Career_BombDefusalT" : "#Career_HostageRescueT" );
		}
		vgui2::IScheme* scheme = vgui2::scheme()->GetIScheme( GetScheme() );
		Color normal = scheme->GetColor( "ControlText", Color( 255, 255, 255, 255 ) );
		Color friendlyFire = scheme->GetColor( "BrightControlText", Color( 255, 242, 0, 255 ) );
		ShowCareerMapDescription( m_pCareerMapDescLabel, TheCareerGame->GetLastMapPtr(), normal, friendlyFire );
		LoadControlSettings( "Resource/CareerLoadingDialog.res", NULL );
		m_pCareerMapDescLabel->SetVerticalScrollbar( false );
	}
	else if ( engine->CheckParm( "-steam", NULL ) || engine->CheckParm( "-showplatform", NULL ) )
	{
		if ( gameuifuncs->IsConnectedToVACSecureServer() )
		{
			LoadControlSettings( "Resource/LoadingDialogVAC.res", NULL );
			m_bShowingVACInfo = true;
		}
		else
		{
			LoadControlSettings( "Resource/LoadingDialog.res", NULL );
		}
	}
	else
	{
		LoadControlSettings( ModInfo()->BShowSimpleLoadingDialog() ?
				"Resource/LoadingDialogNoBannerSingle.res" : "Resource/LoadingDialogNoBanner.res", NULL );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CLoadingDialog::~CLoadingDialog()
{
}

CLoadingDialog* LoadingDialog()
{
	return g_hLoadingDialog.Get();
}

//-----------------------------------------------------------------------------
// Purpose: Activates the loading screen, initializing and making it visible
//-----------------------------------------------------------------------------
void CLoadingDialog::DisplayProgressBar( const char*, const char* )
{
    m_hasGenericError = false;
	SetTitle( "#GameUI_Loading", true );
	vgui2::surface()->RestrictPaintToSinglePanel( GetVPanel() );
	vgui2::Frame::Activate();
	m_pProgress->SetVisible( true );
	if ( !ModInfo()->BShowSimpleLoadingDialog() )
		m_pInfoLabel->SetVisible( true );
	m_pInfoLabel->SetText( "" );
	m_pCancelButton->SetText( "#GameUI_Cancel" );
	m_pCancelButton->SetCommand( "Cancel" );
}

void CLoadingDialog::SetupControlSettingsForErrorDisplay( const char* settingsFile )
{
    m_hasGenericError = false;
    m_isHttpDownloadDialog = false;
	SetTitle( "#GameUI_Disconnected", true );
	LoadControlSettings( settingsFile, NULL );
	vgui2::surface()->RestrictPaintToSinglePanel( GetVPanel() );
	vgui2::Frame::Activate();
	m_pProgress->SetVisible( false );
	m_pInfoLabel->SetVisible( true );
	m_pCancelButton->SetText( "#GameUI_Close" );
	m_pCancelButton->SetCommand( "Close" );
	m_pInfoLabel->SetText( "" );
	m_pCancelButton->RequestFocus( 0 );
	if ( m_pCareerMapDescLabel )
	{
		m_pCareerMapDescLabel->SetVisible( false );
		m_pCareerMapDescLabel->SetVisible( false );
		m_pCareerMapLabel->SetVisible( false );
		m_pCareerScenarioInfo->SetVisible( false );
		m_pCareerMapImagePanel->SetVisible( false );
	}
}

void CLoadingDialog::DisplayGenericError( const char* failureReason, const char* extendedReason )
{
	if ( m_bShowingVACError )
	{
		m_bShowingVACError = false;
		return;
	}
	SetupControlSettingsForErrorDisplay( "Resource/LoadingDialogError.res" );
    m_failureSource = failureReason ? failureReason : "";
    m_extendedFailureSource = extendedReason ? extendedReason : "";
    m_hasGenericError = true;
    RefreshLanguagePresentation();
}

void CLoadingDialog::DisplayVACBannedError()
{
	SetupControlSettingsForErrorDisplay( "Resource/LoadingDialogErrorVACBanned.res" );
	SetTitle( "#VAC_ConnectionRefusedTitle", true );
	m_bShowingVACError = true;
}

void CLoadingDialog::DisplayNoSteamConnectionError()
{
	SetupControlSettingsForErrorDisplay( "Resource/LoadingDialogErrorNoSteamConnection.res" );
	m_bShowingVACError = true;
}

void CLoadingDialog::DisplaySteamConnectionError( const char* username, ESteamLoginFailure failure )
{
	switch ( failure )
	{
	case STEAMLOGINFAILURE_CONNECTIONLOST:
		SetupControlSettingsForErrorDisplay( "Resource/LoadingDialogConnectionLost.res" );
		break;
	case STEAMLOGINFAILURE_NOCONNECTION:
		SetupControlSettingsForErrorDisplay( "Resource/LoadingDialogErrorNoSteamConnection.res" );
		break;
	case STEAMLOGINFAILURE_LOGGED_IN_ELSEWHERE:
		SetupControlSettingsForErrorDisplay( "Resource/LoadingDialogErrorLoggedInElsewhere.res" );
		break;
	default:
		break;
	}
	m_bShowingVACError = true;
	m_pCancelButton->SetText( "#GameUI_Close" );
	m_pCancelButton->SetCommand( "close" );
	strncpy( m_szUserName, username, sizeof( m_szUserName ) );
	m_szUserName[sizeof( m_szUserName ) - 1] = 0;
}

//-----------------------------------------------------------------------------
// Purpose: sets status info text
//-----------------------------------------------------------------------------
void CLoadingDialog::SetStatusText( const char* statusText )
{
    m_hasGenericError = false;
    const char* separator = nullptr;
    if (m_isHttpDownloadDialog && statusText) {
        separator = strchr(statusText, kHttpStatusLineSeparator);
    }
    if (!separator) {
        m_pInfoLabel->SetText(statusText);
        InvalidateLayout(false, false);
        return;
    }
    const std::string totals(statusText, separator - statusText);
    m_pInfoLabel->SetText(totals.c_str());
    m_pTimeRemainingLabel->SetText(separator + 1);
}

void CLoadingDialog::SetProgressPoint( int progressPoint )
{
    // HTTP downloads run disconnected and keep their own layout.
	if ( !m_isHttpDownloadDialog && !m_bShowingVACInfo && gameuifuncs->IsConnectedToVACSecureServer() )
	{
		LoadControlSettings( "Resource/LoadingDialogVAC.res", NULL );
		m_bShowingVACInfo = true;
	}
#ifdef _WIN32
	m_flProgress = (float)progressPoint / (float)( m_iRangeMax - m_iRangeMin );
#else
	m_flProgress = (long double)progressPoint / (long double)( m_iRangeMax - m_iRangeMin );
#endif
	m_pProgress->SetProgress( m_flProgress );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CLoadingDialog::SetProgressRange( int min, int max )
{
	m_iRangeMin = min;
	m_iRangeMax = max;
}

void CLoadingDialog::SetSecondaryProgress( float progress )
{
	if ( !m_bShowingSecondaryProgress )
	{
		if ( progress > 0.99f )
			return;
		if ( m_bShowingVACInfo || gameuifuncs->IsConnectedToVACSecureServer() )
		{
			LoadControlSettings( "Resource/LoadingDialogDualProgressVAC.res", NULL );
			m_bShowingVACInfo = true;
		}
		else
		{
			LoadControlSettings( "Resource/LoadingDialogDualProgress.res", NULL );
		}
		m_bShowingSecondaryProgress = true;
		m_pProgress->SetProgress( m_flProgress );
		m_pProgress2->SetVisible( true );
		m_flSecondaryProgressStartTime = (float)vgui2::system()->GetFrameTime();
	}
	// if progress has increased then update the progress counters
	if ( progress > m_flSecondaryProgress )
	{
		m_pProgress2->SetProgress( progress );
		m_flSecondaryProgress = progress;
		m_flLastSecondaryProgressUpdateTime = (float)vgui2::system()->GetFrameTime();
	}
	if ( m_flSecondaryProgress > progress )
	{
		m_pProgress2->SetProgress( progress );
		m_flSecondaryProgress = progress;
		m_flLastSecondaryProgressUpdateTime = (float)vgui2::system()->GetFrameTime();
		m_flSecondaryProgressStartTime = (float)vgui2::system()->GetFrameTime();
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CLoadingDialog::SetSecondaryProgressText( const char* statusText )
{
	SetControlString( "SecondaryProgressLabel", statusText );
}

void CLoadingDialog::SwitchToHttpDownloadDialog( const char* )
{
    m_isHttpDownloadDialog = true;
    // Both bars stay up for the whole batch: the overall progress, then the oldest open file. PerformLayout
    // replaces the stock geometry, which has no room for the status lines.
    LoadControlSettings("Resource/LoadingDialogDualProgress.res", NULL);
    m_bShowingSecondaryProgress = true;
    m_flSecondaryProgress = 0;
    m_pProgress->SetProgress(m_flProgress);
    m_pProgress2->SetProgress(0);
    m_pProgress2->SetVisible(true);
    m_pTimeRemainingLabel->SetVisible(true);
    m_pTimeRemainingLabel->SetText("");
    SetControlString("SecondaryProgressLabel", "");
    InvalidateLayout(false, false);
}

void CLoadingDialog::LayoutHttpDownloadDialog() {
    // Resource units, scaled like the .res geometry.
    constexpr int kDialogWide = 460;
    constexpr int kMargin = 20;
    constexpr int kContentWide = kDialogWide - 2 * kMargin;
    constexpr int kTextTall = 20;
    constexpr int kControlTall = 24;
    constexpr int kButtonWide = 80;
    constexpr int kButtonGap = 8;
    constexpr int kLineGap = 4;
    constexpr int kSectionGap = 8;
    // Below the title bar, as in the stock dialogs.
    constexpr int kTotalsY = 34;
    constexpr int kRateY = kTotalsY + kTextTall;
    constexpr int kProgressY = kRateY + kTextTall + kSectionGap;
    constexpr int kFileY = kProgressY + kControlTall + kSectionGap;
    constexpr int kFileProgressY = kFileY + kTextTall + kLineGap;
    constexpr int kDialogTall = kFileProgressY + kControlTall + kMargin;
    constexpr int kFileProgressWide = kContentWide - kButtonWide - kButtonGap;

    const auto scaled = [this](int value) {
        return GetProportionalScaledValue(value);
    };
    SetSize(scaled(kDialogWide), scaled(kDialogTall));
    m_pInfoLabel->SetBounds(scaled(kMargin), scaled(kTotalsY), scaled(kContentWide), scaled(kTextTall));
    m_pTimeRemainingLabel->SetBounds(scaled(kMargin), scaled(kRateY), scaled(kContentWide), scaled(kTextTall));
    m_pProgress->SetBounds(scaled(kMargin), scaled(kProgressY), scaled(kContentWide), scaled(kControlTall));
    if (vgui2::Panel* fileLabel = FindChildByName("SecondaryProgressLabel", false)) {
        fileLabel->SetBounds(scaled(kMargin), scaled(kFileY), scaled(kContentWide), scaled(kTextTall));
    }
    m_pProgress2->SetBounds(scaled(kMargin), scaled(kFileProgressY), scaled(kFileProgressWide),
        scaled(kControlTall));
    m_pCancelButton->SetBounds(scaled(kMargin + kFileProgressWide + kButtonGap), scaled(kFileProgressY),
        scaled(kButtonWide), scaled(kControlTall));
}

void CLoadingDialog::SwitchToPausedCareerDialog()
{
	if ( m_isCareerLoadingDialog )
	{
		m_switchTime = (float)( vgui2::system()->GetFrameTime() + 1.5 );
	}
	else
	{
		GameUI()->FinishCareerLoad();
		Close();
	}
}

void CLoadingDialog::CompleteSwitchToPausedCareerDialog()
{
	if ( !m_isCareerLoadingDialog )
		return;
	m_switchTime = 0;
	m_pCancelButton->SetText( "#Career_Start" );
	m_pCancelButton->SetCommand( "StartCareer" );
	int buttonX, buttonY, buttonWide, buttonTall;
	int progressX, progressY, progressWide, progressTall;
	int infoX, infoY, infoWide, infoTall;
	m_pCancelButton->GetBounds( buttonX, buttonY, buttonWide, buttonTall );
	m_pProgress->GetBounds( progressX, progressY, progressWide, progressTall );
	m_pInfoLabel->GetBounds( infoX, infoY, infoWide, infoTall );
	buttonX = GetWide() / 2 - buttonWide;
	buttonY = infoY + ( progressTall + progressY - infoY ) / 2 - buttonTall / 2;
	m_pProgress->SetVisible( false );
	m_pInfoLabel->SetVisible( false );
	m_pCancelButton->SetBounds( buttonX, buttonY, 2 * buttonWide, buttonTall );
	m_pCancelButton->SetContentAlignment( vgui2::Label::a_center );
	m_pCancelButton->RequestFocus( 0 );
}

void CLoadingDialog::OnThink()
{
	vgui2::Frame::OnThink();
    // The HTTP status line carries the overall time left; a per-file estimate would contradict it.
	if ( m_bShowingSecondaryProgress && !m_isHttpDownloadDialog )
	{
		if ( m_flSecondaryProgress < 1.0f )
		{
			wchar_t text[512];
			float progress = m_flSecondaryProgress;
			float lastUpdate = m_flLastSecondaryProgressUpdateTime;
			float now = (float)vgui2::system()->GetFrameTime();
			if ( vgui2::ProgressBar::ConstructTimeRemainingString( text, sizeof( text ),
					m_flSecondaryProgressStartTime, now, progress, lastUpdate, true ) )
				m_pTimeRemainingLabel->SetText( text );
			else
				m_pTimeRemainingLabel->SetText( "" );
		}
		else
		{
			m_pTimeRemainingLabel->SetText( "complete" );
		}
	}
	if ( m_switchTime )
	{
		float switchTime = m_switchTime;
		if ( vgui2::system()->GetFrameTime() > switchTime && m_isCareerLoadingDialog )
			CompleteSwitchToPausedCareerDialog();
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CLoadingDialog::PerformLayout()
{
    if (m_isHttpDownloadDialog) {
        LayoutHttpDownloadDialog();
    } else if (!LayoutSmoked()) {
        RestoreInfoAlignment();
    }
	MoveToCenterOfScreen();
	vgui2::Frame::PerformLayout();
}

// Smoked lays out the plain connection states itself: the status line over a progress row with Cancel, a
// second row for downloads, or an alert for a disconnect reason. Career, Steam/VAC and HTTP layouts keep
// their resources.
bool CLoadingDialog::LayoutSmoked() {
    if (!cse::ui::ControlsSmokedGlass() || m_isCareerLoadingDialog || m_bShowingVACInfo || m_bShowingVACError) {
        return false;
    }
    constexpr int MinimumDialogWidth = 480;
    if (!m_pProgress->IsVisible() && !m_bShowingSecondaryProgress) {
        // A disconnect reason as an alert: the reason (a wrapping label in the error resources) wraps within the
        // alert's fixed minimum width, centred over Close.
        const int alertInset = vgui2::smoked::Pixels(cse::ui::WindowInset);
        if (m_infoAlignment < 0) {
            m_infoAlignment = static_cast<int>(m_pInfoLabel->GetContentAlignment());
        }
        m_pInfoLabel->SetContentAlignment(vgui2::Label::a_north);
        m_pInfoLabel->SetSize(vgui2::smoked::Pixels(MinimumDialogWidth) - alertInset - alertInset,
            m_pInfoLabel->GetTall());
        m_pInfoLabel->InvalidateLayout(true, false);
        vgui2::smoked::LayoutAlert(this, m_pInfoLabel, {m_pCancelButton}, MinimumDialogWidth);
        return true;
    }
    RestoreInfoAlignment();
    constexpr int MinimumActionWidth = 96;
    constexpr int TextGap = 4;
    const int inset = vgui2::smoked::Pixels(cse::ui::WindowInset);
    const int gap = vgui2::smoked::Pixels(cse::ui::ContentGap);
    const int textGap = vgui2::smoked::Pixels(TextGap);
    const int controlTall = vgui2::smoked::Pixels(cse::ui::ControlHeight);
    const int textTall = vgui2::smoked::Pixels(cse::ui::FormTextHeight);
    const int wide = (std::max)(GetWide(), vgui2::smoked::Pixels(MinimumDialogWidth));
    const int contentWide = wide - inset - inset;
    int captionWide = 0;
    int captionTall = 0;
    m_pCancelButton->GetContentSize(captionWide, captionTall);
    const int actionWide = (std::max)(vgui2::smoked::Pixels(MinimumActionWidth),
        captionWide + 2 * vgui2::smoked::Pixels(cse::ui::FieldTextInset));
    const int progressWide = contentWide - actionWide - gap;
    int y = vgui2::smoked::Pixels(cse::ui::WindowHeaderHeight) + gap;
    m_pInfoLabel->SetBounds(inset, y, contentWide, textTall);
    y += textTall + gap;
    if (m_bShowingSecondaryProgress) {
        // Overall progress spans the row; the current file's label, time left and bar follow with Cancel.
        m_pProgress->SetBounds(inset, y, contentWide, controlTall);
        y += controlTall + gap;
        for (const char* name : {"SecondaryProgressLabel", "TimeRemainingLabel"}) {
            vgui2::Panel* label = FindChildByName(name, false);
            if (label && label->IsVisible()) {
                label->SetBounds(inset, y, contentWide, textTall);
                y += textTall + textGap;
            }
        }
        y += gap - textGap;
        m_pProgress2->SetBounds(inset, y, progressWide, controlTall);
    } else {
        m_pProgress->SetBounds(inset, y, progressWide, controlTall);
    }
    m_pCancelButton->SetBounds(inset + progressWide + gap, y, actionWide, controlTall);
    SetSize(wide, y + controlTall + inset);
    return true;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CLoadingDialog::OnClose()
{
	vgui2::surface()->RestrictPaintToSinglePanel( 0 );
	vgui2::Frame::OnClose();
	// delete ourselves
	MarkForDeletion();
}

void CLoadingDialog::OnCommand( const char* command )
{
	if ( !stricmp( command, "Cancel" ) )
	{
		if ( m_isHttpDownloadDialog )
		{
			engine->pfnClientCmd( "httpstop\n" );
		}
		else
		{
			if ( TheCareerGame && TheCareerGame->IsPlayingMatch() && !m_pProgress->IsVisible() )
				GameUI()->FinishCareerLoad();
			engine->pfnClientCmd( "disconnect\n" );
		}
		Close();
	}
	else if ( !stricmp( command, "StartCareer" ) )
	{
		GameUI()->FinishCareerLoad();
		Close();
	}
	else
	{
		vgui2::Frame::OnCommand( command );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Maps ESC to quiting loading
//-----------------------------------------------------------------------------
void CLoadingDialog::OnKeyCodePressed( vgui2::KeyCode code )
{
	if ( code == vgui2::KEY_ESCAPE )
		OnCommand( "Cancel" );
	else
		vgui2::Frame::OnKeyCodePressed( code );
}

// Gives the status label back the alignment the Smoked alert replaced, as the error resources set it.
void CLoadingDialog::RestoreInfoAlignment() {
    if (m_infoAlignment < 0) {
        return;
    }
    m_pInfoLabel->SetContentAlignment(static_cast<vgui2::Label::Alignment>(m_infoAlignment));
    m_infoAlignment = -1;
}

void CLoadingDialog::ApplySchemeSettings( vgui2::IScheme* scheme )
{
	vgui2::Frame::ApplySchemeSettings( scheme );
	if ( m_pCareerMapImagePanel )
		m_pCareerMapImagePanel->SetBorder( scheme->GetBorder( "InsetBorder" ) );
}

void CLoadingDialog::RefreshLanguagePresentation() {
    if (m_hasGenericError) {
        // The reason decides the Smoked alert's height.
        InvalidateLayout(false, false);
        if (!m_extendedFailureSource.empty()) {
            const auto resolve = [](const std::string& source) {
                const wchar_t* localized = source[0] == '#' ? vgui2::localize()->Find(source.c_str()) : nullptr;
                return localized ? std::wstring(localized) : cse::localization::WideLiteral(source.c_str());
            };
            const std::wstring reason = resolve(m_extendedFailureSource);
            std::wstring format = m_failureSource.empty() ? L"" : resolve(m_failureSource);
            wchar_t message[512] = {};
            vgui2::localize()->ConstructString(message, sizeof(message), format.data(), 1, reason.c_str());
            m_pInfoLabel->SetText(message);
        } else {
            m_pInfoLabel->SetText(m_failureSource.c_str());
        }
    }
    if (m_isCareerLoadingDialog && m_pCareerMapDescLabel && TheCareerGame) {
        vgui2::IScheme* style = vgui2::scheme()->GetIScheme(GetScheme());
        ShowCareerMapDescription(m_pCareerMapDescLabel, TheCareerGame->GetLastMapPtr(),
            style->GetColor("ControlText", Color(255, 255, 255, 255)),
            style->GetColor("BrightControlText", Color(255, 242, 0, 255)), true);
    }
}
