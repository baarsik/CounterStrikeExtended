#include "features.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "half.h"
#include "world.h"

namespace cse::botbrain {

namespace {

constexpr float Pi = 3.14159265358979323846f;
constexpr float DegreesToRadians = Pi / 180.0f;
constexpr float RadiansToDegrees = 180.0f / Pi;
constexpr float HalfCircle = 180.0f;
constexpr float FullCircle = 360.0f;

// Player geometry from the game: view heights (VEC_VIEW, VEC_DUCK_VIEW) and
// hull half heights above the origin.
constexpr float StandingViewHeight = 17.0f;
constexpr float DuckingViewHeight = 12.0f;
constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;
constexpr float HullHalfWidth = 16.0f;
// The server links entities one unit beyond their bounds (SV_LinkEdict).
constexpr float LinkMargin = 1.0f;
// ReGameDLL moves a ducked player's visibility origin down by the difference
// of the hull heights (SetupVisibility).
constexpr float DuckedVisibilityShift = StandingHalfHeight - DuckingHalfHeight;
// The highest pitch a player can look up or down.
constexpr float MaxPitch = 89.0f;

// How a seen enemy is remembered, and how velocities are estimated from
// observed positions.
constexpr float MemorySeconds = 5.0f;
constexpr float MaxVelocityGap = 0.25f;
constexpr float MinVelocityGap = 0.001f;
constexpr float MaxPlausibleSpeed = 2000.0f;

// Half angles of the view the game draws: enemies inside it count as in view.
constexpr float ViewHalfWidthDegrees = 50.0f;
constexpr float ViewHalfHeightDegrees = 40.0f;

// Feature scales.
constexpr float SpeedScale = 250.0f;
constexpr float HealthScale = 100.0f;
constexpr float RoundTimeScale = 120.0f;
constexpr float MaxRoundTimeFeature = 2.5f;
constexpr float PitchScale = 90.0f;
constexpr float PunchScale = 10.0f;
constexpr float RateScale = 360.0f;
constexpr float MaxRateFeature = 8.0f;
constexpr float MaxDecisionGapFeature = 4.0f;
// Hold times in seconds; players rarely hold a key or turn longer than this.
constexpr float MaxHoldSeconds = 4.0f;
constexpr float DistanceScale = 1024.0f;
constexpr float MaxDistanceFeature = 4.0f;
constexpr float RayLength = 1024.0f;
constexpr float VerticalProbe = 256.0f;
constexpr float DropProbeStep = 64.0f;
constexpr float MaxVerticalFeature = 2.0f;
constexpr float GoalDistanceScale = 4096.0f;
constexpr float AimYawScale = 180.0f;
constexpr float AimPitchScale = 90.0f;
constexpr float FineAimDegrees = 10.0f;
// First sightings per minute spent in an area; busy chokepoints see a few.
constexpr float ThreatRateScale = 10.0f;
static_assert(ThreatPlaceCount == ThreatSlots, "a threat feature block per place a threat cell holds");

// Commands: a key counts as held above this move value, and a move slower
// than WalkThreshold is walking (the walk key scales moves by
// cl_movespeedkey, 0.52, below every running speed).
constexpr float HeldMove = 1.0f;
constexpr float WalkThreshold = 140.0f;
// Move values a bot sends; the server clips them to the weapon's speed.
constexpr float RunMove = 400.0f;
constexpr float WalkMove = 120.0f;
constexpr float InverseSqrtTwo = 0.70710678f;

enum WeaponCategory : int {
    WeaponNone = 0,
    WeaponKnife,
    WeaponPistol,
    WeaponShotgun,
    WeaponSubmachineGun,
    WeaponRifle,
    WeaponSniper,
    WeaponMachineGun,
    WeaponGrenade,
    WeaponBomb,
};

struct WeaponInfo {
    int category;
    int maxClip;   // 0 without a magazine
};

// By Counter-Strike weapon id (WEAPON_*); id 2 is unused.
constexpr WeaponInfo Weapons[WeaponIdCount] = {
    { WeaponNone, 0 },           // 0 none
    { WeaponPistol, 13 },        // 1 p228
    { WeaponNone, 0 },           // 2 unused
    { WeaponSniper, 10 },        // 3 scout
    { WeaponGrenade, 0 },        // 4 hegrenade
    { WeaponShotgun, 7 },        // 5 xm1014
    { WeaponBomb, 0 },           // 6 c4
    { WeaponSubmachineGun, 30 }, // 7 mac10
    { WeaponRifle, 30 },         // 8 aug
    { WeaponGrenade, 0 },        // 9 smokegrenade
    { WeaponPistol, 30 },        // 10 elite
    { WeaponPistol, 20 },        // 11 fiveseven
    { WeaponSubmachineGun, 25 }, // 12 ump45
    { WeaponSniper, 30 },        // 13 sg550
    { WeaponRifle, 35 },         // 14 galil
    { WeaponRifle, 25 },         // 15 famas
    { WeaponPistol, 12 },        // 16 usp
    { WeaponPistol, 20 },        // 17 glock18
    { WeaponSniper, 10 },        // 18 awp
    { WeaponSubmachineGun, 30 }, // 19 mp5navy
    { WeaponMachineGun, 100 },   // 20 m249
    { WeaponShotgun, 8 },        // 21 m3
    { WeaponRifle, 30 },         // 22 m4a1
    { WeaponSubmachineGun, 30 }, // 23 tmp
    { WeaponSniper, 20 },        // 24 g3sg1
    { WeaponGrenade, 0 },        // 25 flashbang
    { WeaponPistol, 7 },         // 26 deagle
    { WeaponRifle, 30 },         // 27 sg552
    { WeaponRifle, 30 },         // 28 ak47
    { WeaponKnife, 0 },          // 29 knife
    { WeaponSubmachineGun, 50 }, // 30 p90
};

const WeaponInfo &InfoFor(int weaponId) {
    return Weapons[weaponId >= 0 && weaponId < WeaponIdCount ? weaponId : 0];
}

float WrapAngle(float degrees) {
    const float wrapped = std::fmod(degrees + HalfCircle, FullCircle);
    return (wrapped < 0.0f ? wrapped + FullCircle : wrapped) - HalfCircle;
}

float Clamp(float value, float limit) {
    return std::clamp(value, -limit, limit);
}

bool IsCombatTeam(int team) {
    return team == BB_TEAM_TERRORIST || team == BB_TEAM_CT;
}

// Horizontal axes of a view yaw.
struct Frame {
    float forwardX;
    float forwardY;

    explicit Frame(float yawDegrees)
        : forwardX(std::cos(yawDegrees * DegreesToRadians)), forwardY(std::sin(yawDegrees * DegreesToRadians)) {
    }

    // A world vector as forward, left and up components.
    Vec3 Local(const Vec3 &value) const {
        return Vec3(value.x * forwardX + value.y * forwardY, -value.x * forwardY + value.y * forwardX, value.z);
    }

    // A world direction for an angle measured left of forward.
    Vec3 Direction(float degreesLeft) const {
        const float cosine = std::cos(degreesLeft * DegreesToRadians);
        const float sine = std::sin(degreesLeft * DegreesToRadians);
        return Vec3(forwardX * cosine - forwardY * sine, forwardY * cosine + forwardX * sine, 0.0f);
    }
};

float ViewHeight(bool ducking) {
    return ducking ? DuckingViewHeight : StandingViewHeight;
}

float HalfHeight(bool ducking) {
    return ducking ? DuckingHalfHeight : StandingHalfHeight;
}

// Yaw and pitch (positive down) from one point towards another, in degrees.
void AnglesTowards(const Vec3 &from, const Vec3 &to, float &yaw, float &pitch) {
    const Vec3 offset = to - from;
    yaw = std::atan2(offset.y, offset.x) * RadiansToDegrees;
    pitch = -std::atan2(offset.z, Length2D(offset)) * RadiansToDegrees;
}

// Whether a sight line from eye reaches the head, chest or knees of a player
// at origin. Without map data every player that no smoke hides counts as visible.
bool CanSee(const World &world, const Vec3 &eye, const Vec3 &origin, bool ducking, bool throughSmoke = false) {
    const Vec3 points[] = { origin + Vec3(0.0f, 0.0f, ViewHeight(ducking)), origin,
        origin - Vec3(0.0f, 0.0f, HalfHeight(ducking) * 0.5f) };
    for (const Vec3 &point : points) {
        if (SightLine(world, eye, point, throughSmoke)) {
            return true;
        }
    }

    return false;
}

// Writes values in order into a block of features.
class Writer {
public:
    Writer(Features &features, int offset) : m_features(features), m_index(offset) {
    }

    void Put(float value) {
        m_features[static_cast<std::size_t>(m_index++)] = value;
    }

    void PutFlag(bool value) {
        Put(value ? 1.0f : 0.0f);
    }

    void PutOneHot(int value, int count) {
        for (int index = 0; index < count; index++) {
            PutFlag(index == value);
        }
    }

    void Skip(int count) {
        for (int index = 0; index < count; index++) {
            Put(0.0f);
        }
    }

    int Index() const {
        return m_index;
    }

private:
    Features &m_features;
    int m_index;
};

// A player as one slot of the player features.
struct Sighting {
    bool visible = false;
    bool inView = false;
    float age = 0.0f;
    Vec3 origin;
    Vec3 velocity;
    float yaw = 0.0f;
    bool ducking = false;
    int weaponId = 0;
    int entity = 0;
    float order = 0.0f;
};

// How a weapon's bullets go through walls (ReGameDLL's FireBullets3): how
// many walls they pass, how far they jump on from where they strike one, and
// beyond what distance they stop at the first.
struct Penetration {
    int walls;
    float power;
    float range;
};

// By Counter-Strike weapon id: the 7.62 mm, 5.56 mm and .338 rounds of the
// rifles and sniper rifles and the Desert Eagle's .50; the rest pass none.
Penetration PenetrationOf(int weaponId) {
    constexpr Penetration None { 0, 0.0f, 0.0f };
    constexpr Penetration Rifle762 { 1, 39.0f, 5000.0f };
    constexpr Penetration Rifle556 { 1, 35.0f, 4000.0f };
    constexpr Penetration Sniper762 { 2, 39.0f, 5000.0f };
    constexpr Penetration Sniper556 { 1, 35.0f, 4000.0f };
    constexpr Penetration Magnum338 { 2, 45.0f, 8000.0f };
    constexpr Penetration Deagle50 { 1, 30.0f, 1000.0f };
    constexpr int Scout = 3;
    constexpr int Aug = 8;
    constexpr int Sg550 = 13;
    constexpr int Galil = 14;
    constexpr int Famas = 15;
    constexpr int Awp = 18;
    constexpr int M249 = 20;
    constexpr int M4a1 = 22;
    constexpr int G3sg1 = 24;
    constexpr int Deagle = 26;
    constexpr int Sg552 = 27;
    constexpr int Ak47 = 28;
    switch (weaponId) {
    case Ak47:
        return Rifle762;
    case Aug:
    case Galil:
    case Famas:
    case M249:
    case M4a1:
    case Sg552:
        return Rifle556;
    case Scout:
    case G3sg1:
        return Sniper762;
    case Sg550:
        return Sniper556;
    case Awp:
        return Magnum338;
    case Deagle:
        return Deagle50;
    default:
        return None;
    }
}

} // namespace

bool SeesEnemy(const Features &features) {
    for (int slot = 0; slot < EnemySlots; slot++) {
        if (features[static_cast<std::size_t>(PlayerOffset + slot * PlayerSlotFeatures + PlayerVisibleFeature)] > 0.0f) {
            return true;
        }
    }

    return false;
}

bool KnowsEnemy(const Features &features) {
    for (int slot = 0; slot < EnemySlots; slot++) {
        if (features[static_cast<std::size_t>(PlayerOffset + slot * PlayerSlotFeatures + PlayerPresentFeature)] > 0.0f) {
            return true;
        }
    }

    return false;
}

bool SawEnemyWithin(const Features &features, float seconds) {
    for (int slot = 0; slot < EnemySlots; slot++) {
        const std::size_t base = static_cast<std::size_t>(PlayerOffset + slot * PlayerSlotFeatures);
        const float age = features[base + PlayerAgeFeature] * MemorySeconds;
        if (features[base + PlayerPresentFeature] > 0.0f && age <= seconds) {
            return true;
        }
    }

    return false;
}

bool Travelling(const Features &features) {
    return features[static_cast<std::size_t>(IntentOffset + IntentKnownFeature)] > 0.0f
        && features[static_cast<std::size_t>(IntentOffset + IntentInRegionFeature)] <= 0.0f;
}

bool QuietMatters(const Features &features) {
    // First sightings a minute here from which enemies are likely near.
    constexpr float QuietThreatRate = 2.0f;
    // Rifles run faster than this and walk slower.
    constexpr float RunningSpeed = 150.0f;
    constexpr float NoisyMateDistance = 600.0f;
    if (SeesEnemy(features)) {
        return false;
    }

    if (!KnowsEnemy(features) && features[static_cast<std::size_t>(ThreatOffset)] * ThreatRateScale < QuietThreatRate) {
        return false;
    }

    for (int slot = EnemySlots; slot < EnemySlots + TeammateSlots; slot++) {
        const std::size_t base = static_cast<std::size_t>(PlayerOffset + slot * PlayerSlotFeatures);
        const float forward = features[base + PlayerVelocityForwardFeature] * SpeedScale;
        const float left = features[base + PlayerVelocityLeftFeature] * SpeedScale;
        if (features[base + PlayerPresentFeature] > 0.0f
            && features[base + PlayerDistanceFeature] * DistanceScale < NoisyMateDistance
            && std::sqrt(forward * forward + left * left) > RunningSpeed) {
            return false;
        }
    }

    return true;
}

bool VisibleEnemyAim(const Features &features, float &yaw, float &pitch) {
    // Visible enemies come first, the one the bot fights before the rest.
    for (int slot = 0; slot < EnemySlots; slot++) {
        const std::size_t base = static_cast<std::size_t>(PlayerOffset + slot * PlayerSlotFeatures);
        if (features[base + PlayerVisibleFeature] > 0.0f) {
            yaw = features[base + PlayerAimYawFeature] * AimYawScale;
            pitch = features[base + PlayerAimPitchFeature] * AimPitchScale;
            return true;
        }
    }

    return false;
}

float VisibleEnemyAimError(const Features &features) {
    constexpr float NoEnemy = -1.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
    if (!VisibleEnemyAim(features, yaw, pitch)) {
        return NoEnemy;
    }

    return std::sqrt(yaw * yaw + pitch * pitch);
}

float Speed(const Features &features) {
    return features[static_cast<std::size_t>(SelfOffset + SelfSpeedFeature)] * SpeedScale;
}

bool OnLadder(const Features &features) {
    return features[static_cast<std::size_t>(SelfOffset + SelfOnLadderFeature)] > 0.0f;
}

float PitchOffEnemy(const Features &features) {
    const std::size_t enemy = static_cast<std::size_t>(PlayerOffset);
    if (features[enemy + PlayerPresentFeature] <= 0.0f) {
        return 0.0f;
    }

    const float pitch = features[static_cast<std::size_t>(SelfOffset + SelfPitchFeature)] * PitchScale;
    const float enemyPitch = std::clamp(pitch + features[enemy + PlayerAimPitchFeature] * AimPitchScale, -MaxPitch,
        MaxPitch);
    const float highest = std::min(enemyPitch, 0.0f);
    const float lowest = std::max(enemyPitch, 0.0f);
    return std::max({ highest - pitch, pitch - lowest, 0.0f });
}

bool FacesWall(const Features &features, float distance) {
    // Ray features hold the share of RayLength a ray travels.
    return features[static_cast<std::size_t>(GeometryOffset + EyeRayAheadFeature)] * RayLength < distance;
}

int RateBin(float rate) {
    const float magnitude = std::fabs(rate);
    if (!(magnitude >= RateBinEdges[0])) {
        return RateZeroBin;
    }

    int edge = 0;
    while (edge + 1 < RateBinEdgeCount && magnitude >= RateBinEdges[edge + 1]) {
        edge++;
    }

    return rate > 0.0f ? RateZeroBin + 1 + edge : RateZeroBin - 1 - edge;
}

void RateBinRange(int bin, float &low, float &high) {
    bin = std::clamp(bin, 0, RateBinCount - 1);
    if (bin == RateZeroBin) {
        low = -RateBinEdges[0];
        high = RateBinEdges[0];
        return;
    }

    const int edge = bin > RateZeroBin ? bin - RateZeroBin - 1 : RateZeroBin - 1 - bin;
    const float inner = RateBinEdges[edge];
    const float outer = edge + 1 < RateBinEdgeCount ? RateBinEdges[edge + 1] : MaxRate;
    if (bin > RateZeroBin) {
        low = inner;
        high = outer;
    } else {
        low = -outer;
        high = -inner;
    }
}

std::uint8_t ActionButtonsOf(const bb_command &command) {
    std::uint8_t buttons = 0;
    for (int index = 0; index < ActionButtonCount; index++) {
        if ((command.buttons & ActionButtonBits[index]) != 0) {
            buttons = static_cast<std::uint8_t>(buttons | (1u << index));
        }
    }

    return buttons;
}

Action ActionBetween(const bb_command &from, const bb_command &to, float seconds, std::uint8_t buttons) {
    Action action;
    if (seconds > 0.0f) {
        action.yawRate = WrapAngle(to.view_angles.y - from.view_angles.y) / seconds;
        action.pitchRate = WrapAngle(to.view_angles.x - from.view_angles.x) / seconds;
    }

    const auto moveClass = [](float move) {
        return move > HeldMove ? MoveNone + 1 : (move < -HeldMove ? MoveNone - 1 : MoveNone);
    };
    action.forward = moveClass(to.forward_move);
    action.side = moveClass(to.side_move);
    const float magnitude = std::sqrt(to.forward_move * to.forward_move + to.side_move * to.side_move);
    action.walk = magnitude > HeldMove && magnitude < WalkThreshold;
    action.buttons = buttons;
    return action;
}

bb_command CommandFor(const Action &action, const bb_vec3 &previousView, float seconds) {
    bb_command command {};
    command.view_angles.x = std::clamp(previousView.x + action.pitchRate * seconds, -MaxPitch, MaxPitch);
    command.view_angles.y = WrapAngle(previousView.y + action.yawRate * seconds);
    command.view_angles.z = 0.0f;

    const float forward = static_cast<float>(action.forward - MoveNone);
    const float side = static_cast<float>(action.side - MoveNone);
    float speed = action.walk ? WalkMove : RunMove;
    if (forward != 0.0f && side != 0.0f) {
        speed *= InverseSqrtTwo;
    }

    command.forward_move = forward * speed;
    command.side_move = side * speed;
    if (forward != 0.0f) {
        command.buttons = forward > 0.0f ? ForwardKeyBit : BackKeyBit;
    }

    if (side != 0.0f) {
        command.buttons = static_cast<std::uint16_t>(command.buttons | (side > 0.0f ? RightKeyBit : LeftKeyBit));
    }

    for (int index = 0; index < ActionButtonCount; index++) {
        if ((action.buttons & (1u << index)) != 0) {
            command.buttons = static_cast<std::uint16_t>(command.buttons | ActionButtonBits[index]);
        }
    }

    return command;
}

const char *FeatureName(int index) {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> list;
        const auto add = [&list](const std::string &name) {
            list.push_back(name);
        };

        for (const char *name : { "vel_fwd", "vel_left", "vel_up", "speed", "on_ground", "ducking", "on_ladder",
                 "in_water", "health", "armor", "team_t", "team_ct" }) {
            add(std::string("self.") + name);
        }

        for (int weapon = 0; weapon < WeaponIdCount; weapon++) {
            add("self.weapon" + std::to_string(weapon));
        }

        for (const char *name : { "clip", "clip_unknown", "pitch", "yaw_sin", "yaw_cos", "punch_pitch", "punch_yaw",
                 "map_x", "map_y", "map_z" }) {
            add(std::string("self.") + name);
        }

        add("round.bomb_planted");
        add("round.time_left");
        for (const char *name : { "known", "gap", "yaw_rate", "pitch_rate", "forward", "side", "walk", "attack",
                 "attack2", "jump", "duck", "reload", "use", "hold_forward", "hold_side", "hold_attack", "hold_duck",
                 "hold_turn" }) {
            add(std::string("previous.") + name);
        }

        for (const char *height : { "eye", "waist" }) {
            for (int ray = 0; ray < RayDirections; ray++) {
                add(std::string("ray.") + height + std::to_string(ray));
            }
        }

        add("ray.ground");
        add("ray.ceiling");
        for (int ray = 0; ray < DropDirections; ray++) {
            add("ray.drop" + std::to_string(ray));
        }

        add("nav.on_area");
        for (int goal = 0; goal < GoalCount; goal++) {
            for (const char *name :
                { "known", "distance", "way_fwd", "way_left", "way_up", "goal_fwd", "goal_left", "goal_up" }) {
                add("goal" + std::to_string(goal) + "." + name);
            }
        }

        for (const char *name :
            { "in_region", "known", "distance", "way_fwd", "way_left", "way_up", "goal_fwd", "goal_left", "goal_up" }) {
            add(std::string("intent.") + name);
        }

        for (int slot = 0; slot < EnemySlots + TeammateSlots; slot++) {
            const std::string prefix =
                slot < EnemySlots ? "enemy" + std::to_string(slot) : "mate" + std::to_string(slot - EnemySlots);
            for (const char *name : { "present", "visible", "in_view", "age", "fwd", "left", "up", "distance",
                     "aim_yaw", "aim_pitch", "fine_yaw", "fine_pitch", "vel_fwd", "vel_left", "vel_up",
                     "facing_cos", "facing_sin", "ducking" }) {
                add(prefix + "." + name);
            }

            for (int category = 0; category < WeaponCategoryCount; category++) {
                add(prefix + ".weapon" + std::to_string(category));
            }
        }

        add("threat.rate");
        for (int place = 0; place < ThreatPlaceCount; place++) {
            for (const char *name :
                { "share", "aim_yaw", "aim_pitch", "fine_yaw", "fine_pitch", "distance", "height", "in_sight" }) {
                add("threat" + std::to_string(place) + "." + name);
            }
        }

        return list;
    }();

    if (index < 0 || index >= static_cast<int>(names.size())) {
        return "";
    }

    return names[static_cast<std::size_t>(index)].c_str();
}

Vec3 FeetPosition(const bb_player_state &player) {
    return ToVec3(player.origin) - Vec3(0.0f, 0.0f, HalfHeight((player.flags & BB_PLAYER_DUCKING) != 0));
}

Vec3 EyePosition(const bb_player_state &player) {
    return ToVec3(player.origin) + Vec3(0.0f, 0.0f, ViewHeight((player.flags & BB_PLAYER_DUCKING) != 0));
}

bool Blinded(const bb_player_state &player) {
    return (player.flags & BB_PLAYER_BLIND) != 0;
}

bool SightLine(const World &world, const Vec3 &from, const Vec3 &to, bool throughSmoke) {
    return (throughSmoke || !world.Smoke().Blocks(from, to))
        && (!world.HasMapData() || world.Map().LineOfSight(from, to));
}

bool BulletReaches(const World &world, const Vec3 &from, const Vec3 &to, int weaponId) {
    // Bullets jump on by their power times this on concrete, a quarter, on
    // wood the whole of it; the map's materials are not known, and players
    // fire through doors and thin walls, not concrete.
    constexpr float MaterialShare = 0.4f;
    // A bullet that lands this close to its target has reached it.
    constexpr float ReachedDistance = 1.0f;
    if (!world.HasMapData()) {
        return false;
    }

    const Penetration penetration = PenetrationOf(weaponId);
    const float distance = Length(to - from);
    if (distance < ReachedDistance) {
        return true;
    }

    const Vec3 direction = (to - from) * (1.0f / distance);
    Vec3 start = from;
    for (int wall = 0;; wall++) {
        const TraceResult hit = world.Map().Trace(start, to, Hull::Point, TraceMask::Movement);
        if (hit.fraction >= 1.0f || Length(hit.end - to) < ReachedDistance) {
            return true;
        }

        if (wall >= penetration.walls || Length(hit.end - from) > penetration.range) {
            return false;
        }

        start = hit.end + direction * (penetration.power * MaterialShare);
        if (Dot(start - from, direction) >= distance) {
            return true;
        }

        if (world.Map().Trace(start, start, Hull::Point, TraceMask::Movement).startSolid) {
            return false;
        }
    }
}

void AimTowards(const bb_player_state &player, const Vec3 &target, float &yaw, float &pitch) {
    float targetYaw = 0.0f;
    float targetPitch = 0.0f;
    AnglesTowards(EyePosition(player), target, targetYaw, targetPitch);
    yaw = WrapAngle(targetYaw - player.view_angles.y);
    pitch = targetPitch - player.view_angles.x;
}

bool SeesPlayerFrom(const World &world, const Vec3 &eye, const bb_player_state &player) {
    return CanSee(world, eye, ToVec3(player.origin), (player.flags & BB_PLAYER_DUCKING) != 0);
}

bool IsGrenade(int weaponId) {
    return InfoFor(weaponId).category == WeaponGrenade;
}

int WeaponCategoryOf(int weaponId) {
    return InfoFor(weaponId).category;
}

bool SeesPlayer(const World &world, const bb_snapshot &snapshot, int entity) {
    if (snapshot.players == nullptr || snapshot.self >= snapshot.player_count) {
        return false;
    }

    const bb_player_state &self = snapshot.players[snapshot.self];
    if (Blinded(self)) {
        return false;
    }

    const Vec3 eye = ToVec3(self.origin) + Vec3(0.0f, 0.0f, ViewHeight((self.flags & BB_PLAYER_DUCKING) != 0));
    for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
        const bb_player_state &player = snapshot.players[index];
        if (index != snapshot.self && player.entity_index == entity && (player.flags & BB_PLAYER_ALIVE) != 0) {
            return CanSee(world, eye, ToVec3(player.origin), (player.flags & BB_PLAYER_DUCKING) != 0);
        }
    }

    return false;
}

int AimedEnemy(const World &world, const bb_snapshot &snapshot, float maxDegrees) {
    if (snapshot.players == nullptr || snapshot.self >= snapshot.player_count) {
        return 0;
    }

    const bb_player_state &self = snapshot.players[snapshot.self];
    if (Blinded(self)) {
        return 0;
    }

    const bool ducking = (self.flags & BB_PLAYER_DUCKING) != 0;
    const Vec3 eye = ToVec3(self.origin) + Vec3(0.0f, 0.0f, ViewHeight(ducking));
    int aimed = 0;
    float closest = maxDegrees;
    for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
        const bb_player_state &player = snapshot.players[index];
        if (index == snapshot.self || (player.flags & BB_PLAYER_ALIVE) == 0 || !IsCombatTeam(player.team)
            || player.team == self.team) {
            continue;
        }

        // Players aim at the head or the chest; the nearer of the two counts.
        const bool playerDucking = (player.flags & BB_PLAYER_DUCKING) != 0;
        const Vec3 origin = ToVec3(player.origin);
        const Vec3 points[] = { origin + Vec3(0.0f, 0.0f, ViewHeight(playerDucking)), origin };
        for (const Vec3 &point : points) {
            float yaw = 0.0f;
            float pitch = 0.0f;
            AnglesTowards(eye, point, yaw, pitch);
            const float yawError = WrapAngle(yaw - self.view_angles.y);
            const float pitchError = pitch - self.view_angles.x;
            const float error = std::sqrt(yawError * yawError + pitchError * pitchError);
            if (error <= closest && SightLine(world, eye, point)) {
                closest = error;
                aimed = player.entity_index;
            }
        }
    }

    return aimed;
}

bool KeepHeard(Callout &callout) {
    if (callout.heard) {
        return true;
    }

    if (!callout.alsoHeard) {
        return false;
    }

    callout.position = callout.heardPosition;
    callout.time = callout.heardTime;
    callout.heard = true;
    callout.alsoHeard = false;
    return true;
}

Vec3 NamedPlace(const World &world, const Vec3 &feet) {
    const int area = world.HasMapData() ? world.AreaFor(feet) : -1;
    return area >= 0 ? world.Navigation().Areas()[static_cast<std::size_t>(area)].center : feet;
}

void Observer::Reset() {
    m_tracks = {};
    m_focus = 0;
    m_focusTime = 0.0f;
    m_fought = 0;
    m_foughtVisible = false;
    m_visible = {};
    m_noticed = 0;
    m_pending = 0;
    m_hurtBy = 0;
    m_team = 0;
    m_hasHold = false;
    m_hasTime = false;
    m_lastTime = 0.0f;
}

bool Observer::LostEnemy(const World &world, float time, float seconds, Vec3 &head, float &age) const {
    // Players carry on an enemy's movement for about as long as it takes to
    // cross a doorway; further on, where it went is a guess.
    constexpr float PredictSeconds = 0.5f;
    if (m_fought == 0 || m_foughtVisible) {
        return false;
    }

    const Track &track = m_tracks[static_cast<std::size_t>(m_fought)];
    age = time - track.seenTime;
    if (!track.seen || track.heard || age < 0.0f || age > seconds) {
        return false;
    }

    Vec3 origin = track.origin + track.velocity * std::min(age, PredictSeconds);
    if (world.HasMapData()) {
        const Hull hull = track.ducking ? Hull::Ducking : Hull::Standing;
        origin = world.Map().Trace(track.origin, origin, hull, TraceMask::Movement).end;
    }

    head = origin + Vec3(0.0f, 0.0f, ViewHeight(track.ducking));
    return true;
}

bool Observer::KnownEnemy(const Vec3 &origin, float time, float seconds, Vec3 &feet, float &age) const {
    bool found = false;
    float nearest = 0.0f;
    for (int entity = 1; entity < TrackCount; entity++) {
        const Track &track = m_tracks[static_cast<std::size_t>(entity)];
        const float since = time - track.seenTime;
        if (!track.seen || m_visible[static_cast<std::size_t>(entity)] || !IsCombatTeam(track.team)
            || track.team == m_team || since < 0.0f || since > seconds) {
            continue;
        }

        const float distance = Length(track.origin - origin);
        if (!found || distance < nearest) {
            found = true;
            nearest = distance;
            age = since;
            feet = track.origin - Vec3(0.0f, 0.0f, HalfHeight(track.ducking));
        }
    }

    return found;
}

bool Observer::SawEnemyWithin(float time, float seconds) const {
    for (const Track &track : m_tracks) {
        const float age = time - track.seenTime;
        if (track.seen && !track.heard && age >= 0.0f && age <= seconds) {
            return true;
        }
    }

    return false;
}

void Observer::Hurt(int entity) {
    if (m_hasTime && entity > 0 && entity < TrackCount && (m_noticed & EntityBit(entity)) == 0) {
        m_hurtBy |= EntityBit(entity);
    }
}

Vec3 Observer::EstimateVelocity(Track &track, const Vec3 &origin, float time) {
    const float gap = time - track.sampleTime;
    if (!track.sampled || gap < 0.0f || gap > MaxVelocityGap) {
        track.sampled = true;
        track.sampleTime = time;
        track.sampleOrigin = origin;
        track.sampleVelocity = Vec3();
        return track.sampleVelocity;
    }

    if (gap < MinVelocityGap) {
        return track.sampleVelocity;
    }

    Vec3 velocity = (origin - track.sampleOrigin) * (1.0f / gap);
    if (Length(velocity) > MaxPlausibleSpeed) {
        velocity = Vec3();
    }

    track.sampleTime = time;
    track.sampleOrigin = origin;
    track.sampleVelocity = velocity;
    return velocity;
}

bool Observer::Notice(Track &track, bool sightBefore, float time) const {
    // Someone strafing behind a post is not new each time it comes out.
    constexpr float SightBreakSeconds = 0.5f;
    if (sightBefore) {
        track.sightSeconds += time - m_lastTime;
    } else if (time - track.sightTime >= SightBreakSeconds) {
        track.sightSeconds = 0.0f;
        track.noticed = false;
    }

    track.sightTime = time;
    track.noticed = track.noticed || track.sightSeconds >= m_reaction;
    return track.noticed;
}

std::uint32_t Observer::KnownEnemies(bb_known_enemy *out, std::uint32_t capacity) const {
    std::uint32_t count = 0;
    for (int entity = 1; entity < TrackCount; entity++) {
        const Track &track = m_tracks[static_cast<std::size_t>(entity)];
        const std::uint32_t bit = EntityBit(entity);
        const float age = m_lastTime - track.seenTime;
        const bool known = track.seen && track.team != m_team && age >= 0.0f && age <= MemorySeconds;
        if (!known && (m_pending & bit) == 0) {
            continue;
        }

        if (count < capacity) {
            bb_known_enemy &enemy = out[count];
            enemy.entity_index = entity;
            enemy.noticed = (m_noticed & bit) != 0 ? 1 : 0;
            enemy.pending = (m_pending & bit) != 0 ? 1 : 0;
            enemy.noticed_time = track.noticedTime;
            enemy.position = ToBbVec3(track.origin);
        }

        count++;
    }

    return count;
}

bool Observer::Observe(const World &world, const bb_snapshot &snapshot, const Action &previous, bool hasPrevious,
    Features &features, const std::vector<Callout> *callouts) {
    if (snapshot.players == nullptr || snapshot.self >= snapshot.player_count) {
        return false;
    }

    const bb_player_state &self = snapshot.players[snapshot.self];
    if ((self.flags & BB_PLAYER_ALIVE) == 0 || !IsCombatTeam(self.team)) {
        return false;
    }

    // A gap or a step back in time starts a new episode, with no previous decision.
    const float time = snapshot.time;
    if (m_hasTime && (time < m_lastTime || time - m_lastTime > MaxObservationGap)) {
        Reset();
    }

    hasPrevious = hasPrevious && m_hasTime;

    features.fill(0.0f);
    const bool ducking = (self.flags & BB_PLAYER_DUCKING) != 0;
    const Vec3 origin = ToVec3(self.origin);
    const Vec3 eye = origin + Vec3(0.0f, 0.0f, ViewHeight(ducking));
    const float viewYaw = self.view_angles.y;
    const float viewPitch = self.view_angles.x;
    const Frame frame(viewYaw);
    const bool hasMap = world.HasMapData();
    const bool blind = Blinded(self);

    // Self.
    Writer out(features, SelfOffset);
    const Vec3 velocity = frame.Local(ToVec3(self.velocity));
    out.Put(Clamp(velocity.x / SpeedScale, MaxDistanceFeature));
    out.Put(Clamp(velocity.y / SpeedScale, MaxDistanceFeature));
    out.Put(Clamp(velocity.z / SpeedScale, MaxDistanceFeature));
    out.Put(std::min(Length2D(velocity) / SpeedScale, MaxDistanceFeature));
    out.PutFlag((self.flags & BB_PLAYER_ON_GROUND) != 0);
    out.PutFlag(ducking);
    out.PutFlag((self.flags & BB_PLAYER_ON_LADDER) != 0);
    out.PutFlag((self.flags & BB_PLAYER_IN_WATER) != 0);
    out.Put(std::clamp(self.health / HealthScale, 0.0f, MaxDistanceFeature));
    out.Put(std::clamp(self.armor / HealthScale, 0.0f, MaxDistanceFeature));
    out.PutFlag(self.team == BB_TEAM_TERRORIST);
    out.PutFlag(self.team == BB_TEAM_CT);
    const int weaponId = self.weapon_id >= 0 && self.weapon_id < WeaponIdCount ? self.weapon_id : 0;
    out.PutOneHot(weaponId, WeaponIdCount);
    const int maxClip = InfoFor(weaponId).maxClip;
    const bool clipKnown = maxClip > 0 && self.weapon_clip >= 0;
    out.Put(clipKnown ? std::min(static_cast<float>(self.weapon_clip) / static_cast<float>(maxClip), 1.5f) : 0.0f);
    out.PutFlag(!clipKnown);
    out.Put(std::clamp(viewPitch / PitchScale, -1.0f, 1.0f));
    out.Put(std::sin(viewYaw * DegreesToRadians));
    out.Put(std::cos(viewYaw * DegreesToRadians));
    out.Put(Clamp(self.punch_angles.x / PunchScale, MaxDistanceFeature));
    out.Put(Clamp(self.punch_angles.y / PunchScale, MaxDistanceFeature));
    if (hasMap) {
        const Vec3 mins = world.Map().WorldMins();
        const Vec3 maxs = world.Map().WorldMaxs();
        const Vec3 center = (mins + maxs) * 0.5f;
        const Vec3 half = (maxs - mins) * 0.5f;
        out.Put(half.x > 0.0f ? std::clamp((origin.x - center.x) / half.x, -1.0f, 1.0f) : 0.0f);
        out.Put(half.y > 0.0f ? std::clamp((origin.y - center.y) / half.y, -1.0f, 1.0f) : 0.0f);
        out.Put(half.z > 0.0f ? std::clamp((origin.z - center.z) / half.z, -1.0f, 1.0f) : 0.0f);
    } else {
        out.Skip(3);
    }

    // Round.
    out.PutFlag((snapshot.round.flags & BB_ROUND_BOMB_PLANTED) != 0);
    out.Put(std::clamp(snapshot.round.time_remaining / RoundTimeScale, 0.0f, MaxRoundTimeFeature));

    // Previous decision.
    const float decisionGap = m_hasTime ? time - m_lastTime : 0.0f;
    out.PutFlag(hasPrevious);
    out.Put(hasPrevious ? std::clamp(decisionGap / DecisionSeconds, 0.0f, MaxDecisionGapFeature) : 0.0f);
    out.Put(hasPrevious ? Clamp(previous.yawRate / RateScale, MaxRateFeature) : 0.0f);
    out.Put(hasPrevious ? Clamp(previous.pitchRate / RateScale, MaxRateFeature) : 0.0f);
    out.Put(hasPrevious ? static_cast<float>(previous.forward - MoveNone) : 0.0f);
    out.Put(hasPrevious ? static_cast<float>(previous.side - MoveNone) : 0.0f);
    out.PutFlag(hasPrevious && previous.walk);
    for (int button = 0; button < ActionButtonCount; button++) {
        out.PutFlag(hasPrevious && (previous.buttons & (1u << button)) != 0);
    }

    // How long the previous decision's state had lasted by now: a state
    // starts at the decision that changed it.
    if (hasPrevious) {
        const int turn = std::fabs(previous.yawRate) < RateBinEdges[0] ? 0 : (previous.yawRate > 0.0f ? 1 : -1);
        const int attack = (previous.buttons & (1u << ActionAttack)) != 0 ? 1 : 0;
        const int duck = (previous.buttons & (1u << ActionDuck)) != 0 ? 1 : 0;
        const std::array<int, HoldChannelCount> state = { previous.forward, previous.side, attack, duck, turn };
        for (int channel = 0; channel < HoldChannelCount; channel++) {
            if (!m_hasHold || state[channel] != m_holdState[channel]) {
                m_holdState[channel] = state[channel];
                m_holdSince[channel] = m_lastTime;
            }

            out.Put(std::clamp(time - m_holdSince[channel], 0.0f, MaxHoldSeconds));
        }
    } else {
        out.Skip(HoldChannelCount);
    }

    m_hasHold = hasPrevious;

    // Geometry around the player.
    if (hasMap) {
        const Bsp &map = world.Map();
        const float rayStep = FullCircle / static_cast<float>(RayDirections);
        std::array<float, RayDirections> waistReach {};
        for (const bool atEye : { true, false }) {
            const Vec3 start = atEye ? eye : origin;
            for (int ray = 0; ray < RayDirections; ray++) {
                const Vec3 direction = frame.Direction(rayStep * static_cast<float>(ray));
                const TraceResult trace =
                    map.Trace(start, start + direction * RayLength, Hull::Point, TraceMask::Movement);
                const float reach = trace.startSolid ? 0.0f : trace.fraction;
                if (!atEye) {
                    waistReach[static_cast<std::size_t>(ray)] = reach * RayLength;
                }

                out.Put(reach);
            }
        }

        const Vec3 feet = origin - Vec3(0.0f, 0.0f, HalfHeight(ducking) - LinkMargin);
        const TraceResult ground =
            map.Trace(feet, feet - Vec3(0.0f, 0.0f, VerticalProbe), Hull::Point, TraceMask::Movement);
        out.Put(ground.fraction);
        const TraceResult ceiling =
            map.Trace(eye, eye + Vec3(0.0f, 0.0f, VerticalProbe), Hull::Point, TraceMask::Movement);
        out.Put(ceiling.fraction);

        // How far the floor drops a step ahead in each direction; a blocked
        // step reads as no drop.
        const int rayStride = RayDirections / DropDirections;
        for (int drop = 0; drop < DropDirections; drop++) {
            if (waistReach[static_cast<std::size_t>(drop * rayStride)] < DropProbeStep) {
                out.Put(0.0f);
                continue;
            }

            const Vec3 ahead = feet + frame.Direction(rayStep * static_cast<float>(drop * rayStride)) * DropProbeStep;
            const TraceResult floor =
                map.Trace(ahead, ahead - Vec3(0.0f, 0.0f, VerticalProbe), Hull::Point, TraceMask::Movement);
            out.Put(floor.startSolid ? 0.0f : floor.fraction);
        }
    } else {
        out.Skip(GeometryFeatures);
    }

    // A route to a place: whether there is one, its walking distance, the
    // direction and height of the next area on it, and the straight vector to
    // the place, in view axes.
    const int area = hasMap ? world.AreaFor(origin) : -1;
    const auto putRoute = [&](const Vec3 &point, const PathField &paths) {
        const float distance = paths.Empty() || area < 0 ? PathField::Unreachable : paths.Distance(area);
        if (distance == PathField::Unreachable) {
            out.Skip(GoalFeatures);
            return;
        }

        const NavMesh &nav = world.Navigation();
        const NavArea &current = nav.Areas()[static_cast<std::size_t>(area)];
        const int next = paths.NextArea(nav, area);
        Vec3 waypoint = point;
        if (next >= 0) {
            const NavArea &step = nav.Areas()[static_cast<std::size_t>(next)];
            const float x = std::clamp(origin.x, step.lo.x, step.hi.x);
            const float y = std::clamp(origin.y, step.lo.y, step.hi.y);
            waypoint = Vec3(x, y, step.GroundZ(x, y));
        }

        const Vec3 toWaypoint = frame.Local(waypoint - origin);
        const float flat = Length2D(toWaypoint);
        const Vec3 toPoint = frame.Local(point - origin);
        out.PutFlag(true);
        out.Put(std::min((distance + Length(origin - current.center)) / GoalDistanceScale, MaxDistanceFeature));
        out.Put(flat > 1.0f ? toWaypoint.x / flat : 0.0f);
        out.Put(flat > 1.0f ? toWaypoint.y / flat : 0.0f);
        out.Put(Clamp(toWaypoint.z / VerticalProbe, MaxVerticalFeature));
        out.Put(Clamp(toPoint.x / GoalDistanceScale, MaxDistanceFeature));
        out.Put(Clamp(toPoint.y / GoalDistanceScale, MaxDistanceFeature));
        out.Put(Clamp(toPoint.z / GoalDistanceScale, MaxDistanceFeature));
    };

    // Routes to the map's objectives and spawns.
    if (hasMap) {
        out.PutFlag(world.Navigation().AreaAt(origin) >= 0);
        for (int slot = 0; slot < GoalCount; slot++) {
            const Goal &goal = world.GoalAt(slot);
            if (!goal.present) {
                out.Skip(GoalFeatures);
                continue;
            }

            putRoute(goal.point, goal.paths);
        }
    } else {
        out.Skip(NavigationFeatures);
    }

    // The region the bot means to be in soon: whether it is there, and the
    // route there. Where in the region to go, how and where to look on the way
    // are the policy's own.
    const bb_intent &intent = snapshot.intent;
    const int goalRegion = hasMap && (intent.flags & BB_INTENT_GOAL) != 0 ? world.RegionFor(ToVec3(intent.goal)) : -1;
    if (goalRegion >= 0) {
        const Region &region = world.RegionAt(goalRegion);
        out.PutFlag(world.RegionFor(origin) == goalRegion);
        putRoute(region.point, region.paths);
    } else {
        out.Skip(IntentFeatures);
    }

    // Other players: what the server would send this player, as in a demo.
    const Vec3 visibilityOrigin =
        origin + Vec3(0.0f, 0.0f, ViewHeight(ducking) - (ducking ? DuckedVisibilityShift : 0.0f));
    std::vector<Sighting> enemies;
    std::vector<Sighting> mates;
    std::array<bool, TrackCount> visibleNow {};
    std::array<bool, TrackCount> deadNow {};
    std::uint32_t presentNow = 0;
    const std::uint32_t sightBefore = m_noticed | m_pending;
    m_noticed = 0;
    m_pending = 0;
    for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
        const bb_player_state &player = snapshot.players[index];
        if (index == snapshot.self || player.entity_index <= 0 || player.entity_index >= TrackCount) {
            continue;
        }

        const std::uint32_t bit = EntityBit(player.entity_index);
        presentNow |= bit;

        // Players are known to be dead from the scoreboard: forget them.
        if ((player.flags & BB_PLAYER_ALIVE) == 0 || !IsCombatTeam(player.team)) {
            m_tracks[static_cast<std::size_t>(player.entity_index)] = Track {};
            deadNow[static_cast<std::size_t>(player.entity_index)] = true;
            continue;
        }

        const bool playerDucking = (player.flags & BB_PLAYER_DUCKING) != 0;
        const Vec3 playerOrigin = ToVec3(player.origin);
        const float halfHeight = HalfHeight(playerDucking);
        if (hasMap) {
            const Vec3 extent(HullHalfWidth + LinkMargin, HullHalfWidth + LinkMargin, halfHeight + LinkMargin);
            if (!world.Map().PotentiallyVisible(visibilityOrigin, playerOrigin - extent, playerOrigin + extent)) {
                continue;
            }
        }

        Track &track = m_tracks[static_cast<std::size_t>(player.entity_index)];
        if (track.team != player.team) {
            track = Track {};
            track.team = player.team;
        }

        Sighting sighting;
        sighting.origin = playerOrigin;
        sighting.velocity = EstimateVelocity(track, playerOrigin, time);
        sighting.yaw = player.view_angles.y;
        sighting.ducking = playerDucking;
        sighting.weaponId = player.weapon_id;
        sighting.entity = player.entity_index;

        const Vec3 head = playerOrigin + Vec3(0.0f, 0.0f, ViewHeight(playerDucking));
        sighting.visible = !blind && CanSee(world, eye, playerOrigin, playerDucking, m_throughSmoke);

        float aimYaw = 0.0f;
        float aimPitch = 0.0f;
        AnglesTowards(eye, head, aimYaw, aimPitch);
        const float yawError = std::fabs(WrapAngle(aimYaw - viewYaw));
        const float pitchError = std::fabs(aimPitch - viewPitch);
        sighting.inView =
            sighting.visible && yawError <= ViewHalfWidthDegrees && pitchError <= ViewHalfHeightDegrees;
        sighting.order = (sighting.inView ? 0.0f : 1.0f) + (yawError + pitchError) / FullCircle;

        if (player.team == self.team) {
            sighting.order = Length(playerOrigin - origin);
            mates.push_back(sighting);
            continue;
        }

        if (!sighting.visible) {
            continue;
        }

        // An enemy the bot has not noticed yet is out of its sight; with a
        // reaction so is one it does not face, whose time does not run.
        const bool noticed = sighting.inView && Notice(track, (sightBefore & bit) != 0, time);
        if (sighting.inView) {
            (noticed ? m_noticed : m_pending) |= bit;
        }

        if (m_reaction > 0.0f && !noticed) {
            continue;
        }

        visibleNow[static_cast<std::size_t>(player.entity_index)] = true;
        if (sighting.inView) {
            track.seen = true;
            track.heard = false;
            track.seenTime = time;
            track.noticedTime = time;
            track.origin = sighting.origin;
            track.velocity = sighting.velocity;
            track.ducking = sighting.ducking;
            track.weaponId = sighting.weaponId;
        }

        enemies.push_back(sighting);
    }

    // Whoever takes the place of a player who left is new to the bot.
    for (int entity = 1; entity < TrackCount; entity++) {
        if ((presentNow & EntityBit(entity)) == 0) {
            Track &track = m_tracks[static_cast<std::size_t>(entity)];
            track.sightSeconds = 0.0f;
            track.noticed = false;
        }
    }

    const int enemyTeam = self.team == BB_TEAM_TERRORIST ? BB_TEAM_CT : BB_TEAM_TERRORIST;
    const auto hear = [&](Track &track, const Vec3 &place, float heardTime) {
        if (track.team != enemyTeam) {
            track = Track {};
            track.team = enemyTeam;
        }

        track.seen = true;
        track.heard = true;
        track.seenTime = heardTime;
        track.origin = place + Vec3(0.0f, 0.0f, StandingHalfHeight);
        track.velocity = Vec3();
        track.ducking = false;
    };

    // Callouts come this late, and for as long a bot's own sighting is better than a hit: it
    // fires on where it just saw the enemy.
    constexpr float CalloutSeconds = 0.5f;
    // Nearer than this the middle of the attacker's area can lie in quite another direction.
    constexpr float NearHitDistance = 300.0f;

    // A person who is shot in the back turns round, also when the gun is silenced or far
    // away. A bot without a reaction sees through the back of its head and needs no telling.
    const std::uint32_t hurtBy = m_reaction > 0.0f ? m_hurtBy : 0u;
    m_hurtBy = 0;
    for (std::uint32_t index = 0; hurtBy != 0 && index < snapshot.player_count; index++) {
        const bb_player_state &player = snapshot.players[index];
        if (player.entity_index <= 0 || player.entity_index >= TrackCount
            || (hurtBy & EntityBit(player.entity_index)) == 0 || (player.flags & BB_PLAYER_ALIVE) == 0
            || player.team != enemyTeam || visibleNow[static_cast<std::size_t>(player.entity_index)]) {
            continue;
        }

        Track &track = m_tracks[static_cast<std::size_t>(player.entity_index)];
        if (track.team == enemyTeam && track.seen && !track.heard && time - track.seenTime <= CalloutSeconds) {
            continue;
        }

        const Vec3 feet = FeetPosition(player);
        const bool isNear = Length(feet - FeetPosition(self)) < NearHitDistance;
        hear(track, isNear ? feet : NamedPlace(world, feet), time);
    }

    // Players hear where their teammates see enemies, or hear them fire, by
    // the name of the place and a moment late; bots that knew only what they
    // saw themselves ignored their teammates' fights and deaths.
    for (std::size_t index = 0; callouts != nullptr && index < callouts->size(); index++) {
        Callout callout = (*callouts)[index];
        if (callout.entity <= 0 || callout.entity >= TrackCount
            || visibleNow[static_cast<std::size_t>(callout.entity)]
            || deadNow[static_cast<std::size_t>(callout.entity)]) {
            continue;
        }

        // Nobody tells a bot of an enemy before its own eyes that it has yet to
        // notice, but it hears that one fire.
        if ((m_pending & EntityBit(callout.entity)) != 0 && !KeepHeard(callout)) {
            continue;
        }

        Track &track = m_tracks[static_cast<std::size_t>(callout.entity)];
        const float heard = callout.time - CalloutSeconds;
        if (track.team == enemyTeam && track.seen && track.seenTime >= heard) {
            continue;
        }

        hear(track, NamedPlace(world, callout.position), heard);
    }

    // Enemies seen recently but not visible now stay where they were seen.
    constexpr float RememberedOrder = 2.0f;
    for (int entity = 1; entity < TrackCount; entity++) {
        const Track &track = m_tracks[static_cast<std::size_t>(entity)];
        const float age = time - track.seenTime;
        if (!track.seen || visibleNow[static_cast<std::size_t>(entity)] || track.team == self.team || age < 0.0f
            || age > MemorySeconds) {
            continue;
        }

        Sighting remembered;
        remembered.age = age;
        remembered.origin = track.origin;
        remembered.velocity = track.velocity;
        remembered.ducking = track.ducking;
        remembered.weaponId = track.weaponId;
        remembered.entity = entity;
        remembered.order = RememberedOrder + age / MemorySeconds;
        enemies.push_back(remembered);
    }

    // Players keep fighting the enemy they fight while they see it, rather
    // than turn to another that comes closer to their crosshair; slots
    // ordered by angle alone swung bots from one enemy to another mid-fight.
    // The enemy in view nearest the crosshair becomes the one fought, and
    // stays first while visible and for FocusSeconds after.
    constexpr float FocusSeconds = 0.5f;
    constexpr float FocusOrder = -1.0f;
    if (m_focus != 0 && visibleNow[static_cast<std::size_t>(m_focus)]) {
        m_focusTime = time;
    } else if (m_focus != 0 && (time - m_focusTime > FocusSeconds || time < m_focusTime
        || !m_tracks[static_cast<std::size_t>(m_focus)].seen)) {
        m_focus = 0;
    }

    if (m_focus == 0) {
        const Sighting *nearest = nullptr;
        for (const Sighting &sighting : enemies) {
            if (sighting.inView && (nearest == nullptr || sighting.order < nearest->order)) {
                nearest = &sighting;
            }
        }

        if (nearest != nullptr) {
            m_focus = nearest->entity;
            m_focusTime = time;
        }
    }

    for (Sighting &sighting : enemies) {
        if (sighting.entity == m_focus && sighting.visible) {
            sighting.order += FocusOrder;
        }
    }

    if (m_focus != 0 && visibleNow[static_cast<std::size_t>(m_focus)]) {
        m_fought = m_focus;
    }

    if (m_fought != 0 && !m_tracks[static_cast<std::size_t>(m_fought)].seen) {
        m_fought = 0;
    }

    m_foughtVisible = m_fought != 0 && visibleNow[static_cast<std::size_t>(m_fought)];
    m_visible = visibleNow;
    m_team = self.team;

    const auto byOrder = [](const Sighting &left, const Sighting &right) {
        return left.order < right.order;
    };
    std::stable_sort(enemies.begin(), enemies.end(), byOrder);
    std::stable_sort(mates.begin(), mates.end(), byOrder);

    const auto putSlot = [&](const Sighting *sighting) {
        if (sighting == nullptr) {
            out.Skip(PlayerSlotFeatures);
            return;
        }

        const Vec3 head = sighting->origin + Vec3(0.0f, 0.0f, ViewHeight(sighting->ducking));
        const Vec3 offset = frame.Local(sighting->origin - origin);
        float aimYaw = 0.0f;
        float aimPitch = 0.0f;
        AnglesTowards(eye, head, aimYaw, aimPitch);
        const float yawError = WrapAngle(aimYaw - viewYaw);
        const float pitchError = aimPitch - viewPitch;
        const Vec3 velocityLocal = frame.Local(sighting->velocity);
        float towardsSelf = 0.0f;
        float unused = 0.0f;
        AnglesTowards(sighting->origin, origin, towardsSelf, unused);
        const float facing = WrapAngle(towardsSelf - sighting->yaw) * DegreesToRadians;

        out.PutFlag(true);
        out.PutFlag(sighting->visible);
        out.PutFlag(sighting->inView);
        out.Put(sighting->age / MemorySeconds);
        out.Put(Clamp(offset.x / DistanceScale, MaxDistanceFeature));
        out.Put(Clamp(offset.y / DistanceScale, MaxDistanceFeature));
        out.Put(Clamp(offset.z / DistanceScale, MaxDistanceFeature));
        out.Put(std::min(Length(offset) / DistanceScale, MaxDistanceFeature));
        out.Put(yawError / AimYawScale);
        out.Put(Clamp(pitchError / AimPitchScale, 1.0f));
        out.Put(Clamp(yawError / FineAimDegrees, 1.0f));
        out.Put(Clamp(pitchError / FineAimDegrees, 1.0f));
        out.Put(Clamp(velocityLocal.x / SpeedScale, MaxDistanceFeature));
        out.Put(Clamp(velocityLocal.y / SpeedScale, MaxDistanceFeature));
        out.Put(Clamp(velocityLocal.z / SpeedScale, MaxDistanceFeature));
        out.Put(std::cos(facing));
        out.Put(std::sin(facing));
        out.PutFlag(sighting->ducking);
        out.PutOneHot(InfoFor(sighting->weaponId).category, WeaponCategoryCount);
    };

    for (int slot = 0; slot < EnemySlots; slot++) {
        putSlot(slot < static_cast<int>(enemies.size()) ? &enemies[static_cast<std::size_t>(slot)] : nullptr);
    }

    for (int slot = 0; slot < TeammateSlots; slot++) {
        putSlot(slot < static_cast<int>(mates.size()) ? &mates[static_cast<std::size_t>(slot)] : nullptr);
    }

    // Where enemies show up from here, from the crosshair's point of view.
    const ThreatCell *threats = hasMap && area >= 0 ? world.Threats().CellFor(self.team, area) : nullptr;
    if (threats != nullptr) {
        out.Put(std::min(threats->rate / ThreatRateScale, MaxDistanceFeature));
        for (const ThreatPlace &place : threats->places) {
            if (place.share <= 0.0f) {
                out.Skip(ThreatPlaceFeatures);
                continue;
            }

            float aimYaw = 0.0f;
            float aimPitch = 0.0f;
            AnglesTowards(eye, place.point, aimYaw, aimPitch);
            const float yawError = WrapAngle(aimYaw - viewYaw);
            const float pitchError = aimPitch - viewPitch;
            out.Put(place.share);
            out.Put(yawError / AimYawScale);
            out.Put(Clamp(pitchError / AimPitchScale, 1.0f));
            out.Put(Clamp(yawError / FineAimDegrees, 1.0f));
            out.Put(Clamp(pitchError / FineAimDegrees, 1.0f));
            out.Put(std::min(Length(place.point - eye) / DistanceScale, MaxDistanceFeature));
            out.Put(Clamp((place.point.z - eye.z) / VerticalProbe, MaxVerticalFeature));
            out.PutFlag(!blind && SightLine(world, eye, place.point, m_throughSmoke));
        }
    } else {
        out.Skip(ThreatFeatures);
    }

    for (float &value : features) {
        value = RoundToHalf(std::isfinite(value) ? value : 0.0f);
    }

    m_hasTime = true;
    m_lastTime = time;
    return out.Index() == FeatureCount;
}

} // namespace cse::botbrain
