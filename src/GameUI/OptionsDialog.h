//========= Copyright © 1996-2001, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#pragma once

#include "PropertyDialog.h"

class COptionsSubInterface;

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
class COptionsDialog : public vgui2::PropertyDialog
{
    DECLARE_CLASS_SIMPLE_NAMED(COptionsDialog, vgui2::PropertyDialog, "PropertyDialog");
public:
	COptionsDialog( vgui2::Panel* parent );
	~COptionsDialog() override;

	void Run();
	void Activate() override;

protected:
    void PerformLayout() override;
    // PerformLayout picks the width itself, within the workspace margins.
    bool WidensToFitTabs() override {
        return false;
    }
    void OnCommand(const char* command) override;
    void OnThink() override;
	void SetTitle( const char* title, bool surfaceTitle ) override;
	void OnClose() override;

private:
    int StyledHeight();
    COptionsSubInterface* m_interfacePage = nullptr;
    bool m_languageApplyPending = false;
    bool m_closeAfterLanguageApply = false;
    int m_originalStyleHeight = 0;
};
