// Loads any bytes as a sprite with the loader of the client or of the dedicated server, then reads every frame of it.
#include "gl_model.h"
#if !defined(CSE_DEDICATED_ENGINE)
#include "glquake.h"
#endif
#include "common.h"
#include "engine_studio.h"
#include "conprint.h"
#include "sys.h"
#include "zone.h"
#include "model_loading.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace {
struct EngineError {};

constexpr std::size_t HunkBytes = 16 * 1024 * 1024;

std::vector<std::unique_ptr<byte[]>> hunk;
std::size_t hunkUsed = 0;
volatile unsigned readBytes = 0;

int SameLong(int value) {
    return value;
}

float SameFloat(float value) {
    return value;
}
}

int (*LittleLong)(int) = SameLong;
float (*LittleFloat)(float) = SameFloat;
model_t* loadmodel;
char loadname[32] = "fuzz";

void Sys_Error(const char*, ...) {
    throw EngineError();
}

void Con_Printf(const char*, ...) {}
void Con_DPrintf(const char*, ...) {}

void Q_memset(void* output, int value, int bytes) {
    std::memset(output, value, static_cast<std::size_t>(bytes));
}

void Q_memcpy(void* output, const void* input, int bytes) {
    std::memcpy(output, input, static_cast<std::size_t>(bytes));
}

void* Hunk_AllocName(int bytes, const char*) {
    if (bytes < 0 || static_cast<std::size_t>(bytes) > HunkBytes - hunkUsed) {
        throw EngineError();
    }
    hunkUsed += static_cast<std::size_t>(bytes);
    // Each block has its own allocation, so that the address checks see a write past its end.
    hunk.emplace_back(new byte[static_cast<std::size_t>(bytes)]());
    return hunk.back().get();
}

#if defined(CSE_DEDICATED_ENGINE)
int r_pixbytes = 1;

#include "server_sprites.inc"
#else
byte* pspritepal;
qboolean gSpriteMipMap;
static int gSpriteTextureFormat;

int GL_LoadTexture(char*, GL_TEXTURETYPE, int width, int height, byte* pixels, qboolean, int, byte* palette) {
    for (int index = 0; index < width * height; ++index) {
        readBytes = readBytes + pixels[index];
    }
    readBytes = readBytes + palette[ModelLoading::PaletteBytes - 1];
    return 1;
}

#include "client_sprites.inc"
#endif

#include "sprite_frame.inc"

namespace {
void ReadFrame(const mspriteframe_t& frame) {
#if defined(CSE_DEDICATED_ENGINE)
    const byte* pixels = reinterpret_cast<const byte*>(frame.pixels);
    for (int index = 0; index < frame.width * frame.height; ++index) {
        readBytes = readBytes + pixels[index];
    }
#else
    readBytes = readBytes + static_cast<unsigned>(frame.gl_texturenum);
#endif
}

void ReadSprite(msprite_t* sprite) {
    // The frame number comes from the server or from the client library, and may be any number.
    for (int index = -1; index <= sprite->numframes; ++index) {
        if (const mspriteframe_t* frame = R_GetSpriteFrame(sprite, index)) {
            ReadFrame(*frame);
        }
    }
    for (int index = 0; index < sprite->numframes; ++index) {
        if (sprite->frames[index].type != SPR_GROUP) {
            continue;
        }
        const auto* group = reinterpret_cast<const mspritegroup_t*>(sprite->frames[index].frameptr);
        for (int frame = 0; frame < group->numframes; ++frame) {
            readBytes = readBytes + (group->intervals[frame] > 1.0f);
            ReadFrame(*group->frames[frame]);
        }
    }
    const byte* palette = reinterpret_cast<const byte*>(sprite) + sprite->paloffset;
    readBytes = readBytes + palette[0];
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    constexpr std::size_t IdentifierBytes = 4;
    if (size < IdentifierBytes) {
        return 0;
    }
    static model_t model;
    model = {};
    std::strcpy(model.name, "sprites/fuzz.spr");
    loadmodel = &model;
    std::vector<byte> bytes(data, data + size);
    try {
        Mod_LoadSpriteModel(&model, bytes.data(), static_cast<int>(bytes.size()));
        ReadSprite(static_cast<msprite_t*>(model.cache.data));
    } catch (const EngineError&) {
        // The game refuses the sprite with a message.
    }
    hunk.clear();
    hunkUsed = 0;
    return 0;
}
