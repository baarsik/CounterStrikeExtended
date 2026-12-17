//========= Copyright © 1996-2003, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
//=============================================================================

#include "OptionsSubAudio.h"
#include "ObsoleteSoundCredit.h"
#include "CvarSlider.h"
#include "LabeledCommandComboBox.h"
#include "GameUI_Interface.h"
#include "ModInfo.h"

#include "vgui/KeyValues.h"
#include "Label.h"
#include "wrect.h"
#include "cl_dll.h"
#include "../vgui2/controls/SmokedGlass.h"

namespace {

// The engine's mixer quality cvar: 0 keeps the original mixer, 1 and above select the filtered one.
constexpr char MixQualityCvar[] = "snd_mixquality";
constexpr float HighMixQuality = 1.0f;
constexpr int MixQualityHighRow = 0;
constexpr int MixQualityClassicRow = 1;
// After the stock page's sliders and Sound Quality combo.
constexpr int MixQualityTabPosition = 5;
// Space between the stock Sound Quality column and the mixer quality column beside it.
constexpr int MixQualityColumnGap = 20;
constexpr char SoundQualityLabelName[] = "Label1";

} // namespace

COptionsSubAudio::COptionsSubAudio( vgui2::Panel* parent ) : vgui2::PropertyPage( parent, NULL, true )
{
	m_pSFXSlider = new CCvarSlider( this, "SFX Slider", "#GameUI_SoundEffectVolume", 0.0f, 2.0f, "volume", false );
	m_pHEVSlider = new CCvarSlider( this, "Suit Slider", "#GameUI_HEVSuitVolume", 0.0f, 2.0f, "suitvolume", false );
	m_pMP3Slider = new CCvarSlider( this, "MP3 Volume", "#GameUI_MP3Volume", 0.0f, 1.0f, "mp3volume", false );
	m_pSoundQualityCombo = new CLabeledCommandComboBox( this, "Sound Quality" );
	//!! bug no command given
	m_pSoundQualityCombo->AddItem( "#GameUI_High", "hisound 1" );
	m_pSoundQualityCombo->AddItem( "#GameUI_Low", "hisound 0" );
	m_pSoundQualityCombo->SetInitialItem( engine->pfnGetCvarFloat( "hisound" ) == 0.0f ? 1 : 0 );
	m_pMixQualityLabel = new vgui2::Label( this, "MixQualityLabel", "#CSEAudio_MixQuality" );
	m_pMixQualityLabel->SetTabPosition( 0 );
	m_pMixQualityCombo = new CLabeledCommandComboBox( this, "Mix Quality" );
	m_pMixQualityCombo->SetTabPosition( MixQualityTabPosition );
	m_pMixQualityCombo->AddItem( "#CSEAudio_MixQualityHigh", "snd_mixquality 1" );
	m_pMixQualityCombo->AddItem( "#CSEAudio_MixQualityClassic", "snd_mixquality 0" );
	m_pMixQualityCombo->SetInitialItem(
		engine->pfnGetCvarFloat( const_cast<char*>( MixQualityCvar ) ) >= HighMixQuality ? MixQualityHighRow : MixQualityClassicRow );
	m_pMixQualityLabel->SetAssociatedControl( m_pMixQualityCombo );
    new cse::gameui::ObsoleteSoundCredit(this, "MilesAudioLabel");
	LoadControlSettings( "Resource\\OptionsSubAudio.res", NULL );

	// override, hide the HEV suit volume when not in half-life
	if ( ModInfo()->IsMultiplayerOnly() )
	{
		vgui2::Panel* label = FindChildByName( "suit label", false );
		if ( label )
			label->SetVisible( false );
		vgui2::Panel* slider = FindChildByName( "Suit Slider", false );
		if ( slider )
			slider->SetVisible( false );
	}
}

COptionsSubAudio::~COptionsSubAudio()
{
}

void COptionsSubAudio::OnResetData()
{
	m_pSFXSlider->Reset();
	m_pHEVSlider->Reset();
	m_pMP3Slider->Reset();
	m_pSoundQualityCombo->Reset();
	m_pMixQualityCombo->Reset();
}

void COptionsSubAudio::OnApplyChanges()
{
	m_pSFXSlider->ApplyChanges();
	m_pHEVSlider->ApplyChanges();
	m_pMP3Slider->ApplyChanges();
	m_pSoundQualityCombo->ApplyChanges();
	m_pMixQualityCombo->ApplyChanges();
}

// The stock layout file has no mixer quality row, so it takes a column beside Sound Quality at the same size.
void COptionsSubAudio::PerformLayout()
{
	BaseClass::PerformLayout();
    vgui2::Panel* suitLabel = FindChildByName("suit label", false);
    vgui2::Panel* qualityLabel = FindChildByName(SoundQualityLabelName, false);
    if (cse::ui::ControlsSmokedGlass() && suitLabel && !suitLabel->IsVisible() && qualityLabel) {
        // Smoked closes the row the hidden HEV suit volume leaves; the Original keeps its stock gap.
        int suitX = 0;
        int suitY = 0;
        int qualityX = 0;
        int qualityY = 0;
        suitLabel->GetPos(suitX, suitY);
        qualityLabel->GetPos(qualityX, qualityY);
        const int shift = qualityY - suitY;
        if (shift > 0) {
            qualityLabel->SetPos(qualityX, suitY);
            int x = 0;
            int y = 0;
            m_pSoundQualityCombo->GetPos(x, y);
            m_pSoundQualityCombo->SetPos(x, y - shift);
        }
    }
    vgui2::Panel* effectsLabel = FindChildByName("sfx label", false);
    vgui2::Panel* musicLabel = FindChildByName("mp3 label", false);
    if (cse::ui::ControlsSmokedGlass() && effectsLabel && musicLabel) {
        // The stock file sets the first volume label 2 units right of the others; Smoked keeps one text edge.
        int musicX = 0;
        int musicY = 0;
        int effectsX = 0;
        int effectsY = 0;
        musicLabel->GetPos(musicX, musicY);
        effectsLabel->GetPos(effectsX, effectsY);
        effectsLabel->SetPos(musicX, effectsY);
    }
	int comboX;
	int comboY;
	int comboWide;
	int comboTall;
	m_pSoundQualityCombo->GetBounds( comboX, comboY, comboWide, comboTall );
	const int column = comboX + comboWide + MixQualityColumnGap;
	m_pMixQualityCombo->SetBounds( column, comboY, comboWide, comboTall );

	int labelY = comboY - comboTall;
	int labelWide = comboWide;
	int labelTall = comboTall;
	if ( vgui2::Panel* label = FindChildByName( SoundQualityLabelName, false ) )
	{
		int labelX;
		label->GetBounds( labelX, labelY, labelWide, labelTall );
	}
	m_pMixQualityLabel->SetBounds( column, labelY, labelWide, labelTall );
}

void COptionsSubAudio::OnControlModified()
{
	PostActionSignal( new KeyValues( "ApplyButtonEnable" ) );
}
