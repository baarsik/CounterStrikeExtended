#ifndef VGUI_TEXTGRID_H
#define VGUI_TEXTGRID_H

#include "VGUI_Panel.h"
#include "VGUI_Color.h"

#include <stdarg.h>

namespace vgui
{

class VGUIAPI TextGrid : public Panel
{
public:
	TextGrid( int gridWide, int gridTall, int x, int y, int wide, int tall );

	virtual void setGridSize( int wide, int tall );
	virtual void newLine();
	virtual void setXY( int x, int y );

	virtual int vprintf( const char* format, va_list argList );
	virtual int printf( const char* format, ... );

protected:
	virtual void paintBackground() override;

protected:
	int		_xy[2];
	// Declared as in the public header; TextGrid draws with Panel's colors and never uses them.
	int		_bgColor[3];
	int		_fgColor[3];

	char*	_grid;
	int		_gridSize[2];

public:
	TextGrid& operator=( const TextGrid& ) = default;
};

}

#endif
