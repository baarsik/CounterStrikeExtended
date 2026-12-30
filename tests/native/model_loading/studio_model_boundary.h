#pragma once
// Everything the studio renderer and loader need from the rest of the engine. Included after both of them.

struct LoaderError {};

constexpr int kSlots = 4;
#if defined(CSE_DEDICATED_ENGINE)
static model_t slots[kSlots];
#else
model_t mod_known[MAX_KNOWN_MODELS];
static model_t (&slots)[MAX_KNOWN_MODELS] = mod_known;
#endif

static std::map<std::string, std::vector<unsigned char>> files;
static int warnings;
static int repairs;
static std::string lastMessage;

static int Identity(int value) {
    return value;
}

int (*LittleLong)(int) = Identity;
byte texgammatable[256];
globalvars_t gGlobalVariables;
decltype(g_engdstAddrs) g_engdstAddrs{};
int g_bIsCStrike;
int g_bIsCZero;
int g_bIsTerrorStrike;
client_state_t cl;
static cl_entity_t sceneEntities[2];
cl_entity_t* currententity = &sceneEntities[1];
cvar_t sv_clienttrace = {const_cast<char*>("sv_clienttrace"), const_cast<char*>("1"), 0, 1.0f, nullptr};

void Sys_Error(const char*, ...) {
    throw LoaderError();
}

static void IgnoreAngleVectors(const float**, float**, float**, float**) {}

static void Record(const char* format, va_list arguments) {
    char text[512];
    std::vsnprintf(text, sizeof(text), format, arguments);
    lastMessage = text;
}

void Con_Printf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    Record(format, arguments);
    va_end(arguments);
    ++warnings;
}

void Con_DPrintf(const char* format, ...) {
    if (std::strstr(format, "ignored")) {
        va_list arguments;
        va_start(arguments, format);
        Record(format, arguments);
        va_end(arguments);
        repairs = 1;
    }
}

byte* COM_LoadFileForMe(char* name, int* length) {
    const auto file = files.find(name);
    if (file == files.end()) {
        return nullptr;
    }
    const std::size_t bytes = file->second.size();
    auto* data = static_cast<byte*>(std::malloc(bytes + 1));
    std::memcpy(data, file->second.data(), bytes);
    data[bytes] = 0;
    if (length) {
        *length = static_cast<int>(bytes);
    }
    return data;
}

void COM_LoadCacheFile(char* name, cache_user_t* user) {
    constexpr std::size_t kCachedFilePadding = 4;
    const auto file = files.find(name);
    if (file != files.end()) {
        user->data = std::calloc(1, file->second.size() + kCachedFilePadding);
        std::memcpy(user->data, file->second.data(), file->second.size());
    }
}

void COM_FreeFile(void* data) {
    std::free(data);
}

void* Cache_Alloc(cache_user_t* user, int bytes, const char*) {
    return user->data = std::malloc(static_cast<std::size_t>(bytes));
}

void* Cache_Check(cache_user_t* user) {
    return user->data;
}

void Cache_Free(cache_user_t* user) {
    assert(user->data);
    std::free(user->data);
    user->data = nullptr;
}

void* Mem_Calloc(int count, std::size_t size) {
    return std::calloc(static_cast<std::size_t>(count), size);
}

void Mem_Free(void* data) {
    std::free(data);
}

void* Mod_Extradata(model_t* source) {
    return source ? source->cache.data : nullptr;
}

model_t* Mod_ForName(const char* name, qboolean crash, qboolean) {
    const auto file = files.find(name);
    if (file == files.end()) {
        if (crash) {
            throw LoaderError();
        }
        return nullptr;
    }
    model_t* companion = &slots[kSlots - 1];
    if (!companion->cache.data) {
        std::vector<unsigned char> input = file->second;
        std::snprintf(companion->name, sizeof(companion->name), "%s", name);
        Mod_LoadStudioModel(companion, input.data(), static_cast<int>(input.size()));
    }
    return companion;
}

FileHandle_t FS_Open(const char*, const char*) {
    return FileHandle_t();
}

void FS_Close(FileHandle_t) {}

void* FS_GetReadBuffer(FileHandle_t, int*) {
    return nullptr;
}

void FS_ReleaseReadBuffer(FileHandle_t, void*) {}

cvar_t* Cvar_FindVar(const char*) {
    return nullptr;
}

sfx_t* S_PrecacheSound(char*) {
    return nullptr;
}

hull_t* SV_HullForEntity(edict_t*, const float*, const float*, float*) {
    return nullptr;
}

model_t* SV_ModelForIndex(int index) {
    return index >= 0 && index < kSlots ? &slots[index] : nullptr;
}

// The bytes of a loaded model that differ from the file: none, except for the numbers of uploaded textures.
static bool SameModel(const std::vector<unsigned char>& file, const model_t& loaded) {
    std::vector<unsigned char> expected = file;
    studiohdr_t header;
    std::memcpy(&header, expected.data(), sizeof(header));
    const auto* data = static_cast<const byte*>(loaded.cache.data);
    for (int i = 0; header.textureindex != 0 && i < header.numtextures; ++i) {
        const std::size_t offset = header.textureindex + i * sizeof(mstudiotexture_t) +
            offsetof(mstudiotexture_t, index);
        std::memcpy(expected.data() + offset, data + offset, sizeof(int));
    }
    const int retained = header.textureindex != 0 ? header.texturedataindex : header.length;
    return std::memcmp(expected.data(), data, static_cast<std::size_t>(retained)) == 0;
}

static void AssertSameModel(const std::vector<unsigned char>& file, const model_t& loaded) {
    assert(SameModel(file, loaded));
}

#if defined(CSE_DEDICATED_ENGINE)

int r_pixbytes = 1;

static void ResetBoundary() {}
static void InitializeBoundary() {
    g_engdstAddrs.pfnAngleVectors = IgnoreAngleVectors;
    SV_InitStudioHull();
}
static void ExerciseClientSequence(model_t*, int) {}
static void ExerciseClientBodies(model_t*) {}

#else

template<class Result, class... Arguments>
static Result NoOperation(Arguments...) {
    return Result();
}

#define STUDIO_GL_FUNCTION(name) decltype(name) name = NoOperation
STUDIO_GL_FUNCTION(qglAlphaFunc);
STUDIO_GL_FUNCTION(qglBegin);
STUDIO_GL_FUNCTION(qglBlendFunc);
STUDIO_GL_FUNCTION(qglColor4f);
STUDIO_GL_FUNCTION(qglColorPointer);
STUDIO_GL_FUNCTION(qglCullFace);
STUDIO_GL_FUNCTION(qglDepthFunc);
STUDIO_GL_FUNCTION(qglDepthMask);
STUDIO_GL_FUNCTION(qglDisable);
STUDIO_GL_FUNCTION(qglDisableClientState);
STUDIO_GL_FUNCTION(qglDrawElements);
STUDIO_GL_FUNCTION(qglEnable);
STUDIO_GL_FUNCTION(qglEnableClientState);
STUDIO_GL_FUNCTION(qglEnd);
STUDIO_GL_FUNCTION(qglFogfv);
STUDIO_GL_FUNCTION(qglGetFloatv);
STUDIO_GL_FUNCTION(qglGetIntegerv);
STUDIO_GL_FUNCTION(qglGetString);
STUDIO_GL_FUNCTION(qglHint);
STUDIO_GL_FUNCTION(qglIsEnabled);
STUDIO_GL_FUNCTION(qglPopClientAttrib);
STUDIO_GL_FUNCTION(qglPopMatrix);
STUDIO_GL_FUNCTION(qglPushClientAttrib);
STUDIO_GL_FUNCTION(qglPushMatrix);
STUDIO_GL_FUNCTION(qglShadeModel);
STUDIO_GL_FUNCTION(qglTexCoord2f);
STUDIO_GL_FUNCTION(qglTexCoordPointer);
STUDIO_GL_FUNCTION(qglTexEnvf);
STUDIO_GL_FUNCTION(qglVertex3f);
STUDIO_GL_FUNCTION(qglVertex3fv);
STUDIO_GL_FUNCTION(qglVertexPointer);
#undef STUDIO_GL_FUNCTION

const cse::fog::Fog* CL_CseFog() {
    return nullptr;
}

int CL_UPDATE_MASK = 63;
dlight_t cl_dlights[MAX_DLIGHTS];
dlight_t cl_elights[MAX_ELIGHTS];
cl_entity_t* cl_entities = sceneEntities;
movevars_t movevars;
cvar_t ati_npatch;
cvar_t cl_gaitestimation;
cvar_t cl_himodels;
cvar_t developer;
cvar_t gl_affinemodels;
cvar_t gl_dither;
cvar_t gl_ztrick;
cvar_t r_drawentities;
cvar_t r_fullbright;
cvar_t r_glowshellfreq;
cvar_t r_shadows;
cvar_t r_studio_batch;
cvar_t v_direct;
qboolean atismoothing;
qboolean filterMode;
int c_alias_polys;
int gD3DMode;
int r_framecount;
model_t* cl_sprite_shell;
model_t* cl_sprite_white;
float filterBrightness;
float filterColorBlue;
float filterColorGreen;
float filterColorRed;
float gldepthmin;
float r_blend = 1.0f;
double host_frametime = 0.01;
int lightgammatable[1024];
int lineargammatable[1024];
int screengammatable[1024];
vec3_t lightspot;
vec3_t r_origin;
vec3_t shadevector;
vec3_t vpn;
vec3_t vright;
vec3_t vup;
decltype(tri) tri;

static int boundTexture;
static int meshesDrawn;

int SignbitsForPlane(mplane_t*) {
    return 0;
}

dlight_t* CL_AllocDlight(int) {
    return cl_dlights;
}

dlight_t* CL_AllocElight(int) {
    return cl_elights;
}

int CL_FxBlend(cl_entity_t*) {
    return 255;
}

void CL_FxTransform(cl_entity_t*, float (*)[4]) {}

model_t* CL_GetModelByIndex(int index) {
    return index > 0 && index < kSlots ? &slots[index] : nullptr;
}

model_t* hudGetModelByIndex(int index) {
    return CL_GetModelByIndex(index);
}

cvar_t* CVarGetPointer(const char*) {
    return nullptr;
}

void GL_Bind(int texture) {
    boundTexture = texture;
    ++meshesDrawn;
}

void GL_DisableMultitexture() {}

int GL_LoadTexture(char*, GL_TEXTURETYPE, int, int, byte*, int, int, byte*) {
    static int texture;
    return ++texture;
}

void GL_UnloadTexture(char*) {}

qboolean Host_IsSinglePlayerGame() {
    return TRUE;
}

qboolean R_CullBox(float*, float*) {
    return FALSE;
}

colorVec R_LightVec(float*, float*) {
    return {};
}

msurface_t* SurfaceAtPoint(model_t*, mnode_t*, float*, float*) {
    return nullptr;
}

extern "C" {
void ClientDLL_StudioEvent(const mstudioevent_t* event, const cl_entity_t*) {
    assert(std::memchr(event->options, 0, sizeof(event->options)));
}

SDL_FunctionPointer SDL_GL_GetProcAddress(const char*) {
    return nullptr;
}
}

namespace cse {
namespace render {
bool UsingGpu() {
    return false;
}

bool LegacyIndexedDrawingAllowed() {
    return false;
}

Vertex::Vertex() {}

Status SubmitNativeIndexed(const std::vector<Vertex>&, const std::vector<std::uint32_t>&, std::uint32_t, bool) {
    return Status::Ok;
}
} // namespace render
} // namespace cse

static void ResetBoundary() {
    sceneEntities[0] = {};
    sceneEntities[1] = {};
    sceneEntities[1].model = &slots[0];
    sceneEntities[1].index = 1;
    std::memset(static_cast<void*>(&cl), 0, sizeof(cl));
    std::memset(pDM_RemapSkin, 0, sizeof(pDM_RemapSkin));
    std::memset(DM_RemapSkin, 0, sizeof(DM_RemapSkin));
    for (auto& textures : model_texture_cache) {
        for (cache_user_t& texture : textures) {
            std::free(texture.data);
            texture.data = nullptr;
        }
        if (&textures - model_texture_cache >= kSlots) {
            break;
        }
    }
    r_playerinfo = nullptr;
    r_model = &slots[0];
    boundTexture = 0;
    meshesDrawn = 0;
}

static void InitializeBoundary() {
    g_engdstAddrs.pfnAngleVectors = IgnoreAngleVectors;
    tri.SpriteTexture = NoOperation;
    tri.RenderMode = NoOperation;
    tri.Color4ub = NoOperation;
    tri.Color4f = NoOperation;
    tri.Begin = NoOperation;
    tri.End = NoOperation;
    tri.TexCoord2f = NoOperation;
    tri.Vertex3fv = NoOperation;
    tri.Vertex3f = NoOperation;
    tri.Brightness = NoOperation;
    tri.CullFace = NoOperation;
    r_drawentities.value = 1.0f;
    SV_InitStudioHull();
}

static void ExerciseClientSequence(model_t* model, int sequence) {
    constexpr float kClientFrames[] = {0.0f, 128.0f, 255.9f, 256.0f};
    r_model = model;
    currententity->model = model;
    pstudiohdr = static_cast<studiohdr_t*>(model->cache.data);
    for (float frame : kClientFrames) {
        currententity->curstate.sequence = sequence;
        currententity->curstate.frame = frame;
        currententity->latched.prevsequence = (sequence + 1) % std::max(pstudiohdr->numseq, 1);
        currententity->latched.prevframe = frame;
        currententity->latched.sequencetime = frame == 0.0f ? 1.0f : 0.0f;
        cl.time = 1.0;
        R_StudioSetUpTransform(0);
        R_StudioCheckBBox();
        R_StudioSetupBones();
    }
    cl.oldtime = 0.0;
    currententity->curstate.sequence = sequence;
    R_StudioClientEvents();
}

static void ExerciseClientBodies(model_t* model) {
    constexpr int kBodies[] = {0, 1, 5, 1000};
    currententity->curstate.sequence = 0;
    R_StudioSaveBones();
    R_StudioMergeBones(model);
    R_StudioCalcAttachments();
    R_StudioDrawHulls();
    if (pstudiohdr->numbodyparts == 0) {
        return;
    }
    for (int effect : {static_cast<int>(kRenderFxNone), static_cast<int>(kRenderFxGlowShell)}) {
        currententity->curstate.renderfx = effect;
        for (int body : kBodies) {
            currententity->curstate.body = body;
            R_StudioRenderModel();
        }
    }
    currententity->curstate.renderfx = kRenderFxNone;
    currententity->curstate.body = 0;
}

#endif
