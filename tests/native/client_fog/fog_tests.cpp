// Checks which fog the client draws: the game's own or the server's fog line, with the production message handlers,
// the production choice in the client library and the production switch in the engine.
#include "cse_client_features.h"
#include "cse_client_features_api.h"
#include "cse_fog.h"

#include "client.h"
#include "cmd.h"
#include "conprint.h"
#include "cvar.h"
#include "host.h"
#include "ref_params.h"

#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

client_static_t cls;
cvar_t gl_fog = {const_cast<char*>("gl_fog"), const_cast<char*>("1"), 0, 1.0f, nullptr};
// Set by the production V_CalcRefdef. A value that hides all fog shows if that does not happen.
int g_iWaterLevel = 3;
int g_iUser1 = 0;
extern qboolean g_bFogSkybox;
extern qboolean g_bUserFogOn;
extern float flFogDensity;
extern float flFinalFogColor[4];
void R_FogParams(float density, int skybox);
void R_RenderFog(float* color, float start, float end, qboolean on);

namespace {
std::map<std::string, cvar_t*> featureVariables;
int cvarWrites = 0;
}

// The parts of the client library's headers that the extracted functions use.
struct FogParameters {
    float color[3];
    float density;
    bool affectsSkyBox;
};
FogParameters g_FogParameters;
cvar_t* cl_fog_density = nullptr;
cvar_t* cl_fog_r = nullptr;
cvar_t* cl_fog_g = nullptr;
cvar_t* cl_fog_b = nullptr;

struct TriangleApi {
    void (*FogParams)(float density, int skybox);
    void (*Fog)(float* color, float start, float end, qboolean on);
};
TriangleApi triangleApi{R_FogParams, R_RenderFog};

void SetCvar(const char* name, float value) {
    for (cvar_t* variable : {cl_fog_density, cl_fog_r, cl_fog_g, cl_fog_b}) {
        if (std::strcmp(variable->name, name) == 0) {
            variable->value = value;
            ++cvarWrites;
            return;
        }
    }
    std::abort();
}

struct EngineFunctions {
    TriangleApi* pTriAPI;
    void (*Cvar_SetValue)(const char* name, float value);
};
EngineFunctions gEngfuncs{&triangleApi, SetCvar};

// What the start of a HUD resets besides the fog.
constexpr int MAX_PLAYERS = 32;
struct HudElement {
    void InitHUDData() {}
};
struct HUDLIST {
    HudElement* p;
    HUDLIST* pNext;
};
struct CHud {
    HUDLIST* m_pHudList = nullptr;
    bool m_autoBuyStringSent = false;
    bool m_rebuyStringSent = false;
    void MsgFunc_InitHUD(const char*, int, void*);
    void MsgFunc_Fog(const char*, int size, void* buffer);
};
struct Viewport {
    void OnLevelChange() {}
};
struct Environment {
    void Initialize() {}
};
struct BuyPresetManager {
    void ResetItems() {}
};
struct PlayerExtraInfo {
    char location[32];
};
Viewport* gViewPortInterface = nullptr;
Environment g_Environment;
BuyPresetManager* TheBuyPresets = nullptr;
PlayerExtraInfo g_PlayerExtraInfo[MAX_PLAYERS + 1];
int g_iFreezeTimeOver;
bool g_bUnassigned;
void CSE_ResetExtendedStats(bool) {}
void NativeRadar_InitHud() {}

#undef CL_DLLEXPORT
#define CL_DLLEXPORT
void V_CalcIntermissionRefdef(ref_params_s*) {}
void V_CalcSpectatorRefdef(ref_params_s*) {}
void V_CalcNormalRefdef(ref_params_s*) {}
void NativeRadar_SetView(const float*, const float*) {}

const byte* messageNext = nullptr;
const byte* messageEnd = nullptr;
bool messageComplete = true;

void BEGIN_READ(void* data, int size) {
    messageNext = static_cast<const byte*>(data);
    messageEnd = messageNext + size;
    messageComplete = true;
}

int READ_BYTE() {
    if (messageNext == messageEnd) {
        messageComplete = false;
        return -1;
    }
    return *messageNext++;
}

int READ_OK() {
    return messageComplete;
}

#include "client_fog.inc"

namespace {
constexpr char kFogFeature[] = "cl_cse_example_fog";
constexpr char kLockedFog[] = "1 1 200 190 170 500 15 90 15 100";
constexpr char kMapFog[] = "0 1 200 190 170 500 15 90 15 100";
constexpr char kFreeFog[] = "1 2 200 100 50 400 0 500 300";

CHud hud;
// Of the player, as the engine knows it.
int waterLevel = 0;

struct Drawn {
    bool on;
    float density;
    int color[3];
};

// The fog that the next picture has.
Drawn Draw() {
    ref_params_s view{};
    view.waterlevel = waterLevel;
    V_CalcRefdef(&view);
    RenderFog();
    Drawn drawn{g_bUserFogOn != 0, flFogDensity, {}};
    for (int channel = 0; channel < 3; ++channel) {
        drawn.color[channel] = static_cast<int>(std::lround(flFinalFogColor[channel] * 255.0f));
    }
    // The game's fog has never covered the sky.
    assert(g_bFogSkybox == 0);
    return drawn;
}

void RequireFog(float density, int red, int green, int blue) {
    const Drawn drawn = Draw();
    assert(drawn.on && drawn.density == density);
    assert(drawn.color[0] == red && drawn.color[1] == green && drawn.color[2] == blue);
}

void RequireNone() {
    assert(!Draw().on);
}

void InitHud() {
    hud.MsgFunc_InitHUD("InitHUD", 0, nullptr);
}

void ReceiveFog(byte red, byte green, byte blue, float density) {
    byte message[3 + sizeof(density)] = {red, green, blue};
    std::memcpy(message + 3, &density, sizeof(density));
    hud.MsgFunc_Fog("Fog", sizeof(message), message);
}

void Connect() {
    CL_ResetCseFeatures();
    cls.demoplayback = false;
    gl_fog.value = 1.0f;
    waterLevel = 0;
    featureVariables.at(kFogFeature)->value = 1.0f;
}

void Join(const char* policy, const char* fogLine) {
    Connect();
    CL_SetCsePolicy(policy, fogLine);
    CL_SetCseServerinfo("\\pmove\\1");
}

// Without a fog line everything is as it always was.
void TestGameFog() {
    Connect();
    CL_SetCseServerinfo("\\pmove\\1");
    InitHud();
    RequireNone();
    ReceiveFog(10, 20, 30, 0.002f);
    RequireFog(0.002f, 10, 20, 30);
    waterLevel = 1;
    RequireFog(0.002f, 10, 20, 30);
    waterLevel = 2;
    RequireNone();
    waterLevel = 0;
    gl_fog.value = 0.0f;
    RequireNone();
    gl_fog.value = 1.0f;
    byte cut[] = {10, 20, 30, 1};
    hud.MsgFunc_Fog("Fog", sizeof(cut), cut);
    RequireNone();
    ReceiveFog(10, 20, 30, 0.002f);
    InitHud();
    RequireNone();
}

// Also with an allowed feature, for example through HLTV without room for the line.
void TestAllowedWithoutLine() {
    Join("1,01", "");
    InitHud();
    ReceiveFog(10, 20, 30, 0.002f);
    RequireFog(0.002f, 10, 20, 30);
    gl_fog.value = 0.0f;
    RequireNone();
}

void TestLineReplacesMessage() {
    Join("1,01", kLockedFog);
    const int writes = cvarWrites;
    RequireFog(0.0005f, 200, 190, 170);
    assert(cvarWrites == writes);
    // The message arrives after the HUD starts, or not at all.
    InitHud();
    RequireFog(0.0005f, 200, 190, 170);
    ReceiveFog(1, 2, 3, 0.009f);
    RequireFog(0.0005f, 200, 190, 170);
    InitHud();
    RequireFog(0.0005f, 200, 190, 170);

    // The next server has none.
    Connect();
    CL_SetCseServerinfo("\\pmove\\1");
    InitHud();
    RequireNone();
}

void TestLocked() {
    Join("1", kLockedFog);
    gl_fog.value = 0.0f;
    RequireFog(0.0005f, 200, 190, 170);
    waterLevel = 2;
    RequireFog(0.0005f, 200, 190, 170);
    // Under water the water's own fog counts, and out of it the server's again, also without a weapon.
    waterLevel = 3;
    RequireNone();
    waterLevel = 0;
    RequireFog(0.0005f, 200, 190, 170);
    // The player's own setting for the feature only changes how the fog looks.
    Connect();
    featureVariables.at(kFogFeature)->value = 0.0f;
    CL_SetCsePolicy("1,01", kLockedFog);
    gl_fog.value = 0.0f;
    RequireFog(0.0005f, 200, 190, 170);
}

void TestNotLocked() {
    Join("1,01", kMapFog);
    RequireFog(0.0005f, 200, 190, 170);
    waterLevel = 1;
    RequireFog(0.0005f, 200, 190, 170);
    waterLevel = 2;
    RequireNone();
    waterLevel = 0;
    gl_fog.value = 0.0f;
    RequireNone();
}

// Nobody can be locked while watching a demo or HLTV.
void TestViewers() {
    Connect();
    cls.demoplayback = true;
    CL_SetCsePolicy("1,0!1", kLockedFog);
    RequireFog(0.0005f, 200, 190, 170);
    gl_fog.value = 0.0f;
    RequireNone();

    Connect();
    CL_SetCseServerinfo("\\proxy\\10.0.0.1:27015\\cse\\1,0!1\\csefog\\1 1 200 190 170 500 15 90 15 100");
    RequireFog(0.0005f, 200, 190, 170);
    waterLevel = 2;
    RequireNone();
}

void TestFreeFogIsReplaced() {
    Join("1,0!1", kFreeFog);
    RequireFog(0.0006f, 120, 60, 30);
}

// A server that has set fog of no density shows none, not even to a player who is locked.
void TestFogWithoutDensity() {
    Join("1", "1 1 200 190 170 0 15 90 15 100");
    ReceiveFog(10, 20, 30, 0.002f);
    RequireNone();
}

// An older engine, or none, has no such service.
void TestWithoutService() {
    Join("1", kLockedFog);
    Fog_SetEngineFactory(nullptr);
    InitHud();
    RequireNone();
    ReceiveFog(10, 20, 30, 0.002f);
    RequireFog(0.002f, 10, 20, 30);
    Fog_SetEngineFactory(CreateInterface);
}
}

qboolean Host_IsServerActive() {
    return FALSE;
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
    featureVariables[variable->name] = variable;
}

void Cmd_AddCommand(char*, xcommand_t) {}
void Con_Printf(const char*, ...) {}

int main() {
    CL_InitCseFeatures();
    Fog_SetEngineFactory(CreateInterface);
    // The variables exist only when the game starts with "developer 1".
    cvar_t variables[4]{};
    const char* const names[] = {"cl_fog_density", "cl_fog_r", "cl_fog_g", "cl_fog_b"};
    for (const bool developer : {false, true}) {
        if (developer) {
            for (int index = 0; index < 4; ++index) {
                variables[index].name = const_cast<char*>(names[index]);
            }
            cl_fog_density = &variables[0];
            cl_fog_r = &variables[1];
            cl_fog_g = &variables[2];
            cl_fog_b = &variables[3];
        }
        TestGameFog();
        TestAllowedWithoutLine();
        TestLineReplacesMessage();
        TestLocked();
        TestNotLocked();
        TestViewers();
        TestFreeFogIsReplaced();
        TestFogWithoutDensity();
        TestWithoutService();
    }
    return 0;
}
