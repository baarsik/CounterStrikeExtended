#include "hud.h"
#include "cl_util.h"
#include "const.h"
#include "com_model.h"
#include "studio.h"
#include "entity_state.h"
#include "cl_entity.h"
#include "dlight.h"
#include "triangleapi.h"
#include "studio_util.h"
#include "r_studioint.h"
#include "event_api.h"
#include "pm_defs.h"
#include "StudioModelRenderer.h"
#include "GameStudioModelRenderer.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <type_traits>
#include <vector>

extern engine_studio_api_t IEngineStudio;
extern cvar_t* cl_shadows;

// The renderer only reads plain members of the HUD; its constructor needs the whole client.
alignas(CHud) unsigned char hudStorage[sizeof(CHud)] __asm__("_gHUD");
cl_enginefunc_t gEngfuncs;
extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];
bool g_bHoldingShield;
bool g_bHoldingKnife;
char* sPlayerModelFiles[12];

int CHud::IsGame(const char*) {
    return 0;
}

bool CseClientConsumeStudioAuthorization() {
    return true;
}

void CounterStrike_GetOrientation(float*, float*) {
}

void CounterStrike_GetSequence(int*, int*) {
}

float Length(const float* v) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

void VectorScale(const float* in, float scale, float* out) {
    for (int axis = 0; axis < 3; ++axis) {
        out[axis] = in[axis] * scale;
    }
}

void VectorInverse(float* v) {
    VectorScale(v, -1.0f, v);
}

namespace {

constexpr int kMissingModel = 3;
constexpr int kWeaponModel = 2;
constexpr int kBadIndex = 5000;
constexpr float kBoneSpacing = 2.0f;

void Require(bool condition, const char* text) {
    if (!condition) {
        std::fprintf(stderr, "failed: %s\n", text);
        std::exit(1);
    }
}

#define REQUIRE(condition) Require(condition, #condition)

// A studio file with one run of animation values, a sequence without blending and one attachment.
struct Model {
    std::vector<unsigned char> bytes;
    int bones;
    int controllers;
    int sequences;
    int attachments;

    explicit Model(int boneCount = 4, int controllerCount = 1) {
        constexpr int kSequenceCount = 2;
        Add(sizeof(studiohdr_t));
        bones = Add(boneCount * sizeof(mstudiobone_t));
        controllers = Add(controllerCount * sizeof(mstudiobonecontroller_t));
        sequences = Add(kSequenceCount * sizeof(mstudioseqdesc_t));
        const int groups = Add(kSequenceCount * sizeof(mstudioseqgroup_t));
        const int animation = Add(boneCount * sizeof(mstudioanim_t));
        attachments = Add(sizeof(mstudioattachment_t));

        studiohdr_t& header = Header();
        header.numbones = boneCount;
        header.boneindex = bones;
        header.numbonecontrollers = controllerCount;
        header.bonecontrollerindex = controllers;
        header.numseq = kSequenceCount;
        header.seqindex = sequences;
        header.numseqgroups = kSequenceCount;
        header.seqgroupindex = groups;
        header.numattachments = 1;
        header.attachmentindex = attachments;
        header.numbodyparts = 1;
        for (int i = 0; i < boneCount; ++i) {
            mstudiobone_t& bone = Bone(i);
            std::snprintf(bone.name, sizeof(bone.name), "bone%d", i);
            bone.parent = i - 1;
            bone.value[0] = kBoneSpacing;
            for (int& controller : bone.bonecontroller) {
                controller = -1;
            }
        }
        for (int i = 0; i < kSequenceCount; ++i) {
            mstudioseqdesc_t& sequence = Sequence(i);
            sequence.fps = 30;
            sequence.numframes = 2;
            sequence.numblends = 1;
            sequence.animindex = animation;
        }
        At<mstudioattachment_t>(attachments).org[0] = 1.0f;
    }

    int Add(std::size_t size) {
        const int offset = static_cast<int>(bytes.size());
        bytes.resize(bytes.size() + (size + 3) / 4 * 4);
        return offset;
    }

    template <class T> T& At(int offset, int index = 0) {
        return reinterpret_cast<T*>(bytes.data() + offset)[index];
    }

    studiohdr_t& Header() {
        return At<studiohdr_t>(0);
    }

    mstudiobone_t& Bone(int index) {
        return At<mstudiobone_t>(bones, index);
    }

    mstudioseqdesc_t& Sequence(int index) {
        return At<mstudioseqdesc_t>(sequences, index);
    }
};

float g_rotation[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
float g_alias[3][4];
float g_bones[MAXSTUDIOBONES][3][4];
float g_lights[MAXSTUDIOBONES][3][4];
int g_drawnModels;
int g_submissions;
cl_entity_t g_entity;
model_t g_player;
model_t g_weapon;
player_info_t g_info;
entity_state_t g_playerState;
cvar_t g_zero = {"zero", "0", 0, 0};
const char* g_movementVersion = "";

class Renderer : public CGameStudioModelRenderer {
public:
    void Load(Model& model) {
        m_pStudioHeader = &model.Header();
        m_pCurrentEntity = &g_entity;
        m_pRenderModel = &g_player;
        m_clTime = 1;
        m_fDoInterp = 1;
        m_pPlayerInfo = nullptr;
        g_player.cache.data = &model.Header();
    }

    void Pose(Model& model) {
        Load(model);
        StudioSetupBones();
        StudioSaveBones();
    }

    // Draws frames of a standing player who faces yaw while the legs start at zero. Returns how far the legs lag.
    float StandAndTurn(float yaw, double framesPerSecond, double seconds) {
        g_info = {};
        g_playerState = {};
        g_entity.angles[YAW] = yaw;
        g_entity.baseline.fuser1 = 0.0f;
        m_pCurrentEntity = &g_entity;
        m_pPlayerInfo = &g_info;
        m_fGaitEstimation = 1;
        m_clTime = 1.0;
        const int frames = static_cast<int>(framesPerSecond * seconds);
        for (int frame = 1; frame <= frames; ++frame) {
            m_nFrameCount = frame;
            m_clOldTime = m_clTime;
            m_clTime += 1.0 / framesPerSecond;
            StudioEstimateGait(&g_playerState);
        }
        return yaw - g_info.gaityaw;
    }

    const char* CachedName(int bone) const {
        return m_nCachedBoneNames[bone];
    }

    int CachedBones() const {
        return m_nCachedBones;
    }
};

Renderer g_renderer;

// Every bone moves along x from its parent.
void RequireChain(int boneCount) {
    for (int i = 0; i < boneCount; ++i) {
        REQUIRE(g_bones[i][0][3] == kBoneSpacing * (i + 1));
    }
}

void DrawPlayer(int flags, int weaponModel) {
    g_playerState.weaponmodel = weaponModel;
    g_playerState.number = 1;
    g_entity.index = 1;
    g_entity.player = 1;
    g_renderer.StudioDrawPlayer(flags, &g_playerState);
}

void Valid() {
    Model model;
    g_renderer.Pose(model);
    RequireChain(4);
    g_renderer.StudioCalcAttachments();
    REQUIRE(g_entity.attachment[0][0] == kBoneSpacing + 1.0f);
    std::memset(g_bones, 0, sizeof(g_bones));
    g_renderer.StudioMergeBones(&g_player);
    RequireChain(4);
    g_weapon.cache.data = &model.Header();
    DrawPlayer(STUDIO_RENDER | STUDIO_EVENTS, kWeaponModel);
    REQUIRE(g_submissions == 2);
}

void FullSize() {
    Model model(MAXSTUDIOBONES, MAXSTUDIOCONTROLLERS);
    for (int i = 0; i < MAXSTUDIOCONTROLLERS; ++i) {
        auto& controller = model.At<mstudiobonecontroller_t>(model.controllers, i);
        controller.type = STUDIO_X;
        controller.start = 1.0f;
        controller.end = 1.0f;
    }
    model.Bone(0).bonecontroller[0] = MAXSTUDIOCONTROLLERS - 1;
    model.Bone(0).value[0] = kBoneSpacing - 1.0f;
    g_renderer.Pose(model);
    RequireChain(MAXSTUDIOBONES);
    REQUIRE(g_renderer.CachedBones() == MAXSTUDIOBONES);
}

void BoneCount() {
    Model model(MAXSTUDIOBONES + 72);
    g_renderer.Pose(model);
    RequireChain(MAXSTUDIOBONES);
    REQUIRE(g_renderer.CachedBones() == MAXSTUDIOBONES);
    g_renderer.StudioMergeBones(&g_player);
}

void BoneName() {
    Model model(MAXSTUDIOBONES);
    model.Header().boneindex = model.Add(MAXSTUDIOBONES * sizeof(mstudiobone_t) + 20000);
    model.bones = model.Header().boneindex;
    mstudiobone_t& last = model.Bone(MAXSTUDIOBONES - 1);
    std::memset(&last, 'A', sizeof(last) + 19999);
    g_renderer.Load(model);
    g_renderer.StudioSaveBones();
    REQUIRE(std::strlen(g_renderer.CachedName(MAXSTUDIOBONES - 1)) == sizeof(last.name) - 1);
}

void ControllerCount() {
    constexpr int kControllerCount = 40;
    Model model(4, kControllerCount);
    for (int i = 0; i < kControllerCount; ++i) {
        model.At<mstudiobonecontroller_t>(model.controllers, i).type = STUDIO_X;
    }
    g_renderer.Pose(model);
    RequireChain(4);
}

void ControllerReference() {
    Model model;
    model.At<mstudiobonecontroller_t>(model.controllers).index = -kBadIndex;
    model.Bone(1).bonecontroller[0] = kBadIndex;
    model.Bone(2).bonecontroller[3] = -2;
    g_renderer.Pose(model);
    RequireChain(4);
}

void MotionBone() {
    Model model;
    model.Sequence(0).motiontype = STUDIO_X | STUDIO_LX;
    model.Sequence(0).motionbone = MAXSTUDIOBONES + 2;
    g_renderer.Pose(model);
    RequireChain(4);
    model.Sequence(0).motionbone = 0;
    g_renderer.Pose(model);
    REQUIRE(g_bones[0][0][3] == 0.0f);
}

void Parent() {
    Model model;
    model.Bone(1).parent = kBadIndex;
    model.Bone(3).parent = -kBadIndex;
    g_renderer.Pose(model);
    REQUIRE(g_bones[1][0][3] == kBoneSpacing);
    REQUIRE(g_bones[2][0][3] == kBoneSpacing * 2);
    g_entity.player = 1;
    g_renderer.Pose(model);
    REQUIRE(g_bones[1][0][3] == kBoneSpacing);
    model.Header().numbones = 1;
    g_renderer.StudioSaveBones();
    model.Header().numbones = 4;
    g_renderer.StudioMergeBones(&g_player);
    REQUIRE(g_bones[1][0][3] == kBoneSpacing);
}

void SequenceGroup() {
    for (const int group : {40, -1}) {
        Model model;
        model.Sequence(0).seqgroup = group;
        g_renderer.Pose(model);
        RequireChain(4);
    }
}

void GroupFile() {
    Model model;
    model.Sequence(0).seqgroup = 1;
    model.Sequence(0).numblends = 9;
    g_renderer.Pose(model);
    RequireChain(4);
    g_entity.player = 1;
    g_renderer.Pose(model);
    RequireChain(4);
}

void NoSequences() {
    Model model;
    model.Header().numseq = 0;
    std::memset(&model.Sequence(0), 0x7f, sizeof(mstudioseqdesc_t));
    g_renderer.Pose(model);
    RequireChain(4);
}

void FrameRate() {
    Model model;
    model.Sequence(0).fps = NAN;
    g_entity.curstate.framerate = 1;
    g_renderer.Pose(model);
    RequireChain(4);
}

void PreviousSequence() {
    for (const int player : {0, 1}) {
        Model model;
        g_entity.player = player;
        g_entity.latched.prevsequence = -kBadIndex;
        g_entity.latched.sequencetime = 1;
        g_renderer.Pose(model);
        RequireChain(4);
    }
}

void AttachmentBone() {
    Model model;
    model.At<mstudioattachment_t>(model.attachments).bone = kBadIndex;
    g_renderer.Pose(model);
    g_renderer.StudioCalcAttachments();
}

void AttachmentCount() {
    Model model;
    model.Add(4 * sizeof(mstudioattachment_t));
    model.Header().numattachments = 5;
    g_renderer.Pose(model);
    g_renderer.StudioCalcAttachments();
    REQUIRE(g_entity.attachment[0][0] == kBoneSpacing + 1.0f);
}

void WeaponAttachments() {
    for (const int count : {-1, 5}) {
        Model player;
        Model weapon;
        weapon.Add(4 * sizeof(mstudioattachment_t));
        weapon.Header().numattachments = count;
        g_renderer.Load(player);
        g_weapon.cache.data = &weapon.Header();
        DrawPlayer(STUDIO_RENDER, kWeaponModel);
    }
    REQUIRE(g_submissions == 4);
}

void WeaponMissing() {
    Model player;
    g_renderer.Load(player);
    DrawPlayer(STUDIO_RENDER | STUDIO_EVENTS, kMissingModel);
    REQUIRE(g_submissions == 1);
}

void WeaponType() {
    Model player;
    std::vector<unsigned char> sprite(8);
    g_renderer.Load(player);
    g_weapon.type = mod_sprite;
    g_weapon.cache.data = sprite.data();
    DrawPlayer(STUDIO_RENDER | STUDIO_EVENTS, kWeaponModel);
    REQUIRE(g_submissions == 1);
}

void PlayerType() {
    std::vector<unsigned char> sprite(8);
    g_player.type = mod_sprite;
    g_player.cache.data = sprite.data();
    DrawPlayer(STUDIO_RENDER | STUDIO_EVENTS, 0);
    REQUIRE(g_submissions == 0);
}

// The server poses the hitboxes of a standing player once per movement command: every 10 ms, the legs turn towards the
// view until a step is shorter than shortestStep degrees.
float ServerLegLag(float yaw, double seconds, float shortestStep) {
    constexpr float kCommandSeconds = 0.01f;
    constexpr float kFastTurn = 3.5f;
    constexpr float kSlowTurn = 0.05f;
    float lag = yaw;
    float speed = 0.0f;
    for (int command = 0; command < static_cast<int>(seconds / kCommandSeconds); ++command) {
        if (lag > 90.0f) {
            speed = kFastTurn;
        } else if (lag < 5.0f) {
            speed = kSlowTurn;
        }
        const float step = lag * kCommandSeconds * speed;
        lag -= step < shortestStep ? 0.0f : step;
    }
    return lag;
}

void RequireLegsFollowServer(float shortestStep) {
    constexpr double kSeconds = 2.0;
    constexpr float kTolerance = 1.0f;
    for (float yaw : {95.0f, 120.0f, 170.0f}) {
        const float server = ServerLegLag(yaw, kSeconds, shortestStep);
        for (double framesPerSecond : {60.0, 100.0, 144.0, 240.0, 360.0, 1000.0}) {
            const float drawn = g_renderer.StandAndTurn(yaw, framesPerSecond, kSeconds);
            if (std::abs(drawn - server) > kTolerance) {
                std::fprintf(stderr, "turned %.0f at %.0f FPS: legs lag %.1f degrees, on the server %.1f\n",
                    yaw, framesPerSecond, drawn, server);
                Require(false, "a standing player's legs should turn as far as on the server");
            }
        }
    }
}

void StandingTurn() {
    constexpr float kOriginalShortestStep = 1.0f;
    constexpr float kReGameDLLShortestStep = 0.1f;
    g_movementVersion = "";
    RequireLegsFollowServer(kOriginalShortestStep);
    g_movementVersion = "1.0";
    RequireLegsFollowServer(kReGameDLLShortestStep);
}

long Zero() {
    return 0;
}

void Print(char*, ...) {
}

template <class Result, class... Arguments> void Ignore(Result (*&function)(Arguments...)) {
    function = [](Arguments...) -> Result {
        if constexpr (!std::is_void_v<Result>) {
            return Result();
        }
    };
}

template <class Table> void FillTable(Table& table) {
    auto* entries = reinterpret_cast<void**>(&table);
    for (std::size_t i = 0; i < sizeof(table) / sizeof(void*); ++i) {
        entries[i] = reinterpret_cast<void*>(Zero);
    }
}

void InstallEngine() {
    static triangleapi_t triangles;
    FillTable(IEngineStudio);
    FillTable(gEngfuncs);
    FillTable(triangles);
    auto& engine = IEngineStudio;
    engine.Mem_Calloc = [](int count, std::size_t size) {
        return std::calloc(count, size);
    };
    engine.Cache_Check = [](cache_user_s* cache) {
        return cache->data;
    };
    engine.LoadCacheFile = [](char*, cache_user_s* cache) {
        cache->data = nullptr;
    };
    engine.GetCvar = [](const char*) {
        return &g_zero;
    };
    engine.GetModelCounters = [](int** first, int** second) {
        *first = &g_drawnModels;
        *second = &g_drawnModels;
    };
    engine.StudioGetBoneTransform = [] {
        return reinterpret_cast<float****>(g_bones);
    };
    engine.StudioGetLightTransform = [] {
        return reinterpret_cast<float****>(g_lights);
    };
    engine.StudioGetAliasTransform = [] {
        return reinterpret_cast<float***>(g_alias);
    };
    engine.StudioGetRotationMatrix = [] {
        return reinterpret_cast<float***>(g_rotation);
    };
    engine.IsHardware = [] {
        return 1;
    };
    engine.StudioCheckBBox = [] {
        return 1;
    };
    engine.GetCurrentEntity = [] {
        return &g_entity;
    };
    engine.PlayerInfo = [](int) {
        return &g_info;
    };
    engine.GetTimes = [](int* frame, double* time, double* oldTime) {
        *frame = 1;
        *time = 1;
        *oldTime = 0.9;
    };
    engine.Mod_Extradata = [](model_t* model) {
        return model->cache.data;
    };
    engine.GetModelByIndex = [](int index) {
        return index == kWeaponModel ? &g_weapon : nullptr;
    };
    engine.SetupPlayerModel = [](int) {
        return &g_player;
    };
    engine.StudioDrawPoints = [] {
        ++g_submissions;
    };
    Ignore(engine.GetChromeSprite);
    Ignore(engine.GetViewInfo);
    Ignore(engine.GetAliasScale);
    Ignore(engine.StudioSetHeader);
    Ignore(engine.SetRenderModel);
    Ignore(engine.StudioDynamicLight);
    Ignore(engine.StudioEntityLight);
    Ignore(engine.StudioSetupLighting);
    Ignore(engine.StudioSetRemapColors);
    Ignore(engine.StudioClientEvents);
    Ignore(engine.StudioSetupModel);
    Ignore(engine.SetupRenderer);
    Ignore(engine.RestoreRenderer);
    Ignore(engine.GL_SetRenderMode);
    Ignore(engine.GL_StudioDrawShadow);
    Ignore(engine.SetForceFaceFlags);
    Ignore(engine.GetForceFaceFlags);
    Ignore(engine.SetChromeOrigin);
    gEngfuncs.Con_DPrintf = Print;
    gEngfuncs.GetEntityByIndex = [](int) {
        return &g_entity;
    };
    gEngfuncs.GetLocalPlayer = [] {
        return &g_entity;
    };
    gEngfuncs.GetViewModel = []() -> cl_entity_t* {
        return nullptr;
    };
    gEngfuncs.GetMaxClients = [] {
        return static_cast<int>(MAX_PLAYERS);
    };
    gEngfuncs.ServerInfo_ValueForKey = [](const char* key) {
        return std::strcmp(key, "pmove") == 0 ? g_movementVersion : "";
    };
    gEngfuncs.pTriAPI = &triangles;
    gEngfuncs.pfnGetCvarPointer = [](const char*) {
        return &g_zero;
    };
    gEngfuncs.pfnRegisterVariable = [](char*, char*, int) {
        return &g_zero;
    };
    cl_shadows = &g_zero;
    g_renderer.Init();
    g_player.type = mod_studio;
    g_weapon.type = mod_studio;
    g_entity.model = &g_player;
}

} // namespace

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> scenarios = {
        {"valid", Valid},
        {"full-size", FullSize},
        {"bone-count", BoneCount},
        {"bone-name", BoneName},
        {"controller-count", ControllerCount},
        {"controller-reference", ControllerReference},
        {"motion-bone", MotionBone},
        {"parent", Parent},
        {"sequence-group", SequenceGroup},
        {"group-file", GroupFile},
        {"no-sequences", NoSequences},
        {"frame-rate", FrameRate},
        {"previous-sequence", PreviousSequence},
        {"attachment-bone", AttachmentBone},
        {"attachment-count", AttachmentCount},
        {"weapon-attachments", WeaponAttachments},
        {"weapon-missing", WeaponMissing},
        {"weapon-type", WeaponType},
        {"player-type", PlayerType},
        {"standing-turn", StandingTurn},
    };
    const auto scenario = argc == 2 ? scenarios.find(argv[1]) : scenarios.end();
    if (scenario == scenarios.end()) {
        std::fprintf(stderr, "usage: cs_studio_models <scenario>\n");
        return 2;
    }
    InstallEngine();
    scenario->second();
    return 0;
}
