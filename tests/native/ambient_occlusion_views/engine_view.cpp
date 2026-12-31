#include "gl_model.h"
#include "glquake.h"
#include "client.h"
#include "ambient_occlusion.h"
#include "bloom.h"
#include "bloom_world.h"
#include "conprint.h"
#include "cse_client_features.h"
#include "cse_feature_drawing.h"
#include "cse_fog.h"
#include "cshift.h"
#include "cvar.h"
#include "effect_view.h"
#include "mathlib.h"
#include "night_vision.h"
#include "render.h"
#include "smooth_light.h"
#include "sound.h"
#include "sys.h"
#include "volumetric_fog.h"
#include "world_effect.h"
#include "../common/r_studioint.h"
#include "../pm_shared/pm_movevars.h"
#include "render/backend.h"
#include "render/native/ambient_occlusion_renderer.h"
#include "render/native/legacy_dispatch.h"

#include "engine_view.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>

// What the engine functions use. -----------------------------------------------

#define GL_INTENSITY 0x8049
#define BACKFACE_EPSILON 0.01
#define TEXTURE_MASK_DIFFUSE 1
#define TEXTURE_MASK_LIGHTMAP 2
#define TEXTURE_MASK_DETAIL 4
#define MAX_CLIP_VERTS 64
#define ON_EPSILON 0.1
#define SQRT3INV (0.57735f)
#define TURBSCALE (256.0 / (2 * M_PI))

client_state_t cl;
client_static_t cls;
movevars_t movevars;
refdef_t r_refdef;
overviewInfo_t gDevOverview;
cshift_t cshift_water;
colorVec gWaterColor;
// Tells tools about each call of AngleVectors.
void IgnoreAngleVectors(const float**, float**, float**, float**) {
}
cl_enginefunc_dst_t g_engdstAddrs = [] {
    cl_enginefunc_dst_t functions{};
    functions.pfnAngleVectors = IgnoreAngleVectors;
    return functions;
}();
cl_entity_t r_worldentity;
cl_entity_t* cl_entities;
cl_entity_t* cl_visedicts[MAX_VISEDICTS];
cl_entity_t* currententity;
int cl_numvisedicts;
dlight_t cl_dlights[MAX_DLIGHTS];
mplane_t* mirror_plane;
mleaf_t* r_viewleaf;
mleaf_t* r_oldviewleaf;
vec3_t modelorg;
vec3_t r_entorigin;
vec3_t r_origin;
vec3_t vpn;
vec3_t vright;
vec3_t vup;
float filterBrightness;
float filterColorBlue;
float filterColorGreen;
float filterColorRed;
float flFinalFogColor[4];
float flFogDensity;
float flFogEnd;
float flFogStart;
float gldepthmax;
float gldepthmin;
float gProjectionMatrix[16];
float gScreenToWorld[16];
float gWorldToScreen[16];
float r_blend = 1.0f;
float r_world_matrix[16];
float scr_fov_value;
qboolean envmap;
qboolean filterMode;
qboolean g_bFogSkybox;
qboolean g_bUserFogOn;
qboolean gl_texsort;
qboolean mirror;
qboolean r_cache_thrash;
int CL_UPDATE_MASK = 63;
int c_alias_polys;
int c_brush_polys;
int currenttexture = -1;
int gD3DMode;
int gl_FilterTexture;
int gl_lightmap_format = GL_RGBA;
int gl_mtexable = 3;
int glheight;
int glwidth;
int glx;
int gly;
int host_framecount;
int mirrortexturenum = -1;
int r_framecount;
int r_visframecount = 1;
int skytexturenum = -1;
int gSkyTexNumber[6];
byte texgammatable[256];
constexpr int kFirstTextureUnit = 0x835E; // GL_TEXTURE0_SGIS
int TEXTURE0_SGIS = kFirstTextureUnit;
int TEXTURE1_SGIS = kFirstTextureUnit + 1;
int TEXTURE2_SGIS = kFirstTextureUnit + 2;
int lightmap_textures[MAX_LIGHTMAPS];
glpoly_t* lightmap_polys[MAX_LIGHTMAPS];
msurface_t* skychain;
msurface_t* waterchain;
qboolean mtexenabled;
cvar_t gl_alphamin;
cvar_t gl_clear;
cvar_t gl_cull;
cvar_t gl_display_lists;
cvar_t gl_envmapsize;
cvar_t gl_flashblend;
cvar_t gl_flipmatrix;
cvar_t gl_lightholes;
cvar_t gl_reduce_shader_changes;
cvar_t gl_watersides;
cvar_t gl_widescreen_yfov;
cvar_t gl_wireframe;
cvar_t gl_ztrick;
cvar_t r_drawentities;
cvar_t r_mirroralpha;
cvar_t r_norefresh;
cvar_t r_speeds;
cvar_t r_wateralpha;
static int cnttextures[] = {-1, -1, -1, -1};
static int gDecalSurfCount;
static GLuint g_fsWorldProgram[8];
static int isFogEnabled;
static GLenum oldtarget = kFirstTextureUnit;
static qboolean wasUsingShaders;

// The tables of the sky and the water, as gl_warp.cpp has them.
int c_sky;
int st_to_vec[6][3] = {{3, -1, 2}, {-3, 1, 2}, {1, 3, 2}, {-1, -3, 2}, {-2, -1, 3}, {2, -1, -3}};
int vec_to_st[6][3] = {{-2, 3, 1}, {2, 3, -1}, {1, 3, 2}, {-1, 3, -2}, {-2, -1, 3}, {-2, 1, -3}};
float skymins[2][6];
float skymaxs[2][6];
int skytexorder[6] = {0, 2, 1, 3, 4, 5};
vec3_t skyclip[6] = {{1, 1, 0}, {1, -1, 0}, {0, -1, 1}, {0, 1, 1}, {1, 0, 1}, {-1, 0, 1}};
constexpr int kNoSkyPalette = -1;
static int skyPaletteIndices[6] = {kNoSkyPalette, kNoSkyPalette, kNoSkyPalette, kNoSkyPalette, kNoSkyPalette,
    kNoSkyPalette};
// Calm water.
float turbsin[256];

namespace occlusion_views {

Settings settings;

} // namespace occlusion_views

namespace {

using occlusion_views::AddEvent;
using occlusion_views::settings;

std::vector<cl_entity_t*> seeThrough;
bool developerOverview = false;
bool drawsStandIn = false;
bool worldFails = false;
occlusion_views::Fog serverFog = occlusion_views::Fog::None;
cse::fog::Fog serverFogLine;
float nextFogDensity = 0.0f;
std::vector<occlusion_views::SpriteDraw> sprites;

struct AttachmentPoint {
    int owner = 0;
    int number = 0;
    std::array<float, 3> place = {};
};
AttachmentPoint attachmentPoint;

void Require(bool condition, const char* what) {
    if (!condition) {
        throw std::runtime_error(what);
    }
}

} // namespace

void CL_SetDevOverView(refdef_t*) {}
void DrawGLPolyScroll(msurface_t*, cl_entity_t*) {}
void DrawGLSolidPoly(glpoly_t*) {}
void DT_ClearRenderState() {}
void DT_SetTextureCoordinates(float, float) {}
void GL_PaletteSelect(int) {}
void R_AddDecalSurface(msurface_t*) {}
void R_AnimateLight() {}
void R_BlendLightmaps() {}
void R_CheckVariables() {}
void R_DrawDecals(qboolean) {}
void R_DrawSurfaceWireframe(glpoly_t*) {}
void R_ForceCVars(qboolean) {}
void R_LoadShaders() {}
void R_MarkLights(dlight_t*, int, mnode_t*, msurface_t*) {}
void R_MarkLeaves() {}
void R_MirrorChain(msurface_t*) {}
void R_RenderBrushPoly(msurface_t*) {}
void R_RenderDynamicLightmaps(msurface_t*) {}
void R_ReUploadLightmaps() {}
void R_SetFrustum() {}
void R_StoreEfrags(efrag_t**) {}
void R_UploadLightmap(int) {}
void R_UseProgram(GLuint) {}
void SmoothLight_UpdateModel(const model_t&) {}
void S_ExtraUpdate() {}
void V_CalcBlend() {}

extern void (APIENTRY* qglFogi)(GLenum, GLint);

void GL_DisableMultitexture();
void GL_EnableMultitexture();
void R_DrawSequentialPoly(msurface_t* surface, int face, qboolean cleanUpShaderState);
void R_SetRenderMode(cl_entity_t* entity);
void R_DrawBrushModel(cl_entity_t* entity);
void R_DrawEntitiesOnList();
void R_DrawSkyAndWater();
void R_DrawWorld();
void R_RotateForEntity(vec_t* origin, cl_entity_t* entity);

void Q_memset(void* memory, int value, int bytes) {
    std::memset(memory, value, static_cast<std::size_t>(bytes));
}

int DT_SetRenderState(int) {
    return 0;
}

float ScrollOffset(msurface_t*, cl_entity_t*) {
    return 0.0f;
}

mleaf_t* Mod_PointInLeaf(vec_t*, model_t*) {
    return nullptr;
}

qboolean R_CullBox(vec_t*, vec_t*) {
    return FALSE;
}

qboolean R_UsingShaders() {
    return FALSE;
}

texture_t* R_TextureAnimation(msurface_t* surface) {
    texture_t* texture = surface->texinfo->texture;
    return currententity->curstate.frame != 0.0f && texture->alternate_anims ? texture->alternate_anims : texture;
}

qboolean CL_IsDevOverviewMode() {
    return developerOverview ? TRUE : FALSE;
}

double Sys_FloatTime() {
    return 0.0;
}

float* R_GetAttachmentPoint(int entity, int attachment) {
    return entity == attachmentPoint.owner && attachment == attachmentPoint.number ? attachmentPoint.place.data() :
        nullptr;
}

void R_SetFogEnabled(qboolean enabled) {
    if (enabled) {
        qglEnable(GL_FOG);
    } else {
        qglDisable(GL_FOG);
    }
}

void R_SetFogMode(int mode) {
    qglFogi(GL_FOG_MODE, mode);
}

// The features. ----------------------------------------------------------------

bool AmbientOcclusion_Allowed() {
    return settings.allowed;
}

bool Bloom_Allowed() {
    return settings.bloomAllowed;
}

bool CL_HighEffectQuality() {
    return settings.highQuality;
}

const cse::fog::Fog* CL_CseFog() {
    return serverFog == occlusion_views::Fog::None ? nullptr : &serverFogLine;
}

bool VolumetricFog_InView() {
    return serverFog == occlusion_views::Fog::Matched || serverFog == occlusion_views::Fog::Free;
}

// The renderers in these tests have no grid.
const cse::volfog::VolumetricFogRenderer* VolumetricFog_Renderer() {
    return nullptr;
}

void VolumetricFog_BeginView() {
    if (VolumetricFog_InView()) {
        cse::render::SetBackendFogGrid(cse::render::FogGrid::Surface);
    }
}

void VolumetricFog_EndView() {
    if (VolumetricFog_InView()) {
        cse::render::SetBackendFogGrid(cse::render::FogGrid::None);
    }
}

void SmoothLight_UpdateWorld() {
    if (std::exchange(worldFails, false)) {
        throw std::runtime_error("the world fails");
    }
}

void SmoothLight_BeginView() {
    AddEvent("begin smooth colors");
    if (settings.smoothColors) {
        cse::render::SetBackendSmoothColor(cse::render::SmoothColor::Noise);
    }
}

void SmoothLight_EndView() {
    AddEvent("end smooth colors");
    if (settings.smoothColors) {
        cse::render::SetBackendSmoothColor(cse::render::SmoothColor::Off);
    }
}

void cse::nightvision::ApplyToView(int x, int y, int width, int height) {
    AddEvent(R_IsMainView() ? "night vision" : "no night vision");
    if (settings.nightVision) {
        settings.nightVision(x, y, width, height);
    }
}

bool cse::nightvision::IsOn() {
    return settings.wantsNightVision && R_IsMainView();
}

namespace cse {

// ambient_occlusion.cpp calls this in the place of DescribeWorldView, for the view that it is a part of.
bool DescribeTestView(const render::SceneExtent& scene, render::EffectView& view) {
    if (settings.strength >= 0.0f) {
        static_cast<occlusion::OcclusionFrame&>(view).strength = settings.strength;
    }
    return DescribeWorldView(scene, view);
}

} // namespace cse

void VGUI2_ResetCurrentTexture() {
}

// Every sprite of the tests has one picture.
mspriteframe_t* R_GetSpriteFrame(msprite_t* sprite, int) {
    return reinterpret_cast<mspriteframe_t*>(sprite);
}

#include "gl_draw.inc"
#include "r_triangle_sprite.inc"
#include "gl_warp.inc"
#include "gl_rsurf.inc"

// The map. ---------------------------------------------------------------------

namespace {

using Color = std::array<std::uint8_t, 4>;
using Corner = std::array<float, 3>;

// Of a wall, as its stone or paint.
constexpr int kTextureSize = 16;
constexpr float kTextureUnits = 64.0f;
constexpr int kLastPaletteByte = 12;

struct Texture {
    texture_t engine = {};
    std::string name;
    mtexinfo_t projection = {};
    std::array<byte, kLastPaletteByte + 1> palette = {};
};

struct Box {
    Corner mins;
    Corner maxs;
};

struct Model {
    std::string name;
    model_t engine = {};
};

struct Map {
    std::map<std::string, std::unique_ptr<Texture>> textures;
    std::vector<std::unique_ptr<mplane_t>> planes;
    std::vector<std::unique_ptr<glpoly_t>> polygons;
    std::vector<std::string> surfaceNames;
    std::vector<msurface_t> surfaces;
    std::vector<msurface_t*> marked;
    std::map<std::string, std::unique_ptr<Model>> models;
    std::map<std::string, std::unique_ptr<cl_entity_t>> entities;
    model_t world = {};
    mnode_t root = {};
    mleaf_t open = {};
    mleaf_t solid = {};
    cl_entity_t worldEntity = {};
    // Only a map with lamps has these.
    std::vector<texture_t*> textureList;
    std::vector<dmodel_t> parts;
    std::string entityText;
};
std::unique_ptr<Map> map;

// A pattern, so that a picture shows where each texel is.
int CreateTexture(const Color& color, bool holes = false) {
    std::vector<std::uint8_t> texels;
    for (int texel = 0; texel < kTextureSize * kTextureSize; ++texel) {
        constexpr int kCheck = 4;
        const bool light = (texel % kTextureSize / kCheck + texel / kTextureSize / kCheck) % 2 == 0;
        for (int channel = 0; channel < 3; ++channel) {
            texels.push_back(static_cast<std::uint8_t>(light ? color[channel] : color[channel] * 3 / 4));
        }
        texels.push_back(holes && !light ? 0 : color[3]);
    }
    GLuint name = 0;
    qglGenTextures(1, &name);
    qglBindTexture(GL_TEXTURE_2D, name);
    qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kTextureSize, kTextureSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    return static_cast<int>(name);
}

Texture& AddTexture(const std::string& name, const Color& color, bool holes = false) {
    std::unique_ptr<Texture>& texture = map->textures[name];
    texture = std::make_unique<Texture>();
    texture->name = name;
    texture->engine.gl_texturenum = CreateTexture(color, holes);
    texture->engine.pPal = texture->palette.data();
    // Water takes the color of a view under it from here.
    constexpr int kFirstPaletteByte = 9;
    for (int index = kFirstPaletteByte; index <= kLastPaletteByte; ++index) {
        texture->palette[index] = color[index - kFirstPaletteByte];
    }
    texture->projection.texture = &texture->engine;
    return *texture;
}

void AddSurface(const std::string& name, Texture& texture, int flags, const std::array<Corner, 4>& corners,
    int axis, float side) {
    auto plane = std::make_unique<mplane_t>();
    *plane = {};
    plane->normal[axis] = side;
    plane->dist = corners[0][axis] * side;
    // The engine knows only planes that look along an axis in its fast tests.
    plane->type = static_cast<byte>(axis == 2 && side > 0.0f ? PLANE_Z : PLANE_ANYZ);
    auto polygon = std::make_unique<glpoly_t>();
    *polygon = {};
    polygon->numverts = static_cast<int>(corners.size());
    for (std::size_t index = 0; index < corners.size(); ++index) {
        float* vertex = polygon->verts[index];
        std::copy(corners[index].begin(), corners[index].end(), vertex);
        vertex[3] = corners[index][axis == 0 ? 1 : 0] / kTextureUnits;
        vertex[4] = corners[index][axis == 2 ? 1 : 2] / kTextureUnits;
        vertex[5] = index == 1 || index == 2 ? 1.0f : 0.0f;
        vertex[6] = index >= 2 ? 1.0f : 0.0f;
    }
    msurface_t surface = {};
    surface.plane = plane.get();
    surface.polys = polygon.get();
    surface.texinfo = &texture.projection;
    surface.flags = flags;
    map->planes.push_back(std::move(plane));
    map->polygons.push_back(std::move(polygon));
    map->surfaceNames.push_back(name);
    map->surfaces.push_back(surface);
}

// The four corners of a side of a box.
std::array<Corner, 4> SideOf(const Box& box, int axis, bool upper) {
    const int first = axis == 0 ? 1 : 0;
    const int second = axis == 2 ? 1 : 2;
    std::array<Corner, 4> corners;
    for (int index = 0; index < 4; ++index) {
        corners[index][axis] = upper ? box.maxs[axis] : box.mins[axis];
        corners[index][first] = index == 1 || index == 2 ? box.maxs[first] : box.mins[first];
        corners[index][second] = index >= 2 ? box.maxs[second] : box.mins[second];
    }
    return corners;
}

void AddBox(const std::string& name, Texture& texture, int flags, const Box& box) {
    for (int axis = 0; axis < 3; ++axis) {
        for (const bool upper : {false, true}) {
            AddSurface(name, texture, flags, SideOf(box, axis, upper), axis, upper ? 1.0f : -1.0f);
        }
    }
}

void AddBrushModel(const std::string& name, Texture& texture, int flags, const Box& box) {
    auto model = std::make_unique<Model>();
    model->name = name;
    model->engine.type = mod_brush;
    model->engine.firstmodelsurface = static_cast<int>(map->surfaces.size());
    AddBox(name, texture, flags, box);
    model->engine.nummodelsurfaces = static_cast<int>(map->surfaces.size()) - model->engine.firstmodelsurface;
    std::copy(box.mins.begin(), box.mins.end(), model->engine.mins);
    std::copy(box.maxs.begin(), box.maxs.end(), model->engine.maxs);
    map->models[name] = std::move(model);
}

void AddOtherModel(const std::string& name, modtype_t type) {
    auto model = std::make_unique<Model>();
    model->name = name;
    model->engine.type = type;
    map->models[name] = std::move(model);
}

constexpr char kLampTexture[] = "+0~lamp";
constexpr float kHalfLamp = 12.0f;
const Corner kGlowPlace = {120.0f, 185.0f, 75.0f};

// Lit by the brightest light that a map can have.
void AddLight(msurface_t& surface) {
    constexpr int kExtent = 32;
    constexpr int kPlaces = (kExtent / 16 + 1) * (kExtent / 16 + 1);
    static std::array<color24, kPlaces> white;
    white.fill({255, 255, 255});
    std::fill(std::begin(surface.extents), std::end(surface.extents), static_cast<short>(kExtent));
    std::fill(std::begin(surface.styles), std::end(surface.styles), static_cast<byte>(255));
    surface.styles[0] = 0;
    surface.samples = white.data();
}

// As the engine builds the polygons of a map, with the corners in clockwise order for who sees the bright side.
void AddLampSurface(const std::string& name, const Box& box, int axis, bool upper) {
    std::array<Corner, 4> corners = SideOf(box, axis, upper);
    // SideOf counts them the other way around the axes x and z, seen from their upper end.
    constexpr int kSideways = 1;
    if (upper != (axis == kSideways)) {
        std::reverse(corners.begin(), corners.end());
    }
    AddSurface(name, *map->textures.at(kLampTexture), 0, corners, axis, upper ? 1.0f : -1.0f);
    AddLight(map->surfaces.back());
}

void AddLampModel(const std::string& name) {
    auto model = std::make_unique<Model>();
    model->name = name;
    model->engine.type = mod_brush;
    model->engine.firstmodelsurface = static_cast<int>(map->surfaces.size());
    const Box box = {{-kHalfLamp, -kHalfLamp, -kHalfLamp}, {kHalfLamp, kHalfLamp, kHalfLamp}};
    for (int axis = 0; axis < 3; ++axis) {
        for (const bool upper : {false, true}) {
            AddLampSurface(name, box, axis, upper);
        }
    }
    model->engine.nummodelsurfaces = static_cast<int>(map->surfaces.size()) - model->engine.firstmodelsurface;
    model->engine.radius = 2.0f * kHalfLamp;
    map->models[name] = std::move(model);
}

void AddLampTexture(const std::string& name, const Color& color) {
    Texture& texture = AddTexture(name, color);
    std::copy(name.begin(), name.end(), texture.engine.name);
    texture.engine.width = kTextureSize;
    texture.engine.height = kTextureSize;
    // As gl_model.cpp does while it loads a map.
    const std::array<std::uint8_t, kTextureSize * kTextureSize> texels = {};
    std::array<std::uint8_t, cse::bloom::kPaletteColors * 3> colors = {};
    std::copy(color.begin(), color.end() - 1, colors.begin());
    cse::bloom::RememberTexture(texture.engine, texels.data(), colors.data());
}

void AddLampTextures() {
    cse::bloom::ForgetTextures();
    AddLampTexture(kLampTexture, {255, 250, 240, 255});
    AddLampTexture("+a~lamp", {60, 60, 60, 255});
    map->textures.at(kLampTexture)->engine.alternate_anims = &map->textures.at("+a~lamp")->engine;
}

// What the map file says about the lamps.
void DescribeLamps(int worldSurfaces) {
    for (const auto& [name, texture] : map->textures) {
        map->textureList.push_back(&texture->engine);
    }
    dmodel_t part = {};
    part.numfaces = worldSurfaces;
    map->parts.push_back(part);
    map->entityText = "{\n\"classname\" \"worldspawn\"\n}\n";
    for (const auto& [name, keys] : {std::pair{"lantern", "\"func_wall\""},
            {"shade", "\"func_illusionary\" \"rendermode\" \"2\" \"renderamt\" \"255\""}}) {
        const model_t& model = map->models.at(name)->engine;
        part.firstface = model.firstmodelsurface;
        part.numfaces = model.nummodelsurfaces;
        map->entityText += "{ \"model\" \"*" + std::to_string(map->parts.size()) + "\" \"classname\" " + keys + " }\n";
        map->parts.push_back(part);
    }
    map->entityText += "{ \"classname\" \"env_glow\" \"model\" \"sprites/glow01.spr\" \"rendermode\" \"5\" "
        "\"renderamt\" \"255\" \"origin\" \"" + std::to_string(kGlowPlace[0]) + " " +
        std::to_string(kGlowPlace[1]) + " " + std::to_string(kGlowPlace[2]) + "\" }\n";
    map->world.textures = map->textureList.data();
    map->world.numtextures = static_cast<int>(map->textureList.size());
    map->world.submodels = map->parts.data();
    map->world.numsubmodels = static_cast<int>(map->parts.size());
    map->world.numsurfaces = static_cast<int>(map->surfaces.size());
    map->world.nummodelsurfaces = worldSurfaces;
    map->world.entities = map->entityText.data();
}

constexpr int kPlayerIndex = 1;

cl_entity_t& AddEntity(const std::string& name, int index, int mode = kRenderNormal) {
    auto entity = std::make_unique<cl_entity_t>();
    *entity = {};
    entity->index = index;
    entity->model = &map->models.at(name)->engine;
    entity->curstate.rendermode = mode;
    entity->curstate.scale = 1.0f;
    return *(map->entities[name] = std::move(entity));
}

const std::string& NameOfEntity(const cl_entity_t* entity) {
    for (const auto& [name, candidate] : map->entities) {
        if (candidate.get() == entity) {
            return name;
        }
    }
    throw std::runtime_error("the view shows an entity that it has not");
}

// Colors of what comes after the shade. The other ones differ in every texel.
Color LateColor(const Color& color) {
    constexpr std::uint8_t kOther = 128;
    Color result = color;
    if (settings.otherColors) {
        for (int channel = 0; channel < 3; ++channel) {
            result[channel] = static_cast<std::uint8_t>(result[channel] ^ kOther);
        }
    }
    return result;
}

// Stands for a model or a sprite: a box in one color.
void DrawBox(const Box& box, const Color& color) {
    GL_DisableMultitexture();
    drawsStandIn = true;
    qglDisable(GL_TEXTURE_2D);
    qglColor4ub(color[0], color[1], color[2], color[3]);
    qglBegin(GL_QUADS);
    for (int axis = 0; axis < 3; ++axis) {
        for (const bool upper : {false, true}) {
            for (const Corner& corner : SideOf(box, axis, upper)) {
                qglVertex3fv(corner.data());
            }
        }
    }
    qglEnd();
    qglEnable(GL_TEXTURE_2D);
    drawsStandIn = false;
}

const std::map<std::string, Box> kPlaces = {
    {"player", {{40, 100, 0}, {72, 132, 72}}},
    {"carried weapon", {{30, 105, 40}, {80, 110, 46}}},
    {"sprite", {{150, -20, 60}, {151, 10, 90}}},
    {"glow", {{120, 170, 60}, {121, 200, 90}}},
};

void DrawStandIn(const std::string& name, const Color& color) {
    AddEvent(name);
    DrawBox(kPlaces.at(name), color);
}

int DrawStudioModel(int flags) {
    const std::string& name = NameOfEntity(currententity);
    if ((flags & STUDIO_RENDER) == 0) {
        AddEvent("bones of " + name);
        return 1;
    }
    DrawStandIn(name, LateColor({120, 90, 60, 255}));
    return 1;
}

int DrawStudioPlayer(int flags, entity_state_t* state) {
    Require(state == &cl.frames[cl.parsecount & CL_UPDATE_MASK].playerstate[currententity->index - 1],
        "a player is drawn with its own state");
    return DrawStudioModel(flags);
}

r_studio_interface_t studio = {STUDIO_INTERFACE_VERSION, DrawStudioModel, DrawStudioPlayer};

} // namespace

r_studio_interface_t* pStudioAPI = &studio;

// The draws of a view that are not under test. ----------------------------------

void AddTEntity(cl_entity_t* entity) {
    AddEvent("remember " + NameOfEntity(entity));
    seeThrough.push_back(entity);
}

void R_DrawSpriteModel(cl_entity_t* entity) {
    Require(entity == currententity, "a sprite is the current entity");
    sprites.push_back({NameOfEntity(entity), {r_entorigin[0], r_entorigin[1], r_entorigin[2]}, r_blend});
    DrawStandIn(NameOfEntity(entity), LateColor({200, 200, 60, 255}));
}

void R_DrawTEntitiesOnList(qboolean) {
    AddEvent("see-through things");
    for (cl_entity_t* entity : seeThrough) {
        currententity = entity;
        if (entity->model->type == mod_brush) {
            constexpr float kGlassStrength = 0.4f;
            r_blend = entity->curstate.rendermode == kRenderTransTexture ? kGlassStrength : 1.0f;
            R_DrawBrushModel(entity);
        } else {
            qglBlendFunc(GL_ONE, GL_ONE);
            qglEnable(GL_BLEND);
            qglDepthMask(GL_FALSE);
            DrawStandIn(NameOfEntity(entity), {40, 40, 10, 255});
            qglDepthMask(GL_TRUE);
            qglDisable(GL_BLEND);
        }
    }
    seeThrough.clear();
    if (settings.smoke) {
        settings.smoke();
    }
    // Leftovers of a view must not reach the next one.
    constexpr float kLeftStrength = 0.25f;
    r_blend = kLeftStrength;
    // The library decides here about the fog of the next view.
    g_bUserFogOn = nextFogDensity > 0.0f ? TRUE : FALSE;
    flFogDensity = nextFogDensity;
}

void ClientDLL_DrawNormalTriangles() {
    AddEvent("triangles");
}

void R_RenderDlights() {
    AddEvent("lights");
}

void R_DrawParticles() {
    AddEvent("particles");
}

void R_PreDrawViewModel() {
}

void R_DrawViewModel() {
    AddEvent("weapon");
    constexpr double kWeaponDepth = 0.3;
    qglDepthRange(gldepthmin, gldepthmin + kWeaponDepth * (gldepthmax - gldepthmin));
    Corner center;
    for (int axis = 0; axis < 3; ++axis) {
        center[axis] = r_origin[axis] + vpn[axis] * 20.0f + vright[axis] * 8.0f - vup[axis] * 8.0f;
    }
    const Color color = LateColor({70, 80, 90, 255});
    DrawBox({{center[0] - 3, center[1] - 3, center[2] - 3}, {center[0] + 3, center[1] + 3, center[2] + 3}}, color);
    qglDepthRange(gldepthmin, gldepthmax);
}

void R_PolyBlend() {
    AddEvent("blend");
}

#include "r_triangle.inc"
#include "gl_rmain.inc"

// The controls. ----------------------------------------------------------------

namespace occlusion_views {
namespace {

std::vector<std::string> events;

constexpr Box kRoom = {{-256, -256, 0}, {256, 256, 192}};
constexpr Color kStone = {150, 140, 130, 255};
constexpr Color kWood = {140, 100, 60, 255};
constexpr Color kWorldWater = {30, 60, 120, 200};
constexpr Color kPoolWater = {20, 110, 60, 90};

void AddWorld(bool hasLamps) {
    Texture& stone = AddTexture("stone", kStone);
    for (int axis = 0; axis < 3; ++axis) {
        for (const bool upper : {false, true}) {
            if (axis == 2 && upper) {
                continue;
            }
            AddSurface("wall", stone, 0, SideOf(kRoom, axis, upper), axis, upper ? -1.0f : 1.0f);
        }
    }
    AddBox("wall", stone, 0, {{90, 40, 0}, {150, 100, 60}});
    if (hasLamps) {
        // On the wall that the view looks at.
        AddLampTextures();
        AddLampSurface("lamp", {{255, 0, 130}, {256, 32, 162}}, 0, false);
    }
    AddSurface("sky", AddTexture("sky", kStone), SURF_DRAWSKY, SideOf(kRoom, 2, true), 2, -1.0f);
    AddSurface("water", AddTexture("water", LateColor(kWorldWater)), SURF_DRAWTURB,
        SideOf({{-60, -220, 0}, {80, -90, 6}}, 2, true), 2, 1.0f);
}

void LinkWorld() {
    const int worldSurfaces = map->models.at("door")->engine.firstmodelsurface;
    for (int index = 0; index < worldSurfaces; ++index) {
        map->marked.push_back(&map->surfaces[index]);
    }
    map->solid.contents = CONTENTS_SOLID;
    map->open.contents = CONTENTS_EMPTY;
    map->open.visframe = r_visframecount;
    map->open.firstmarksurface = map->marked.data();
    map->open.nummarksurfaces = worldSurfaces;
    // Everybody is on the front side of this plane, so every surface counts as seen from the front.
    static mplane_t split = {{1.0f, 0.0f, 0.0f}, -10000.0f, PLANE_X};
    map->root.visframe = r_visframecount;
    map->root.plane = &split;
    map->root.children[0] = reinterpret_cast<mnode_t*>(&map->open);
    map->root.children[1] = reinterpret_cast<mnode_t*>(&map->solid);
    map->root.numsurfaces = static_cast<unsigned short>(worldSurfaces);
    map->world.type = mod_brush;
    map->world.surfaces = map->surfaces.data();
    map->world.nodes = &map->root;
    for (auto& [name, model] : map->models) {
        model->engine.surfaces = map->surfaces.data();
        model->engine.nodes = &map->root;
    }
    map->worldEntity.model = &map->world;
    // The height of the waves.
    map->worldEntity.curstate.scale = 0.0f;
    cl_entities = &map->worldEntity;
    cl.worldmodel = &map->world;
    r_worldentity.model = &map->world;
}

} // namespace

void SetUp(int width, int height, bool hasLamps) {
    glwidth = width;
    glheight = height;
    r_refdef = {};
    r_refdef.vrect.width = width;
    r_refdef.vrect.height = height;
    scr_fov_value = 90.0f;
    movevars.zmax = 4096.0f;
    cl.maxclients = 1;
    gl_clear.value = 1.0f;
    gl_alphamin.value = 0.25f;
    gl_envmapsize.value = 128.0f;
    gDevOverview.zoom = 1.0f;
    gDevOverview.z_min = -4096.0f;
    gDevOverview.z_max = 4096.0f;
    gl_ztrick.value = 0.0f;
    r_drawentities.value = 1.0f;
    r_mirroralpha.value = 1.0f;
    r_wateralpha.value = 1.0f;
    cshift_water = {{1, 2, 3}, 4};
    gWaterColor = {};
    std::fill(std::begin(cnttextures), std::end(cnttextures), -1);
    currenttexture = -1;
    mtexenabled = FALSE;
    oldtarget = kFirstTextureUnit;
    qglEnable(GL_TEXTURE_2D);

    // As the engine does before a new map: the backend finds the shape of a surface by its address.
    cse::render::ClearBackendSurfaceMeshes();
    map = std::make_unique<Map>();
    for (std::size_t value = 0; value < std::size(texgammatable); ++value) {
        texgammatable[value] = static_cast<byte>(value);
    }
    AddWorld(hasLamps);
    AddBrushModel("door", AddTexture("door", kWood), 0, {{180, -100, 0}, {200, -30, 110}});
    AddBrushModel("crate", AddTexture("crate", kWood), 0, {{100, -90, 0}, {140, -50, 40}});
    AddBrushModel("pool", AddTexture("pool", kPoolWater), SURF_DRAWTURB, {{-40, 140, -10}, {30, 220, 8}});
    AddBrushModel("fence", AddTexture("fence", LateColor(kWood), true), 0, {{60, -40, 0}, {62, 30, 50}});
    AddBrushModel("glass", AddTexture("glass", kWorldWater), 0, {{20, 20, 0}, {22, 80, 80}});
    AddOtherModel("player", mod_studio);
    AddOtherModel("carried weapon", mod_studio);
    AddOtherModel("sprite", mod_sprite);
    AddOtherModel("glow", mod_sprite);
    if (hasLamps) {
        AddLampModel("lantern");
        AddLampModel("shade");
        DescribeLamps(map->models.at("door")->engine.firstmodelsurface);
    }
    LinkWorld();

    int index = kPlayerIndex;
    AddEntity("player", index).player = TRUE;
    cl_entity_t& weapon = AddEntity("carried weapon", ++index);
    weapon.curstate.movetype = MOVETYPE_FOLLOW;
    weapon.curstate.aiment = kPlayerIndex;
    AddEntity("door", ++index);
    AddEntity("crate", ++index);
    AddEntity("pool", ++index).curstate.scale = 0.0f;
    AddEntity("sprite", ++index);
    AddEntity("fence", ++index, kRenderTransAlpha);
    AddEntity("glass", ++index, kRenderTransTexture);
    AddEntity("glow", ++index, kRenderTransAdd);
    if (hasLamps) {
        AddEntity("lantern", ++index);
        AddEntity("shade", ++index, kRenderTransTexture);
        PlaceEntity("lantern", {100, 150, 120}, {0, 0, 0});
        PlaceEntity("shade", {150, -60, 130}, {0, 0, 0});
        PlaceEntity("glow", kGlowPlace, {0, 0, 0});
        constexpr int kMostAmount = 255;
        SetStrengthOf("shade", kMostAmount);
        SetStrengthOf("glow", kMostAmount);
    }
    for (int face = 0; face < static_cast<int>(std::size(gSkyTexNumber)); ++face) {
        gSkyTexNumber[face] = CreateTexture(LateColor({90, 130, static_cast<std::uint8_t>(180 + face * 10), 255}));
    }
    lightmap_textures[0] = CreateTexture({230, 230, 230, 255});
    SetThings({});
    attachmentPoint = {};
    sprites.clear();
    SetServerFog(Fog::None);
    SetGameFog(0.0f);
    g_bUserFogOn = FALSE;
    flFogDensity = 0.0f;
    qglDisable(GL_FOG);
    SetWaterLevel(0);
    SetEye({-190, -150, 110}, {14, 32, 0});
    events.clear();
}

void SetThings(const Things& things) {
    cl_numvisedicts = 0;
    for (const std::string& name : things.names) {
        cl_visedicts[cl_numvisedicts++] = map->entities.at(name).get();
    }
}

void PlaceSprite(const std::array<float, 3>& origin, int owner, int point) {
    cl_entity_t& sprite = *map->entities.at("sprite");
    std::copy(origin.begin(), origin.end(), sprite.origin);
    sprite.curstate.skin = static_cast<short>(owner);
    sprite.curstate.body = point;
}

void PlaceEntity(const std::string& name, const std::array<float, 3>& origin, const std::array<float, 3>& angles) {
    cl_entity_t& entity = *map->entities.at(name);
    std::copy(origin.begin(), origin.end(), entity.origin);
    std::copy(angles.begin(), angles.end(), entity.angles);
}

void MoveEntity(const std::string& name, const std::array<float, 3>& from, const std::array<float, 3>& to) {
    constexpr float kBetweenUpdates = 0.05f; // Seconds
    constexpr double kShare = 0.8;           // Of that time since the last one.
    PlaceEntity(name, to, {0, 0, 0});
    cl_entity_t& entity = *map->entities.at(name);
    entity.curstate.movetype = MOVETYPE_PUSH;
    entity.curstate.animtime = static_cast<float>(cl.time - kBetweenUpdates * kShare);
    entity.latched.prevanimtime = entity.curstate.animtime - kBetweenUpdates;
    std::copy(from.begin(), from.end(), entity.latched.prevorigin);
}

void SetStrengthOf(const std::string& name, int amount, const std::array<int, 3>& color) {
    entity_state_t& state = map->entities.at(name)->curstate;
    state.renderamt = amount;
    state.rendercolor = {static_cast<byte>(color[0]), static_cast<byte>(color[1]), static_cast<byte>(color[2])};
}

void SwitchOff(const std::string& name, bool off) {
    map->entities.at(name)->curstate.frame = off ? 1.0f : 0.0f;
}

void SetAttachmentPoint(int owner, int point, const std::array<float, 3>& place) {
    attachmentPoint = {owner, point, place};
}

void DrawTriangle() {
    qglBegin(GL_TRIANGLES);
    qglVertex3f(0, 0, 0);
    qglVertex3f(1, 0, 0);
    qglVertex3f(0, 1, 0);
    qglEnd();
}

void ChooseSprite(const char* name) {
    static mspriteframe_t picture;
    static model_t model;
    model = {};
    model.type = mod_sprite;
    model.cache.data = &picture;
    std::snprintf(model.name, sizeof(model.name), "%s", name);
    Require(R_TriangleSpriteTexture(&model, 0), "the engine takes the sprite");
}

std::vector<SpriteDraw> TakeSprites() {
    return std::exchange(sprites, {});
}

void SetServerFog(Fog fog) {
    serverFog = fog;
    serverFogLine = {};
    serverFogLine.kind = fog == Fog::Free ? cse::fog::Kind::Free : cse::fog::Kind::Matched;
}

void SetGameFog(float density) {
    nextFogDensity = density;
    const float color[] = {0.6f, 0.65f, 0.7f, 1.0f};
    std::copy(std::begin(color), std::end(color), flFinalFogColor);
}

void SetWaterLevel(int level) {
    cl.waterlevel = level;
}

void ShowWorldWater(bool shown) {
    // The view does not show the back of a surface.
    for (std::size_t index = 0; index < map->surfaces.size(); ++index) {
        if (map->surfaceNames[index] == "water") {
            map->surfaces[index].flags = SURF_DRAWTURB | (shown ? 0 : SURF_PLANEBACK);
        }
    }
}

void SetDrawEntities(bool on) {
    r_drawentities.value = on ? 1.0f : 0.0f;
}

void SetDepthTrick(bool on) {
    gl_ztrick.value = on ? 1.0f : 0.0f;
}

void FailNextWorld() {
    worldFails = true;
}

void SetEye(const std::array<float, 3>& eye, const std::array<float, 3>& angles) {
    std::copy(eye.begin(), eye.end(), r_refdef.vieworg);
    std::copy(angles.begin(), angles.end(), r_refdef.viewangles);
}

void DrawView(ViewKind kind) {
    if (kind != ViewKind::Inset) {
        ++host_framecount;
    }
    envmap = kind == ViewKind::EnvironmentMap ? TRUE : FALSE;
    developerOverview = kind == ViewKind::DeveloperOverview;
    r_refdef.onlyClientDraws = kind == ViewKind::OnlyClientDraws ? TRUE : FALSE;
    const int width = glwidth;
    const int height = glheight;
    // Of the callers, only V_RenderView marks a view.
    if (kind != ViewKind::EnvironmentMap) {
        R_SetMainView(kind != ViewKind::Inset);
    }
    R_RenderView();
    R_SetMainView(false);
    envmap = FALSE;
    glwidth = width;
    glheight = height;
}

std::array<int, 4> WaterShift() {
    return {cshift_water.destcolor[0], cshift_water.destcolor[1], cshift_water.destcolor[2], cshift_water.percent};
}

std::array<int, 3> WaterColor() {
    return {static_cast<int>(gWaterColor.r), static_cast<int>(gWaterColor.g), static_cast<int>(gWaterColor.b)};
}

void AddEvent(const std::string& event) {
    if (events.empty() || events.back() != event) {
        events.push_back(event);
    }
}

std::vector<std::string> TakeEvents() {
    return std::exchange(events, {});
}

std::string NameOfTexture() {
    if (drawsStandIn || !map) {
        return {};
    }
    if (std::find(std::begin(gSkyTexNumber), std::end(gSkyTexNumber), currenttexture) != std::end(gSkyTexNumber)) {
        return "sky";
    }
    for (const char* name : {"water", "pool", "glass"}) {
        if (map->textures.at(name)->engine.gl_texturenum == currenttexture) {
            return name;
        }
    }
    // The other lamps are drawn as surfaces.
    const auto lamp = map->textures.find(kLampTexture);
    if (lamp != map->textures.end() && lamp->second->engine.gl_texturenum == currenttexture) {
        return "shade";
    }
    return {};
}

std::string NameOfSurface(const void* polygon) {
    for (std::size_t index = 0; index < map->surfaces.size(); ++index) {
        if (map->surfaces[index].polys == polygon) {
            return map->surfaceNames[index];
        }
    }
    throw std::runtime_error("the view shows a surface that the map has not");
}

} // namespace occlusion_views
