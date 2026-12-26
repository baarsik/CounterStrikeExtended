// VGUI1 bitmaps have no destructor, so deleting one leaks its pixels and its texture. The VGUI1 classes keep their
// exported layout; pointers to the protected members reach them from here.
#pragma once

#include <string.h>

#include "VGUI_Bitmap.h"

class BitmapPixels : public vgui::Bitmap {
public:
    static void Resize(vgui::Bitmap& bitmap, int wide, int tall) {
        (bitmap.*(&BitmapPixels::setSize))(wide, tall);
    }

    // Bitmap::setSize frees the old pixels before it refuses a negative size.
    static void Free(vgui::Bitmap& bitmap) {
        constexpr int REFUSED_SIZE = -1;
        Resize(bitmap, REFUSED_SIZE, REFUSED_SIZE);
    }

    static void Copy(vgui::Bitmap& destination, vgui::Bitmap& source) {
        int wide = 0;
        int tall = 0;
        source.getSize(wide, tall);
        const uchar* pixels = source.*(&BitmapPixels::_rgba);
        if (!pixels || wide <= 0 || tall <= 0) {
            Free(destination);
            return;
        }
        Resize(destination, wide, tall);
        uchar* copy = destination.*(&BitmapPixels::_rgba);
        if (copy) {
            constexpr size_t RGBA_BYTES = 4;
            memcpy(copy, pixels, RGBA_BYTES * wide * tall);
        }
    }
};

template <class BitmapType>
void DestroyBitmap(BitmapType*& bitmap) {
    if (bitmap) {
        BitmapPixels::Free(*bitmap);
        delete bitmap;
        bitmap = nullptr;
    }
}

// Shows a newly loaded image in place of the current one. The current bitmap and its texture stay in use and only
// the pixels change. Takes ownership of the loaded bitmap; without one, the current bitmap is deleted.
template <class BitmapType>
void ReplaceBitmap(BitmapType*& current, BitmapType* loaded) {
    if (!loaded) {
        DestroyBitmap(current);
    } else if (!current) {
        current = loaded;
    } else {
        BitmapPixels::Copy(*current, *loaded);
        DestroyBitmap(loaded);
    }
}
