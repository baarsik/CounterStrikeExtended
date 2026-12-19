#ifndef VGUI_DEFAULTBORDER_H
#define VGUI_DEFAULTBORDER_H

namespace vgui
{

class Border;

// The border a built-in widget gives a panel it makes. A Panel never frees its border, and these borders
// keep no state but the inset and color their constructor sets, so every caller shares one TBorder.
template <class TBorder>
Border* defaultBorder()
{
    static TBorder border;
    return &border;
}

}

#endif
