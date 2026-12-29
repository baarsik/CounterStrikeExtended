// Checks what the radar still marks in fog that the player cannot turn off, with the production line-of-sight code and
// invented players, walls and server fog. The limit is a visible share of 5 percent.
#include "../Test.h"

#include "NativeSdk.h"
#include "hud/NativeRadar.h"
#include "hud/radar/policy/RadarPolicy.h"
#include "hud/radar/policy/SmokeRegistry.h"
#include "hud/radar/policy/Visibility.h"

#include "cse_client_features_api.h"

#include <array>
#include <cstdint>

CHud gHUD{};
extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1]{};
cl_enginefunc_t gEngfuncs{};
extern "C" playermove_t* pmove = nullptr;

namespace {
using cse::clientfeatures::ClientFeaturesApi;
using cse::clientfeatures::FeatureState;
using cse::clientfeatures::FogState;
using ncl_math::Vector3;

constexpr int kSelf = 1;
constexpr int kEnemy = 2;
constexpr int kTeammate = 3;
constexpr int kPlayers = 3;
constexpr int kMessage = 7;
constexpr float kFov = 90.0f;
constexpr float kRunSpeed = 320.0f;
constexpr float kStart = 10.0f;
// Longer than the radar waits between two looks.
constexpr float kNextLook = 0.1f;

constexpr std::uint32_t kMatched = 1;
constexpr std::uint32_t kFree = 2;

// Dense matched fog: exp(-(0.001 * z)^2) is 0.051 at 1725 units and 0.049 at 1736.
constexpr float kMatchedDensity = 0.001f;
constexpr float kMatchedClear = 1725.0f;
constexpr float kMatchedHidden = 1736.0f;
// Flat fog of 1.5 times the density 0.0004: exp(-(0.0006 * z)^2) is 0.0505 at 2880 units and 0.0494 at 2890.
constexpr float kReplacedDensity = 0.0004f;
constexpr float kReplacedClear = 2880.0f;
constexpr float kReplacedHidden = 2890.0f;
// Free fog of the same density everywhere: exp(-0.001 * distance) is 0.0503 at 2990 units and 0.0497 at 3001.
constexpr float kFreeDensity = 0.001f;
constexpr float kFreeClear = 2990.0f;
constexpr float kFreeHidden = 3001.0f;

struct Service {
    bool hasLine = false;
    FogState line{};
    // Whether the client knows the feature at all, and the version in use.
    bool known = false;
    std::uint32_t version = 0;
    int fogReads = 0;
    int stateReads = 0;
};

Service service;
std::array<cl_entity_t, kPlayers + 1> players{};
playermove_t playerMove{};
event_api_t events{};
bool wall = false;
// What lies below the height of waterSurface.
int waterContents = CONTENTS_EMPTY;
constexpr float kNoWater = -4096.0f;
float waterSurface = kNoWater;

std::uint32_t CSE_ABI_CALL CountFeatures() {
    return 0;
}

const char* CSE_ABI_CALL FeatureName(std::uint32_t) {
    return nullptr;
}

bool CSE_ABI_CALL ReadState(const char* name, FeatureState* state) {
    ++service.stateReads;
    if (!service.known || std::strcmp(name, "volumetric_fog") != 0 || state->size < sizeof(FeatureState)) {
        return false;
    }
    state->version = service.version;
    return true;
}

bool CSE_ABI_CALL ReadFog(FogState* fog) {
    ++service.fogReads;
    if (!service.hasLine || fog->size < sizeof(FogState)) {
        return false;
    }
    *fog = service.line;
    return true;
}

ClientFeaturesApi features{sizeof(ClientFeaturesApi), cse::clientfeatures::ClientFeaturesVersion, CountFeatures,
                           FeatureName, ReadState, ReadFog};

void* EngineFactory(const char* name, int*) {
    const bool wanted = std::strcmp(name, cse::clientfeatures::ClientFeaturesInterface) == 0;
    return wanted ? &features : nullptr;
}

pmtrace_t TraceLine(float*, float*, int, int (*)(physent_t*)) {
    pmtrace_t trace{};
    trace.fraction = wall ? 0.5f : 1.0f;
    return trace;
}

int PointContents(float* point, int*) {
    return point[2] < waterSurface ? waterContents : CONTENTS_EMPTY;
}

void PreparePlayers() {
    events.EV_SetUpPlayerPrediction = [](int, int) {};
    events.EV_PushPMStates = [] {};
    events.EV_PopPMStates = [] {};
    events.EV_SetTraceHull = [](int) {};
    gEngfuncs.pEventAPI = &events;
    gEngfuncs.GetMaxClients = [] { return kPlayers; };
    gEngfuncs.GetLocalPlayer = [] { return &players[kSelf]; };
    gEngfuncs.GetEntityByIndex = [](int index) { return &players[index]; };
    gEngfuncs.GetClientTime = [] { return kStart; };
    gEngfuncs.pfnGetScreenFade = [](screenfade_t*) {};
    gEngfuncs.PM_PointContents = PointContents;
    playerMove.PM_PlayerTraceEx = TraceLine;
    pmove = &playerMove;
    gHUD.m_iFOV = static_cast<int>(kFov);
}
} // namespace

// The player stands at the origin and looks along +x. The teammate is dead until a test needs him.
class RadarFogTest {
  protected:
    RadarPolicy policy;
    SmokeRegistry smoke;
    radar::integration::Performance performance;
    RadarVisibility visibility{smoke, performance};
    float time = kStart;

    void SetUp() {
        PreparePlayers();
        service = {};
        wall = false;
        waterContents = CONTENTS_WATER;
        waterSurface = kNoWater;
        // No test changes anything else of a player.
        for (cl_entity_t& player : players) {
            Vector3::Ref(player.curstate.origin) = {};
            Vector3::Ref(player.angles) = {};
            player.player = TRUE;
            player.curstate.messagenum = kMessage;
        }
        g_PlayerExtraInfo[kSelf] = {TEAM_CT, false};
        g_PlayerExtraInfo[kEnemy] = {TEAM_TERRORIST, false};
        g_PlayerExtraInfo[kTeammate] = {TEAM_CT, true};
        SetView({0.0f, 0.0f, PM_VEC_VIEW}, 0.0f);
        NativeRadar_SetEngineFactory(EngineFactory);
    }

    static void SetView(const Vector3& eye, float yaw) {
        Vector3::Ref(g_MainViewOrigin) = eye;
        Vector3::Ref(g_MainViewAngles) = {0.0f, yaw, 0.0f};
    }

    static void Place(int player, const Vector3& position) {
        Vector3::Ref(players[player].curstate.origin) = position;
    }

    void AddTeammate(const Vector3& position, float yaw) {
        g_PlayerExtraInfo[kTeammate].dead = false;
        Place(kTeammate, position);
        players[kTeammate].angles[1] = yaw;
        policy.BeginFrame(time, kRunSpeed, true);
        policy.ObserveAlly(kTeammate, true, {position.x, position.y}, position);
        CHECK_TRUE(policy.IsAllyRevealed(kTeammate));
    }

    static void SetFog(std::uint32_t kind, float density, bool locked = true) {
        service.hasLine = true;
        service.line = {};
        service.line.size = sizeof(FogState);
        service.line.locked = locked ? 1 : 0;
        service.line.kind = kind;
        service.line.density = density;
    }

    static void DrawFree() {
        service.known = true;
        service.version = 1;
    }

    void Look() {
        time += kNextLook;
        visibility.Update(kSelf, RadarTeam::CounterTerrorist, false, time, policy);
    }

    bool SeesEnemy(const Vector3& position) {
        Place(kEnemy, position);
        Look();
        Vector3 seen;
        float yaw = 0.0f;
        return visibility.IsEnemyVisible(kEnemy, seen, yaw);
    }

    bool SeesBomb(const Vector3& position) {
        Look();
        return visibility.CheckPointVisible(position, time);
    }

    void RequireLimit(float clear, float hidden) {
        CHECK_TRUE(SeesEnemy({clear, 0.0f, 0.0f}));
        CHECK_FALSE(SeesEnemy({hidden, 0.0f, 0.0f}));
        CHECK_TRUE(SeesBomb({clear, 0.0f, 0.0f}));
        CHECK_FALSE(SeesBomb({hidden, 0.0f, 0.0f}));
    }

    void RequireNoLimit() {
        constexpr float kFarAway = 8000.0f;
        CHECK_TRUE(SeesEnemy({kFarAway, 0.0f, 0.0f}));
        CHECK_TRUE(SeesBomb({kFarAway, 0.0f, 0.0f}));
    }
};

RADAR_TEST_F(RadarFogTest, MatchedFogHidesTheSameHoweverItIsDrawn) {
    SetFog(kMatched, kMatchedDensity);
    // Drawn flat, because this client does not know the feature.
    RequireLimit(kMatchedClear, kMatchedHidden);
    // Known, but turned off by the player or impossible for the renderer.
    service.known = true;
    RequireLimit(kMatchedClear, kMatchedHidden);
    service.version = 1;
    RequireLimit(kMatchedClear, kMatchedHidden);
}

RADAR_TEST_F(RadarFogTest, FreeFogHidesWhatThisClientDraws) {
    SetFog(kFree, kFreeDensity);
    DrawFree();
    RequireLimit(kFreeClear, kFreeHidden);
}

RADAR_TEST_F(RadarFogTest, FreeFogCountsAsItsFlatReplacementWhenDrawnFlat) {
    SetFog(kFree, kReplacedDensity);
    RequireLimit(kReplacedClear, kReplacedHidden);
    service.known = true;
    RequireLimit(kReplacedClear, kReplacedHidden);
    // Drawn as free fog, exp(-0.0004 * distance) is 0.31 there.
    service.version = 1;
    CHECK_TRUE(SeesEnemy({kReplacedHidden, 0.0f, 0.0f}));
    CHECK_TRUE(SeesBomb({kReplacedHidden, 0.0f, 0.0f}));
}

// The fog gets thinner above the ground, so the higher of the two points on a target stays clear longer. From
// the eye at 17 to the head at 22 units the mean density is 0.9618 of that on the ground: 5 percent at 3115 units.
// The feet are hidden from 3047 units on.
RADAR_TEST_F(RadarFogTest, FreeFogThinsOutWithHeight) {
    constexpr int kFalloff = 500;
    SetFog(kFree, kFreeDensity);
    service.line.falloff = kFalloff;
    DrawFree();
    RequireLimit(3105.0f, 3125.0f);
    // Fog that thins out only from 4096 units on has its full density here.
    constexpr int kHighBase = 4096;
    service.line.base = kHighBase;
    RequireLimit(kFreeClear, kFreeHidden);
}

// Flat and matched fog measure along the view, so they are thinner toward the edge of the screen. Free fog is not.
RADAR_TEST_F(RadarFogTest, DepthCountsForMatchedFogAndDistanceForFreeFog) {
    SetFog(kMatched, kMatchedDensity);
    CHECK_TRUE(SeesEnemy({kMatchedClear, kMatchedClear, 0.0f}));
    CHECK_TRUE(SeesBomb({kMatchedClear, -kMatchedClear, 0.0f}));
    CHECK_FALSE(SeesEnemy({kMatchedHidden, kMatchedHidden, 0.0f}));
    CHECK_FALSE(SeesBomb({kMatchedHidden, -kMatchedHidden, 0.0f}));

    // 2110 and 2125 units to both sides are 2984 and 3005 units away.
    SetFog(kFree, kFreeDensity);
    DrawFree();
    CHECK_TRUE(SeesEnemy({2110.0f, 2110.0f, 0.0f}));
    CHECK_FALSE(SeesEnemy({2125.0f, 2125.0f, 0.0f}));
}

// The depth of matched fog follows the view up and down too. Along a view 45 degrees up or down, a target that is as
// far away sideways as in height has a depth of 1.4142 times that distance at its feet. Its head, 22 units higher, is
// 15.6 units nearer in depth when it stands below, and as much deeper when it stands above.
RADAR_TEST_F(RadarFogTest, DepthFollowsTheViewUpAndDown) {
    constexpr float kHalfDown = 45.0f;
    const auto below = [](float away) { return Vector3{away, 0.0f, PM_VEC_VIEW - away}; };
    const auto above = [](float away) { return Vector3{away, 0.0f, PM_VEC_VIEW + away}; };
    SetFog(kMatched, kMatchedDensity);

    // The heads are at depths of 1725 and 1737 units.
    g_MainViewAngles[0] = kHalfDown;
    CHECK_TRUE(SeesEnemy(below(1231.0f)));
    CHECK_TRUE(SeesBomb(below(1231.0f)));
    CHECK_FALSE(SeesEnemy(below(1239.0f)));
    CHECK_FALSE(SeesBomb(below(1239.0f)));

    // The feet are at depths of 1725 and 1737 units.
    g_MainViewAngles[0] = -kHalfDown;
    CHECK_TRUE(SeesEnemy(above(1220.0f)));
    CHECK_TRUE(SeesBomb(above(1220.0f)));
    CHECK_FALSE(SeesEnemy(above(1228.0f)));
    CHECK_FALSE(SeesBomb(above(1228.0f)));

    // Looking level, the player has the same target at a depth of only 1228 units.
    g_MainViewAngles[0] = 0.0f;
    CHECK_TRUE(SeesEnemy(above(1228.0f)));
}

RADAR_TEST_F(RadarFogTest, FogThatCanBeTurnedOffHidesNothing) {
    SetFog(kMatched, kMatchedDensity, false);
    RequireNoLimit();
    SetFog(kFree, kFreeDensity, false);
    RequireNoLimit();
    DrawFree();
    RequireNoLimit();
}

RADAR_TEST_F(RadarFogTest, NothingChangesWithoutLineOrService) {
    RequireNoLimit();

    SetFog(kMatched, kMatchedDensity);
    NativeRadar_SetEngineFactory(nullptr);
    RequireNoLimit();
    NativeRadar_SetEngineFactory([](const char*, int*) -> void* { return nullptr; });
    RequireNoLimit();
    NativeRadar_SetEngineFactory(EngineFactory);
    RequireLimit(kMatchedClear, kMatchedHidden);
}

RADAR_TEST_F(RadarFogTest, FogWithoutDensityHidesNothing) {
    SetFog(kMatched, 0.0f);
    RequireNoLimit();
}

// A teammate's own eyes and view direction count, not those of the player.
RADAR_TEST_F(RadarFogTest, TeammateSeesThroughHisOwnFog) {
    SetFog(kMatched, kMatchedDensity);
    constexpr float kFarSide = 5000.0f;
    constexpr float kWest = 180.0f;
    AddTeammate({kFarSide, 0.0f, 0.0f}, kWest);
    CHECK_TRUE(SeesEnemy({kFarSide - kMatchedClear, 0.0f, 0.0f}));
    CHECK_FALSE(SeesEnemy({kFarSide - kMatchedHidden, 0.0f, 0.0f}));
    CHECK_TRUE(SeesBomb({kFarSide - kMatchedClear, 0.0f, 0.0f}));
    CHECK_FALSE(SeesBomb({kFarSide - kMatchedHidden, 0.0f, 0.0f}));

    // Looking half to the side, he has the same enemy at a depth of 1736 * cos 45 = 1228 units.
    constexpr float kSouthWest = 225.0f;
    AddTeammate({kFarSide, 0.0f, 0.0f}, kSouthWest);
    CHECK_TRUE(SeesEnemy({kFarSide - kMatchedHidden, 0.0f, 0.0f}));
}

// With the eyes under water a player sees the water's own fog instead of the server's.
RADAR_TEST_F(RadarFogTest, FogHidesNothingFromEyesUnderWater) {
    constexpr float kAboveEyes = PM_VEC_VIEW + 1.0f;
    constexpr float kBelowEyes = PM_VEC_VIEW - 1.0f;
    SetFog(kMatched, kMatchedDensity);
    waterSurface = kBelowEyes;
    RequireLimit(kMatchedClear, kMatchedHidden);
    waterSurface = kAboveEyes;
    RequireNoLimit();
    waterContents = CONTENTS_SLIME;
    RequireNoLimit();
    // The current of a river.
    waterContents = CONTENTS_CURRENT_DOWN;
    RequireNoLimit();
    // A ladder is no water.
    waterContents = CONTENTS_LADDER;
    RequireLimit(kMatchedClear, kMatchedHidden);

    SetFog(kFree, kFreeDensity);
    DrawFree();
    RequireLimit(kFreeClear, kFreeHidden);
    waterContents = CONTENTS_WATER;
    RequireNoLimit();
}

// The eyes of each viewer count: here the player is under water and the teammate above it, then the other way around.
RADAR_TEST_F(RadarFogTest, OnlyTheViewerUnderWaterSeesWithoutTheFog) {
    constexpr float kDepth = 200.0f;
    constexpr float kBehind = 6000.0f;
    constexpr float kEast = 0.0f;
    SetFog(kMatched, kMatchedDensity);
    waterSurface = kDepth / 2.0f;
    SetView({0.0f, 0.0f, kDepth + PM_VEC_VIEW}, kEast);
    CHECK_FALSE(SeesEnemy({kMatchedHidden, 0.0f, kDepth}));

    AddTeammate({-kBehind, 0.0f, 0.0f}, kEast);
    CHECK_TRUE(SeesEnemy({kMatchedHidden, 0.0f, kDepth}));
    AddTeammate({-kBehind, 0.0f, kDepth}, kEast);
    CHECK_FALSE(SeesEnemy({kMatchedHidden, 0.0f, kDepth}));
    SetView({0.0f, 0.0f, PM_VEC_VIEW}, kEast);
    CHECK_TRUE(SeesEnemy({kMatchedHidden, 0.0f, kDepth}));
}

RADAR_TEST_F(RadarFogTest, WallsAndSmokeStillHide) {
    constexpr float kNear = 1000.0f;
    SetFog(kMatched, kMatchedDensity);
    CHECK_TRUE(SeesEnemy({kNear, 0.0f, 0.0f}));
    wall = true;
    CHECK_FALSE(SeesEnemy({kNear, 0.0f, 0.0f}));
    CHECK_FALSE(SeesBomb({kNear, 0.0f, 0.0f}));
    wall = false;
    // The cloud has its full size a few seconds after it starts, and is reported once a second.
    constexpr float kGrown = 2.0f;
    smoke.OnSmoke({kNear / 2.0f, 0.0f, 0.0f}, true, time);
    time += kGrown;
    smoke.OnSmoke({kNear / 2.0f, 0.0f, 0.0f}, true, time);
    CHECK_FALSE(SeesEnemy({kNear, 0.0f, 0.0f}));
    CHECK_FALSE(SeesBomb({kNear, 0.0f, 0.0f}));
}

// Every sight line of one look uses the same answer of the engine, and so do the objectives until the next look.
RADAR_TEST_F(RadarFogTest, OneLookAsksTheEngineOnce) {
    SetFog(kFree, kFreeDensity);
    AddTeammate({0.0f, 100.0f, 0.0f}, 0.0f);
    CHECK_FALSE(SeesEnemy({kFreeHidden, 0.0f, 0.0f}));
    CHECK_FALSE(visibility.CheckPointVisible({kFreeHidden, 0.0f, 0.0f}, time));
    CHECK_EQ(service.fogReads, 1);
    CHECK_EQ(service.stateReads, 1);

    // Too early for another look.
    visibility.Update(kSelf, RadarTeam::CounterTerrorist, false, time, policy);
    service.hasLine = false;
    CHECK_FALSE(visibility.CheckPointVisible({kFreeHidden, 0.0f, 0.0f}, time));
    CHECK_EQ(service.fogReads, 1);

    // The next map has no fog.
    RequireNoLimit();
}
