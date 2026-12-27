#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "botbrain/botbrain.h"
#include "vec3.h"

namespace cse::botbrain {

class World;

// Observations and actions shared by training data and live bots. Any change
// to what Observer computes, or to the action encoding, must raise
// FeatureVersion so models trained on older data are refused, and update the
// layout constants tools/botbrain_train.py mirrors.
// Smoke and flashes hide players since version 8 without raising it: no
// recording holds either, so training data is what it was, and a live bot that
// loses an enemy to them sees what it saw when one stepped behind a wall.
constexpr std::uint32_t FeatureVersion = 8;

// A bot decides this often and holds its decision in between. Training data
// is sampled at the same interval.
constexpr float DecisionSeconds = 1.0f / 32.0f;
// Observations further apart than this start a new episode: the observer
// forgets what it saw and there is no previous decision.
constexpr float MaxObservationGap = 0.25f;

// Player input buttons (usercmd_t IN_* bits) a policy controls, in action order.
enum ActionButton : int {
    ActionAttack = 0,
    ActionAttack2 = 1,
    ActionJump = 2,
    ActionDuck = 3,
    ActionReload = 4,
    ActionUse = 5,
    ActionButtonCount = 6,
};

constexpr std::uint16_t ActionButtonBits[ActionButtonCount] = {
    1u << 0,    // IN_ATTACK
    1u << 11,   // IN_ATTACK2
    1u << 1,    // IN_JUMP
    1u << 2,    // IN_DUCK
    1u << 13,   // IN_RELOAD
    1u << 5,    // IN_USE
};

// Key bits for the movement keys a command holds: ladders, trains and
// pushables read these, not the move values.
constexpr std::uint16_t ForwardKeyBit = 1u << 3;    // IN_FORWARD
constexpr std::uint16_t BackKeyBit = 1u << 4;       // IN_BACK
constexpr std::uint16_t LeftKeyBit = 1u << 9;       // IN_MOVELEFT
constexpr std::uint16_t RightKeyBit = 1u << 10;     // IN_MOVERIGHT

// View rates are classified into bins: one around zero, then bins bounded by
// these edges (degrees per second) on either side, the last open-ended.
constexpr float RateBinEdges[] = {
    2.0f, 5.0f, 10.0f, 20.0f, 35.0f, 55.0f, 80.0f, 110.0f, 150.0f,
    200.0f, 270.0f, 360.0f, 480.0f, 640.0f, 850.0f, 1150.0f, 1600.0f, 2400.0f,
};
constexpr int RateBinEdgeCount = static_cast<int>(sizeof(RateBinEdges) / sizeof(RateBinEdges[0]));
constexpr int RateBinCount = 2 * RateBinEdgeCount + 1;
constexpr int RateZeroBin = RateBinEdgeCount;
// Rates beyond the last edge are drawn up to this magnitude.
constexpr float MaxRate = 3200.0f;

// Movement keys: back or left, none, forward or right.
constexpr int MoveClassCount = 3;
constexpr int MoveNone = 1;

int RateBin(float rate);
// The rate range of a bin, for drawing a rate from it.
void RateBinRange(int bin, float &low, float &high);

// One decision: the view rates the view comes to by the next decision, at once
// or gliding (TurnGlide) from those it had, the movement keys
// and buttons held meanwhile.
struct Action {
    float yawRate = 0.0f;     // degrees per second, positive to the left
    float pitchRate = 0.0f;   // degrees per second, positive down
    int forward = MoveNone;   // MoveClass: back, none, forward
    int side = MoveNone;      // MoveClass: left, none, right
    bool walk = false;
    std::uint8_t buttons = 0; // bit i holds ActionButtonBits[i]
};

// The action that turns the view of `from` into the view of `to` over
// seconds, holding the movement keys of `to` and the given buttons.
Action ActionBetween(const bb_command &from, const bb_command &to, float seconds, std::uint8_t buttons);
// Buttons of a command, as ActionButton bits.
std::uint8_t ActionButtonsOf(const bb_command &command);
// The command a bot runs for seconds while holding action, starting from the
// view angles of its previous command.
bb_command CommandFor(const Action &action, const bb_vec3 &previousView, float seconds);

// What the previous decision held, with how long it had held it: movement
// keys, fire, crouch and which way the view turned. Knowing how long a key is
// held, a policy can learn how long players hold one; with the previous
// decision alone it can only draw each decision afresh.
enum HoldChannel : int {
    HoldForward = 0,
    HoldSide = 1,
    HoldAttack = 2,
    HoldDuck = 3,
    HoldTurn = 4,
    HoldChannelCount = 5,
};

// Feature layout. Every feature is rounded to half precision.
constexpr int WeaponIdCount = 31;      // Counter-Strike weapon ids 0..30
constexpr int WeaponCategoryCount = 10;
constexpr int RayDirections = 16;
constexpr int DropDirections = 8;
constexpr int EnemySlots = 5;
constexpr int TeammateSlots = 4;

constexpr int SelfFeatures = 3 + 1 + 4 + 2 + 2 + WeaponIdCount + 2 + 3 + 2 + 3;
constexpr int RoundFeatures = 2;
constexpr int PreviousActionFeatures = 2 + 2 + 3 + ActionButtonCount + HoldChannelCount;
constexpr int GeometryFeatures = 2 * RayDirections + 2 + DropDirections;
constexpr int GoalFeatures = 8;
constexpr int NavigationFeatures = 1 + GoalFeatures * 4;
constexpr int IntentFeatures = 1 + GoalFeatures;
constexpr int PlayerSlotFeatures = 18 + WeaponCategoryCount;
// A player slot's flag that it holds a player, seen now or recently.
constexpr int PlayerPresentFeature = 0;
// A player slot's flag that the player is in the bot's line of sight now.
constexpr int PlayerVisibleFeature = 1;
// A player slot's flag that the player is also in the view the game draws.
constexpr int PlayerInViewFeature = 2;
// A player slot's time since the player was last in sight, as a share of
// how long sightings are remembered.
constexpr int PlayerAgeFeature = 3;
// A player slot's distance from the bot.
constexpr int PlayerDistanceFeature = 7;
// A player slot's yaw and pitch from the crosshair to the player's head.
constexpr int PlayerAimYawFeature = 8;
constexpr int PlayerAimPitchFeature = 9;
// The same within a few degrees of the crosshair, at a finer scale.
constexpr int PlayerFineYawFeature = 10;
constexpr int PlayerFinePitchFeature = 11;
// A player slot's velocity forward and to the left of the bot's view.
constexpr int PlayerVelocityForwardFeature = 12;
constexpr int PlayerVelocityLeftFeature = 13;
// The intent features: whether the bot is in its goal's region, and whether
// it has a route there.
constexpr int IntentInRegionFeature = 0;
constexpr int IntentKnownFeature = 1;
// The self features of the bot's speed, whether it is on a ladder, and its
// view's pitch, which follows what it wears and holds.
constexpr int SelfSpeedFeature = 3;
constexpr int SelfOnLadderFeature = 6;
constexpr int SelfPitchFeature = 3 + 1 + 4 + 2 + 2 + WeaponIdCount + 2;
// The geometry feature of the eye-height ray straight ahead.
constexpr int EyeRayAheadFeature = 0;
constexpr int PlayerFeatures = (EnemySlots + TeammateSlots) * PlayerSlotFeatures;
// Where enemies show up from here (see threats.h): how often, then for each
// place its share and where it lies from the crosshair.
constexpr int ThreatPlaceFeatures = 8;
constexpr int ThreatPlaceCount = 3;
constexpr int ThreatFeatures = 1 + ThreatPlaceCount * ThreatPlaceFeatures;
// A threat place's share and its yaw and pitch from the crosshair.
constexpr int ThreatShareFeature = 0;
constexpr int ThreatAimYawFeature = 1;
constexpr int ThreatAimPitchFeature = 2;
// Whether the place is in the bot's line of sight.
constexpr int ThreatInSightFeature = 7;
static_assert(ThreatInSightFeature < ThreatPlaceFeatures, "the line of sight is a threat place's last feature");

constexpr int SelfOffset = 0;
constexpr int RoundOffset = SelfOffset + SelfFeatures;
constexpr int PreviousActionOffset = RoundOffset + RoundFeatures;
constexpr int GeometryOffset = PreviousActionOffset + PreviousActionFeatures;
constexpr int NavigationOffset = GeometryOffset + GeometryFeatures;
constexpr int IntentOffset = NavigationOffset + NavigationFeatures;
constexpr int PlayerOffset = IntentOffset + IntentFeatures;
constexpr int ThreatOffset = PlayerOffset + PlayerFeatures;
// The places' features follow the rate.
constexpr int ThreatPlaceOffset = ThreatOffset + 1;
constexpr int FeatureCount = ThreatOffset + ThreatFeatures;

using Features = std::array<float, FeatureCount>;

// Whether any enemy slot of features is in the bot's line of sight.
bool SeesEnemy(const Features &features);
// Whether any enemy slot of features holds an enemy seen now or recently.
bool KnowsEnemy(const Features &features);
// Whether any enemy slot of features holds an enemy in the bot's line of
// sight within the last seconds.
bool SawEnemyWithin(const Features &features, float seconds);
// Whether a wall stands within distance units ahead of the bot's eyes.
bool FacesWall(const Features &features, float distance);
// The bot's speed in units per second.
float Speed(const Features &features);
// Whether the bot is on a ladder.
bool OnLadder(const Features &features);
// Degrees the view's pitch lies outside the range from level to the head of
// the first enemy slot, 0 within it or without an enemy.
float PitchOffEnemy(const Features &features);
// Whether the bot has a goal region it is not in yet, with a route there.
bool Travelling(const Features &features);
// Whether quiet footsteps could matter: no enemy in sight, enemies likely
// near, since they show up here often or one was seen lately, and no
// teammate near running, whose footsteps would give the place away anyway.
bool QuietMatters(const Features &features);
// Degrees between the crosshair and the head of the first enemy slot in the
// bot's line of sight, or a negative value when it sees none. That is the
// enemy the bot fights if it sees it, else the one nearest its crosshair.
float VisibleEnemyAimError(const Features &features);
// The yaw and pitch, in degrees, from the crosshair to the head of the first
// enemy slot in the bot's line of sight; false when it sees none.
bool VisibleEnemyAim(const Features &features, float &yaw, float &pitch);

// Name of a feature for diagnostics, such as "enemy2.aim_yaw".
const char *FeatureName(int index);

// The bottom of a player's hull: an intent waypoint for where it stands.
Vec3 FeetPosition(const bb_player_state &player);
// Where a player's eyes are, standing or crouched.
Vec3 EyePosition(const bb_player_state &player);

// Whether a flash has blinded player, who then sees nobody.
bool Blinded(const bb_player_state &player);
// Whether neither the map nor smoke is between two points; without map data
// only smoke counts. Every sight of a player follows this and Blinded, but for
// an observer that looks through smoke.
bool SightLine(const World &world, const Vec3 &from, const Vec3 &to, bool throughSmoke = false);

// Whether snapshot.self has a sight line to the live player with this entity index.
bool SeesPlayer(const World &world, const bb_snapshot &snapshot, int entity);
// Whether eyes at eye that no flash has blinded have a sight line to some part
// of player.
bool SeesPlayerFrom(const World &world, const Vec3 &eye, const bb_player_state &player);
// Whether a Counter-Strike weapon id is a grenade's.
bool IsGrenade(int weaponId);
// The weapon category of a Counter-Strike weapon id, 0 for none or unknown;
// below WeaponCategoryCount.
int WeaponCategoryOf(int weaponId);

// The entity index of the enemy of snapshot.self closest to its crosshair,
// visible and within maxDegrees of where it looks, or 0 when there is none.
int AimedEnemy(const World &world, const bb_snapshot &snapshot, float maxDegrees);

// The bit of an entity, 1 to 32, in a set of players.
constexpr std::uint32_t EntityBit(int entity) {
    return 1u << (entity - 1);
}

// What a bot's team knows of an enemy: where one of its players last saw it
// or heard it fire, at its feet, and when, the newer of the two.
struct Callout {
    int entity = 0;
    Vec3 position;
    float time = 0.0f;
    // Whether the above is where it was heard.
    bool heard = false;
    // With a sighting: whether the enemy was heard this round too, where and when.
    bool alsoHeard = false;
    Vec3 heardPosition {};
    float heardTime = 0.0f;
};

// Leaves of callout what a bot goes by that has the enemy in sight and has not
// noticed it: where it was heard. False when the team only saw it.
bool KeepHeard(Callout &callout);

// Where a bot takes an enemy to stand that was named to be at feet: in the middle
// of the navigation area there, on its ground, or at feet itself without one.
Vec3 NamedPlace(const World &world, const Vec3 &feet);

// Whether a bullet of weaponId fired from from reaches to, going through
// walls as Counter-Strike's bullets do: weapons that pierce (rifles, sniper
// rifles and the Desert Eagle) jump on by their penetration power from where
// they strike a wall, scaled for an unknown material, and stop if they land
// inside it, at most as many times as the weapon allows and within its
// penetration range.
bool BulletReaches(const World &world, const Vec3 &from, const Vec3 &to, int weaponId);

// How far player's view must turn, in degrees of yaw and pitch, to aim its
// crosshair at target.
void AimTowards(const bb_player_state &player, const Vec3 &target, float &yaw, float &pitch);

// For how long a bot fires at where it last saw an enemy. So long a hit by that enemy does
// not replace what the bot saw.
constexpr float WallbangSeconds = 1.0f;

// Turns snapshots into features for one bot. It remembers what it saw: the
// enemies it saw recently and the positions it estimates velocities from, so
// one Observer must see every decision of one life, in order.
class Observer {
public:
    Observer() = default;

    // With throughSmoke it sees as if the world held no smoke, for records in
    // which bots must see what recordings of people, which hold none, show.
    explicit Observer(bool throughSmoke) : m_throughSmoke(throughSmoke) {
    }

    // Forgets everything but how it was created and its reaction.
    void Reset();

    // Seconds an enemy is in sight (a clear line, and in view) before the bot
    // notices it; until then it counts as out of sight. With 0, as at first,
    // every enemy with a clear line counts as in sight, in view or not. Holds
    // from the next observation on; an enemy noticed before stays noticed.
    void SetReaction(float seconds) {
        m_reaction = seconds;
    }

    // A shot or a stab of this player hurt the bot since the last observation; see bb_bot_hurt.
    void Hurt(int entity);

    // The enemies in sight at the last observation that the bot has not
    // noticed yet, bit entity - 1.
    std::uint32_t Pending() const {
        return m_pending;
    }

    // Writes up to capacity of the enemies pending or known at the last
    // observation, by entity, and returns how many there are; see
    // bb_bot_known_enemies.
    std::uint32_t KnownEnemies(bb_known_enemy *out, std::uint32_t capacity) const;

    // Features for snapshot.self. previous is the action decided at the last
    // observation and hasPrevious tells whether there was one. Observations
    // more than MaxObservationGap apart, or back in time, reset the observer
    // first and ignore previous. Returns false when the snapshot has no live
    // self on a team; the caller should then Reset.
    // callouts, when given, are what the bot's team knows of enemies: one
    // newer than the bot's own sighting becomes its memory of that enemy, as
    // a player hears a callout, at the middle of the navigation area named
    // and CalloutSeconds old. Of a pending enemy it takes only where it was heard.
    bool Observe(const World &world, const bb_snapshot &snapshot, const Action &previous, bool hasPrevious,
        Features &features, const std::vector<Callout> *callouts = nullptr);

    // Where the head of the enemy the bot fought last should be now, when it
    // went out of the bot's line of sight at most seconds ago and lives: where
    // it was last seen, carried on at its velocity for a moment and stopped by
    // walls. age receives how long ago it was seen.
    bool LostEnemy(const World &world, float time, float seconds, Vec3 &head, float &age) const;

    // Whether the bot itself saw a live enemy in its view at most seconds
    // ago; what the team called out does not count.
    bool SawEnemyWithin(float time, float seconds) const;

    // The nearest live enemy the bot knows of but does not see now: one it
    // saw, or its team called out, at most seconds ago. A pending enemy that it
    // knew before is among them, where it knew it.
    // feet receives where it was last known to stand and age how long ago.
    bool KnownEnemy(const Vec3 &origin, float time, float seconds, Vec3 &feet, float &age) const;

private:
    static constexpr float NeverNoticed = -1.0f;

    // What the observer knows about one player slot.
    struct Track {
        bool seen = false;           // the position below is a sighting
        bool heard = false;          // ... a teammate's, or a hit's, mostly at the middle of its area
        float seenTime = 0.0f;
        Vec3 origin;
        Vec3 velocity;
        bool ducking = false;
        int weaponId = 0;
        int team = 0;
        float noticedTime = NeverNoticed;
        // For how long the enemy has been in sight, but for short breaks, when
        // it last was, and whether that was long enough at some time.
        float sightSeconds = 0.0f;
        float sightTime = 0.0f;
        bool noticed = false;
        // Velocity estimation from observed positions.
        bool sampled = false;
        float sampleTime = 0.0f;
        Vec3 sampleOrigin;
        Vec3 sampleVelocity;
    };

    Vec3 EstimateVelocity(Track &track, const Vec3 &origin, float time);
    // Counts an enemy as in sight now and returns whether the bot has noticed
    // it; sightBefore says whether it was in sight at the last observation.
    bool Notice(Track &track, bool sightBefore, float time) const;

    static constexpr int TrackCount = 33;   // entity indices 0..32
    static_assert(TrackCount - 1 <= 32, "Pending has a bit for every entity but 0");
    bool m_throughSmoke = false;
    float m_reaction = 0.0f;
    std::array<Track, TrackCount> m_tracks {};
    // The enemy the bot fights, 0 for none, and when it last saw it.
    int m_focus = 0;
    float m_focusTime = 0.0f;
    // The live enemy the bot fought last, 0 for none, and whether it was in
    // the bot's line of sight at the last observation.
    int m_fought = 0;
    bool m_foughtVisible = false;
    // Enemies the bot saw at the last observation: in its line of sight, and
    // with a reaction also noticed, so no pending one.
    std::array<bool, TrackCount> m_visible {};
    // Enemies in sight and in view at the last observation, noticed and not,
    // bit entity - 1.
    std::uint32_t m_noticed = 0;
    std::uint32_t m_pending = 0;
    // Who hurt the bot since the last observation, bit entity - 1.
    std::uint32_t m_hurtBy = 0;
    int m_team = 0;
    // Per HoldChannel: the state the previous decision held and since when.
    bool m_hasHold = false;
    std::array<int, HoldChannelCount> m_holdState {};
    std::array<float, HoldChannelCount> m_holdSince {};
    bool m_hasTime = false;
    float m_lastTime = 0.0f;
};

} // namespace cse::botbrain
