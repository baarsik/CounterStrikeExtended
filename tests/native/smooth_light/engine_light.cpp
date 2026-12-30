#include "gl_model.h"
#include "glquake.h"
#include "client.h"
#include "mathlib.h"
#include "smooth_light.h"

#include "engine_light.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <stdexcept>

cvar_t v_gamma;
cvar_t v_lightgamma;
cvar_t v_texgamma;
cvar_t v_brightness;
byte texgammatable[light_test::TextureValues];
int lightgammatable[light_test::LightValues];
int lineargammatable[light_test::LightValues];
int screengammatable[light_test::LightValues];

client_state_t cl;
static cl_entity_t worldEntity;
cl_entity_t* currententity = &worldEntity;
dlight_t cl_dlights[MAX_DLIGHTS];
int d_lightstylevalue[256];
int r_framecount = 1;
int r_dlightactive;
int gl_lightmap_format = GL_RGBA;
qboolean gl_texsort;
qboolean filterMode;
float filterBrightness;
float filterColorBlue;
float filterColorGreen;
float filterColorRed;
cvar_t gl_monolights;
cvar_t gl_overbright;
cvar_t r_fullbright;

void Sys_Error(const char*, ...) {
    throw std::runtime_error("the engine stopped with an error");
}

qboolean R_UsingShaders() {
    return FALSE;
}

#include "gamma.inc"
#include "lightmap.inc"

namespace light_test {

void SetGamma(const GammaSetting& setting) {
    v_gamma.value = setting.gamma;
    v_brightness.value = setting.brightness;
    // Counter-Strike does not let players change these two.
    v_lightgamma.value = 2.5f;
    v_texgamma.value = 2.0f;
    BuildGammaTable(setting.gamma);
}

const std::uint8_t* TextureTable() {
    return texgammatable;
}

const int* LightTable() {
    return lightgammatable;
}

int LightValue(int stored) {
    // As in R_BuildLightMap, which brightens all light when it draws without the shaders of OpenGL.
    constexpr int Scale = 338;
    constexpr int IndexShift = 14;
    return lightgammatable[std::min((Scale * NormalStyle * stored) >> IndexShift, LightValues - 1)];
}

void BuildLightmap(const Surface& surface, std::uint8_t* pixels, int stride) {
    static_assert(sizeof(Color) == sizeof(color24), "Colors have the layout of the map file");
    static model_t map;
    static byte lightData;
    map.lightdata = reinterpret_cast<color24*>(&lightData);
    cl.worldmodel = &map;

    static mplane_t plane;
    plane.normal[2] = 1.0f;
    static texture_t texture;
    static mtexinfo_t texinfo;
    texinfo.vecs[0][0] = 1.0f;
    texinfo.vecs[1][1] = 1.0f;
    texinfo.texture = &texture;

    msurface_t face = {};
    face.plane = &plane;
    face.texinfo = &texinfo;
    face.extents[0] = static_cast<short>((surface.width - 1) * LuxelSpacing);
    face.extents[1] = static_cast<short>((surface.height - 1) * LuxelSpacing);
    face.samples = const_cast<color24*>(reinterpret_cast<const color24*>(surface.light.data()));
    std::fill(std::begin(face.styles), std::end(face.styles), static_cast<byte>(255));
    for (std::size_t style = 0; style < surface.styles.size(); ++style) {
        face.styles[style] = static_cast<byte>(style);
        d_lightstylevalue[style] = surface.styles[style];
    }
    for (std::size_t index = 0; index < surface.movingLights.size(); ++index) {
        const MovingLight& light = surface.movingLights[index];
        cl_dlights[index] = {};
        VectorCopy(light.origin, cl_dlights[index].origin);
        cl_dlights[index].radius = light.radius;
        cl_dlights[index].color = {light.color.red, light.color.green, light.color.blue};
        face.dlightbits |= 1 << index;
    }
    r_dlightactive = face.dlightbits;
    face.dlightframe = r_framecount;
    R_BuildLightMap(&face, pixels, stride);
}

void SetFullBright(bool enabled) {
    r_fullbright.value = enabled ? 1.0f : 0.0f;
}

void SetLightInAlpha(bool enabled) {
    gl_monolights.value = enabled ? 1.0f : 0.0f;
}

void SetFilter(bool enabled, float red, float green, float blue, float brightness) {
    filterMode = enabled ? TRUE : FALSE;
    filterColorRed = red;
    filterColorGreen = green;
    filterColorBlue = blue;
    filterBrightness = brightness;
}

} // namespace light_test
