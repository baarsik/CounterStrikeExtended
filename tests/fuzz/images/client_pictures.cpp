#include "client_pictures.h"

#include "../../../src/cl_dll/wrect.h"
#include "../../../src/cl_dll/cl_dll.h"
#include "VGUI.h"
#include "VGUI_BitmapTGA.h"
#include "fileimage.h"
#include "image_codec.h"
#include "vfontdata.h"
#include "vgui_loadtga.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

cl_enginefunc_t gEngfuncs;

namespace {
const std::vector<std::uint8_t>* pictureFile = nullptr;

byte* LoadPictureFile(char*, int, int* length) {
    *length = static_cast<int>(pictureFile->size());
    byte* copy = static_cast<byte*>(std::malloc(pictureFile->size() + 1));
    std::memcpy(copy, pictureFile->data(), pictureFile->size());
    copy[pictureFile->size()] = 0;
    return copy;
}

void FreePictureFile(void* file) {
    std::free(file);
}

struct PictureAccess : vgui::BitmapTGA {
    static uchar* Pixels(vgui::BitmapTGA& picture) {
        return picture.*(&PictureAccess::_rgba);
    }
};
}

void ShowClientPicture(const std::vector<std::uint8_t>& file, bool invertAlpha) {
    pictureFile = &file;
    gEngfuncs.COM_LoadFile = LoadPictureFile;
    gEngfuncs.COM_FreeFile = FreePictureFile;
    vgui::BitmapTGA* picture =
        invertAlpha ? vgui_LoadTGA("gfx/vgui/picture.tga") : vgui_LoadTGANoInvertAlpha("gfx/vgui/picture.tga");
    if (picture == nullptr) {
        return;
    }
    int width = 0;
    int height = 0;
    picture->getSize(width, height);
    // A small file can announce a picture of 2 GB. The start and the end show whether that much is there.
    constexpr std::size_t PartBytes = 1 << 20;
    const uchar* pixels = PictureAccess::Pixels(*picture);
    const std::size_t bytes = static_cast<std::size_t>(width) * height * cse::image::RgbaChannels;
    const std::size_t part = (std::min)(bytes, PartBytes);
    ReadAll(pixels, part);
    ReadAll(pixels + bytes - part, part);
    // The library never frees the pixels of a bitmap.
    delete[] PictureAccess::Pixels(*picture);
    delete picture;
}

void LoadClientFont(const std::vector<std::uint8_t>& file) {
    std::vector<std::uint8_t> copy = file;
    FileImageStream_Memory stream(copy.data(), static_cast<int>(copy.size()));
    VFontData font;
    if (LoadVFontDataFrom32BitTGA(&stream, &font)) {
        ReadAll(font.m_pBitmap, static_cast<std::size_t>(font.m_BitmapCharWidth) * VFONT_GLYPH_COUNT
            * font.m_BitmapCharHeight);
    }
}
