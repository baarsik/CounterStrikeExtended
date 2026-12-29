// The client library's side: the production particle library, smoke puff and weather.
#include "pman_main.h"
#include "pman_misc.h"
#include "cl_entity.h"
#include "com_model.h"
#include "const.h"
#include "cvardef.h"
#include "event_api.h"
#include "pmtrace.h"
#include "r_studioint.h"
#include "triangleapi.h"
#include "../../../src/cstrike/cl_dll/tri.h"
// The engine has a header of this name too.
#include "../../../src/pm_shared/pm_defs.h"
#include "../../../src/public/soft_smoke_api.h"
#include "scene.h"

#include <algorithm>
#include <type_traits>

engine_studio_api_t IEngineStudio;
float VectorNormalize(float* vector);
void VectorAngles(const float* forward, float* angles);

// What the function for the transparent triangles and the weather use besides the particles.
#define CL_DLLEXPORT

struct {
    Vector m_vecAngles;
} gHUD;
Vector v_angles;
int g_iUser1 = 0;

struct {
    void Update() {}
    float GetOldTime() const { return 0.0f; }
    model_s* GetRippleSprite() const { return sprite; }
    model_s* GetSplashSprite() const { return sprite; }

    model_s* sprite = nullptr;
} g_Environment;

void RenderFog() {
}

#include "client_smoke.inc"
#include "client_weather.inc"

namespace {

using handover::Append;
using handover::Camera;
using handover::PuffValues;
using handover::Require;

constexpr float kLongLife = 1000.0f;

enum class Call : std::uint8_t { RenderMode, Begin, End, Color, Coordinate, Vertex, Cull, Sprite };

handover::CallBytes calls;
std::vector<std::array<float, 4>> colors;
std::vector<int> order;
std::vector<handover::Picture> pictures;
bool aboveWater = false;
float clientTime = 1.0f;
const model_s* loadedSprite = nullptr;

void Record(Call call) {
    Append(calls, call);
}

void RenderMode(int mode) {
    Record(Call::RenderMode);
    Append(calls, mode);
    // The mode comes after the sprite, and another one after the picture.
    if (!pictures.empty() && pictures.back().corners.empty()) {
        pictures.back().additive = mode == kRenderTransAdd;
    }
}

void Begin(int primitive) {
    Record(Call::Begin);
    Append(calls, primitive);
}

void End() {
    Record(Call::End);
}

void SetColor(float red, float green, float blue, float alpha) {
    Record(Call::Color);
    for (const float value : {red, green, blue, alpha}) {
        Append(calls, value);
    }
    colors.push_back({red, green, blue, alpha});
    pictures.back().color = colors.back();
}

void SetCoordinate(float u, float v) {
    Record(Call::Coordinate);
    Append(calls, u);
    Append(calls, v);
}

void AddVertex(float* position) {
    Record(Call::Vertex);
    for (int axis = 0; axis < 3; ++axis) {
        Append(calls, position[axis]);
    }
    pictures.back().corners.push_back({position[0], position[1], position[2]});
}

void SetCull(TRICULLSTYLE style) {
    Record(Call::Cull);
    Append(calls, static_cast<int>(style));
}

int BindSprite(model_s* sprite, int frame) {
    Record(Call::Sprite);
    Append(calls, sprite);
    Append(calls, frame);
    order.push_back(frame);
    pictures.emplace_back();
    pictures.back().frame = frame;
    return 1;
}

void ReadMatrix(const int name, float* matrix) {
    handover::engine::GetMatrix(name, matrix);
}

int AlwaysInPvs(float*, float*) {
    return 1;
}

void LightEverywhere(float*, float* light) {
    constexpr float kLight = 100.0f;
    std::fill(light, light + 3, kLight);
}

// Everything below the ground is water in the test of a ripple, and nothing in the test of a splash.
int PointContents(float* point, int*) {
    return aboveWater && point[2] < 0.0f ? CONTENTS_WATER : CONTENTS_EMPTY;
}

triangleapi_t triangles{};
event_api_t events{};

float ReadClientTime() {
    return clientTime;
}

float MiddleFloat(float low, float high) {
    return (low + high) * 0.5f;
}

int32 LowestLong(int32 low, int32) {
    return low;
}

void ReadAngleVectors(const float* angles, float* forward, float* right, float* up) {
    handover::AngleVectors(angles, forward, right, up);
}

cl_entity_t localPlayer;

cl_entity_t* ReadLocalPlayer() {
    return &localPlayer;
}

cvar_t statistics{};

cvar_t* RegisterVariable(char*, char*, int) {
    return &statistics;
}

HSPRITE LoadNamedSprite(const char*) {
    return 1;
}

const model_s* ReadSprite(HSPRITE) {
    return loadedSprite;
}

void PrintNothing(char*, ...) {
}

int HasHardware() {
    return 1;
}

void SetTraceHull(int) {
}

void TraceNothing(float*, float* end, int, int, pmtrace_t* trace) {
    *trace = {};
    trace->fraction = 1.0f;
    std::copy(end, end + 3, &trace->endpos[0]);
}

// Remembers the smoke, which the game's function for a new puff does not return.
class Manager final : public IParticleMan_Active {
public:
    char* RequestNewMemBlock(int size) override {
        lastBlock = IParticleMan_Active::RequestNewMemBlock(size);
        return lastBlock;
    }

    char* lastBlock = nullptr;
};

Manager* manager = nullptr;
std::vector<CPartSmokeGrenade*> puffs;

void Place(CBaseParticle& particle, const PuffValues& values) {
    particle.m_vOrigin = Vector(values.origin[0], values.origin[1], values.origin[2]);
    particle.m_vVelocity = Vector(0, 0, 0);
    particle.m_vAVelocity = Vector(0, 0, 0);
    particle.m_vAngles.z = values.roll;
    particle.m_flSize = values.side;
    particle.m_flScaleSpeed = values.growth;
    particle.m_iFrame = values.frame;
    particle.m_flBrightness = values.brightness;
    particle.m_vColor = Vector(values.shade, values.shade, values.shade);
    particle.m_flDampingTime = 0.0f;
    particle.m_flDieTime = clientTime + kLongLife;
}

// The class as it was before it had a Draw of its own.
class EarlierSmoke : public CBaseParticle {
public:
    bool m_bInsideSmoke = false;
    bool m_bSpawnInside = false;
    bool m_bDampMod = false;
    Vector m_vRingOrigin;
    bool m_bAffectedByForce = false;
    int bdsg;
    int dsgads;

    void Think(float) {}
    void Force() {}
};

struct EarlierWithMarker : EarlierSmoke {
    virtual void Marker() {}
};

struct SmokeWithMarker : CPartSmokeGrenade {
    virtual void Marker() {}
};

#if !defined(_MSC_VER)
// The place in the table of virtual functions, which this compiler's member pointers hold.
template<typename Function>
std::ptrdiff_t TablePlace(Function function) {
    std::ptrdiff_t place = 0;
    std::memcpy(&place, &function, sizeof(place));
    return place;
}
#endif

} // namespace

namespace handover {
namespace client {

void Start() {
    static cl_enginefunc_t functions{};
    triangles.version = TRI_API_VERSION;
    triangles.RenderMode = RenderMode;
    triangles.Begin = Begin;
    triangles.End = End;
    triangles.Color4f = SetColor;
    triangles.TexCoord2f = SetCoordinate;
    triangles.Vertex3fv = AddVertex;
    triangles.CullFace = SetCull;
    triangles.SpriteTexture = BindSprite;
    triangles.GetMatrix = ReadMatrix;
    triangles.BoxInPVS = AlwaysInPvs;
    triangles.LightAtPoint = LightEverywhere;
    events.EV_SetTraceHull = SetTraceHull;
    events.EV_PlayerTrace = TraceNothing;
    functions.pTriAPI = &triangles;
    functions.pEventAPI = &events;
    functions.GetClientTime = ReadClientTime;
    functions.pfnRandomFloat = MiddleFloat;
    functions.pfnRandomLong = LowestLong;
    functions.pfnAngleVectors = ReadAngleVectors;
    functions.GetLocalPlayer = ReadLocalPlayer;
    functions.pfnRegisterVariable = RegisterVariable;
    functions.pfnSPR_Load = LoadNamedSprite;
    functions.GetSpritePointer = ReadSprite;
    functions.Con_DPrintf = PrintNothing;
    functions.PM_PointContents = PointContents;
    IEngineStudio.IsHardware = HasHardware;
    IEngineStudio.GetViewInfo = handover::engine::GetView;
    manager = new Manager;
    manager->SetUp(&functions);
    manager->AddCustomParticleClassSize(sizeof(CPartSmokeGrenade));
    manager->SetRender(1);
    clientTime = 1.0f;
    puffs.clear();
    calls.clear();
    colors.clear();
    order.clear();
    pictures.clear();
    g_flGravity = 800.0f;
}

void Stop() {
    CMiniMem::Instance()->Reset();
    CMiniMem::Instance()->Shutdown();
    delete manager;
    manager = nullptr;
    SoftSmoke_SetEngineFactory(nullptr);
}

void SetTime(float time) {
    clientTime = time;
}

void UseFactory(Factory factory) {
    SoftSmoke_SetEngineFactory(factory);
}

void AddPuff(const PuffValues& values) {
    loadedSprite = values.sprite;
    CreateGasSmoke(Vector(values.origin[0], values.origin[1], values.origin[2]), Vector(0, 0, 0), false, false, true);
    Require(manager->lastBlock != nullptr, "the particle library has room for a puff");
    auto* puff = reinterpret_cast<CPartSmokeGrenade*>(manager->lastBlock);
    Place(*puff, values);
    puffs.push_back(puff);
}

void MoveNewestPuff(const std::array<float, 3>& origin) {
    puffs.back()->m_vOrigin = Vector(origin[0], origin[1], origin[2]);
}

void AddDyingPuff(const PuffValues& values) {
    AddPuff(values);
    puffs.back()->m_flDieTime = clientTime;
}

void AddOtherParticle(const PuffValues& values) {
    auto* particle = new CBaseParticle;
    Require(particle != nullptr, "the particle library has room for another particle");
    particle->InitializeSprite(Vector(0, 0, 0), Vector(0, 0, 1), const_cast<model_s*>(values.sprite), 1, 255);
    particle->m_iRendermode = kRenderTransAlpha;
    particle->SetLightFlag(LIGHT_NONE);
    particle->SetRenderFlag(RENDER_FACEPLAYER);
    Place(*particle, values);
}

void AddWeather(Weather kind, const PuffValues& values) {
    CPartWeather* particle = nullptr;
    int mode = kRenderTransAdd;
    float stretch = 1.0f;
    switch (kind) {
        case Weather::Rain:
            particle = new CPartRainDrop;
            mode = kRenderTransAlpha;
            stretch = 40.0f;
            break;
        case Weather::Snow:
            particle = new CPartSnowFlake;
            break;
        case Weather::Grass:
            particle = new CPartGrassPiece;
            mode = kRenderTransAlpha;
            break;
        case Weather::Wind:
            particle = new CPartWind;
            mode = kRenderTransAlpha;
            break;
        case Weather::Ripple:
        case Weather::Splash:
            break;
    }
    if (kind == Weather::Ripple || kind == Weather::Splash) {
        // A raindrop makes these where it lands.
        auto* drop = new CPartRainDrop;
        Require(drop != nullptr, "the particle library has room for a raindrop");
        drop->InitializeSprite(Vector(0, 0, 0), Vector(0, 0, 0), const_cast<model_s*>(values.sprite), 2, 1);
        drop->m_bTouched = false;
        drop->m_flDieTime = clientTime;
        g_Environment.sprite = const_cast<model_s*>(values.sprite);
        aboveWater = kind == Weather::Ripple;
        char* const dropBlock = manager->lastBlock;
        drop->Touch(Vector(0, 0, 0), Vector(0, 0, 1), 0);
        Require(manager->lastBlock != nullptr && manager->lastBlock != dropBlock, "a raindrop splashes");
        auto* landed = reinterpret_cast<CBaseParticle*>(manager->lastBlock);
        Require(landed->m_iRendermode == mode && ((landed->GetCollisionFlags() & TRI_ANIMATEDIE) != 0) ==
            (kind == Weather::Splash), "a ripple on water and a splash on the ground");
        Place(*landed, values);
        return;
    }
    Require(particle != nullptr, "the particle library has room for the weather");
    particle->InitializeSprite(Vector(0, 0, 0), Vector(0, 0, 0), const_cast<model_s*>(values.sprite), 1, 255);
    particle->m_iRendermode = mode;
    particle->m_flStretchY = stretch;
    particle->SetLightFlag(kind == Weather::Grass ? LIGHT_COLOR : LIGHT_NONE);
    if (kind == Weather::Snow || kind == Weather::Wind) {
        particle->SetRenderFlag(RENDER_FACEPLAYER_ROTATEZ);
    }
    Place(*particle, values);
}

void RemoveParticles() {
    manager->ResetParticles();
    puffs.clear();
}

void SetView(const Camera& camera) {
    gHUD.m_vecAngles = Vector(camera.angles[0], camera.angles[1], camera.angles[2]);
    localPlayer.origin = Vector(camera.eye[0], camera.eye[1], camera.eye[2]);
}

void DrawTransparentTriangles() {
    HUD_DrawTransparentTriangles();
}

void DrawPuffsAsPictures() {
    std::vector<CPartSmokeGrenade*> sorted = puffs;
    std::stable_sort(sorted.begin(), sorted.end(), [](CPartSmokeGrenade* first, CPartSmokeGrenade* second) {
        return first->GetPlayerDistance() > second->GetPlayerDistance();
    });
    for (CPartSmokeGrenade* puff : sorted) {
        puff->CBaseParticle::Draw();
    }
}

CallBytes TakeCalls() {
    CallBytes taken;
    taken.swap(calls);
    return taken;
}

std::vector<std::array<float, 4>> TakeColors() {
    std::vector<std::array<float, 4>> taken;
    taken.swap(colors);
    return taken;
}

void NoteSoftSmoke() {
    order.push_back(kSoftSmoke);
    pictures.emplace_back();
}

std::vector<int> TakeOrder() {
    std::vector<int> taken;
    taken.swap(order);
    return taken;
}

std::vector<Picture> TakePictures() {
    std::vector<Picture> taken;
    taken.swap(pictures);
    return taken;
}

int PuffsAlive() {
    return static_cast<int>(CMiniMem::Instance()->GetTotalParticles());
}

void CheckLayout() {
    static_assert(sizeof(CPartSmokeGrenade) == sizeof(EarlierSmoke), "The puff keeps its size");
    static_assert(alignof(CPartSmokeGrenade) == alignof(EarlierSmoke), "The puff keeps its alignment");
    static_assert(std::is_base_of<CBaseParticle, CPartSmokeGrenade>::value, "The puff keeps its base class");
    static_assert(sizeof(CPartWeather) == sizeof(CBaseParticle) && sizeof(CPartGrassPiece) == sizeof(CBaseParticle) &&
        sizeof(CPartWind) == sizeof(CBaseParticle), "The weather needs no more room than a plain particle");
    static_assert(sizeof(CPartRainDrop) <= sizeof(CPartSmokeGrenade) &&
        sizeof(CPartSnowFlake) <= sizeof(CPartSmokeGrenade), "The weather fits into the particle library's blocks");
    CPartSmokeGrenade* smoke = new CPartSmokeGrenade;
    EarlierSmoke* earlier = new EarlierSmoke;
    Require(smoke && earlier, "the particle library has room for two puffs");
    const auto offset = [](const void* object, const void* member) {
        return static_cast<const char*>(member) - static_cast<const char*>(object);
    };
    Require(offset(smoke, &smoke->m_bInsideSmoke) == offset(earlier, &earlier->m_bInsideSmoke) &&
        offset(smoke, &smoke->m_vRingOrigin) == offset(earlier, &earlier->m_vRingOrigin) &&
        offset(smoke, &smoke->dsgads) == offset(earlier, &earlier->dsgads), "the members keep their places");
#if !defined(_MSC_VER)
    Require(TablePlace(&SmokeWithMarker::Marker) == TablePlace(&EarlierWithMarker::Marker),
        "the table of virtual functions keeps its length");
    Require(TablePlace(&CPartSmokeGrenade::Draw) == TablePlace(&CBaseParticle::Draw),
        "Draw keeps its place in the table of virtual functions");
    Require(TablePlace(&CPartWeather::Draw) == TablePlace(&CBaseParticle::Draw), "the Draw of the weather too");
#endif
}

Visibility CheckVisibility() {
    Require(!puffs.empty(), "there is a puff to look for");
    CPartSmokeGrenade& puff = *puffs.back();
    Visibility visibility;
    visibility.game = puff.CheckVisibility();
    CPartSmokeGrenade former(puff);
    former.SetCullFlag(CULL_PVS | CULL_FRUSTUM_PLANE);
    visibility.box = former.CheckVisibility();
    return visibility;
}

void DrawNewestPuff() {
    puffs.back()->Draw();
}

} // namespace client
} // namespace handover
