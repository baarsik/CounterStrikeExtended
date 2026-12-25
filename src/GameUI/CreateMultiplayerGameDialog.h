//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#pragma once

#include "PropertyDialog.h"

class CCreateMultiplayerGameServerPage;
class CCreateMultiplayerGameGameplayPage;
class CCreateMultiplayerGameBotPage;
class KeyValues;

//-----------------------------------------------------------------------------
// Purpose: dialog for launching a listenserver
//-----------------------------------------------------------------------------
class CCreateMultiplayerGameDialog : public vgui2::PropertyDialog
{
    DECLARE_CLASS_SIMPLE_NAMED(CCreateMultiplayerGameDialog, vgui2::PropertyDialog, "PropertyDialog");

public:
	CCreateMultiplayerGameDialog( vgui2::Panel* parent );
	~CCreateMultiplayerGameDialog() override;

protected:
    void OnCommand( const char* command ) override;
	void OnOK() override;
	void OnClose() override;
	void SetTitle( const char* title, bool surfaceTitle ) override;
    void PerformLayout() override;

private:
    bool StartServer();
    MESSAGE_FUNC(OnBotTypeChanged, "BotTypeChanged");

    // Smoked grew the dialog past its Original size.
    bool m_smokedResized = false;

	CCreateMultiplayerGameServerPage*		m_pServerPage;
	CCreateMultiplayerGameGameplayPage*	m_pGameplayPage;
	CCreateMultiplayerGameBotPage*		m_pBotPage;
	bool								m_bBotsEnabled;
	// for loading/saving bot config
	KeyValues*							m_pBotSavedData;
};
