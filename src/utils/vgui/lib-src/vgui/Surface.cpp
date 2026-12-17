#include "VGUI_Surface.h"

#include "VGUI_Panel.h"

using namespace vgui;

Surface::Surface( Panel* embeddedPanel ) : SurfaceBase( embeddedPanel )
{
	createPlat();
	recreateContext();
}

void Surface::createPopup( Panel* embeddedPanel )
{
	embeddedPanel->setParent( NULL );
	new Surface( embeddedPanel );
}

#if defined(_WIN32)
void Surface::GetMousePos( int&, int& )
{
}
#endif
