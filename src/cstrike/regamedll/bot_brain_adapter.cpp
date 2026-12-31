#include "precompiled.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <utility>

#include <botbrain/botbrain.h>

#include "bbot_seed.h"
#include "bbot_sight.h"
#include "bbot_skill.h"
#include "bbot_type.h"
#include "bot_brain_adapter.h"
#include "bot_brain_beside.h"
#include "bot_brain_blocked.h"
#include "bot_brain_clock.h"
#include "bot_brain_fire.h"
#include "bot_brain_grenades.h"
#include "bot_brain_nav.h"
#include "bot_brain_senses.h"
#include "bot_brain_turn.h"
#include "bot_brain_watch.h"
#include "bot_brain_weapons.h"

namespace {

using cse::bbot::BotType;
using cse::botbrain_clock::CarryMsec;
using cse::botbrain_fire::Attack;
using cse::botbrain_fire::Body;
using cse::botbrain_fire::MateBlocks;
using cse::botbrain_fire::MateGuard;
using cse::botbrain_fire::MayHit;
using cse::botbrain_fire::Reach;
using cse::botbrain_fire::ReachAtPlayer;
using cse::botbrain_watch::BotMover;
using cse::botbrain_watch::BotSent;
using cse::botbrain_watch::StallClock;
using cse::botbrain_watch::StallReset;
using cse::botbrain_watch::StallRule;

// bot_brain 0 leaves bots to ZBot; 1 sends their commands through the
// pass-through policy; 2 runs the learned policy of bot_brain_model. It counts
// while ZBot plays (bot_type); bbot always runs the learned policy.
constexpr int BotBrainOff = 0;
constexpr int BotBrainPassThrough = 1;
constexpr int BotBrainLearned = 2;
// A bot moving faster than this, beyond a margin, was teleported, as a round
// restart moves survivors to the spawns; training data ends its episodes there.
constexpr float MaxTravelSpeed = 2000.0f;
constexpr float TeleportMargin = 64.0f;

// Which bot plays: zbot or bbot, the learned bot with a skill. cvar_t takes writable
// strings.
char g_botTypeCVarName[] = "bot_type";
char g_botTypeCVarDefault[] = "zbot";
cvar_t cv_bot_type = { g_botTypeCVarName, g_botTypeCVarDefault, FCVAR_SERVER, 0.0f, nullptr };
// How good a bbot is at each bot_difficulty, a skill line (bbot_skill.h) each. Their
// default texts are written as they are registered.
char g_skillEasyCVarName[] = "bbot_skill_easy";
char g_skillNormalCVarName[] = "bbot_skill_normal";
char g_skillHardCVarName[] = "bbot_skill_hard";
char g_skillExpertCVarName[] = "bbot_skill_expert";
std::array<cvar_t, cse::bbot::LevelCount> g_skillCVars { {
    { g_skillEasyCVarName, nullptr, 0, 0.0f, nullptr },
    { g_skillNormalCVarName, nullptr, 0, 0.0f, nullptr },
    { g_skillHardCVarName, nullptr, 0, 0.0f, nullptr },
    { g_skillExpertCVarName, nullptr, 0, 0.0f, nullptr },
} };
// The difficulty of terrorist bbots instead, when not empty: two levels play each other.
char g_botDifficultyTCVarName[] = "bot_difficulty_t";
char g_botDifficultyTCVarDefault[] = "";
cvar_t cv_bot_difficulty_t = { g_botDifficultyTCVarName, g_botDifficultyTCVarDefault, 0, 0.0f, nullptr };

char g_botBrainCVarName[] = "bot_brain";
char g_botBrainCVarDefault[] = "0";
cvar_t cv_bot_brain = { g_botBrainCVarName, g_botBrainCVarDefault, 0, 0.0f, nullptr };
// Relative to the game directory. Read when a map starts and again whenever it
// changes, since a server config runs after the map has started.
char g_botBrainModelCVarName[] = "bot_brain_model";
char g_botBrainModelCVarDefault[] = "botbrain/policy.bbmodel";
cvar_t cv_bot_brain_model = { g_botBrainModelCVarName, g_botBrainModelCVarDefault, 0, 0.0f, nullptr };
// A model for terrorist bots instead, when not empty: two policies play each
// other to tell which wins more.
char g_botBrainModelTCVarName[] = "bot_brain_model_t";
char g_botBrainModelTCVarDefault[] = "";
cvar_t cv_bot_brain_model_t = { g_botBrainModelTCVarName, g_botBrainModelTCVarDefault, 0, 0.0f, nullptr };
// Divides the learned policy's logits before every draw: 1 draws as the model
// learned, lower values keep bots from acting on rare draws.
char g_botBrainTemperatureCVarName[] = "bot_brain_temperature";
char g_botBrainTemperatureCVarDefault[] = "1";
cvar_t cv_bot_brain_temperature = { g_botBrainTemperatureCVarName, g_botBrainTemperatureCVarDefault, 0, 0.0f,
    nullptr };
// Scales how often learned bots start to turn or press a movement key after
// holding still (see bb_bot_desc::onset): 1 starts as often as the model
// learned. The shipped policy learned players' chances to start in self-play;
// policies before it start far more often than players do, and 0.6 brought their
// turns and key changes closest to players' on de_dust2.
char g_botBrainOnsetCVarName[] = "bot_brain_onset";
char g_botBrainOnsetCVarDefault[] = "1";
cvar_t cv_bot_brain_onset = { g_botBrainOnsetCVarName, g_botBrainOnsetCVarDefault, 0, 0.0f, nullptr };
// The rules on learned bots' odds to leave out, as a sum of bb_odds. The shipped
// policy learned to do without the first four; policies before it need them all.
char g_botBrainOddsOffCVarName[] = "bot_brain_odds_off";
char g_botBrainOddsOffCVarDefault[] = "15";
cvar_t cv_bot_brain_odds_off = { g_botBrainOddsOffCVarName, g_botBrainOddsOffCVarDefault, 0, 0.0f, nullptr };
// Held looks: 2 has the look a learned bot holds turn its view, 1 has the bot lose odds
// for turns that leave the look, bot_brain_looks_rein being the factor, and 0 leaves the
// view to the policy. bot_brain_looks_model is relative to the game directory too.
char g_botBrainLooksCVarName[] = "bot_brain_looks";
char g_botBrainLooksCVarDefault[] = "2";
cvar_t cv_bot_brain_looks = { g_botBrainLooksCVarName, g_botBrainLooksCVarDefault, 0, 0.0f, nullptr };
char g_botBrainLooksReinCVarName[] = "bot_brain_looks_rein";
char g_botBrainLooksReinCVarDefault[] = "0.3";
cvar_t cv_bot_brain_looks_rein = { g_botBrainLooksReinCVarName, g_botBrainLooksReinCVarDefault, 0, 0.0f, nullptr };
char g_botBrainLooksModelCVarName[] = "bot_brain_looks_model";
char g_botBrainLooksModelCVarDefault[] = "botbrain/looks.bbintent";
cvar_t cv_bot_brain_looks_model = { g_botBrainLooksModelCVarName, g_botBrainLooksModelCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots stop where people stop: with no enemy about, more often and for longer
// where few enemies would see them, and seldom in the open (maps/<map>.bbopen and
// botbrain/stops.bbstops); 0 stops as the policy learned, everywhere alike.
char g_botBrainStopsCVarName[] = "bot_brain_stops";
char g_botBrainStopsCVarDefault[] = "1";
cvar_t cv_bot_brain_stops = { g_botBrainStopsCVarName, g_botBrainStopsCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots that stand with no enemy about look past the walls next to them, as people
// do; 0 lets their held looks go to such a wall as often as the looks learned.
char g_botBrainWallLooksCVarName[] = "bot_brain_wall_looks";
char g_botBrainWallLooksCVarDefault[] = "1";
cvar_t cv_bot_brain_wall_looks = { g_botBrainWallLooksCVarName, g_botBrainWallLooksCVarDefault, 0, 0.0f, nullptr };
constexpr char StopsPath[] = "botbrain/stops.bbstops";
// Whether learned bots keep to their way, so that they walk to and fro less: 1 has their team's
// coordinator weigh where to send a bot by where it went in the last 2 s while no enemy is about, 2 has the bot press
// the keys that lead along its way more often as well, while it runs with no enemy about; 0 does neither.
char g_botBrainWayCVarName[] = "bot_brain_way";
char g_botBrainWayCVarDefault[] = "0";
cvar_t cv_bot_brain_way = { g_botBrainWayCVarName, g_botBrainWayCVarDefault, 0, 0.0f, nullptr };
constexpr int WayOff = 0;
constexpr int WayPlan = 1;
constexpr int WayKeys = 2;
// The share of BB_INTENT_GOAL_SECONDS of running that a learned bot's goal
// leads it along ZBot's path. Players cover about half that distance in that
// time, stopping and checking corners on the way; a shorter lead slows bots
// down to match, at the cost of rounds that run out more often.
char g_botBrainPaceCVarName[] = "bot_brain_pace";
char g_botBrainPaceCVarDefault[] = "1";
cvar_t cv_bot_brain_pace = { g_botBrainPaceCVarName, g_botBrainPaceCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots go where their team's coordinator sends them
// (botbrain/coordinator.bbteam, one for every map with navigation); 0 leaves
// it to ZBot.
char g_botBrainTeamCVarName[] = "bot_brain_team";
char g_botBrainTeamCVarDefault[] = "1";
cvar_t cv_bot_brain_team = { g_botBrainTeamCVarName, g_botBrainTeamCVarDefault, 0, 0.0f, nullptr };

// Whether learned bots find their way over the bot brain's own navigation,
// generated from the map's geometry for the server's gravity and the bot's
// speed and jump, which also takes them through jumps, gaps, drops and
// ladders; 0 leads them along ZBot's paths.
char g_botBrainNavCVarName[] = "bot_brain_nav";
char g_botBrainNavCVarDefault[] = "1";
cvar_t cv_bot_brain_nav = { g_botBrainNavCVarName, g_botBrainNavCVarDefault, 0, 0.0f, nullptr };

// Whether learned bots with no enemy in sight that stare at a wall turn to
// the angle their route's lookout picks (bot_brain_nav routes only); 0 leaves
// their look to the policy.
char g_botBrainLookoutCVarName[] = "bot_brain_lookout";
char g_botBrainLookoutCVarDefault[] = "0";
cvar_t cv_bot_brain_lookout = { g_botBrainLookoutCVarName, g_botBrainLookoutCVarDefault, 0, 0.0f, nullptr };
// Whether learned bots run through quiet parts of the map along their route when
// their own keys do not. That took their keys 30 times a minute for a tenth of a
// second each: on de_dust2 and de_inferno bots turned from forward to back 11 times
// a minute with it and 8 without (players 4 to 7), at 160 and 145 units a second
// (players 127 to 157). Bots after the hostages on a map without threats always do.
char g_botBrainHurryCVarName[] = "bot_brain_hurry";
char g_botBrainHurryCVarDefault[] = "0";
cvar_t cv_bot_brain_hurry = { g_botBrainHurryCVarName, g_botBrainHurryCVarDefault, 0, 0.0f, nullptr };

// Whether learned bots step around a teammate in their way by rule while the policy moves
// them. It overrules nearly every key they press toward one within 80 units, and self-play
// learns nothing from keys that a rule overruled: 0 leaves it to the policy, which learned
// without the rule. Where the route walks a bot, the rule holds either way.
char g_botBrainSidestepCVarName[] = "bot_brain_sidestep";
char g_botBrainSidestepCVarDefault[] = "0";
cvar_t cv_bot_brain_sidestep = { g_botBrainSidestepCVarName, g_botBrainSidestepCVarDefault, 0, 0.0f, nullptr };

// What a recorded learned bot also pays for in self-play, as a sum: 1 for being in a
// teammate's way, 2 for going back to where it just was.
char g_botBrainPlaceCostsCVarName[] = "bot_brain_place_costs";
char g_botBrainPlaceCostsCVarDefault[] = "0";
cvar_t cv_bot_brain_place_costs = { g_botBrainPlaceCostsCVarName, g_botBrainPlaceCostsCVarDefault, 0, 0.0f, nullptr };
constexpr int PlaceCostTeammate = 1;
constexpr int PlaceCostReturn = 2;
// What the first of them costs a second at an opening, in kills; on open ground half.
char g_botBrainBesideCostCVarName[] = "bot_brain_beside_cost";
char g_botBrainBesideCostCVarDefault[] = "0.15";
cvar_t cv_bot_brain_beside_cost = { g_botBrainBesideCostCVarName, g_botBrainBesideCostCVarDefault, 0, 0.0f, nullptr };
// How long ago a bot was where it comes back to, 4 s, in places PlaceSeconds apart.
constexpr float PlaceSeconds = 0.25f;
constexpr std::size_t PlacesKept = 16;

// Whether learned bots buy whatever ZBot does; 0 keeps them to the weapons the
// policy learned to fight with. Among the server's rules and in its log, as it
// changes what a game is like.
char g_botBrainAnyWeaponCVarName[] = "bot_brain_any_weapon";
char g_botBrainAnyWeaponCVarDefault[] = "0";
cvar_t cv_bot_brain_any_weapon = { g_botBrainAnyWeaponCVarName, g_botBrainAnyWeaponCVarDefault, FCVAR_SERVER, 0.0f,
    nullptr };

// The number of the server's start that goes into the seeds of bots whose model draws whole turns: 0 for one of
// its own at each start, or the same bots join with the same habits as often as it is given.
char g_botBrainSeedCVarName[] = "bot_brain_seed";
char g_botBrainSeedCVarDefault[] = "0";
cvar_t cv_bot_brain_seed = { g_botBrainSeedCVarName, g_botBrainSeedCVarDefault, 0, 0.0f, nullptr };

// Learned bots record their decisions, and what came of them, for learning
// from play (tools/botbrain_rl.py) while this holds a path prefix: each map
// writes <prefix><map>-<n>.bbroll. Empty records nothing.
char g_botBrainRolloutCVarName[] = "bot_brain_rollout";
char g_botBrainRolloutCVarDefault[] = "";
cvar_t cv_bot_brain_rollout = { g_botBrainRolloutCVarName, g_botBrainRolloutCVarDefault, 0, 0.0f, nullptr };

// What learned bots do is recorded as a spectator would see it, to tell bots
// from people, while this holds a path prefix: each map writes
// <prefix><map>-<n>.bbplay. Empty records nothing. It changes nothing of how
// bots play.
char g_botBrainPlayCVarName[] = "bot_brain_play";
char g_botBrainPlayCVarDefault[] = "";
cvar_t cv_bot_brain_play = { g_botBrainPlayCVarName, g_botBrainPlayCVarDefault, 0, 0.0f, nullptr };

// Temperatures, onsets and the rein of looks are kept above this, so 0 cannot mean the
// library's default.
constexpr float MinTemperature = 0.01f;
constexpr float DefaultTemperature = 1.0f;
constexpr float MinOnset = 0.01f;
constexpr float MaxOnset = 1.0f;
constexpr float MinRein = 0.01f;
constexpr float MaxRein = 1.0f;
constexpr float MinPace = 0.1f;
constexpr float MaxPace = 1.0f;

// What the coordinator has a bot do about the bomb, beyond where it sends it.
enum class BombRole {
    None,
    Fetch,          // pick up the dropped bomb
    GuardLoose,     // guard the dropped bomb from terrorists
    GuardPlanted,   // guard the planted bomb from counter-terrorists
};

struct BrainSlot {
    bb_bot *brain = nullptr;
    unsigned int botId = 0;
    int mode = BotBrainOff;
    const bb_model *model = nullptr;
    float temperature = 0.0f;
    float onset = 0.0f;
    uint32_t oddsOff = 0;
    uint32_t looksMode = BB_LOOKS_OFF;
    float looksRein = 0.0f;
    bool stops = false;
    bool wallLooks = false;
    bool keepsWay = false;
    // The bb_skill::reaction the brain plays with: whoever gives it another skill
    // sets this too. At 0 nobody asks what the bot has noticed.
    float reaction = 0.0f;
    // The enemies it had in sight and had not noticed at its last command, bit
    // entity index - 1.
    uint32_t pending = 0;
    // The learned policy's own view: ZBot's look updates move pev->v_angle
    // between commands, and the policy must not see or keep them.
    bool hasView = false;
    Vector view;
    // Where the bot was at its last command, to notice teleports.
    bool hasPosition = false;
    Vector position;
    float positionTime = 0.0f;
    // Blocked: the policy pressed movement keys and the bot stood since blockedSince.
    bool blocked = false;
    float blockedSince = 0.0f;
    // The same for a bot that plays as its network draws.
    cse::botbrain_blocked::BlockTest blockTest;
    // Frees another learned bot that something carries to and fro, whoever moves it.
    cse::botbrain_blocked::BlockTest carryTest { cse::botbrain_blocked::Frees::Carried };
    // Keeps the bot's shots and slashes from teammates in their line.
    MateGuard mateGuard;
    // ZBot moves the bot since zbotMovesSince, to free it, for at least
    // zbotMoveSeconds of moving.
    bool zbotMoves = false;
    float zbotMovesSince = 0.0f;
    float zbotMoveSeconds = 0.0f;
    // A stalled bot is moved on along its route rather than by ZBot.
    bool routeMoves = false;
    // Turning from a wall to a point its lookout gave, until it looks at it, and
    // whether WatchAngles had its say in the bot's last command.
    bool watching = false;
    Vector watchPoint;
    bool lookedOut = false;
    // Whether it may begin such a turn. A bot with a reaction may only on a new
    // decision: an enemy that stepped out since then is not known to be pending yet.
    bool mayStartWatch = true;
    // What turned the view of late, for the rules that turn it.
    cse::botbrain_turn::TurnLimit turnLimit;
    // When the bot began to wait for its team before a retake, or -1, and
    // whether it waits now, for its team or for hostages that follow it.
    float retakeSince = -1.0f;
    bool waitsForTeam = false;
    // When the bot last saw each player, by entity index, while recording.
    std::array<float, MAX_CLIENTS + 1> sawAt {};
    // The last of forward (1) and back (-1) that the bot held, whether a rule
    // pressed it, and when it last did, for LetGoFirst.
    int heldKey = 0;
    bool heldKeyRuled = false;
    float heldKeyAt = 0.0f;
    // Where the bot was, every PlaceSeconds, for bot_brain_place_costs.
    std::array<Vector, PlacesKept> places {};
    std::size_t placeCount = 0;
    float placeTime = 0.0f;
    // The bot stands still, pressing nothing, far from its goal since
    // stalledSince.
    bool stalled = false;
    float stalledSince = 0.0f;
    // How far the bot still has to go along its way to the end of ZBot's
    // path, while ZBot has one.
    float pathEndDistance = -1.0f;
    // The last goal taken from the bot's way, and when.
    bool hasGoal = false;
    Vector goal;
    float goalTime = 0.0f;
    // The bot's way over the bot brain's navigation (bot_brain_nav), to the
    // end of ZBot's path, and what it last asked of the bot.
    bb_route *route = nullptr;
    bb_route_result routeResult {};
    // What its route has to know of the bot's last command.
    BotBrainNavCommand lastCommand;
    // The region the coordinator sent the bot to that ZBot was told to reach
    // (-1 for none), and whether ZBot was told to hold there.
    int ledRegion = -1;
    bool ledHold = false;
    // Where the coordinator's lead takes the bot, as a feet position: the
    // region's centre on the way, a spot to hold once there.
    bool led = false;
    Vector ledDestination;
    // The teammate it is led to, to back him up, by entity index, or 0.
    int helps = 0;
    // Where the coordinator sent the bot when its route last looked for a way
    // there, and when that was; whether it found none, and whether that was so
    // twice in a row.
    bool leadMissed = false;
    bool ledInVain = false;
    Vector vainDestination;
    float vainTime = 0.0f;
    // The bomb role the coordinator gave the bot, and when.
    BombRole bombRole = BombRole::None;
    float bombRoleTime = 0.0f;
    // What the bot does about the hostages (a bb_hostage_role), which hostage it
    // fetches, where it is sent, and when ZBot was last told.
    int errand = BB_HOSTAGE_ROLE_NONE;
    int errandHostage = 0;
    bool errandSent = false;
    Vector errandGoal;
    float errandTime = 0.0f;
    // Since when it talks to the hostage, or -1, until when it does not try
    // again, and when it last pressed use, or -1.
    float talkSince = -1.0f;
    float talkPausedUntil = 0.0f;
    float pressedAt = -1.0f;
    // Whether it waits for hostages that follow it.
    bool waitsForHostages = false;
    // For a sniper's scope: how fast the policy has turned its view lately,
    // in degrees per second, how long the bot has stood or crept and how
    // long it has run, and the pause it takes before scoping in.
    float turnRate = 0.0f;
    float stillSeconds = 0.0f;
    float runSeconds = 0.0f;
    float scopeDelay = 0.0f;
    // When the adapter last told ZBot to plant.
    float plantTime = -1.0f;
    // When the brain's next command is due, on its own clock.
    bool hasCommandClock = false;
    float nextCommandTime = 0.0f;
    // The part of a millisecond that the learned bot's commands so far fell short of the time.
    double msecCarry = 0.0;
    // For the log alone, which nothing here goes by: the clock of the rule that
    // moves on a bot that stands, who chose where the bot is sent, where that is, a
    // feet position, and whether there is no way there.
    StallClock stall;
    BotSent sent = BotSent::Nowhere;
    Vector destination;
    bool noWay = false;
};

// Indexed by entity index; index 0 is the world and stays empty.
std::array<BrainSlot, MAX_CLIENTS + 1> g_slots;
bb_world *g_world = nullptr;
bb_model *g_model = nullptr;
// The bot_brain_model value g_model was loaded for.
std::string g_modelPath;
// The terrorists' model, from bot_brain_model_t, and the value it was
// loaded for; null when they play g_model.
bb_model *g_modelT = nullptr;
std::string g_modelTPath;
// Checksums of their files, 0 for none, for the log.
uint32_t g_modelId = 0;
uint32_t g_modelTId = 0;
// The held looks and the bot_brain_looks_model value they were read for, empty
// while bot_brain_looks is 0.
bb_looks *g_looks = nullptr;
std::string g_looksPath;
uint32_t g_looksId = 0;
// The mode the world and model could not serve, reported once per map.
int g_reportedMode = BotBrainOff;
// Whether g_world knows the map, without which no learned policy runs.
bool g_worldHasMap = false;
bb_recorder *g_recorder = nullptr;
// The coordinators of the terrorists and the counter-terrorists, when the map
// has a coordinator file, and when they last heard where everyone is.
std::array<bb_coordinator *, 2> g_coordinators {};
// Whether one of them goes by where its bots went, as some models have it.
bool g_planByCourse = false;
// The bot_brain_way they were last told of.
int g_planWay = WayOff;
float g_coordinatorTime = 0.0f;
// When the freeze period of the round under way ended; negative during it.
float g_liveSince = -1.0f;
// The bot_brain_rollout value g_recorder was opened for, and how many
// rollout files this server has written.
std::string g_rolloutPrefix;
int g_rolloutFiles = 0;
bb_play_record *g_playRecord = nullptr;
// The bot_brain_play value g_playRecord was opened for, and how many play
// files this server has written.
std::string g_playPrefix;
int g_playFiles = 0;
// The type of the bots in the game, and the last bot_type looked at.
cse::bbot::TypeLatch g_type;
std::optional<std::string> g_typeText;
// The map has no .nav, and that alone keeps the library from reading it.
bool g_onlyNavMissing = false;
// The map has a .nav, and the library could read the map only without it.
bool g_navMisfit = false;
// Learning this map has ended, well or not, and whether the map is still to be read again.
bool g_learned = false;
bool g_readAgain = false;
// The game says that a bot learns the map, but none is at work: it found no place to
// start from, or it left.
bool g_nobodyLearns = false;
// Where it was already said why no bbot joins, since the map started or bbot was chosen.
bool g_toldConsole = false;
bool g_toldHost = false;
// BotBrain_KickBots ran and its bots may still be there.
bool g_botsLeave = false;
// A bbot's skill as of its last spawn, by entity index. Not in its BrainSlot: brains are
// made after the spawn and again in mid-life.
struct KeptSkill {
    bool known = false;
    unsigned int botId = 0;
    bb_skill skill {};
};
std::array<KeptSkill, MAX_CLIENTS + 1> g_skills {};
cse::bbot::SkillReports g_skillReports;
// The primaries each bot tried to buy since it spawned, by entity index: a bit
// for each index into LearnedPrimaries.
std::array<uint32_t, MAX_CLIENTS + 1> g_triedPrimaries {};

// A file from the game's search paths, freed with the object.
class GameFile {
public:
    explicit GameFile(const std::string &path) {
        m_data = LOAD_FILE_FOR_ME(path.c_str(), &m_length);
    }

    GameFile(const GameFile &) = delete;
    GameFile &operator=(const GameFile &) = delete;

    ~GameFile() {
        if (m_data != nullptr) {
            FREE_FILE(m_data);
        }
    }

    const uint8_t *Data() const {
        return m_data;
    }

    uint32_t Size() const {
        return m_data != nullptr && m_length > 0 ? static_cast<uint32_t>(m_length) : 0;
    }

private:
    byte *m_data = nullptr;
    int m_length = 0;
};

bb_vec3 ToVec3(const Vector &value) {
    return { value.x, value.y, value.z };
}

const char *CVarString(const cvar_t &cvar) {
    return cvar.string != nullptr ? cvar.string : "";
}

bool PlaysBbot() {
    return g_type.Current() == BotType::Bbot;
}

// Who decides what the bots in the game do: BotBrainOff, BotBrainPassThrough or
// BotBrainLearned, or another value of bot_brain, which does nothing.
int BrainMode() {
    return PlaysBbot() ? BotBrainLearned : static_cast<int>(cv_bot_brain.value);
}

// Works out a bbot's skill from the settings as they are now. A wrong line is told once.
bb_skill SkillFromSettings(CBot *bot) {
    const int level = cse::bbot::LevelFor(
        bot->m_iTeam == TERRORIST, CCSBotManager::GetDifficultyLevel(), CVarString(cv_bot_difficulty_t));
    const cvar_t &setting = g_skillCVars[static_cast<size_t>(level)];
    const char *text = CVarString(setting);
    cse::bbot::SkillLine line {};
    std::string error;
    // Asked for good lines too, so that one put right and broken again is told again.
    const bool fresh = g_skillReports.Fresh(level, text);
    if (!cse::bbot::ParseSkillLine(text, level, line, error) && fresh) {
        CONSOLE_ECHO("%s: %s; the built-in values apply\n", setting.name, error.c_str());
    }

    return cse::bbot::SkillOf(line, cse::bbot::DrawFactors(bot->GetID()));
}

// The skill the bot plays with: that of its last spawn for a bbot, and none, which is
// the policy as it is, for ZBot's learned bots and while decisions are recorded.
bb_skill SkillFor(CBot *bot) {
    if (!PlaysBbot() || g_recorder != nullptr) {
        return {};
    }

    const int index = bot->entindex();
    if (index <= 0 || index >= static_cast<int>(g_skills.size())) {
        return {};
    }

    KeptSkill &kept = g_skills[static_cast<size_t>(index)];
    if (!kept.known || kept.botId != bot->GetID()) {
        kept = { true, bot->GetID(), SkillFromSettings(bot) };
    }

    return kept.skill;
}

void LogSkill(CBot *bot, const bb_skill &skill) {
    if (!BotBrainNav_Logs()) {
        return;
    }

    constexpr std::size_t MaxLineLength = 192;
    char line[MaxLineLength];
    std::snprintf(line, sizeof(line), "skill %s %d team %s reaction %.3g settle %.3g preaim-cut %.3g",
        STRING(gpGlobals->mapname), bot->entindex(), bot->m_iTeam == TERRORIST ? "t" : "ct",
        static_cast<double>(skill.reaction), static_cast<double>(skill.settle),
        static_cast<double>(skill.preaim_cut));
    BotBrainNav_Print(line);
}

// Whether bots that BotBrain_KickBots kicked are still there. They leave before the next
// frame, or later where a "wait" holds back the host's commands. Nobody joins meanwhile.
bool BotsLeave() {
    g_botsLeave = g_botsLeave && UTIL_BotsInGame() > 0;
    return g_botsLeave;
}

// A bbot spawned: what the settings say now is its skill until it spawns again.
void KeepSkill(CBot *bot) {
    const int index = bot->entindex();
    if (!PlaysBbot() || BotsLeave() || index <= 0 || index >= static_cast<int>(g_skills.size())) {
        return;
    }

    const bb_skill before = SkillFor(bot);
    g_skills[static_cast<size_t>(index)] = { true, bot->GetID(), SkillFromSettings(bot) };
    const bb_skill skill = SkillFor(bot);
    BrainSlot &slot = g_slots[static_cast<size_t>(index)];
    if (slot.brain == nullptr || slot.botId != bot->GetID() || bb_bot_set_skill(slot.brain, &skill) != BB_OK) {
        return;
    }

    slot.reaction = skill.reaction;
    if (skill.reaction != before.reaction || skill.settle != before.settle
        || skill.preaim_cut != before.preaim_cut) {
        LogSkill(bot, skill);
    }
}

// Ends what the bot does about the hostages.
void ForgetErrand(BrainSlot &slot) {
    slot.errand = BB_HOSTAGE_ROLE_NONE;
    slot.errandHostage = 0;
    slot.errandSent = false;
    slot.talkSince = -1.0f;
    slot.talkPausedUntil = 0.0f;
    slot.pressedAt = -1.0f;
    slot.waitsForHostages = false;
}

void ReleaseSlot(BrainSlot &slot) {
    bb_bot_destroy(slot.brain);
    bb_route_destroy(slot.route);
    slot = BrainSlot {};
}

// Whether the bot does what its network draws, as models of version 2 do: the rules that shift
// the keys and the view of version 1 leave it alone.
bool PlaysAsDrawn(const BrainSlot &slot) {
    constexpr uint32_t DrawnVersion = 2;
    return bb_model_version(slot.model) == DrawnVersion;
}

// The bb_looks_mode that bot_brain_looks asks for.
uint32_t WantedLooks() {
    const float setting = cv_bot_brain_looks.value;
    if (setting == static_cast<float>(BB_LOOKS_REIN)) {
        return BB_LOOKS_REIN;
    }

    return setting == static_cast<float>(BB_LOOKS_STEER) ? BB_LOOKS_STEER : BB_LOOKS_OFF;
}

// How much bot_brain_way asks for; what is none of its values asks for nothing.
int WantedWay() {
    const float setting = cv_bot_brain_way.value;
    if (setting == static_cast<float>(WayPlan)) {
        return WayPlan;
    }

    return setting == static_cast<float>(WayKeys) ? WayKeys : WayOff;
}

// The factor of bot_brain_looks_rein; one that is no number changes no odds.
float LooksRein() {
    const float setting = cv_bot_brain_looks_rein.value;
    return std::isfinite(setting) ? std::clamp(setting, MinRein, MaxRein) : MaxRein;
}

// What bot_brain_seed gives, or 0.
uint32_t WantedStart() {
    constexpr float Largest = static_cast<float>(cse::bbot::LargestStart);
    const float setting = cv_bot_brain_seed.value;
    return std::isfinite(setting) && setting >= 1.0f ? static_cast<uint32_t>(std::min(setting, Largest)) : 0;
}

// The number that this start of the server took from the clock.
uint32_t OwnStart() {
    static const uint32_t Number = cse::bbot::StartNumber();
    return Number;
}

// OwnStart where the seeds of bots hold it, else 0: with it in bot_brain_seed the same bots begin the same way.
uint32_t StartInUse() {
    const bool drawsTurns = bb_model_version(g_model) > 1 || bb_model_version(g_modelT) > 1;
    return drawsTurns && WantedStart() == 0 ? OwnStart() : 0;
}

// The seed of a bot's brain. Those of version 1 go by the id alone, as they always did.
uint32_t SeedFor(unsigned int botId, const bb_model *model) {
    if (bb_model_version(model) <= 1) {
        return botId;
    }

    const uint32_t wanted = WantedStart();
    return cse::bbot::BrainSeed(wanted != 0 ? wanted : OwnStart(), botId);
}

// Returns the brain of the bot in this slot, recreating it when another bot
// took the slot or the mode, model, temperature, onset, odds, looks, stops, looks past walls or the
// way's keys changed since the last command. A new one gets the skill kept for the bot.
bb_bot *SlotBrain(BrainSlot &slot, CBot *bot, int mode, const bb_model *model) {
    const unsigned int botId = bot->GetID();
    const float temperature = std::isfinite(cv_bot_brain_temperature.value)
        ? std::max(MinTemperature, cv_bot_brain_temperature.value) : DefaultTemperature;
    const float onset =
        std::isfinite(cv_bot_brain_onset.value) ? std::clamp(cv_bot_brain_onset.value, MinOnset, MaxOnset) : MaxOnset;
    const uint32_t oddsOff = std::isfinite(cv_bot_brain_odds_off.value) && cv_bot_brain_odds_off.value > 0.0f
        ? static_cast<uint32_t>(std::min(cv_bot_brain_odds_off.value, static_cast<float>(BB_ODDS_ALL))) : 0;
    const uint32_t looksMode = g_looks != nullptr ? WantedLooks() : BB_LOOKS_OFF;
    const float looksRein = LooksRein();
    const bool sameLooks =
        slot.looksMode == looksMode && (looksMode != BB_LOOKS_REIN || slot.looksRein == looksRein);
    const bool stops = cv_bot_brain_stops.value != 0.0f;
    const bool wallLooks = cv_bot_brain_wall_looks.value != 0.0f;
    const bool keepsWay = WantedWay() == WayKeys;
    if (slot.brain != nullptr && slot.botId == botId && slot.mode == mode && slot.model == model
        && slot.temperature == temperature && slot.onset == onset && slot.oddsOff == oddsOff && sameLooks
        && slot.stops == stops && slot.wallLooks == wallLooks && slot.keepsWay == keepsWay) {
        return slot.brain;
    }

    ReleaseSlot(slot);

    bb_bot_desc desc {};
    desc.policy = mode == BotBrainLearned ? BB_POLICY_LEARNED : BB_POLICY_PASSTHROUGH;
    desc.model = model;
    desc.seed = SeedFor(botId, model);
    desc.temperature = temperature;
    desc.onset = onset;
    desc.odds_off = oddsOff;
    desc.looks = g_looks;
    desc.looks_mode = looksMode;
    desc.looks_rein = looksRein;
    desc.stops = stops ? 1 : 0;
    desc.wall_looks = wallLooks ? 1 : 0;
    desc.keeps_way = keepsWay ? 1 : 0;
    desc.recorder = g_recorder;
    if (mode == BotBrainLearned) {
        desc.skill = SkillFor(bot);
    }

    bb_bot *brain = nullptr;
    if (bb_bot_create(g_world, &desc, &brain) != BB_OK) {
        // Why bbot does not play is told once, by TellWhyNot.
        if (g_reportedMode != mode && !PlaysBbot()) {
            g_reportedMode = mode;
            CONSOLE_ECHO("bot_brain %d: no %s; bots keep their own commands\n", mode,
                model == nullptr ? "model (bot_brain_model)" : "map data (maps/<map>.bsp and .nav)");
        }

        return nullptr;
    }

    slot.brain = brain;
    slot.botId = botId;
    slot.mode = mode;
    slot.model = model;
    slot.temperature = temperature;
    slot.onset = onset;
    slot.oddsOff = oddsOff;
    slot.looksMode = looksMode;
    slot.looksRein = looksRein;
    slot.stops = stops;
    slot.wallLooks = wallLooks;
    slot.keepsWay = keepsWay;
    slot.reaction = desc.skill.reaction;
    if (mode == BotBrainLearned) {
        LogSkill(bot, desc.skill);
    }

    return brain;
}

bb_player_state DescribePlayer(CBasePlayer *player) {
    bb_player_state state {};
    state.entity_index = player->entindex();
    state.team = player->m_iTeam;

    if (player->IsAlive()) {
        state.flags |= BB_PLAYER_ALIVE;
        if (BotBrainSenses_Blind(player)) {
            state.flags |= BB_PLAYER_BLIND;
        }
    }

    if (player->pev->flags & FL_ONGROUND) {
        state.flags |= BB_PLAYER_ON_GROUND;
    }

    if (player->pev->flags & FL_DUCKING) {
        state.flags |= BB_PLAYER_DUCKING;
    }

    if (player->IsOnLadder()) {
        state.flags |= BB_PLAYER_ON_LADDER;
    }

    if (player->pev->waterlevel != 0) {
        state.flags |= BB_PLAYER_IN_WATER;
    }

    if (player->IsBot()) {
        state.flags |= BB_PLAYER_BOT;
    }

    state.origin = ToVec3(player->pev->origin);
    state.velocity = ToVec3(player->pev->velocity);
    state.view_angles = ToVec3(player->pev->v_angle);
    state.punch_angles = ToVec3(player->pev->punchangle);
    state.health = player->pev->health;
    state.armor = player->pev->armorvalue;
    state.weapon_clip = -1;

    CBasePlayerItem *item = player->m_pActiveItem;
    if (item != nullptr) {
        state.weapon_id = item->m_iId;

        if (item->IsWeapon()) {
            state.weapon_clip = static_cast<CBasePlayerWeapon *>(item)->m_iClip;
        }
    }

    // Gunfire others hear: a shot within FiringSeconds, not of a knife or a
    // silenced weapon. The player's shooting animation marks the time.
    constexpr float FiringSeconds = 0.25f;
    const bool justFired = player->IsAlive() && gpGlobals->time - player->m_flLastFired <= FiringSeconds;
    const bool loudWeapon = item != nullptr && item->m_iId != WEAPON_KNIFE && item->IsWeapon()
        && (static_cast<CBasePlayerWeapon *>(item)->m_iWeaponState
               & (WPNSTATE_USP_SILENCED | WPNSTATE_M4A1_SILENCED))
            == 0;
    if (justFired && loudWeapon) {
        state.flags |= BB_PLAYER_FIRING;
    }

    if (player->IsAlive() && player->m_bHasC4) {
        state.flags |= BB_PLAYER_HAS_BOMB;
    }

    return state;
}

// The timer of a snapshot runs on as the recordings' does, or stands at whole seconds, as the bots of
// version 1 have always been told it.
bb_round_state DescribeRound(bool runningTimer) {
    bb_round_state round {};

    CHalfLifeMultiplay *rules = CSGameRules();
    if (rules != nullptr) {
        const float remaining = std::max(0.0f, rules->GetRoundRemainingTimeReal());
        round.time_remaining = runningTimer ? remaining : std::floor(remaining);

        if (rules->IsFreezePeriod()) {
            round.flags |= BB_ROUND_FREEZE_PERIOD;
        }
    }

    CCSBotManager *manager = TheCSBots();
    if (manager != nullptr && manager->IsBombPlanted()) {
        round.flags |= BB_ROUND_BOMB_PLANTED;
        CGrenade *bomb = nullptr;
        while ((bomb = UTIL_FindEntityByClassname(bomb, "grenade")) != nullptr) {
            if (bomb->m_bIsC4) {
                round.bomb = ToVec3(bomb->pev->origin);
                break;
            }
        }
    } else if (manager != nullptr && manager->GetLooseBomb() != nullptr) {
        round.flags |= BB_ROUND_BOMB_LOOSE;
        round.bomb = ToVec3(manager->GetLooseBomb()->pev->origin);
    }

    return round;
}

// Leads the bot over the bot brain's own navigation to destination, a feet
// position, or nowhere when it is null: a climb under way goes on without
// one. Keeps what the route asks of the bot in slot.routeResult and returns
// whether it leads on, with its goal reach along the way: false with
// bot_brain_nav 0, without navigation or without a way there.
bool UpdateRoute(BrainSlot &slot, CBot *bot, const bb_player_state &self, const Vector *destination, float reach) {
    constexpr float DefaultRunSpeed = 250.0f;
    if (cv_bot_brain_nav.value == 0.0f) {
        bb_route_destroy(slot.route);
        slot.route = nullptr;
        return false;
    }

    if (slot.route == nullptr && bb_route_create(g_world, &slot.route) != BB_OK) {
        slot.route = nullptr;
        return false;
    }

    const bb_vec3 feet = destination != nullptr ? ToVec3(*destination) : bb_vec3 {};
    bb_route_set_destination(slot.route, destination != nullptr ? &feet : nullptr);
    // Every Counter-Strike bot is a CCSBot.
    CCSBot *csBot = static_cast<CCSBot *>(bot);
    bb_movement movement {};
    const float gravityScale = bot->pev->gravity != 0.0f ? bot->pev->gravity : 1.0f;
    movement.gravity = g_psv_gravity->value * gravityScale;
    movement.flags = BotBrainNav_MovementFlags(csBot, slot.lastCommand);
    // The freeze period leaves players a speed of 1, at which no gap can be
    // jumped and any detour looks long; the way is for when it is over.
    const bool frozen = CSGameRules()->IsFreezePeriod();
    movement.max_speed = bot->pev->maxspeed > 0.0f && !frozen ? bot->pev->maxspeed : DefaultRunSpeed;
    movement.stamina_ms = bot->pev->fuser2;
    bb_route_result result {};
    if (bb_route_update(slot.route, &self, &movement, gpGlobals->time, reach, &result) != BB_OK) {
        return false;
    }

    // A move can end in an update that finds no way on.
    BotBrainNav_Event(csBot, result.event);
    if ((result.flags & (BB_ROUTE_PATH | BB_ROUTE_STEER | BB_ROUTE_LOOK)) != 0) {
        slot.routeResult = result;
    }

    return (result.flags & BB_ROUTE_PATH) != 0;
}

// Leads the bot to destination as UpdateRoute does, and takes the route's
// goal as the policy's; leaves point alone where there is no way.
bool RouteGoal(BrainSlot &slot, CBot *bot, const bb_player_state &self, const Vector &destination, float reach,
    Vector &point) {
    if (!UpdateRoute(slot, bot, self, &destination, reach)) {
        return false;
    }

    const bb_route_result &result = slot.routeResult;
    point = Vector(result.goal.x, result.goal.y, result.goal.z);
    slot.pathEndDistance = result.remaining;
    return true;
}

// Whether the bot's route should look for a way to where the coordinator sends
// it. While there is none it leads to the end of ZBot's path: asked for both at
// every command it would forget each time how long the bot has been breaking
// something or waiting for a ladder, and never give up. So it looks again only
// after a while, and not while it moves the bot, unless the bot is sent elsewhere.
bool LooksForLead(const BrainSlot &slot) {
    constexpr float RetrySeconds = 1.0f;
    constexpr float SamePlaceDistance = 64.0f;
    if (!slot.led || !slot.ledInVain) {
        return slot.led;
    }

    const float since = gpGlobals->time - slot.vainTime;
    const bool steers = (slot.lastCommand.routeFlags & BB_ROUTE_STEER) != 0;
    return (slot.ledDestination - slot.vainDestination).Length() > SamePlaceDistance || since < 0.0f
        || (since >= RetrySeconds && !steers);
}

// Notes for the log where the bot is sent and whether its route, which has just looked
// for a way there, found none. A climb or a ride that goes on without a way says
// nothing about it.
void NoteWay(BrainSlot &slot, CBot *bot, BotSent sent, const Vector &destination, bool leads) {
    slot.sent = sent;
    slot.destination = destination;
    slot.noWay = !leads && slot.routeResult.flags == 0 && slot.route != nullptr && cv_bot_brain_nav.value != 0.0f;
    // Every Counter-Strike bot is a CCSBot.
    BotBrainNav_Way(static_cast<CCSBot *>(bot), sent, destination, !slot.noWay);
}

// Leads the bot where the coordinator sends it, as RouteGoal does.
bool FollowLead(BrainSlot &slot, CBot *bot, const bb_player_state &self, float reach, Vector &point) {
    const BotSent sent = slot.bombRole == BombRole::Fetch ? BotSent::Bomb
        : slot.errand != BB_HOSTAGE_ROLE_NONE             ? BotSent::Hostage
                                                          : BotSent::Lead;
    if (!LooksForLead(slot)) {
        // Led in vain a moment ago.
        slot.sent = slot.led ? sent : BotSent::Nowhere;
        slot.destination = slot.ledDestination;
        slot.noWay = slot.led && slot.route != nullptr && cv_bot_brain_nav.value != 0.0f;
        return false;
    }

    const bool leads = RouteGoal(slot, bot, self, slot.ledDestination, reach, point);
    NoteWay(slot, bot, sent, slot.ledDestination, leads);
    // A climb or a ride goes on without a way there, and says nothing about it.
    // Nor does one command without a way: a route whose move has just failed
    // plans again at the next.
    const bool missed = !leads && slot.routeResult.flags == 0;
    slot.ledInVain = missed && slot.leadMissed;
    slot.leadMissed = missed;
    slot.vainDestination = slot.ledDestination;
    slot.vainTime = gpGlobals->time;
    return leads;
}

// Leads the bot to the end of ZBot's path, as RouteGoal does.
bool FollowPathEnd(BrainSlot &slot, CCSBot *bot, const bb_player_state &self, float reach, Vector &point) {
    const Vector end = bot->GetPathEndpoint();
    const bool leads = RouteGoal(slot, bot, self, end, reach, point);
    NoteWay(slot, bot, BotSent::ZBot, end, leads);
    return leads;
}

// Takes the bot's destination away; its route may still see it off a ladder.
void LeadNowhere(BrainSlot &slot, CBot *bot, const bb_player_state &self, float reach) {
    if (slot.route != nullptr) {
        UpdateRoute(slot, bot, self, nullptr, reach);
    }
}

// Runs the bot toward yaw (degrees) at speed, whatever way it looks.
void MoveToward(float yaw, float speed, usercmd_t &cmd) {
    constexpr float DegreesToRadians = static_cast<float>(M_PI) / 180.0f;
    const float turn = static_cast<float>(NormalizeAngle(yaw - cmd.viewangles.y)) * DegreesToRadians;
    cmd.forwardmove = speed * std::cos(turn);
    cmd.sidemove = -speed * std::sin(turn);
}

// Points the command's view at angles, keeping the way it moves the bot.
void TurnView(const Vector &angles, usercmd_t &cmd) {
    constexpr float DegreesToRadians = static_cast<float>(M_PI) / 180.0f;
    const float turn = static_cast<float>(NormalizeAngle(angles.y - cmd.viewangles.y)) * DegreesToRadians;
    const float cosine = std::cos(turn);
    const float sine = std::sin(turn);
    const float forward = cmd.forwardmove;
    const float side = cmd.sidemove;
    cmd.forwardmove = forward * cosine - side * sine;
    cmd.sidemove = side * cosine + forward * sine;
    cmd.viewangles = angles;
}

// Turns an angle (degrees) from from toward to over seconds, quickly at
// first and easing in, as players flick to an angle and settle on it.
float EaseTurn(float from, float to, float seconds) {
    // Degrees per second per degree off target, and the fastest and slowest turns.
    constexpr float TurnGain = 8.0f;
    constexpr float MaxTurnRate = 540.0f;
    constexpr float MinTurnRate = 20.0f;
    const float error = static_cast<float>(NormalizeAngle(to - from));
    const float rate = std::clamp(std::fabs(error) * TurnGain, MinTurnRate, MaxTurnRate);
    const float step = std::min(std::fabs(error), rate * seconds);
    return from + std::copysign(step, error);
}

// Whether bot runs away from what lies toward of it, by the measures of the
// lookout, which picks no place behind a running bot.
bool RunsFrom(const CCSBot *bot, const Vector &toward) {
    constexpr float RunSpeed = 150.0f;
    constexpr float RunConeCosine = -0.34f;    // 110 degrees from the way the bot runs
    const Vector2D velocity = bot->pev->velocity.Make2D();
    const Vector2D way = toward.Make2D();
    const float speed = velocity.Length();
    const float distance = way.Length();
    return speed > RunSpeed && distance > 0.0f && DotProduct(velocity, way) < RunConeCosine * speed * distance;
}

// Players moving through places nobody has cleared keep their crosshair on
// the angles enemies would come from; the policy, left to itself, at times
// stared at walls. While a bot that has seen no enemy for a moment and does
// not fight looks at a wall close by, it turns from where it last looked
// toward the point its route's lookout picks, quickly at first and easing
// in, as players flick to an angle and settle on it, and then the policy
// looks again. Turned whenever no enemy was in sight, bots placed their
// crosshair worse than the policy did. team is what the bot's team knows,
// or null. A blind bot is not turned. It turns to one point before the lookout
// picks another: picking on the way there, usually farther round the same way,
// chained turns until the bot had gone all the way round. For that too it leaves
// alone what would take the view past its TurnLimit. It lets go of a point that a
// bot on the run has left behind, as the lookout does, or it ran on backward.
// Returns the parts of the command replaced.
uint32_t WatchAngles(BrainSlot &slot, CCSBot *bot, const bb_player_state *players, uint32_t count, uint32_t self,
    const bb_coordinator *team, float seconds, usercmd_t &cmd) {
    constexpr float QuietSeconds = 1.0f;
    constexpr float RadiansToDegrees = 180.0f / static_cast<float>(M_PI);
    slot.lookedOut = true;
    if (cv_bot_brain_lookout.value == 0.0f || slot.route == nullptr || !slot.hasView
        || (slot.routeResult.flags & (BB_ROUTE_AIM | BB_ROUTE_LOOK)) != 0 || bot->IsAttacking()
        || bot->GetTimeSinceLastSawEnemy() < QuietSeconds || bot->IsUsingKnife() || bot->IsOnLadder()
        || CSGameRules()->IsFreezePeriod() || BotBrainSenses_Blind(bot)) {
        slot.watching = false;
        return 0;
    }

    // Only a bot staring at a wall this near is turned; elsewhere the
    // policy's own look held angles better.
    constexpr float WallDistance = 250.0f;
    const Vector eye = bot->pev->origin + bot->pev->view_ofs;
    if (!slot.watching) {
        if (!slot.mayStartWatch) {
            return 0;
        }

        UTIL_MakeVectors(slot.view);
        TraceResult trace;
        UTIL_TraceLine(eye, eye + gpGlobals->v_forward * WallDistance, ignore_monsters, bot->edict(), &trace);
        if (trace.flFraction >= 1.0f) {
            return 0;
        }

        bb_vec3 point {};
        if (bb_route_lookout(slot.route, players, count, self, team, gpGlobals->time, &point) == 0) {
            return 0;
        }

        slot.watchPoint = Vector(point.x, point.y, point.z);
    }

    const Vector toward = slot.watchPoint - eye;
    const float flat = toward.Make2D().Length();
    const float wantYaw = std::atan2(toward.y, toward.x) * RadiansToDegrees;
    // A positive pitch looks down.
    const float wantPitch = -std::atan2(toward.z, flat) * RadiansToDegrees;
    const float turn = static_cast<float>(NormalizeAngle(wantYaw - slot.view.y));
    if (RunsFrom(bot, toward) || !slot.turnLimit.Allows(gpGlobals->time, turn)) {
        // It has not looked there, so the place must not count as checked.
        bb_route_rest_lookout(slot.route);
        slot.watching = false;
        return 0;
    }

    const Vector angles(EaseTurn(slot.view.x, wantPitch, seconds), EaseTurn(slot.view.y, wantYaw, seconds), 0.0f);
    TurnView(angles, cmd);
    // Turned until it looks at the point, then the policy looks again.
    constexpr float SettledDegrees = 5.0f;
    slot.watching = std::fabs(NormalizeAngle(wantYaw - angles.y)) > SettledDegrees;
    return BB_PART_VIEW;
}

// The enemies of a brain's latest decision for which wanted holds, bit entity
// index - 1.
template <typename Wanted>
uint32_t KnownEnemies(const bb_bot *brain, Wanted wanted) {
    std::array<bb_known_enemy, MAX_CLIENTS> known;
    const uint32_t count = bb_bot_known_enemies(brain, known.data(), static_cast<uint32_t>(known.size()));
    uint32_t enemies = 0;
    for (uint32_t index = 0; index < std::min(count, static_cast<uint32_t>(known.size())); index++) {
        if (wanted(known[index])) {
            enemies |= 1u << (known[index].entity_index - 1);
        }
    }

    return enemies;
}

// Tells the route which enemies the bot has in sight and has not noticed as of
// the decision it holds, so its lookout does not turn it onto one. A turn under
// way when there is a new one ends, as the route's own look does: its place was
// chosen before, and may be where that enemy was called out.
void HoldBackPending(BrainSlot &slot) {
    const uint32_t before = slot.pending;
    slot.pending = slot.reaction > 0.0f
        ? KnownEnemies(slot.brain, [](const bb_known_enemy &enemy) { return enemy.pending != 0; }) : 0;
    bb_route_set_pending(slot.route, slot.pending);
    if ((slot.pending & ~before) != 0) {
        slot.watching = false;
    }
}

// Tells the lookout of a blind bot's route that it sees nothing, whatever moves
// the bot meanwhile: else the place it last looked at would count as checked
// once the flash is over. WatchAngles does not ask the lookout of a blind bot.
void RestBlindLookout(const BrainSlot &slot, const CCSBot *bot) {
    if (BotBrainSenses_Blind(bot)) {
        bb_route_rest_lookout(slot.route);
    }
}

uint32_t StepAroundTeammates(CBasePlayer *bot, usercmd_t &cmd);

// Gives cmd what the bot's way asks of it: through a jump, gap, drop or
// ladder the way moves the bot, and on a ladder aims it; where standing does
// not fit it ducks. Where the way only walks the bot it steps around teammates.
// Returns the parts of the command replaced.
uint32_t SteerAlongRoute(const BrainSlot &slot, CBasePlayer *bot, usercmd_t &cmd) {
    const bb_route_result &route = slot.routeResult;
    uint32_t parts = 0;
    if ((route.flags & BB_ROUTE_AIM) != 0) {
        cmd.viewangles = Vector(route.view_angles.x, route.view_angles.y, 0.0f);
        parts |= BB_PART_VIEW;
    }

    constexpr int MoveButtons = IN_JUMP | IN_DUCK;
    if ((route.flags & BB_ROUTE_STEER) != 0) {
        MoveToward(route.move_yaw, route.move_speed, cmd);
        cmd.buttons = static_cast<unsigned short>((cmd.buttons & ~MoveButtons) | (route.buttons & MoveButtons));
        if ((route.flags & BB_ROUTE_WALK) != 0) {
            StepAroundTeammates(bot, cmd);
        }

        parts |= BB_PART_MOVE;
    } else if ((route.buttons & BB_BUTTON_DUCK) != 0 && (cmd.buttons & IN_DUCK) == 0) {
        cmd.buttons = static_cast<unsigned short>(cmd.buttons | IN_DUCK);
        parts |= BB_PART_MOVE;
    }

    return parts;
}

// Where the learned policy should be soon: the point the bot's way to the
// end of ZBot's path (its route, or else ZBot's path itself) reaches after
// BB_INTENT_GOAL_SECONDS of running from the bot's place on it, or the way's
// end. ZBot's team play picks the destination; the policy chooses its line,
// its spot in the goal's region and where to look. Without a path the bot
// holds where it is, unless ZBot is only between two paths: a player's goal
// does not flip back and forth.
bb_intent DescribeIntent(BrainSlot &slot, CBot *bot, const bb_player_state &self) {
    // Run speed without a weapon speed (knife and pistols run this fast).
    constexpr float DefaultRunSpeed = 250.0f;
    // How long a goal outlasts its path while ZBot plans the next one.
    constexpr float PathGapSeconds = 1.0f;

    const bool ducking = (bot->pev->flags & FL_DUCKING) != 0;
    const Vector feet = bot->pev->origin + (ducking ? VEC_DUCK_HULL_MIN_Z : VEC_HULL_MIN_Z);
    // Every Counter-Strike bot is a CCSBot.
    CCSBot *csBot = static_cast<CCSBot *>(bot);
    const int pathLength = csBot->HasPath() ? csBot->GetPathLength() : 0;
    const float now = gpGlobals->time;
    Vector point = feet;
    slot.routeResult = bb_route_result {};
    const float speed = bot->pev->maxspeed > 0.0f ? bot->pev->maxspeed : DefaultRunSpeed;
    const float pace =
        std::isfinite(cv_bot_brain_pace.value) ? std::clamp(cv_bot_brain_pace.value, MinPace, MaxPace) : MaxPace;
    const float reach = speed * BB_INTENT_GOAL_SECONDS * pace;
    if (FollowLead(slot, bot, self, reach, point)) {
        // ZBot is led the same way: its path must not run out while the bot
        // takes its own.
        csBot->KeepPathProgress();
        slot.hasGoal = true;
        slot.goal = point;
        slot.goalTime = now;
    } else if (pathLength > 0 && FollowPathEnd(slot, csBot, self, reach, point)) {
        // ZBot gives up a path when its bot enters no new area for five
        // seconds; the bot keeps to its own way instead, which plans again
        // when the bot strays.
        csBot->KeepPathProgress();
        slot.hasGoal = true;
        slot.goal = point;
        slot.goalTime = now;
    } else if (pathLength > 0) {
        // The point nearest the bot on the path from ZBot's node on: that
        // node lags when the bot cuts a corner, and a goal measured from it
        // doubles back. Earlier nodes are behind the bot.
        const int firstNode = std::clamp(csBot->GetPathIndex(), 1, pathLength);
        int segment = firstNode - 1;
        Vector start = csBot->GetPathPosition(segment);
        float nearest = (start - feet).Length();
        for (int node = firstNode; node < pathLength; node++) {
            const Vector &from = csBot->GetPathPosition(node - 1);
            const Vector along = csBot->GetPathPosition(node) - from;
            const float lengthSquared = DotProduct(along, along);
            const float fraction =
                lengthSquared > 0.0f ? std::clamp(DotProduct(feet - from, along) / lengthSquared, 0.0f, 1.0f) : 0.0f;
            const Vector candidate = from + along * fraction;
            const float distance = (candidate - feet).Length();
            if (distance < nearest) {
                nearest = distance;
                start = candidate;
                segment = node;
            }
        }

        // ZBot gives up a path when its bot enters no new area for five
        // seconds, and plans afresh: a learned bot that stops to check a
        // corner, as players do, would keep its team from ever arriving.
        // Pausing near the path is progress enough; a bot that strays far
        // from it still lets ZBot give up.
        constexpr float OnPathDistance = 192.0f;
        if (nearest < OnPathDistance) {
            csBot->KeepPathProgress();
        }

        // The goal lies reach along the path; the way left is measured along
        // it too, as a route measures it, since a path end beyond a wall or a
        // floor is farther than it looks.
        float travelled = 0.0f;
        bool goalPlaced = false;
        Vector along = start;
        for (int node = segment; node < pathLength; node++) {
            const Vector &next = csBot->GetPathPosition(node);
            const float step = (next - along).Length();
            if (!goalPlaced && travelled + step >= reach) {
                point = step > 0.0f ? along + (next - along) * ((reach - travelled) / step) : along;
                goalPlaced = true;
            }

            travelled += step;
            along = next;
        }

        if (!goalPlaced) {
            point = along;
        }

        slot.hasGoal = true;
        slot.goal = point;
        slot.goalTime = now;
        slot.pathEndDistance = nearest + travelled;
    } else if (slot.hasGoal && now - slot.goalTime < PathGapSeconds) {
        LeadNowhere(slot, bot, self, reach);
        slot.pathEndDistance = -1.0f;
        point = slot.goal;
    } else {
        LeadNowhere(slot, bot, self, reach);
        slot.hasGoal = false;
        slot.pathEndDistance = -1.0f;
    }

    bb_intent intent {};
    intent.flags = BB_INTENT_GOAL;
    intent.goal = ToVec3(point);
    if ((slot.routeResult.flags & BB_ROUTE_PATH) != 0) {
        intent.flags |= BB_INTENT_WAY;
        intent.way_yaw = slot.routeResult.path_yaw;
    }

    return intent;
}

bb_command ToBrainCommand(const usercmd_t &cmd, byte msec) {
    bb_command command {};
    command.view_angles = ToVec3(cmd.viewangles);
    command.forward_move = cmd.forwardmove;
    command.side_move = cmd.sidemove;
    command.up_move = cmd.upmove;
    command.buttons = cmd.buttons;
    command.impulse = cmd.impulse;
    command.msec = msec;
    return command;
}

// Whether a counter-terrorist on its way to defuse would arrive too late at
// the pace of the learned policy: learned bots on their way to a goal ran
// about 140 units a second on de_dust2, stopping now and then, and the bomb
// went off while they were still on their way.
bool LateToDefuse(CCSBot *bot, const BrainSlot &slot) {
    constexpr float PolicyPace = 140.0f;
    constexpr float DefuseKitSeconds = 5.0f;
    constexpr float DefuseSeconds = 10.0f;
    // Time for a fight on the way.
    constexpr float SlackSeconds = 3.0f;
    const CCSBotManager *manager = TheCSBots();
    if (manager == nullptr || !manager->IsBombPlanted() || bot->GetTask() != CCSBot::DEFUSE_BOMB
        || slot.pathEndDistance < 0.0f) {
        return false;
    }

    const float defuse = bot->m_bHasDefuser ? DefuseKitSeconds : DefuseSeconds;
    return manager->GetBombTimeLeft() < slot.pathEndDistance / PolicyPace + defuse + SlackSeconds;
}

// The last units of a way that the policy, which picks its own spot in its goal's
// region, is not left to walk.
constexpr float LastStretch = 600.0f;

// Whether the bots play for hostages; without that nothing of the errand happens.
bool IsHostageMap() {
    const CCSBotManager *manager = TheCSBots();
    return manager != nullptr && manager->GetScenario() == CCSBotManager::SCENARIO_RESCUE_HOSTAGES;
}

// The living hostage with this entity index, or null.
CHostage *FindHostage(int index) {
    if (index <= 0 || index >= gpGlobals->maxEntities) {
        return nullptr;
    }

    CBaseEntity *entity = nullptr;
    while ((entity = UTIL_FindEntityByClassname(entity, "hostage_entity")) != nullptr) {
        if (entity->entindex() == index) {
            return entity->pev->deadflag == DEAD_NO ? static_cast<CHostage *>(entity) : nullptr;
        }
    }

    return nullptr;
}

// The hostage the bot fetches while it still is there to be fetched, or null.
CHostage *HostageToFetch(const BrainSlot &slot) {
    CHostage *hostage = slot.errand == BB_HOSTAGE_ROLE_FETCH ? FindHostage(slot.errandHostage) : nullptr;
    return hostage != nullptr && !hostage->IsFollowingSomeone() ? hostage : nullptr;
}

// Whether a fight, or a flash, takes the bot's mind off the hostages: then nothing
// of the errand moves it, turns it or presses its keys.
bool ForgetsHostages(CCSBot *bot) {
    constexpr float ErrandQuietSeconds = 1.0f;
    return bot->IsAttacking() || bot->GetTimeSinceLastSawEnemy() < ErrandQuietSeconds || BotBrainSenses_Blind(bot);
}

// Whether the bot is on the last stretch to the hostage it fetches, or into the
// rescue zone: the hostages have to get in there after it.
bool ErrandLastStretch(CCSBot *bot, const BrainSlot &slot) {
    // Half again a player's width.
    constexpr float ZoneArrived = 48.0f;
    if (slot.errand == BB_HOSTAGE_ROLE_NONE || slot.pathEndDistance < 0.0f || slot.pathEndDistance >= LastStretch
        || ForgetsHostages(bot)) {
        return false;
    }

    return slot.errand == BB_HOSTAGE_ROLE_RESCUE ? slot.pathEndDistance > ZoneArrived
                                                 : HostageToFetch(slot) != nullptr;
}

// Whether the bot runs that stretch along its own route.
bool RunsErrand(CCSBot *bot, const BrainSlot &slot) {
    return (slot.routeResult.flags & BB_ROUTE_PATH) != 0 && ErrandLastStretch(bot, slot);
}

// ZBot plants only inside the bomb zone, defuses only beside the bomb and
// picks a dropped bomb up only by walking over it, but the policy picks its
// own spot in its goal's region, which can stop short of each: sent for a
// dropped bomb, learned bots never picked it up, ambling toward it and
// stopping in its region. On the last stretch of a path to plant or to
// defuse, all the way to a dropped bomb the coordinator sent the bot for, on
// the way to a defuse that would come too late at the policy's pace, on the
// last stretch to a hostage or into the rescue zone, and on the run from a bomb
// about to blow, ZBot moves the bot; the policy keeps looking where it looks.
bool ZBotFinishesTask(CCSBot *bot, const BrainSlot &slot) {
    const CCSBot::TaskType task = bot->GetTask();
    const bool planting = task == CCSBot::PLANT_BOMB && bot->IsCarryingBomb();
    const bool defusing = task == CCSBot::DEFUSE_BOMB;
    const bool fetching = slot.bombRole == BombRole::Fetch;
    const bool lastStretch = slot.pathEndDistance >= 0.0f && slot.pathEndDistance < LastStretch;
    return ((planting || defusing) && lastStretch) || fetching || LateToDefuse(bot, slot) || bot->IsEscapingFromBomb()
        || ErrandLastStretch(bot, slot);
}

// A counter-terrorist who could not reach the bomb and defuse it before it
// blows runs from it instead, as players save themselves; ZBot sent bots to
// defuse whatever the time. Bots run about 250 units a second.
void SaveIfTooLate(CCSBot *bot, const BrainSlot &slot) {
    constexpr float RunSpeed = 250.0f;
    constexpr float DefuseKitSeconds = 5.0f;
    constexpr float DefuseSeconds = 10.0f;
    const CCSBotManager *manager = TheCSBots();
    if (manager == nullptr || !manager->IsBombPlanted() || bot->m_iTeam != CT || bot->IsDefusingBomb()
        || bot->GetTask() != CCSBot::DEFUSE_BOMB || slot.pathEndDistance < 0.0f) {
        return;
    }

    const float defuse = bot->m_bHasDefuser ? DefuseKitSeconds : DefuseSeconds;
    if (manager->GetBombTimeLeft() < slot.pathEndDistance / RunSpeed + defuse) {
        bot->EscapeFromBomb();
    }
}

// On its way to defuse a bot does not reload, and cancels a reload by
// taking out its knife once near the bomb: players arriving late do. ZBot
// starts the defuse by pressing use, which reaches the game while the policy
// keeps the other buttons. Learned bots reloaded on the bomb and ZBot, its use
// lost, gave up the defuse after a second and tried again.
int DefuseButtons(CCSBot *bot, const BrainSlot &slot, int buttons, int zbotButtons) {
    constexpr float NearBombDistance = 200.0f;
    if (bot->GetTask() != CCSBot::DEFUSE_BOMB) {
        return buttons;
    }

    const CBasePlayerWeapon *weapon = bot->GetActiveWeapon();
    if (weapon != nullptr && weapon->m_fInReload && slot.pathEndDistance >= 0.0f
        && slot.pathEndDistance < NearBombDistance) {
        bot->EquipKnife();
    }

    return (buttons & ~IN_RELOAD) | (zbotButtons & IN_USE);
}

// ZBot flees a bomb about to blow 6.6 s before it does (8 s, less 2 for each
// unit of its 0.7 aggression) and not in a fight. Its blast reaches about
// 1750 units, and terrorists guarding their bomb at the learned policy's
// pace died in it. Terrorists start their run EscapeSeconds before;
// counter-terrorists keep ZBot's time, to defuse.
void EscapeBombInTime(CCSBot *bot) {
    constexpr float EscapeSeconds = 15.0f;
    const CCSBotManager *manager = TheCSBots();
    if (manager == nullptr || manager->GetScenario() != CCSBotManager::SCENARIO_DEFUSE_BOMB
        || !manager->IsBombPlanted() || bot->m_iTeam != TERRORIST || bot->IsEscapingFromBomb()
        || !bot->GetGameState()->IsPlantedBombLocationKnown() || manager->GetBombTimeLeft() >= EscapeSeconds
        || bot->IsAttacking()) {
        return;
    }

    bot->EscapeFromBomb();
}

// Whether ZBot runs the bot outright. Planting holds fire on the bomb and
// defusing holds use, both standing still, which the policy's own buttons
// would break. A grenade flies where the bot looks when ZBot lets go of fire,
// and ZBot lets go once its own aim reaches the spot it chose, so it aims too
// while it lines up a throw: from the policy's view, at its usual turning
// speed. ZBot takes a grenade out for the early part of the round it guesses
// is safe; until it throws, the policy moves the bot.
bool ZBotRunsBot(CCSBot *bot) {
    const CBasePlayerWeapon *weapon = bot->GetActiveWeapon();
    return bot->IsDefusingBomb() || bot->IsThrowingGrenade() || (weapon != nullptr && weapon->m_iId == WEAPON_C4);
}

// ZBot plants only once it reaches the spot it picked in the bomb zone, and
// moves the bot there; where it cannot reach the spot it jumps as it does
// when stuck, and a carrier stood in the bomb zone jumping until the round
// was lost. A learned carrier in the bomb zone plants, once no enemy has been
// in sight for a moment or the round is nearly over.
void PlantOnSite(CCSBot *bot, BrainSlot &slot) {
    constexpr float ClearSeconds = 2.0f;
    // With this little of the round left, the carrier plants regardless.
    constexpr float LastRoundSeconds = 10.0f;
    // PlantBombState gives up after 5 s; the adapter tries again after that.
    constexpr float RetrySeconds = 5.0f;
    const float now = gpGlobals->time;
    if (!bot->IsCarryingBomb() || !bot->IsAtBombsite() || bot->IsAttacking() || ZBotRunsBot(bot)
        || CSGameRules()->IsFreezePeriod() || (slot.plantTime >= 0.0f && now >= slot.plantTime
        && now - slot.plantTime < RetrySeconds)) {
        return;
    }

    const bool clear = bot->GetTimeSinceLastSawEnemy() >= ClearSeconds;
    if (!clear && CSGameRules()->GetRoundRemainingTime() >= LastRoundSeconds) {
        return;
    }

    slot.plantTime = now;
    bot->PlantBomb();
}

// Players hold their knife about half the time where enemies seldom show up
// (under one first sighting in two minutes there), one time in ten where
// they show up four or more times a minute, and almost never once they know
// of an enemy. ZBot takes its knife, or a grenade, in the early part of the
// round it guesses is safe and its gun after, wherever it is. A learned bot
// that has seen no enemy for a while takes its knife where its threats say
// enemies seldom show up, both where it stands and a few seconds along its
// route, and its gun back before it reaches a place where they often do or
// once it sees an enemy. A grenade ZBot took out stays out for ZBot to
// throw.
void ChooseWeapon(CCSBot *bot, const BrainSlot &slot) {
    // First sightings per minute below which the knife comes out, and at or
    // above which the gun does: apart, so a bot does not switch to and fro.
    constexpr float KnifeRate = 2.0f;
    constexpr float GunRate = 4.0f;
    // How long since it last saw an enemy before a bot feels safe.
    constexpr float QuietSeconds = 5.0f;
    if (g_world == nullptr || bot->IsUsingGrenade() || bot->IsEscapingFromBomb() || bot->IsDefusingBomb()
        || CSGameRules()->IsFreezePeriod()) {
        return;
    }

    const int team = bot->m_iTeam == TERRORIST ? BB_TEAM_TERRORIST : BB_TEAM_CT;
    const float here = bb_world_threat_rate(g_world, team, ToVec3(bot->pev->origin));
    const float ahead = slot.hasGoal ? bb_world_threat_rate(g_world, team, ToVec3(slot.goal)) : here;
    const bool known = here >= 0.0f && ahead >= 0.0f;
    const bool quiet = bot->GetTimeSinceLastSawEnemy() > QuietSeconds && !bot->IsAttacking();
    if (bot->IsUsingKnife()) {
        if (!known || !quiet || here >= GunRate || ahead >= GunRate) {
            bot->EquipBestWeapon(MUST_EQUIP);
        } else {
            // ZBot would take its gun back once its safe time is over.
            bot->HoldEquipped();
        }
    } else if (known && quiet && here < KnifeRate && ahead < KnifeRate && !bot->IsCarryingBomb()) {
        bot->EquipKnife();
        bot->HoldEquipped();
    }
}

// How far an attack goes that may hit somebody by mistake.
float AttackRange(CCSBot *bot) {
    constexpr float ShotRange = 8192.0f;
    return bot->IsUsingKnife() ? cse::botbrain_fire::SlashRange : ShotRange;
}

// Whether nothing but people and glass is between a gun and somebody's middle or head.
bool InReachOfShots(CCSBot *bot, const Vector &gun, CBaseEntity *target) {
    constexpr float MiddleShare = 0.5f;
    constexpr float HeadShare = 0.9f;
    for (const float share : { MiddleShare, HeadShare }) {
        const Vector aim = target->pev->origin + Vector(0.0f, 0.0f, target->pev->maxs.z * share);
        TraceResult result {};
        UTIL_TraceLine(gun, aim, ignore_monsters, ignore_glass, bot->edict(), &result);
        if (result.flFraction == 1.0f) {
            return true;
        }
    }

    return false;
}

// Whether an attack with this view may hit a hostage: the policy knows nothing of
// them, and bots shot those that followed them. One behind the player that the attack
// hits first counts only where it goes through that player.
bool HostageInLineOfFire(CCSBot *bot, const Vector &view) {
    if (!IsHostageMap()) {
        return false;
    }

    Vector forward;
    UTIL_MakeVectorsPrivate(view + bot->pev->punchangle, forward, nullptr, nullptr);
    const Vector gun = bot->GetGunPosition();
    const float range = AttackRange(bot);
    TraceResult result {};
    UTIL_TraceLine(gun, gun + forward * range, dont_ignore_monsters, ignore_glass, bot->edict(), &result);
    CBaseEntity *hit = result.flFraction < 1.0f ? CBaseEntity::Instance(result.pHit) : nullptr;
    Reach reach = { range, range };
    if (hit != nullptr && hit->IsPlayer()) {
        const CBasePlayerWeapon *weapon = bot->GetActiveWeapon();
        reach = ReachAtPlayer(weapon != nullptr ? weapon->m_iId : WEAPON_NONE, range, result.flFraction * range,
            result.iHitgroup == HITGROUP_SHIELD);
    }

    const Attack attack = bot->IsUsingKnife() ? Attack::Knife : Attack::Shot;
    CBaseEntity *entity = nullptr;
    while ((entity = UTIL_FindEntityByClassname(entity, "hostage_entity")) != nullptr) {
        const Vector low = entity->pev->origin + entity->pev->mins;
        const Vector high = entity->pev->origin + entity->pev->maxs;
        if (entity->pev->deadflag == DEAD_NO
            && MayHit(attack, ToVec3(gun), ToVec3(forward), reach, ToVec3(low), ToVec3(high))
            && InReachOfShots(bot, gun, entity)) {
            return true;
        }
    }

    return false;
}

// Whether a teammate is in the line of an attack with this view, before any enemy.
bool MateInLineOfFire(CCSBot *bot, Attack attack, const Vector &view) {
    if (CSGameRules()->IsFreeForAll()) {
        return false;
    }

    std::array<Body, MAX_CLIENTS> bodies {};
    std::size_t count = 0;
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player) || player == bot || !player->IsAlive()
            || (player->m_iTeam != TERRORIST && player->m_iTeam != CT)) {
            continue;
        }

        const Vector low = player->pev->origin + player->pev->mins;
        const Vector high = player->pev->origin + player->pev->maxs;
        bodies[count] = { ToVec3(low), ToVec3(high), bot->BotRelationship(player) == CBot::BOT_TEAMMATE };
        count++;
    }

    Vector forward;
    UTIL_MakeVectorsPrivate(view + bot->pev->punchangle, forward, nullptr, nullptr);
    return MateBlocks(attack, ToVec3(bot->GetGunPosition()), ToVec3(forward), bodies.data(), count);
}

// Whether the bot has a gun in its hand: no knife, grenade or bomb.
bool HoldsGun(CCSBot *bot) {
    const CBasePlayerWeapon *weapon = bot->GetActiveWeapon();
    return weapon != nullptr && weapon->m_iId != WEAPON_C4 && !bot->IsUsingKnife() && !bot->IsUsingGrenade();
}

// The buttons of a learned bot without a shot or a slash at a teammate, whoever pressed the key: its policy, its
// network or ZBot, which has a sniper rifle's trigger and looks for teammates only where friendly fire is on. The
// bot goes on turning and walking. view is where the command looks. The second button of a knife stays ZBot's or
// the network's.
int WithoutShotsAtMates(BrainSlot &slot, CCSBot *bot, const Vector &view, int buttons) {
    const Attack attack = bot->IsUsingKnife() ? Attack::Knife : Attack::Shot;
    const bool attacks = (buttons & IN_ATTACK) != 0 && (attack == Attack::Knife || HoldsGun(bot));
    const bool mateInLine = attacks && MateInLineOfFire(bot, attack, view);
    const bool lets = slot.mateGuard.Lets(attack, attacks, mateInLine, gpGlobals->time);
    return attacks && !lets ? buttons & ~IN_ATTACK : buttons;
}

// The policy fires at enemies it sees itself (the bot brain library holds
// fire with none in sight now or a moment ago), never at a hostage.
// Waiting for the enemy ZBot engages held bots that saw an enemy for ZBot's
// reaction time, and bots whose ZBot engaged another enemy did not fire at
// all. The second attack button is the one zbotButtons holds, ZBot's or the
// sniper scope's: players in the demos press it to zoom, to fit a silencer
// or to stab, and the policy cannot tell those apart.
// A sniper fires when ZBot does: zoomed for the range and on target, and a
// grenade ZBot holds out flies when ZBot throws it. ZBot fires some of its
// shots blind; a blinded sniper does not. The grenade's trigger stays ZBot's
// even then, as letting go of it throws. No attack of a knife, ZBot's stab among
// them, goes at a hostage; with a shield the second button only raises that.
// view is where the command looks.
int DisciplinedButtons(CCSBot *bot, const Vector &view, int buttons, int zbotButtons) {
    buttons = (buttons & ~IN_ATTACK2) | (zbotButtons & IN_ATTACK2);
    if (bot->IsUsingSniperRifle() && BotBrainSenses_Blind(bot)) {
        return buttons & ~IN_ATTACK;
    }

    if (bot->IsUsingGrenade()) {
        return (buttons & ~IN_ATTACK) | (zbotButtons & IN_ATTACK);
    }

    if (bot->IsUsingSniperRifle()) {
        buttons = (buttons & ~IN_ATTACK) | (zbotButtons & IN_ATTACK);
    }

    const int attacks = bot->IsUsingKnife() && !bot->HasShield() ? IN_ATTACK | IN_ATTACK2 : IN_ATTACK;
    return (buttons & attacks) != 0 && HostageInLineOfFire(bot, view) ? buttons & ~attacks : buttons;
}

// The buttons of a bot that plays as its network draws, which has its own trigger, scope and
// silencer. A grenade in its hand still flies when ZBot, which picks the throw, lets go of it, and no
// shot or stab goes at a hostage, of which the network knows nothing.
int DrawnButtons(CCSBot *bot, const Vector &view, int buttons, int zbotButtons) {
    constexpr int Attacks = IN_ATTACK | IN_ATTACK2;
    if (bot->IsUsingGrenade()) {
        return (buttons & ~Attacks) | (zbotButtons & IN_ATTACK);
    }

    const int attacks = bot->IsUsingKnife() && !bot->HasShield() ? Attacks : IN_ATTACK;
    return (buttons & attacks) != 0 && HostageInLineOfFire(bot, view) ? buttons & ~attacks : buttons;
}

// How far the bot looks, as ZBot measures it: to a wall or to whoever stands there. A bot
// looks past an enemy it has not noticed, or its zoom would change as one steps in.
float SightRange(CCSBot *bot) {
    constexpr float FarthestSight = 10000.0f;
    const float range = bot->ComputeWeaponSightRange();
    if (SkillFor(bot).reaction <= 0.0f) {
        return range;
    }

    Vector forward;
    UTIL_MakeVectorsPrivate(bot->pev->v_angle + bot->pev->punchangle, forward, nullptr, nullptr);
    const Vector gun = bot->GetGunPosition();
    const Vector end = gun + forward * FarthestSight;
    TraceResult result {};
    UTIL_TraceLine(gun, end, dont_ignore_monsters, ignore_glass, bot->edict(), &result);
    CBaseEntity *hit = result.flFraction < 1.0f ? CBaseEntity::Instance(result.pHit) : nullptr;
    if (hit == nullptr || !hit->IsPlayer() || !BotBrain_Overlooks(bot, static_cast<CBasePlayer *>(hit))) {
        return range;
    }

    UTIL_TraceLine(gun, end, ignore_monsters, ignore_glass, bot->edict(), &result);
    return (result.vecEndPos - gun).Length();
}

// Players hold angles with a sniper rifle scoped: in de_dust2 demos, AWP
// holders with no enemy about were scoped (counting their second attack
// presses) 58 per cent of the time standing still, 49 moving slowly, 33 at
// 100 to 160 units a second and 17 faster; with an enemy known out of sight,
// 78 per cent standing still. ZBot scopes only while its own view rests, and
// the policy moves the view, so learned bots held angles unscoped and ZBot
// scoped them out whenever they turned. Outside ZBot's fights a learned bot
// with a sniper rifle scopes in once it has stood or crept a moment, turning
// slowly and looking further than ZBot zooms at, taking the second zoom for
// far sights as ZBot does; it scopes out after moving faster a while, longer
// with an enemy known. In a fight ZBot keeps the zoom it picks for the range. Returns the
// second attack button to press now.
int SniperScopeButtons(CCSBot *bot, BrainSlot &slot, const Vector &view, float seconds, int zbotButtons) {
    constexpr float CreepSpeed = 100.0f;
    constexpr float RunSeconds = 0.4f;
    // With an enemy known, players moving at 100 to 160 units a second were
    // scoped 42 per cent of the time; bots that never scoped out then were
    // 92 per cent.
    constexpr float KnownRunSeconds = 1.2f;
    // Turning faster than this, players are looking for an angle rather
    // than holding one.
    constexpr float HoldTurnRate = 90.0f;
    constexpr float TurnRateSeconds = 0.2f;
    constexpr float MinScopeDelay = 0.2f;
    constexpr float MaxScopeDelay = 0.6f;
    // An enemy seen this recently is still about.
    constexpr float KnownEnemySeconds = 5.0f;
    // ZBot's AdjustZoom: no zoom up to the first range, the second zoom past
    // the second.
    constexpr float ZoomRange = 300.0f;
    constexpr float FarZoomRange = 1500.0f;
    if (slot.hasView && seconds > 0.0f) {
        const float yaw = static_cast<float>(NormalizeAngle(view.y - slot.view.y));
        const float pitch = view.x - slot.view.x;
        const float rate = std::sqrt(yaw * yaw + pitch * pitch) / seconds;
        const float blend = std::min(1.0f, seconds / TurnRateSeconds);
        slot.turnRate += (rate - slot.turnRate) * blend;
    }

    const float speed = bot->pev->velocity.Length2D();
    slot.stillSeconds = speed < CreepSpeed ? slot.stillSeconds + seconds : 0.0f;
    slot.runSeconds = speed >= CreepSpeed ? slot.runSeconds + seconds : 0.0f;
    if (slot.stillSeconds == 0.0f) {
        slot.scopeDelay = RANDOM_FLOAT(MinScopeDelay, MaxScopeDelay);
    }

    if (!bot->IsUsingSniperRifle() || bot->IsAttacking()) {
        return zbotButtons & IN_ATTACK2;
    }

    CBasePlayerWeapon *weapon = bot->GetActiveWeapon();
    if (weapon == nullptr || weapon->m_fInReload || bot->m_bResumeZoom) {
        return 0;
    }

    const bool enemyKnown = bot->GetEnemy() != nullptr && bot->GetTimeSinceLastSawEnemy() < KnownEnemySeconds;
    const CCSBot::ZoomType zoom = bot->GetZoomLevel();
    CCSBot::ZoomType wanted = zoom;
    if (slot.stillSeconds >= slot.scopeDelay && slot.turnRate < HoldTurnRate) {
        const float range = SightRange(bot);
        if (range > FarZoomRange) {
            wanted = CCSBot::HIGH_ZOOM;
        } else if (range > ZoomRange) {
            wanted = CCSBot::LOW_ZOOM;
        }
    } else if (slot.runSeconds >= (enemyKnown ? KnownRunSeconds : RunSeconds)) {
        wanted = CCSBot::NO_ZOOM;
    }

    // Each press steps the zoom on, from none to the first, the second and
    // back to none; the weapon takes a held button once its pause is over.
    return wanted != zoom ? IN_ATTACK2 : 0;
}

bool RouteBreaks(const BrainSlot &slot) {
    return (slot.routeResult.flags & BB_ROUTE_BREAK) != 0;
}

bool RouteRides(const BrainSlot &slot) {
    return (slot.routeResult.flags & BB_ROUTE_RIDE) != 0;
}

// Whether the bot's route has the bot, before anything else that moves it but
// ZBot when that runs it outright. ZBot's tasks come after: its shots at a
// grate do not reach the game, and it would stand before one, and it knows
// nothing of lifts. A bot that plants, defuses or runs from the bomb waits for
// nobody, though; one that runs its own route to a dropped bomb or to a hostage
// takes its turn.
bool RouteHolds(CCSBot *bot, const BrainSlot &slot) {
    const bool waits = (slot.routeResult.flags & BB_ROUTE_WAIT) != 0;
    const bool runsRoute = slot.bombRole == BombRole::Fetch || RunsErrand(bot, slot);
    return RouteBreaks(slot) || RouteRides(slot) || (waits && (runsRoute || !ZBotFinishesTask(bot, slot)));
}

// Turns the bot toward a point, as players do. Returns the parts of the command
// replaced.
uint32_t TurnToward(BrainSlot &slot, const CBot *bot, const Vector &point, float seconds, usercmd_t &cmd) {
    constexpr float RadiansToDegrees = 180.0f / static_cast<float>(M_PI);
    const Vector toward = point - (bot->pev->origin + bot->pev->view_ofs);
    const float wantYaw = std::atan2(toward.y, toward.x) * RadiansToDegrees;
    // A positive pitch looks down.
    const float wantPitch = -std::atan2(toward.z, toward.Make2D().Length()) * RadiansToDegrees;
    const Vector &view = slot.hasView ? slot.view : cmd.viewangles;
    TurnView(Vector(EaseTurn(view.x, wantPitch, seconds), EaseTurn(view.y, wantYaw, seconds), 0.0f), cmd);
    slot.watching = false;
    return BB_PART_VIEW;
}

// Turns the bot to where its route has it look. Returns the parts of the command
// replaced.
uint32_t LookAlongRoute(BrainSlot &slot, const CBot *bot, float seconds, usercmd_t &cmd) {
    if ((slot.routeResult.flags & BB_ROUTE_LOOK) == 0) {
        return 0;
    }

    const bb_vec3 &look = slot.routeResult.look;
    return TurnToward(slot, bot, Vector(look.x, look.y, look.z), seconds, cmd);
}

// Has a bot that has just got off a ladder, looking up or down it, look ahead
// again, unless it has an enemy to look at. Returns the parts of the command
// replaced.
uint32_t LookUpFromLadder(BrainSlot &slot, const CCSBot *bot, float seconds, usercmd_t &cmd) {
    constexpr float QuietSeconds = 1.0f;
    if (bot->IsAttacking() || bot->GetTimeSinceLastSawEnemy() < QuietSeconds) {
        return 0;
    }

    return LookAlongRoute(slot, bot, seconds, cmd);
}

// Leads a bot its route has: it looks where the route has it look, or else
// around with bot_brain_lookout, and moves as the route does. It is not stuck where it stands for that.
// Returns the parts of the command replaced.
uint32_t HoldToRoute(BrainSlot &slot, CCSBot *bot, const bb_player_state *players, uint32_t count, uint32_t self,
    const bb_coordinator *team, float seconds, usercmd_t &cmd) {
    slot.blocked = false;
    slot.stalled = false;
    slot.zbotMoves = false;
    slot.routeMoves = false;
    const uint32_t parts = LookAlongRoute(slot, bot, seconds, cmd) | SteerAlongRoute(slot, bot, cmd);
    return parts | WatchAngles(slot, bot, players, count, self, team, seconds, cmd);
}

// Has a bot that breaks what is in its way take out what does it: its knife
// where that reaches and it has it out already, a slow gun or an empty one in
// hand, else a gun with ammunition, which reloads by itself.
void WeaponForBreaking(CCSBot *bot, const BrainSlot &slot) {
    const CBasePlayerWeapon *weapon = bot->GetActiveWeapon();
    // Weapons count their times down to 0; a reload sets this one as well.
    const bool switching = bot->m_flNextAttack > 0.0f && !bot->IsActiveWeaponReloading();
    if (weapon != nullptr && switching) {
        return;
    }

    const bool knifeReaches = (slot.routeResult.flags & BB_ROUTE_KNIFE) != 0;
    const bool knife = bot->IsUsingKnife();
    if (weapon != nullptr && knifeReaches && (knife || bot->IsUsingSniperRifle() || weapon->m_iClip == 0)) {
        bot->EquipKnife();
        bot->HoldEquipped();
        return;
    }

    if (!HoldsGun(bot) || !bot->HasAnyAmmo(bot->GetActiveWeapon())) {
        bot->EquipBestWeapon(MUST_EQUIP);
    }
}

// Whether an attack would hit a teammate, also one behind the breakable it
// hits first: that is about to go. pev->v_angle must already hold the
// command's view.
bool TeammateInLineOfFire(CCSBot *bot) {
    // The breakable, and what is behind it.
    constexpr int Traces = 2;
    if (CSGameRules()->IsFreeForAll()) {
        return false;
    }

    Vector forward;
    UTIL_MakeVectorsPrivate(bot->pev->v_angle + bot->pev->punchangle, forward, nullptr, nullptr);
    Vector start = bot->GetGunPosition();
    const Vector end = start + forward * AttackRange(bot);
    edict_t *ignored = bot->edict();
    for (int trace = 0; trace < Traces; trace++) {
        TraceResult result;
        UTIL_TraceLine(start, end, dont_ignore_monsters, ignore_glass, ignored, &result);
        CBaseEntity *hit = result.flFraction < 1.0f ? CBaseEntity::Instance(result.pHit) : nullptr;
        if (hit == nullptr) {
            return false;
        }

        if (hit->IsPlayer()) {
            return hit->IsAlive() && bot->BotRelationship(static_cast<CBasePlayer *>(hit)) == CBot::BOT_TEAMMATE;
        }

        if (!FClassnameIs(hit->pev, "func_breakable")) {
            return false;
        }

        start = result.vecEndPos;
        ignored = hit->edict();
    }

    return false;
}

// Whether a press of the use key would go to a hostage: players talk to one they
// look about at from far away before they press a button beside them.
bool HostageTakesUse(CCSBot *bot, const Vector &view) {
    constexpr float HostageRange = 1000.0f;
    // The cosine of 45 degrees.
    constexpr float LeastDot = 0.7f;
    Vector forward;
    UTIL_MakeVectorsPrivate(view, forward, nullptr, nullptr);
    const Vector eye = bot->pev->origin + bot->pev->view_ofs;
    CBaseEntity *entity = nullptr;
    while ((entity = UTIL_FindEntityInSphere(entity, bot->pev->origin, HostageRange)) != nullptr) {
        if (!FClassnameIs(entity->pev, "hostage_entity") || !entity->IsAlive()) {
            continue;
        }

        const Vector toward = (entity->pev->origin - eye).Normalize();
        if (DotProduct(toward, forward) >= LeastDot && bot->FVisible(entity)) {
            return true;
        }
    }

    return false;
}

// The buttons of a bot that its route has. One that breaks what is in its way
// attacks when its route says so, but never through a teammate or a hostage, and
// remembers for the route that one kept it from it. One by a lift uses nothing but that
// lift's button; view is where it looks.
int RouteButtons(BrainSlot &slot, CCSBot *bot, const Vector &view, int buttons) {
    if (RouteRides(slot)) {
        if (bot->IsDefusingBomb()) {
            return buttons;
        }

        const bool use = (slot.routeResult.buttons & BB_BUTTON_USE) != 0 && !HostageTakesUse(bot, view);
        return use ? buttons | IN_USE : buttons & ~IN_USE;
    }

    buttons &= ~(IN_ATTACK | IN_ATTACK2);
    // Between two attacks what kept the bot from the last one counts on.
    if ((slot.routeResult.buttons & BB_BUTTON_ATTACK) == 0) {
        return buttons;
    }

    bot->pev->v_angle = view;
    slot.lastCommand.noShot = TeammateInLineOfFire(bot) || HostageInLineOfFire(bot, view);
    return slot.lastCommand.noShot ? buttons : buttons | IN_ATTACK;
}

// Presses the movement keys of the move values: ladders, trains and pushables
// read the key bits, not the values. A small correction presses no key.
void SetMoveKeys(usercmd_t &cmd) {
    // The smallest value that is a held key, and the sine of 22.5 degrees: a
    // movement nearer than that to straight ahead or aside is one key's.
    constexpr float HeldMove = 1.0f;
    constexpr float LeastShare = 0.38f;
    constexpr int KeyButtons = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;
    const float least =
        std::max(HeldMove, LeastShare * std::max(std::fabs(cmd.forwardmove), std::fabs(cmd.sidemove)));
    int keys = 0;
    if (std::fabs(cmd.forwardmove) > least) {
        keys |= cmd.forwardmove > 0.0f ? IN_FORWARD : IN_BACK;
    }

    if (std::fabs(cmd.sidemove) > least) {
        keys |= cmd.sidemove > 0.0f ? IN_MOVERIGHT : IN_MOVELEFT;
    }

    cmd.buttons = static_cast<unsigned short>((cmd.buttons & ~KeyButtons) | keys);
}

// Players let go of forward for 0.1 to 0.3 s before they press back, and turn one
// into the other straight away less than once in ten minutes. The policy's own keys do
// so too, but rules that took the keys, gave them back or changed their mind did it 3 to
// 4 times a minute, half of all such turns a bot made. Leaves the bot without either key
// until the last one is let go for LetGoSeconds, when a rule pressed one of the two.
// Returns the parts of the command replaced.
uint32_t LetGoFirst(BrainSlot &slot, bool ruled, usercmd_t &cmd) {
    constexpr float LetGoSeconds = 0.2f;
    const bool forward = (cmd.buttons & IN_FORWARD) != 0;
    const bool back = (cmd.buttons & IN_BACK) != 0;
    if (forward == back) {
        return 0;
    }

    const int key = forward ? 1 : -1;
    const float since = gpGlobals->time - slot.heldKeyAt;
    if (key == -slot.heldKey && since >= 0.0f && since < LetGoSeconds && (ruled || slot.heldKeyRuled)) {
        cmd.forwardmove = 0.0f;
        cmd.buttons = static_cast<unsigned short>(cmd.buttons & ~(IN_FORWARD | IN_BACK));
        return BB_PART_MOVE;
    }

    slot.heldKey = key;
    slot.heldKeyRuled = ruled;
    slot.heldKeyAt = gpGlobals->time;
    return 0;
}

// Gives cmd, which looks where the policy looks, ZBot's movement: its move
// values turned from ZBot's view into the policy's, and its jump and duck. On a
// ladder the view decides where a bot climbs, so there it gets ZBot's too. ZBot
// staggers about at random while blind; a blind bot keeps the policy's movement.
// Returns the parts of the command replaced.
uint32_t MoveLikeZBot(CBot *bot, const usercmd_t &zbot, usercmd_t &cmd) {
    if (BotBrainSenses_Blind(bot)) {
        return 0;
    }

    constexpr float DegreesToRadians = static_cast<float>(M_PI) / 180.0f;
    const float turn = static_cast<float>(NormalizeAngle(zbot.viewangles.y - cmd.viewangles.y)) * DegreesToRadians;
    const float cosine = std::cos(turn);
    const float sine = std::sin(turn);
    cmd.forwardmove = zbot.forwardmove * cosine + zbot.sidemove * sine;
    cmd.sidemove = zbot.sidemove * cosine - zbot.forwardmove * sine;
    cmd.upmove = zbot.upmove;
    constexpr int MoveButtons = IN_JUMP | IN_DUCK;
    cmd.buttons = static_cast<unsigned short>((cmd.buttons & ~MoveButtons) | (zbot.buttons & MoveButtons));
    if (!bot->IsOnLadder()) {
        return BB_PART_MOVE;
    }

    TurnView(zbot.viewangles, cmd);
    return BB_PART_MOVE | BB_PART_VIEW;
}

// Players step around a teammate in their way before they reach them; the
// policy, which barely saw that in the demos, walked into teammates and
// pushed. A bot moving toward a living teammate within PersonalSpace whose
// body overlaps its line of movement bends its movement away from them, the
// more the closer they are, at the same speed. Returns the parts of the command
// replaced.
uint32_t StepAroundTeammates(CBasePlayer *bot, usercmd_t &cmd) {
    constexpr float PersonalSpace = 80.0f;
    constexpr float BodyRadius = 40.0f;
    constexpr float DegreesToRadians = static_cast<float>(M_PI) / 180.0f;
    const float speed = std::sqrt(cmd.forwardmove * cmd.forwardmove + cmd.sidemove * cmd.sidemove);
    if (speed <= 0.0f) {
        return 0;
    }

    // View axes on the ground; side moves are to the right.
    const float yaw = cmd.viewangles.y * DegreesToRadians;
    const Vector2D ahead(std::cos(yaw), std::sin(yaw));
    const Vector2D right(std::sin(yaw), -std::cos(yaw));
    const Vector2D move = (ahead * cmd.forwardmove + right * cmd.sidemove) / speed;
    Vector2D bent = move;
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player) || player == bot || !player->IsAlive() || player->m_iTeam != bot->m_iTeam) {
            continue;
        }

        const Vector2D toMate = (player->pev->origin - bot->pev->origin).Make2D();
        const float distance = toMate.Length();
        const float along = DotProduct(toMate, move);
        const Vector2D across = toMate - move * along;
        if (distance >= PersonalSpace || along <= 0.0f || across.Length() >= BodyRadius) {
            continue;
        }

        // Away from the teammate's side of the line; straight ahead, to the right.
        const float side = DotProduct(across, Vector2D(-move.y, move.x)) > 0.0f ? -1.0f : 1.0f;
        const Vector2D away = Vector2D(-move.y, move.x) * side;
        bent = bent + away * (1.0f - distance / PersonalSpace);
    }

    const float length = bent.Length();
    if (length <= 0.0f || bent == move) {
        return 0;
    }

    bent = bent / length * speed;
    cmd.forwardmove = static_cast<float>(DotProduct(bent, ahead));
    cmd.sidemove = static_cast<float>(DotProduct(bent, right));
    return BB_PART_MOVE;
}

// Players crossing quiet parts of the map run; they walk, stop and check
// only where enemies are expected. The policy, which learned from players
// who walked toward danger, also walked and paused on its way through quiet
// places: travelling with no enemy seen for 5 s and its way's end over 400
// units off, bots ran at full speed 31 per cent of the time and stood or
// crept 24 per cent. A bot hurries while it has seen no enemy for a while,
// does not fight or wait for a ladder or a lift, has far to go and its threats say enemies
// seldom show up where it stands and a few seconds along its way. Without threats to
// go by, one that is after the hostages hurries everywhere: the policy, on a map unlike
// those it learned from, cut a bend beside a pit and fell in, and pushed at a yard's
// walls for half a minute with its way round the corner.
bool Hurries(const BrainSlot &slot, const CCSBot *bot) {
    constexpr float QuietSeconds = 3.0f;
    constexpr float FarDistance = 600.0f;
    // First sightings per minute at or above which a place is not quiet:
    // on de_dust2, a fifth of the ground bots travel, its chokes and sites.
    constexpr float QuietRate = 8.0f;
    if (g_world == nullptr || CSGameRules()->IsFreezePeriod() || bot->IsAttacking()
        || bot->GetTimeSinceLastSawEnemy() < QuietSeconds || slot.pathEndDistance < FarDistance || !slot.hasGoal
        || (slot.routeResult.flags & (BB_ROUTE_WAIT | BB_ROUTE_RIDE)) != 0) {
        return false;
    }

    const int team = bot->m_iTeam == TERRORIST ? BB_TEAM_TERRORIST : BB_TEAM_CT;
    const float here = bb_world_threat_rate(g_world, team, ToVec3(bot->pev->origin));
    const float ahead = bb_world_threat_rate(g_world, team, ToVec3(slot.goal));
    if (here < 0.0f || ahead < 0.0f) {
        return slot.errand != BB_HOSTAGE_ROLE_NONE;
    }

    return cv_bot_brain_hurry.value != 0.0f && here < QuietRate && ahead < QuietRate;
}

void Reward(CBasePlayer *player, float reward);

// A hurrying bot moves along its route when the policy presses no key or
// moves it more than 45 degrees off the route's way: even hurrying, bots
// stood a fifth of the time. A bot the policy walks keeps walking: players
// walk through quiet places 15 per cent of the time, and bots whose walks
// the rule turned into runs walked 10. It
// neither jumps nor ducks on its own, as players in a hurry do not:
// Counter-Strike slows a player for a moment after each jump, and bots
// hurrying were in the air or slowed by a landing 16 per cent of the time
// and ducked 4. Its route still jumps and ducks where the way needs it.
// Setting the policy's keys right is not replacing them: a rollout keeps
// them as the policy's, and charges the bot for each second they had to be
// set right, so self-play teaches the policy to run its way itself, with
// its own keys, rather than be run by rule. Returns the parts of the
// command replaced.
uint32_t RunWhenHurrying(const BrainSlot &slot, CCSBot *bot, float seconds, usercmd_t &cmd) {
    constexpr float CorrectionCostPerSecond = 0.05f;
    const float maxSpeed = bot->pev->maxspeed;
    if (maxSpeed <= 0.0f || !Hurries(slot, bot)) {
        return 0;
    }

    uint32_t parts = 0;
    constexpr int SlowButtons = IN_JUMP | IN_DUCK;
    if ((cmd.buttons & SlowButtons) != 0) {
        cmd.buttons = static_cast<unsigned short>(cmd.buttons & ~SlowButtons);
        parts |= BB_PART_MOVE;
    }

    constexpr float OffRouteDegrees = 45.0f;
    constexpr float RadiansToDegrees = 180.0f / static_cast<float>(M_PI);
    const float speed = std::sqrt(cmd.forwardmove * cmd.forwardmove + cmd.sidemove * cmd.sidemove);
    const bool hasPath = (slot.routeResult.flags & BB_ROUTE_PATH) != 0;
    if (hasPath && speed > 0.0f) {
        const float keysYaw = cmd.viewangles.y + std::atan2(-cmd.sidemove, cmd.forwardmove) * RadiansToDegrees;
        if (std::fabs(static_cast<float>(NormalizeAngle(keysYaw - slot.routeResult.path_yaw))) > OffRouteDegrees) {
            MoveToward(slot.routeResult.path_yaw, maxSpeed, cmd);
            Reward(bot, -CorrectionCostPerSecond * seconds);
            return parts;
        }
    }

    if (speed > 0.0f || !hasPath) {
        return parts;
    }

    MoveToward(slot.routeResult.path_yaw, maxSpeed, cmd);
    Reward(bot, -CorrectionCostPerSecond * seconds);
    return parts;
}

// Whether there is no ground this far along a player's way, or so far down that the
// fall hurts.
bool IsPitAhead(CBasePlayer *player, const Vector2D &way, float distance) {
    // A fall of 210 units hurts nobody.
    constexpr float SafeFall = 210.0f;
    // So a slope or a stair down begins no lower than its end.
    constexpr float StepUp = 18.0f;
    const int hull = (player->pev->flags & FL_DUCKING) != 0 ? head_hull : human_hull;
    const Vector start = player->pev->origin + Vector(0.0f, 0.0f, StepUp);
    TraceResult ahead {};
    UTIL_TraceHull(start, start + Vector(way.x, way.y, 0.0f) * distance, ignore_monsters, hull, player->edict(),
        &ahead);
    if (ahead.fStartSolid || ahead.fAllSolid || ahead.flFraction < 1.0f) {
        return false;
    }

    TraceResult down {};
    UTIL_TraceHull(ahead.vecEndPos, ahead.vecEndPos - Vector(0.0f, 0.0f, StepUp + SafeFall), ignore_monsters, hull,
        player->edict(), &down);
    return !down.fStartSolid && !down.fAllSolid && down.flFraction >= 1.0f;
}

// Whether a player that goes this way is about to leave the ground over a pit.
bool LeadsIntoPit(CBasePlayer *player, const Vector2D &way) {
    // A quarter of a second's run, in which a player turns or stops. Half of it is
    // looked at too: beyond the gap beside a bridge's end lies the bridge.
    constexpr float EdgeReach = 64.0f;
    return IsPitAhead(player, way, EdgeReach) || IsPitAhead(player, way, EdgeReach * 0.5f);
}

Vector2D WayOf(float yaw) {
    constexpr float DegreesToRadians = static_cast<float>(M_PI) / 180.0f;
    return Vector2D(std::cos(yaw * DegreesToRadians), std::sin(yaw * DegreesToRadians));
}

// The policy knows no pits: on its way to a bridge a bot cut the bend and fell 500
// units, once a round on cs_siege. Where its keys, those that lead it around a
// teammate, or its own speed take it over such an edge, it follows its route, or the
// way nearest that with ground to it, and brakes against its speed as players do. Without
// a route it follows ZBot. Bomb maps are left as they were. Returns the parts of the
// command replaced.
uint32_t KeepOffEdge(const BrainSlot &slot, CBot *bot, const usercmd_t &zbotCommand, usercmd_t &cmd) {
    constexpr float RadiansToDegrees = 180.0f / static_cast<float>(M_PI);
    // Slower than this a player stops within a few units.
    constexpr float DriftSpeed = 60.0f;
    if (!IsHostageMap() || (bot->pev->flags & FL_ONGROUND) == 0 || bot->IsOnLadder()) {
        return 0;
    }

    const float keys = std::sqrt(cmd.forwardmove * cmd.forwardmove + cmd.sidemove * cmd.sidemove);
    const float keysYaw = cmd.viewangles.y + std::atan2(-cmd.sidemove, cmd.forwardmove) * RadiansToDegrees;
    const Vector2D velocity = bot->pev->velocity.Make2D();
    const float drift = velocity.Length();
    const bool slides = drift > DriftSpeed && LeadsIntoPit(bot, velocity / drift);
    if (!slides && (keys <= 0.0f || !LeadsIntoPit(bot, WayOf(keysYaw)))) {
        return 0;
    }

    if ((slot.routeResult.flags & BB_ROUTE_PATH) == 0) {
        return MoveLikeZBot(bot, zbotCommand, cmd);
    }

    const float speed = bot->pev->maxspeed;
    for (const float off : { 0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f }) {
        const Vector2D way = WayOf(slot.routeResult.path_yaw + off);
        if (!LeadsIntoPit(bot, way)) {
            const Vector2D push = slides ? way * speed - velocity : way;
            MoveToward(std::atan2(push.y, push.x) * RadiansToDegrees, speed, cmd);
            return BB_PART_MOVE;
        }
    }

    return 0;
}

// ZBot keeps moving a blocked bot at least this long, so it clears the obstacle.
constexpr float ZBotMoveSeconds = 1.0f;

// Whether the bot's route moves it through a jump, a climb or another move of its
// own. Only what the route walks may be in somebody's way.
bool RouteTakesMove(const BrainSlot &slot) {
    return (slot.routeResult.flags & (BB_ROUTE_STEER | BB_ROUTE_WALK)) == BB_ROUTE_STEER;
}

// Where a bot that talks to a hostage looks: at its face, three quarters up its 62
// units. From right beside it its middle is still within 45 degrees of that.
Vector FaceOf(const CHostage *hostage) {
    constexpr float TalkHeight = 46.0f;
    return hostage->pev->origin + Vector(0.0f, 0.0f, TalkHeight);
}

// Whether the bot stands beside the hostage it fetches and has it follow now. ZBot
// presses use only once the view, which is the policy's, points at the hostage, and
// waits for that without an end. Where it does not come about the bot stops trying
// for a while, and its route moves it meanwhile.
bool TalksToHostage(CCSBot *bot, BrainSlot &slot) {
    // The use key's 64 units, less the 14 ZBot leaves to be sure.
    constexpr float TalkReach = 50.0f;
    constexpr float TalkSeconds = 5.0f;
    constexpr float TalkPauseSeconds = 3.0f;
    const float now = gpGlobals->time;
    CHostage *hostage = HostageToFetch(slot);
    bool talks = hostage != nullptr && now >= slot.talkPausedUntil && !ForgetsHostages(bot)
        && (bot->pev->flags & FL_ONGROUND) != 0 && !bot->IsOnLadder() && !RouteTakesMove(slot) && !ZBotRunsBot(bot)
        && !BotBrainGrenades_Throwing(bot);
    if (talks) {
        const Vector &origin = bot->pev->origin;
        const Vector &lo = hostage->pev->absmin;
        const Vector &hi = hostage->pev->absmax;
        const Vector nearest(std::clamp(origin.x, lo.x, hi.x), std::clamp(origin.y, lo.y, hi.y),
            std::clamp(origin.z, lo.z, hi.z));
        talks = (nearest - origin).Length() <= TalkReach && bot->FVisible(hostage);
    }

    if (!talks) {
        slot.talkSince = -1.0f;
        return false;
    }

    if (slot.talkSince < 0.0f) {
        slot.talkSince = now;
        BotBrainNav_Errand(bot, "talk");
    } else if (now - slot.talkSince >= TalkSeconds) {
        slot.talkSince = -1.0f;
        slot.talkPausedUntil = now + TalkPauseSeconds;
        BotBrainNav_Errand(bot, "gives-up-talking");
        return false;
    }

    return true;
}

// Has the bot stand and turn to the hostage it talks to. Returns the parts of the
// command replaced.
uint32_t TalkToHostage(BrainSlot &slot, const CCSBot *bot, float seconds, usercmd_t &cmd) {
    slot.blocked = false;
    slot.stalled = false;
    slot.zbotMoves = false;
    slot.routeMoves = false;
    cmd.forwardmove = 0.0f;
    cmd.sidemove = 0.0f;
    cmd.upmove = 0.0f;
    cmd.buttons = static_cast<unsigned short>(cmd.buttons & ~(IN_JUMP | IN_DUCK));
    const CHostage *hostage = HostageToFetch(slot);
    if (hostage != nullptr) {
        TurnToward(slot, bot, FaceOf(hostage), seconds, cmd);
    }

    return BB_PART_VIEW | BB_PART_MOVE | BB_PART_FIRE | BB_PART_BUTTONS;
}

// The hostage a press of the use key goes to with this view: the one nearest its
// middle, not over 45 degrees off, within the key's reach. Null for none.
CHostage *HostageForUse(const CCSBot *bot, const Vector &view) {
    Vector forward;
    UTIL_MakeVectorsPrivate(view, forward, nullptr, nullptr);
    const Vector eye = bot->pev->origin + bot->pev->view_ofs;
    float best = static_cast<float>(VIEW_FIELD_NARROW);
    CHostage *chosen = nullptr;
    CBaseEntity *entity = nullptr;
    while ((entity = UTIL_FindEntityInSphere(entity, bot->pev->origin, MAX_PLAYER_USE_RADIUS)) != nullptr) {
        if (!FClassnameIs(entity->pev, "hostage_entity")) {
            continue;
        }

        const Vector toward = (entity->Center() - eye).Normalize();
        const float dot = static_cast<float>(DotProduct(toward, forward));
        if (dot > best) {
            best = dot;
            chosen = static_cast<CHostage *>(entity);
        }
    }

    return chosen;
}

// The buttons of a bot that talks to a hostage: use, pressed once and let go of soon
// after, once the game would give the press to that hostage or to another free one
// beside it. One that follows the bot already would stop.
int TalkButtons(BrainSlot &slot, const CCSBot *bot, const Vector &view, int buttons) {
    // Far under the second after which a hostage takes the release for another use.
    constexpr float PressSeconds = 0.1f;
    // That second, and some time until the coordinator hears of it.
    constexpr float PressAgainSeconds = 1.5f;
    const float now = gpGlobals->time;
    buttons &= ~(IN_ATTACK | IN_ATTACK2 | IN_RELOAD | IN_USE);
    const float since = now - slot.pressedAt;
    const bool pressed = slot.pressedAt >= 0.0f && since >= 0.0f;
    if (pressed && since < PressSeconds) {
        return buttons | IN_USE;
    }

    CHostage *hostage = HostageForUse(bot, view);
    const bool free = hostage != nullptr && hostage->pev->deadflag == DEAD_NO && !hostage->IsFollowingSomeone();
    if ((pressed && since < PressAgainSeconds) || !free) {
        return buttons;
    }

    slot.pressedAt = now;
    return buttons | IN_USE;
}

// Turns a bot that is about to reach the hostage it fetches to it, as players look at
// who they come to talk to. Returns the parts of the command replaced.
uint32_t WatchHostage(BrainSlot &slot, CCSBot *bot, float seconds, usercmd_t &cmd) {
    constexpr float WatchHostageRange = 100.0f;
    CHostage *hostage = HostageToFetch(slot);
    if (hostage == nullptr || (slot.routeResult.flags & (BB_ROUTE_AIM | BB_ROUTE_LOOK)) != 0
        || (hostage->pev->origin - bot->pev->origin).Length() > WatchHostageRange || !bot->FVisible(hostage)) {
        return 0;
    }

    return TurnToward(slot, bot, FaceOf(hostage), seconds, cmd);
}

// This command of a bot, for the tests of one that gets nowhere.
cse::botbrain_blocked::Moment MomentOf(const BrainSlot &slot, CBot *bot, const usercmd_t &cmd) {
    const auto sign = [](float move) {
        return move > 0.0f ? 1 : (move < 0.0f ? -1 : 0);
    };
    cse::botbrain_blocked::Moment moment;
    moment.time = gpGlobals->time;
    moment.origin = ToVec3(bot->pev->origin);
    moment.viewYaw = cmd.viewangles.y;
    moment.hasWay = (slot.routeResult.flags & BB_ROUTE_PATH) != 0;
    moment.wayYaw = slot.routeResult.path_yaw;
    moment.climbs = bot->IsOnLadder() != FALSE;
    moment.keys = { sign(cmd.forwardmove), sign(cmd.sidemove) };
    return moment;
}

// Presses these movement keys at full speed.
void PressMoveKeys(CBot *bot, const cse::botbrain_blocked::MoveKeys &keys, usercmd_t &cmd) {
    constexpr float DiagonalShare = 0.70710678f;
    const bool diagonal = keys.forward != 0 && keys.side != 0;
    const float speed = bot->pev->maxspeed * (diagonal ? DiagonalShare : 1.0f);
    cmd.forwardmove = static_cast<float>(keys.forward) * speed;
    cmd.sidemove = static_cast<float>(keys.side) * speed;
}

// A bot that presses movement keys and stands is blocked, mostly by a
// teammate in its way: players in the demos rarely are, so the policy never
// learned to step aside. Once blocked a moment, ZBot moves the bot, avoiding
// friends and getting unstuck as it does, until it runs freely again. Sets mover,
// for the log, when a rule moves the bot. Returns the parts of the command replaced.
uint32_t FreeBlockedBot(BrainSlot &slot, CBot *bot, const usercmd_t &zbot, usercmd_t &cmd, BotMover &mover) {
    // Slower than this, a bot pressing keys is not getting anywhere.
    constexpr float BlockedSpeed = 20.0f;
    constexpr float BlockedSeconds = 0.3f;
    // Players stop on their way to check a corner, but their goal is where
    // they are six seconds later: one who stays put has it at their feet.
    // ZBot's goal stays ahead of a bot that stops, and the policy, never
    // shown a player who stands that long with a goal so far away, can stand
    // there for good. Past this distance and this long, ZBot moves it on.
    // After 3 s, bots stood a median 2.2 s in each such pause early in the
    // round, most of the 3 s at the end, which reads as idle. After 1 s they
    // stood a quarter less than players, and the takeover's sudden start gave
    // them away; 2.5 s, with the walk-on below, took a third of these
    // takeovers away, brought standing nearer players' and did not stand bots
    // at walls any more often.
    constexpr float StalledGoalDistance = 400.0f;
    constexpr float StalledSeconds = 2.5f;
    // Nearer its goal, a bot that stands while ZBot would walk on, to a
    // hiding spot or along a path that ends close by, stood there for 10 to
    // 20 seconds with no enemy about, looking idle; one sent to the bomb let
    // the clock run. ZBot moves such a bot on after a pause players also
    // take to hold an angle, and a counter-terrorist after the bomb sooner.
    constexpr float WalkOnDistance = 100.0f;
    constexpr float WalkOnSeconds = 8.0f;
    constexpr float BombWalkOnSeconds = 1.5f;
    // Long enough that the bot does not stop again a step further on.
    constexpr float ZBotWalkOnSeconds = 2.0f;
    // Players run out as the freeze period ends; the policy, shown players
    // who stood there buying, stood a median 1.8 s before it ran. Early in
    // the round a bot stands only this long with its goal far away.
    constexpr float OpeningSeconds = 8.0f;
    constexpr float OpeningStalledSeconds = 0.2f;
    constexpr float OpeningMoveSeconds = 1.5f;
    const float now = gpGlobals->time;
    // Every Counter-Strike bot is a CCSBot.
    const CCSBot *csBot = static_cast<const CCSBot *>(bot);
    // A bot that climbs moves up and down only.
    const Vector &velocity = bot->pev->velocity;
    const float speed = static_cast<float>(bot->IsOnLadder() ? velocity.Length() : velocity.Length2D());
    // What the policy presses means nothing while the route takes a move: a bot
    // that rests its legs before a jump is neither blocked nor idle.
    const bool moving = speed >= BlockedSpeed || RouteTakesMove(slot);
    const bool pressing = cmd.forwardmove != 0.0f || cmd.sidemove != 0.0f;
    const bool farFromGoal = slot.hasGoal && (slot.goal - bot->pev->origin).Length2D() > StalledGoalDistance;
    // ZBot's keys of a blind bot are random.
    const bool zbotWalksOn = !BotBrainSenses_Blind(bot) && (zbot.forwardmove != 0.0f || zbot.sidemove != 0.0f)
        && slot.pathEndDistance > WalkOnDistance && !csBot->IsAttacking();
    const CCSBot::TaskType task = csBot->GetTask();
    const bool afterBomb = task == CCSBot::DEFUSE_BOMB || task == CCSBot::FIND_TICKING_BOMB;
    const bool opening = g_liveSince >= 0.0f && now - g_liveSince < OpeningSeconds;
    // Hurrying through a quiet place, a bot stands only a short look.
    constexpr float HurryStalledSeconds = 1.5f;
    const bool hurries = Hurries(slot, csBot);
    const float quietSeconds = hurries ? HurryStalledSeconds : StalledSeconds;
    const float farSeconds = opening ? OpeningStalledSeconds : quietSeconds;
    const float stalledSeconds = farFromGoal ? farSeconds : (afterBomb ? BombWalkOnSeconds : WalkOnSeconds);
    if (moving || pressing || !(farFromGoal || zbotWalksOn) || CSGameRules()->IsFreezePeriod()) {
        slot.stalled = false;
        slot.stall.reset = CSGameRules()->IsFreezePeriod() ? StallReset::Freeze
            : RouteTakesMove(slot)                         ? StallReset::Held
            : moving                                       ? StallReset::Moving
            : pressing                                     ? StallReset::Keys
                                                           : StallReset::Near;
        slot.stall.resetAt = now;
    } else if (!slot.stalled) {
        slot.stalled = true;
        slot.stalledSince = now;
    }

    if (CSGameRules()->IsFreezePeriod()) {
        slot.blocked = false;
        slot.zbotMoves = false;
        slot.routeMoves = false;
    } else if (slot.zbotMoves) {
        if (moving && now - slot.zbotMovesSince >= slot.zbotMoveSeconds) {
            slot.zbotMoves = false;
            slot.routeMoves = false;
            slot.blocked = false;
        } else if (slot.routeMoves && !moving && now - slot.zbotMovesSince >= BlockedSeconds) {
            // Its route runs into something: ZBot, which gets unstuck,
            // moves it instead. Pushed along the route, one bot stood 9 s.
            slot.routeMoves = false;
            slot.zbotMovesSince = now;
            slot.zbotMoveSeconds = ZBotMoveSeconds;
        }
    } else if (slot.stalled && now - slot.stalledSince >= stalledSeconds) {
        // The policy stood where players would have walked on, and ZBot's
        // takeover, a stop then a sudden start, is what gives the bot away
        // to a spectator. Charged in self-play, so the policy moves on itself.
        constexpr float StallCost = 0.1f;
        Reward(bot, -StallCost);
        slot.stalled = false;
        slot.zbotMoves = true;
        // Along the bot's own way when it has one, which is where its goal lies.
        slot.routeMoves = (slot.routeResult.flags & BB_ROUTE_PATH) != 0;
        slot.zbotMovesSince = now;
        const float moveOn = opening ? OpeningMoveSeconds : ZBotMoveSeconds;
        slot.zbotMoveSeconds = farFromGoal ? moveOn : ZBotWalkOnSeconds;
    } else if (moving || !pressing) {
        slot.blocked = false;
    } else if (!slot.blocked) {
        slot.blocked = true;
        slot.blockedSince = now;
    } else if (now - slot.blockedSince >= BlockedSeconds) {
        slot.zbotMoves = true;
        slot.routeMoves = false;
        slot.zbotMovesSince = now;
        slot.zbotMoveSeconds = ZBotMoveSeconds;
    }

    slot.stall.rule = StallRule::None;
    if (slot.zbotMoves) {
        slot.stall.reset = StallReset::TookOver;
        slot.stall.resetAt = now;
    } else if (slot.stalled) {
        const StallRule quietRule = hurries ? StallRule::Hurry : StallRule::Far;
        const StallRule farRule = opening ? StallRule::Opening : quietRule;
        const StallRule nearRule = afterBomb ? StallRule::Bomb : StallRule::WalkOn;
        slot.stall.rule = farFromGoal ? farRule : nearRule;
        slot.stall.since = slot.stalledSince;
        slot.stall.limit = stalledSeconds;
    } else if (slot.blocked) {
        slot.stall.rule = StallRule::Blocked;
        slot.stall.since = slot.blockedSince;
        slot.stall.limit = BlockedSeconds;
    }

    if (slot.zbotMoves && slot.routeMoves && (slot.routeResult.flags & BB_ROUTE_PATH) != 0) {
        MoveToward(slot.routeResult.path_yaw, bot->pev->maxspeed, cmd);
        mover = BotMover::WalkOn;
        return BB_PART_MOVE;
    }

    const uint32_t parts = slot.zbotMoves ? MoveLikeZBot(bot, zbot, cmd) : 0;
    if ((parts & BB_PART_MOVE) != 0) {
        mover = BotMover::Unstick;
    }

    return parts;
}

// Frees a bot that plays as its network draws once it holds movement keys and gets nowhere: it
// takes other keys for a moment, and its view stays its own. One in a fight, throwing or led by its
// route is left alone. Sets mover, for the log, when it does. Returns the parts of the command replaced.
uint32_t FreeStuckBot(BrainSlot &slot, CCSBot *bot, usercmd_t &cmd, BotMover &mover) {
    slot.stall.rule = StallRule::None;
    const bool fights = (bb_bot_decision_basis(slot.brain) & BB_BASIS_ENEMY_IN_SIGHT) != 0;
    if (fights || CSGameRules()->IsFreezePeriod() || RouteTakesMove(slot) || BotBrainGrenades_Throwing(bot)) {
        slot.blockTest.Reset();
        return 0;
    }

    const cse::botbrain_blocked::Moment moment = MomentOf(slot, bot, cmd);
    const std::optional<cse::botbrain_blocked::MoveKeys> keys = slot.blockTest.Follow(moment);
    if (!keys.has_value()) {
        if (slot.blockTest.Counts()) {
            slot.stall.rule = StallRule::Blocked;
            slot.stall.since = slot.blockTest.Since();
            slot.stall.limit = cse::botbrain_blocked::BlockedSeconds;
        }

        return 0;
    }

    PressMoveKeys(bot, *keys, cmd);
    slot.stall.reset = StallReset::TookOver;
    slot.stall.resetAt = gpGlobals->time;
    mover = BotMover::Unstick;
    return BB_PART_MOVE;
}

// Frees a bot that a door carries to and fro: it moves, so FreeBlockedBot does not take it for a blocked one,
// and its route and ZBot may press into the door as the policy does. So this looks at the keys that are about
// to be pressed, whoever chose them. One in a fight, throwing, climbing or led by its route is left alone. Sets
// mover, for the log, when it does. Returns the parts of the command replaced.
uint32_t FreeCarriedBot(BrainSlot &slot, CCSBot *bot, usercmd_t &cmd, BotMover &mover) {
    if (bot->IsAttacking() || CSGameRules()->IsFreezePeriod() || RouteTakesMove(slot) || bot->IsOnLadder()
        || BotBrainGrenades_Throwing(bot)) {
        slot.carryTest.Reset();
        return 0;
    }

    // A route moves its bot in any direction: a few degrees to either side of the view are not other keys.
    cse::botbrain_blocked::Moment moment = MomentOf(slot, bot, cmd);
    moment.keys = cse::botbrain_blocked::NearestKeys(cmd.forwardmove, cmd.sidemove);
    const std::optional<cse::botbrain_blocked::MoveKeys> keys = slot.carryTest.Follow(moment);
    if (!keys.has_value()) {
        return 0;
    }

    // What moved it until now is over, and the view is not to follow these keys.
    slot.blocked = false;
    slot.zbotMoves = false;
    slot.routeMoves = false;
    PressMoveKeys(bot, *keys, cmd);
    mover = BotMover::Unstick;
    return BB_PART_MOVE;
}

// Frees a bot by the rules that go with its model.
uint32_t FreeBot(BrainSlot &slot, CCSBot *bot, const usercmd_t &zbot, usercmd_t &cmd, BotMover &mover) {
    uint32_t parts =
        PlaysAsDrawn(slot) ? FreeStuckBot(slot, bot, cmd, mover) : FreeBlockedBot(slot, bot, zbot, cmd, mover);
    if (!PlaysAsDrawn(slot)) {
        parts |= FreeCarriedBot(slot, bot, cmd, mover);
    }

    return parts;
}

// No stall rule has a say while something other than the policy has the bot.
void HoldStallClock(BrainSlot &slot) {
    slot.blockTest.Reset();
    slot.carryTest.Reset();
    slot.stall.rule = StallRule::None;
    slot.stall.reset = StallReset::Held;
    slot.stall.resetAt = gpGlobals->time;
}

// Tells the bot's route what its command pushes toward. When the bot is stuck
// there, it is moved along the new way the route takes, also while the policy
// still looks at what is in the old one, unless it plays as its network draws: then
// its goal alone changes. self is the bot as the route saw it.
void ReportPush(BrainSlot &slot, CCSBot *bot, const bb_player_state &self, const usercmd_t &cmd) {
    const uint32_t flags = slot.routeResult.flags;
    if ((flags & BB_ROUTE_PATH) == 0 || (flags & BB_ROUTE_STEER) != 0 || CSGameRules()->IsFreezePeriod()) {
        return;
    }

    const char *className = nullptr;
    const bb_push push = BotBrainNav_Push(bot, cmd, className);
    bb_block block {};
    if (bb_route_push(slot.route, &self, &push, gpGlobals->time, &block) == 0) {
        return;
    }

    if (block.strikes > 0) {
        BotBrainNav_Blocked(block, className);
    }

    if (PlaysAsDrawn(slot)) {
        return;
    }

    if (!slot.zbotMoves || !slot.routeMoves) {
        slot.zbotMoves = true;
        slot.routeMoves = true;
        slot.zbotMovesSince = gpGlobals->time;
        slot.zbotMoveSeconds = ZBotMoveSeconds;
        slot.blocked = false;
    }
}

// Players who stand and then move on turn to where they go and run
// forward. FreeBlockedBot moves a bot whatever way it looks: three in four
// of its takeovers came with no enemy seen for 10 s, and in more than half
// the way lay over 45 degrees off the view, so a bot that had stood looking
// one way ran sideways or backward at full speed. While its route moves it with
// no enemy seen for a while, the bot turns toward the way it moves, as
// WatchAngles turns and within the same TurnLimit. One that ZBot moves turns to
// where its route goes on: ZBot's keys go by the view, so turning after them it
// went round without end, and keeping its view it ran on backward once free. A
// blind one that its route does not move keeps its view. Returns the parts of the
// command replaced.
uint32_t FaceTheWay(BrainSlot &slot, CCSBot *bot, float seconds, usercmd_t &cmd) {
    constexpr float QuietSeconds = 3.0f;
    constexpr float RadiansToDegrees = 180.0f / static_cast<float>(M_PI);
    const bool keys = cmd.forwardmove != 0.0f || cmd.sidemove != 0.0f;
    if (!slot.zbotMoves || !slot.hasView || !keys || bot->IsAttacking()
        || bot->GetTimeSinceLastSawEnemy() < QuietSeconds || bot->IsOnLadder()
        || (slot.routeResult.flags & (BB_ROUTE_AIM | BB_ROUTE_LOOK)) != 0) {
        return 0;
    }

    if ((slot.routeResult.flags & BB_ROUTE_PATH) == 0 || (BotBrainSenses_Blind(bot) && !slot.routeMoves)) {
        return 0;
    }

    const float wayYaw = slot.routeMoves
        ? cmd.viewangles.y + std::atan2(-cmd.sidemove, cmd.forwardmove) * RadiansToDegrees
        : slot.routeResult.path_yaw;
    if (!slot.turnLimit.Allows(gpGlobals->time, static_cast<float>(NormalizeAngle(wayYaw - slot.view.y)))) {
        return 0;
    }

    TurnView(Vector(cmd.viewangles.x, EaseTurn(slot.view.y, wayYaw, seconds), 0.0f), cmd);
    slot.watching = false;
    return BB_PART_VIEW;
}

// The next charge for where the bot stands counts from here on.
void ForgetPlaces(BrainSlot &slot) {
    slot.placeCount = 0;
}

// The bot has no view of its own to turn from: it died or was put elsewhere. Nor did it press
// against anything there.
void ForgetView(BrainSlot &slot) {
    ForgetPlaces(slot);
    slot.hasView = false;
    slot.watching = false;
    slot.pending = 0;
    slot.turnLimit.Reset();
    slot.blockTest.Reset();
    slot.carryTest.Reset();
    slot.mateGuard = MateGuard();
}

void ApplyBrainCommand(const bb_command &command, usercmd_t &cmd, byte &msec) {
    cmd.viewangles = Vector(command.view_angles.x, command.view_angles.y, command.view_angles.z);
    cmd.forwardmove = command.forward_move;
    cmd.sidemove = command.side_move;
    cmd.upmove = command.up_move;
    cmd.buttons = command.buttons;
    cmd.impulse = command.impulse;
    msec = command.msec;
}

// The model a game path names, or null, and in id a checksum of its file.
bb_model *ReadModel(const std::string &path, uint32_t &id) {
    id = 0;
    if (path.empty()) {
        return nullptr;
    }

    bb_model *loaded = nullptr;
    const GameFile model(path);
    if (model.Size() != 0 && bb_model_create(model.Data(), model.Size(), &loaded) != BB_OK) {
        loaded = nullptr;
        CONSOLE_ECHO("bot_brain: %s is not a model for this build\n", path.c_str());
    }

    if (loaded != nullptr) {
        id = cse::botbrain_watch::Checksum(model.Data(), model.Size());
    }

    return loaded;
}

// The model that bots of this team play.
const bb_model *ModelOf(int team) {
    return g_modelT != nullptr && team == TERRORIST ? g_modelT : g_model;
}

// Has the coordinator of this team go by where its bots went too, where their model holds the numbers
// for that or bot_brain_way asks for it, and returns whether it does. Models that draw whole turns go by
// their own numbers or by none.
bool PlansByCourse(bb_coordinator *coordinator, int team) {
    if (bb_coordinator_plan_by_course(coordinator, ModelOf(team)) != 0) {
        return true;
    }

    if (coordinator == nullptr || g_planWay == WayOff || bb_model_version(ModelOf(team)) != 1) {
        return false;
    }

    bb_coordinator_plan_by_people(coordinator);
    return true;
}

void TellCoordinatorsOfWay() {
    g_planWay = WantedWay();
    const bool terrorists = PlansByCourse(g_coordinators[0], TERRORIST);
    const bool counterTerrorists = PlansByCourse(g_coordinators[1], CT);
    g_planByCourse = terrorists || counterTerrorists;
}

// Loads the models bot_brain_model and bot_brain_model_t name, after every
// brain using the current ones is gone.
void LoadModel() {
    for (BrainSlot &slot : g_slots) {
        ReleaseSlot(slot);
    }

    bb_model_destroy(g_model);
    bb_model_destroy(g_modelT);
    g_reportedMode = BotBrainOff;
    g_modelPath = CVarString(cv_bot_brain_model);
    g_modelTPath = CVarString(cv_bot_brain_model_t);
    g_model = ReadModel(g_modelPath, g_modelId);
    g_modelT = ReadModel(g_modelTPath, g_modelTId);
    TellCoordinatorsOfWay();
}

// Loads the models again when one of their settings names another file.
void LoadRenamedModels() {
    if (g_modelPath != CVarString(cv_bot_brain_model) || g_modelTPath != CVarString(cv_bot_brain_model_t)) {
        LoadModel();
        // What was told may not be so any more, or be so again for another file.
        g_toldConsole = false;
        g_toldHost = false;
    } else if (g_planWay != WantedWay()) {
        TellCoordinatorsOfWay();
    }
}

// Reads the held looks when learned bots first play with bot_brain_looks or its setting
// names another file, and lets go of them when it asks no more. Without a file that fits,
// bots play as with bot_brain_looks 0. ZBot has no use for them.
void LoadWantedLooks() {
    const bool wants = BrainMode() == BotBrainLearned && WantedLooks() != BB_LOOKS_OFF;
    const std::string wanted = wants ? CVarString(cv_bot_brain_looks_model) : "";
    if (g_looksPath == wanted) {
        return;
    }

    for (BrainSlot &slot : g_slots) {
        ReleaseSlot(slot);
    }

    bb_looks_destroy(g_looks);
    g_looks = nullptr;
    g_looksPath = wanted;
    if (wanted.empty()) {
        return;
    }

    const GameFile file(wanted);
    if (file.Size() == 0) {
        CONSOLE_ECHO("bot_brain_looks: no %s; bots hold no looks and turn less like people\n", wanted.c_str());
    } else if (bb_looks_create(file.Data(), file.Size(), &g_looks) != BB_OK) {
        g_looks = nullptr;
        CONSOLE_ECHO("bot_brain_looks: %s is not a file of looks for this build; "
            "bots hold no looks and turn less like people\n",
            wanted.c_str());
    } else {
        g_looksId = cse::botbrain_watch::Checksum(file.Data(), file.Size());
    }
}

// The settings a game's log names, by the cvars that hold them: those that change
// what learned bots do. The bots in the game may be of another type than bot_type says,
// which is told too.
cse::botbrain_watch::LogPairs BrainSettings() {
    constexpr struct {
        const char *key;
        const char *cvar;
    } Settings[] = {
        { "log", "bot_brain_nav_log" },
        { "brain", nullptr },
        { "type", nullptr },
        { "model", nullptr },
        { "model-t", nullptr },
        { "temperature", "bot_brain_temperature" },
        { "onset", "bot_brain_onset" },
        { "odds-off", "bot_brain_odds_off" },
        { "pace", "bot_brain_pace" },
        { "team", "bot_brain_team" },
        { "nav", "bot_brain_nav" },
        { "lookout", "bot_brain_lookout" },
        { "hurry", "bot_brain_hurry" },
        { "sidestep", "bot_brain_sidestep" },
        { "senses", "bot_brain_senses" },
        { "any-weapon", "bot_brain_any_weapon" },
        { "break", "bot_brain_nav_break" },
        { "blocks", "bot_brain_nav_blocks" },
        { "ladders", "bot_brain_nav_ladders" },
        { "ways", "bot_brain_nav_ways" },
        { "ride", "bot_brain_nav_ride" },
        { "nade-presence", "bot_brain_grenade_presence" },
        { "nade-places", "bot_brain_grenade_places" },
        { "nade-lead", "bot_brain_grenade_lead" },
        { "nade-run", "bot_brain_grenade_run" },
    };
    constexpr std::size_t MaxValueLength = 32;
    cse::botbrain_watch::LogPairs settings;
    for (const auto &setting : Settings) {
        char value[MaxValueLength];
        const std::string key = setting.key;
        if (key == "brain") {
            std::snprintf(value, sizeof(value), "%d", BrainMode());
        } else if (key == "type") {
            std::snprintf(value, sizeof(value), "%s", PlaysBbot() ? "bbot" : "zbot");
        } else if (setting.cvar != nullptr) {
            std::snprintf(value, sizeof(value), "%g", static_cast<double>(CVAR_GET_FLOAT(setting.cvar)));
        } else {
            const uint32_t id = key == "model" ? g_modelId : g_modelTId;
            std::snprintf(value, sizeof(value), id != 0 ? "%08x" : "%x", static_cast<unsigned int>(id));
        }

        settings.emplace_back(setting.key, value);
    }

    // Only where one of the models draws whole turns.
    const uint32_t version = bb_model_version(g_model);
    const uint32_t versionT = bb_model_version(g_modelT);
    if (version > 1 || versionT > 1) {
        settings.emplace_back("model-version", std::to_string(version));
        settings.emplace_back("model-t-version", std::to_string(versionT));
        // How often a second each of them decides, by which a slow server shows.
        const std::pair<const char *, const bb_model *> models[] = {
            { "decision-rate", g_model },
            { "decision-rate-t", g_modelT },
        };
        for (const auto &[key, model] : models) {
            const float seconds = bb_model_decision_seconds(model);
            if (seconds > 0.0f) {
                char value[MaxValueLength];
                std::snprintf(value, sizeof(value), "%g", static_cast<double>(1.0f / seconds));
                settings.emplace_back(key, value);
            }
        }

        // One of the server's own would make every game's settings differ, and has a line of its own.
        if (WantedStart() != 0) {
            settings.emplace_back("seed", std::to_string(WantedStart()));
        }
    }

    // Only where one of the models is told of places: by the map's table, or by the shape of each place.
    if (bb_model_knows_places(g_model) != 0 || bb_model_knows_places(g_modelT) != 0) {
        settings.emplace_back("places", bb_world_has_places(g_world) != 0 ? "table" : "shape");
    }

    if (g_planByCourse) {
        settings.emplace_back("course-plan", "1");
    }

    // Only bots of version 1 stop where people stop, and only on a map with the table for it.
    const bool isVersion1 = version == 1 || versionT == 1;
    if (isVersion1) {
        const bool stops = cv_bot_brain_stops.value != 0.0f && bb_world_has_stops(g_world) != 0;
        settings.emplace_back("stops", stops ? "1" : "0");
        settings.emplace_back("way", std::to_string(WantedWay()));
    }

    // Only while bots hold looks, as those of version 1 do.
    if (isVersion1 && g_looks != nullptr && WantedLooks() != BB_LOOKS_OFF) {
        char value[MaxValueLength];
        settings.emplace_back("looks", std::to_string(WantedLooks()));
        std::snprintf(value, sizeof(value), "%g", static_cast<double>(LooksRein()));
        settings.emplace_back("looks-rein", value);
        std::snprintf(value, sizeof(value), "%08x", static_cast<unsigned int>(g_looksId));
        settings.emplace_back("looks-model", value);
        settings.emplace_back("wall-looks", cv_bot_brain_wall_looks.value != 0.0f ? "1" : "0");
    }

    return settings;
}

// Opens a rollout file for bot_brain_rollout, after every brain recording to
// the current one is gone.
void OpenRecorder() {
    for (BrainSlot &slot : g_slots) {
        ReleaseSlot(slot);
    }

    bb_recorder_destroy(g_recorder);
    g_recorder = nullptr;
    g_rolloutPrefix = CVarString(cv_bot_brain_rollout);
    if (g_rolloutPrefix.empty()) {
        return;
    }

    const std::string path =
        g_rolloutPrefix + STRING(gpGlobals->mapname) + "-" + std::to_string(g_rolloutFiles) + ".bbroll";
    g_rolloutFiles++;
    if (bb_recorder_create(path.c_str(), &g_recorder) != BB_OK) {
        g_recorder = nullptr;
        CONSOLE_ECHO("bot_brain: cannot write %s\n", path.c_str());
    } else if (bb_model_version(g_model) > 1 || bb_model_version(g_modelT) > 1) {
        CONSOLE_ECHO("bot_brain_rollout: bots with a model of version 2 write nothing there\n");
    }
}

// Opens a play file for bot_brain_play in place of the current one.
void OpenPlayRecord() {
    bb_play_record_destroy(g_playRecord);
    g_playRecord = nullptr;
    g_playPrefix = CVarString(cv_bot_brain_play);
    // Without map data no learned policy runs either.
    if (g_playPrefix.empty() || !g_worldHasMap) {
        return;
    }

    const std::string path = g_playPrefix + STRING(gpGlobals->mapname) + "-" + std::to_string(g_playFiles) + ".bbplay";
    g_playFiles++;
    if (bb_play_record_create(g_world, path.c_str(), &g_playRecord) != BB_OK) {
        g_playRecord = nullptr;
        CONSOLE_ECHO("bot_brain: cannot write %s\n", path.c_str());
    }
}

// Records the command the game runs for snapshot.self, whose view in the
// snapshot is the one before it: the record takes the command's.
void RecordPlay(const bb_snapshot &snapshot, const usercmd_t &cmd, byte msec) {
    if (g_playRecord == nullptr) {
        return;
    }

    const bb_command command = ToBrainCommand(cmd, msec);
    bb_play_record_add(g_playRecord, &snapshot, &command);
}

// What the game runs of a learned bot, after every rule: for the play record, and for the past
// that the bot is shown.
void CommandRuns(bb_bot *brain, const bb_snapshot &snapshot, const usercmd_t &cmd, byte msec) {
    const bb_command command = ToBrainCommand(cmd, msec);
    bb_bot_ran(brain, &command);
    RecordPlay(snapshot, cmd, msec);
}

CBasePlayer *PlayerOf(CBaseEntity *entity) {
    return entity != nullptr && entity->IsPlayer() ? static_cast<CBasePlayer *>(entity) : nullptr;
}

bool IsLearnedBot(CBasePlayer *player) {
    const int index = player->entindex();
    return player->IsBot() && index > 0 && index < static_cast<int>(g_slots.size())
        && g_slots[index].mode == BotBrainLearned;
}

// Tells a learned bot that an enemy's shot or knife hurt it. Of those the inflictor is the
// attacker himself; of a grenade or the bomb it is what blew up, which does not show who
// threw or planted it.
void TellHurt(CBasePlayer *victim, CBasePlayer *attacker) {
    if (victim == nullptr || attacker == nullptr || !IsLearnedBot(victim) || !victim->IsAlive() || !attacker->IsAlive()
        || attacker->m_iTeam == victim->m_iTeam || victim->pev->dmg_inflictor != attacker->edict()) {
        return;
    }

    // Until the bot's first command its slot may hold the brain of one that left.
    const BrainSlot &slot = g_slots[victim->entindex()];
    if (slot.botId == static_cast<CBot *>(victim)->GetID()) {
        bb_bot_hurt(slot.brain, attacker->entindex());
    }
}

// Credits reward to the decision a recorded learned bot holds.
void Reward(CBasePlayer *player, float reward) {
    if (player != nullptr && IsLearnedBot(player)) {
        bb_bot_reward(g_slots[player->entindex()].brain, reward);
    }
}

// Players hold their crosshair where enemies show up. While recording, a
// learned bot earns for where it looks as an enemy comes into view after
// none was for a second: CrosshairReward looking at the enemy's eyes,
// nothing 15 degrees off and -CrosshairReward at 30 or more. Neutral at 45
// degrees and worst at 90, it had bots look the other way less often than
// players, but within 5 degrees of an enemy they had not known of only 23 per
// cent of the time, public players 33 and professionals 42. While held looks turn the
// view it earns nothing for it: only its keys would learn from that.
void RewardCrosshair(CCSBot *bot, BrainSlot &slot) {
    constexpr float CrosshairReward = 0.15f;
    constexpr float NeutralDegrees = 15.0f;
    constexpr float WorstDegrees = 30.0f;
    constexpr float UnseenSeconds = 1.0f;
    constexpr float RadiansToDegrees = 180.0f / static_cast<float>(M_PI);
    if (g_recorder == nullptr || slot.mode != BotBrainLearned || !slot.hasView || !bot->IsAlive()) {
        return;
    }

    const float now = gpGlobals->time;
    const Vector eye = bot->pev->origin + bot->pev->view_ofs;
    Vector forward;
    UTIL_MakeVectorsPrivate(slot.view, forward, nullptr, nullptr);
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *enemy = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(enemy) || !enemy->IsAlive() || enemy->m_iTeam == bot->m_iTeam
            || (enemy->m_iTeam != TERRORIST && enemy->m_iTeam != CT) || !bot->IsVisible(enemy, false)) {
            continue;
        }

        float &sawAt = slot.sawAt[static_cast<size_t>(index)];
        const bool fresh = sawAt <= 0.0f || now - sawAt >= UnseenSeconds || now < sawAt;
        sawAt = now;
        if (!fresh) {
            continue;
        }

        const Vector toward = (enemy->pev->origin + enemy->pev->view_ofs - eye).Normalize();
        const float cosine = std::clamp(static_cast<float>(DotProduct(toward, forward)), -1.0f, 1.0f);
        const float degrees = std::min(std::acos(cosine) * RadiansToDegrees, WorstDegrees);
        bb_bot_reward_view(slot.brain, CrosshairReward * (1.0f - degrees / NeutralDegrees));
    }
}

// The costs bot_brain_place_costs asks for, 0 while nothing is recorded.
int PlaceCosts() {
    const float setting = cv_bot_brain_place_costs.value;
    if (g_recorder == nullptr || !std::isfinite(setting) || setting <= 0.0f) {
        return 0;
    }

    return static_cast<int>(std::min(setting, static_cast<float>(PlaceCostTeammate | PlaceCostReturn)));
}

// Whether a player stands in a door, a corridor or another narrow way, by how far its body
// can move. ZBot's navigation areas do not tell: the best rule made of their sizes and
// connections covered 65 per cent of the time players spend near them, and half of what it marked was elsewhere.
bool AtOpening(CBasePlayer *player) {
    using cse::botbrain_beside::WayDirections;
    using cse::botbrain_beside::WayReach;
    // Over steps and thresholds, as far as the ceiling lets it.
    constexpr float StepUp = 18.0f;
    constexpr float DegreesBetween = 360.0f / static_cast<float>(WayDirections);
    const int hull = (player->pev->flags & FL_DUCKING) != 0 ? head_hull : human_hull;
    TraceResult up {};
    UTIL_TraceHull(player->pev->origin, player->pev->origin + Vector(0.0f, 0.0f, StepUp), ignore_monsters, hull,
        player->edict(), &up);
    if (up.fStartSolid) {
        return false;
    }

    const Vector start = up.vecEndPos;
    std::array<float, WayDirections> ways {};
    for (std::size_t direction = 0; direction < ways.size(); direction++) {
        const Vector2D way = WayOf(DegreesBetween * static_cast<float>(direction));
        TraceResult trace {};
        UTIL_TraceHull(start, start + Vector(way.x, way.y, 0.0f) * WayReach, ignore_monsters, hull, player->edict(),
            &trace);
        ways[direction] = static_cast<float>(trace.flFraction) * WayReach;
    }

    return cse::botbrain_beside::AtOpening(ways);
}

// People keep out of each other's way, and bots crowd doors: from 6 s into a round on, both
// slower than 100 units/s and within 130 of each other at an opening, bots spent 1.5 per cent
// of the time, professionals 0.4 and the players of public servers 0.25. A recorded bot pays
// for every moment of it, from the first: an earlier charge after a second of it, not in the
// first 15 s and not for 5 s after an enemy, met 14 per cent of the time in which bots stood
// beside a teammate. policyLeads as PolicyAnswers has it.
void ChargeForBeside(CCSBot *bot, BotMover mover, bool policyLeads, float seconds) {
    const float cost = cv_bot_brain_beside_cost.value;
    if ((PlaceCosts() & PlaceCostTeammate) == 0 || !std::isfinite(cost) || cost <= 0.0f
        || !cse::botbrain_beside::PolicyAnswers(mover, policyLeads) || CSGameRules()->IsFreezePeriod()) {
        return;
    }

    cse::botbrain_beside::Beside beside;
    beside.speed = static_cast<float>(bot->pev->velocity.Length2D());
    beside.sinceLive = g_liveSince >= 0.0f ? gpGlobals->time - g_liveSince : -1.0f;
    beside.sinceEnemy = bot->GetTimeSinceLastSawEnemy();
    float share = 0.0f;
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *mate = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(mate) || mate == bot || !mate->IsAlive() || mate->m_iTeam != bot->m_iTeam) {
            continue;
        }

        beside.distance = static_cast<float>((mate->pev->origin - bot->pev->origin).Length());
        beside.mateSpeed = static_cast<float>(mate->pev->velocity.Length2D());
        // The most this teammate can cost: most need no look at the map.
        beside.atOpening = true;
        if (cse::botbrain_beside::ShareOfCost(beside) <= share) {
            continue;
        }

        beside.atOpening = AtOpening(bot) || AtOpening(mate);
        share = std::max(share, cse::botbrain_beside::ShareOfCost(beside));
    }

    if (share > 0.0f) {
        Reward(bot, -cost * share * seconds);
    }
}

// In quiet times players came back to where they were 4 s before 0.5 to 0.7 times a
// minute, bots 0.9. With bot_brain_place_costs 2 a recorded bot pays for it while the
// policy moves it.
void ChargeForReturn(CCSBot *bot, BrainSlot &slot, bool policyMoves) {
    constexpr float ReturnDistance = 50.0f;
    static constexpr float AwayDistance = 150.0f;
    constexpr float ReturnCost = 0.2f;
    constexpr float QuietSeconds = 5.0f;
    // What a rule, the route or an order to wait does with the bot is not charged, nor
    // does it count toward a charge.
    if ((PlaceCosts() & PlaceCostReturn) == 0 || !policyMoves || CSGameRules()->IsFreezePeriod()
        || bot->GetTimeSinceLastSawEnemy() < QuietSeconds) {
        ForgetPlaces(slot);
        return;
    }

    const float now = gpGlobals->time;
    const Vector here = bot->pev->origin;
    if (slot.placeCount > 0 && now - slot.placeTime < PlaceSeconds) {
        return;
    }

    // Once around: the oldest place is the one PlacesKept samples ago.
    if (slot.placeCount >= PlacesKept) {
        const Vector &before = slot.places[slot.placeCount % PlacesKept];
        const bool wentAway = std::any_of(slot.places.begin(), slot.places.end(), [&here](const Vector &place) {
            return (place - here).Length() > AwayDistance;
        });
        if (wentAway && (before - here).Length() < ReturnDistance) {
            Reward(bot, -ReturnCost);
            slot.placeCount = 0;
        }
    }

    slot.places[slot.placeCount % PlacesKept] = here;
    slot.placeCount++;
    slot.placeTime = now;
}

} // namespace

void BotBrain_OnEvent(int event, CBaseEntity *entity, CBaseEntity *other) {
    // Rewards in kills: a kill is worth one, as is dying, and so is the
    // health of a player in damage dealt or taken. Hurting a teammate costs
    // twice what hurting an enemy earns; winning a round is worth a kill to
    // every learned bot alive on the team, and losing one costs as much.
    constexpr float KillReward = 1.0f;
    constexpr float DeathReward = -1.0f;
    constexpr float FullHealth = 100.0f;
    constexpr float DamageReward = KillReward / FullHealth;
    constexpr float TeammateFactor = -2.0f;
    constexpr float RoundReward = 1.0f;
    // A round without a freeze period, which no command saw begin.
    if (event == EVENT_ROUND_START && g_liveSince >= 0.0f) {
        BotBrainNav_NewRound(g_world);
    }

    // Other events can pass what is not an entity.
    const bool hurt = event == EVENT_PLAYER_TOOK_DAMAGE || event == EVENT_PLAYER_DIED;
    CBasePlayer *victim = hurt ? PlayerOf(entity) : nullptr;
    CBasePlayer *attacker = hurt ? PlayerOf(other) : nullptr;
    if (event == EVENT_PLAYER_TOOK_DAMAGE) {
        TellHurt(victim, attacker);
    }

    if (event == EVENT_PLAYER_DIED && victim != nullptr && IsLearnedBot(victim)) {
        BotBrainNav_Died(victim);
    }

    BotBrainGrenades_OnEvent(event, entity, other);
    if (event == EVENT_PLAYER_SPAWNED) {
        CBasePlayer *spawned = PlayerOf(entity);
        if (spawned != nullptr && spawned->IsBot()) {
            KeepSkill(static_cast<CBot *>(spawned));
        }
    }

    if (g_recorder == nullptr) {
        return;
    }

    const bool byOther = victim != nullptr && attacker != nullptr && attacker != victim;
    const float attackerFactor = byOther && attacker->m_iTeam == victim->m_iTeam ? TeammateFactor : 1.0f;
    switch (event) {
    case EVENT_PLAYER_TOOK_DAMAGE: {
        if (victim == nullptr) {
            break;
        }

        const float damage = std::clamp(static_cast<float>(victim->m_lastDamageAmount), 0.0f, FullHealth);
        Reward(victim, -damage * DamageReward);
        if (byOther) {
            Reward(attacker, attackerFactor * damage * DamageReward);
        }

        break;
    }

    case EVENT_PLAYER_DIED:
        if (victim == nullptr) {
            break;
        }

        Reward(victim, DeathReward);
        if (byOther) {
            Reward(attacker, attackerFactor * KillReward);
        }

        break;

    case EVENT_TERRORISTS_WIN:
    case EVENT_CTS_WIN: {
        const int winners = event == EVENT_TERRORISTS_WIN ? TERRORIST : CT;
        for (int index = 1; index <= gpGlobals->maxClients; index++) {
            CBasePlayer *player = UTIL_PlayerByIndex(index);
            if (UTIL_IsValidPlayer(player) && player->IsAlive()) {
                Reward(player, player->m_iTeam == winners ? RoundReward : -RoundReward);
            }
        }

        break;
    }

    default:
        break;
    }
}

// Each team's coordinator, from botbrain/coordinator.bbteam: one model for
// every map with navigation data. Without the file, coordinators only share
// what each team knows of its enemies with its bots.
void LoadCoordinators(const std::string &mapName) {
    const GameFile file("botbrain/coordinator.bbteam");
    if (g_world == nullptr) {
        return;
    }

    constexpr uint64_t CoordinatorSeeds[] = { 0x7465616D54ull, 0x7465616D43ull };
    const int teams[] = { BB_TEAM_TERRORIST, BB_TEAM_CT };
    for (size_t index = 0; index < g_coordinators.size(); index++) {
        const bool hasModel = file.Size() != 0;
        if (bb_coordinator_create(g_world, hasModel ? file.Data() : nullptr, hasModel ? file.Size() : 0, teams[index],
                CoordinatorSeeds[index],
                &g_coordinators[index])
            != BB_OK) {
            // Neither team is led when either cannot be.
            for (bb_coordinator *&coordinator : g_coordinators) {
                bb_coordinator_destroy(coordinator);
                coordinator = nullptr;
            }

            CONSOLE_ECHO("bot_brain: botbrain/coordinator.bbteam is not a coordinator for this build or %s has no "
                         "navigation\n",
                mapName.c_str());
            return;
        }
    }
}

// The coordinator holding what a team knows of its enemies, which its bots
// hear whether or not the coordinator leads them.
const bb_coordinator *SharedKnowledgeOf(int team) {
    return team == TERRORIST ? g_coordinators[0] : team == CT ? g_coordinators[1] : nullptr;
}

bb_coordinator *CoordinatorOf(int team) {
    if (cv_bot_brain_team.value == 0.0f) {
        return nullptr;
    }

    return team == TERRORIST ? g_coordinators[0] : team == CT ? g_coordinators[1] : nullptr;
}

// Players regroup before retaking a planted bomb rather than walking in one
// at a time: a counter-terrorist bot near the bomb its team knows of stops
// and watches while the coordinator says to wait for the rest, for at most
// MaxWaitSeconds from its first wait after the plant, unless the defuse cannot
// wait. Returns whether the bot should wait now.
bool RetakeWaits(CCSBot *bot, BrainSlot &slot) {
    constexpr float MaxWaitSeconds = 10.0f;
    constexpr float DefuseKitSeconds = 5.0f;
    constexpr float DefuseSeconds = 10.0f;
    const CCSBotManager *manager = TheCSBots();
    bb_coordinator *coordinator = CoordinatorOf(bot->m_iTeam);
    const Vector *bomb = bot->GetGameState()->GetBombPosition();
    bb_vec3 hold {};
    const bool planted = manager != nullptr && manager->IsBombPlanted();
    const bool waits = planted && coordinator != nullptr && bot->m_iTeam == CT && bomb != nullptr
        && !bot->IsAttacking() && !bot->IsDefusingBomb() && !LateToDefuse(bot, slot) && !bot->IsEscapingFromBomb()
        && bb_coordinator_retake(coordinator, bot->entindex(), ToVec3(*bomb), manager->GetBombTimeLeft(),
               bot->m_bHasDefuser ? DefuseKitSeconds : DefuseSeconds, &hold)
            != 0;
    if (!planted) {
        slot.retakeSince = -1.0f;
    }

    if (!waits) {
        return false;
    }

    const float now = gpGlobals->time;
    if (slot.retakeSince < 0.0f) {
        slot.retakeSince = now;
    }

    return now - slot.retakeSince <= MaxWaitSeconds;
}

// Whether the bot stands and waits now for hostages that follow it and fell behind,
// for as long as the coordinator says so. One in a move of its route ends that first.
bool WaitsForHostages(CCSBot *bot, BrainSlot &slot) {
    const bool waits = slot.errand != BB_HOSTAGE_ROLE_NONE && !ForgetsHostages(bot) && !RouteTakesMove(slot)
        && bb_coordinator_waits_for_hostages(SharedKnowledgeOf(CT), bot->entindex()) != 0;
    if (waits != slot.waitsForHostages) {
        slot.waitsForHostages = waits;
        BotBrainNav_Errand(bot, waits ? "waits" : "walks-on");
    }

    return waits;
}

// Carries out the bomb roles the coordinators give learned bots (see
// bb_coordinator_bomb_role). ZBot moves each bot as its own bots act when
// they come across the bomb; led by the coordinator, they seldom did, and a
// dropped bomb lay where it fell.
void AssignBombRoles() {
    // A fetcher whose path ZBot gave up this long ago is sent again.
    constexpr float RefetchSeconds = 3.0f;
    CCSBotManager *manager = TheCSBots();
    const bool defuse = manager != nullptr && manager->GetScenario() == CCSBotManager::SCENARIO_DEFUSE_BOMB;
    const float now = gpGlobals->time;
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        BrainSlot &slot = g_slots[static_cast<size_t>(index)];
        if (!defuse || player == nullptr || !player->IsBot() || !player->IsAlive() || slot.mode != BotBrainLearned) {
            slot.bombRole = BombRole::None;
            continue;
        }

        // Every Counter-Strike bot is a CCSBot.
        CCSBot *bot = static_cast<CCSBot *>(player);
        const bb_coordinator *coordinator = CoordinatorOf(bot->m_iTeam);
        const int given = coordinator != nullptr ? bb_coordinator_bomb_role(coordinator, index) : BB_BOMB_ROLE_NONE;
        const Vector *bombPosition = bot->GetGameState()->GetBombPosition();
        BombRole role = BombRole::None;
        if (given == BB_BOMB_ROLE_FETCH && manager->GetLooseBomb() != nullptr) {
            role = BombRole::Fetch;
        } else if (given == BB_BOMB_ROLE_GUARD_LOOSE && manager->GetLooseBombArea() != nullptr) {
            role = BombRole::GuardLoose;
        } else if (given == BB_BOMB_ROLE_GUARD_PLANTED && manager->IsBombPlanted() && bombPosition != nullptr) {
            role = BombRole::GuardPlanted;
        }

        const bool refetch = role == BombRole::Fetch && slot.bombRole == role && !bot->HasPath()
            && now - slot.bombRoleTime > RefetchSeconds;
        if (role == slot.bombRole && !refetch) {
            continue;
        }

        slot.bombRole = role;
        slot.bombRoleTime = now;
        slot.ledRegion = -1;
        slot.led = false;
        switch (role) {
        case BombRole::Fetch:
            bot->FetchBomb();
            break;
        case BombRole::GuardLoose:
            bot->SetTask(CCSBot::GUARD_LOOSE_BOMB);
            bot->Hide(manager->GetLooseBombArea());
            break;
        case BombRole::GuardPlanted:
            bot->SetTask(CCSBot::GUARD_TICKING_BOMB);
            bot->Hide(TheNavAreaGrid.GetNavArea(bombPosition));
            break;
        case BombRole::None:
            break;
        }
    }
}

// Whether the counter-terrorist bots leave the hostages to a person of their team
// (bot_defer_to_human). ZBot then has them guard the hostages.
bool LeavesHostagesToPeople() {
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (UTIL_IsValidPlayer(player) && player->IsBot() && player->IsAlive() && player->m_iTeam == CT) {
            // Every Counter-Strike bot is a CCSBot, and all of a team do the same.
            return !static_cast<CCSBot *>(player)->IsDoingScenario();
        }
    }

    return false;
}

// Tells the counter-terrorists' coordinator where the hostages are, which their radar
// shows them, whom they follow, and where they are rescued.
void TellHostages() {
    static_assert(CCSBotManager::MAX_ZONES <= BB_MAX_RESCUE_POINTS, "the coordinator takes every zone");
    bb_coordinator *coordinator = g_coordinators[1];
    if (coordinator == nullptr || !IsHostageMap()) {
        return;
    }

    std::array<bb_hostage, BB_MAX_HOSTAGES> hostages {};
    uint32_t count = 0;
    CBaseEntity *entity = LeavesHostagesToPeople() ? nullptr : UTIL_FindEntityByClassname(nullptr, "hostage_entity");
    while (entity != nullptr && count < hostages.size()) {
        // One that was rescued is about to go.
        if (entity->pev->deadflag == DEAD_NO) {
            CHostage *hostage = static_cast<CHostage *>(entity);
            CBaseEntity *leader = hostage->IsFollowingSomeone() ? hostage->GetLeader() : nullptr;
            bb_hostage &told = hostages[count];
            told.entity_index = hostage->entindex();
            told.feet = ToVec3(hostage->pev->origin);
            told.leader = leader != nullptr && leader->IsPlayer() ? leader->entindex() : 0;
            count++;
        }

        entity = UTIL_FindEntityByClassname(entity, "hostage_entity");
    }

    std::array<bb_vec3, BB_MAX_RESCUE_POINTS> zones {};
    const CCSBotManager *manager = TheCSBots();
    const uint32_t zoneCount = static_cast<uint32_t>(manager->GetZoneCount());
    for (uint32_t zone = 0; zone < zoneCount; zone++) {
        zones[zone] = ToVec3(manager->GetZone(static_cast<int>(zone))->m_center);
    }

    bb_coordinator_set_hostages(coordinator, hostages.data(), count, zones.data(), zoneCount);
}

// What ZBot has the bot do about the hostages, where no coordinator says so: the
// adapter then only sees it through the last stretch and the talk. hostage is the one
// it fetches.
int ErrandOfZBot(CCSBot *bot, int &hostage) {
    if (bot->GetTask() == CCSBot::COLLECT_HOSTAGES) {
        CHostage *goal = bot->GetGoalEntity<CHostage>();
        if (goal != nullptr && goal->pev->deadflag == DEAD_NO && !goal->IsFollowingSomeone()) {
            hostage = goal->entindex();
            return BB_HOSTAGE_ROLE_FETCH;
        }

        // It would stand before one that follows somebody for good.
        bot->Idle();
    }

    return bot->GetHostageEscortCount() > 0 ? BB_HOSTAGE_ROLE_RESCUE : BB_HOSTAGE_ROLE_NONE;
}

// Sends ZBot on the bot's errand too: its path leads where the bot's route has no way,
// and its own ideas would take the bot elsewhere.
void SendOnErrand(CCSBot *bot, BrainSlot &slot) {
    slot.errandTime = gpGlobals->time;
    if (slot.errand == BB_HOSTAGE_ROLE_FETCH) {
        CHostage *hostage = HostageToFetch(slot);
        if (hostage == nullptr) {
            return;
        }

        slot.errandGoal = hostage->pev->origin;
        bot->SetTask(CCSBot::COLLECT_HOSTAGES);
        bot->Run();
        bot->SetGoalEntity(hostage);
        bot->ResetWaitForHostagePatience();
        bot->MoveTo(&slot.errandGoal, bot->GetHostageEscortCount() > 0 ? FASTEST_ROUTE : SAFEST_ROUTE);
        slot.errandSent = true;
        return;
    }

    const CCSBotManager *manager = TheCSBots();
    const CCSBotManager::Zone *zone = manager->GetClosestZone(bot->GetLastKnownArea(), PathCost(bot, FASTEST_ROUTE));
    if (zone == nullptr) {
        zone = manager->GetClosestZone(bot);
    }

    if (zone == nullptr) {
        return;
    }

    const Vector *place = manager->GetRandomPositionInZone(zone);
    slot.errandGoal = place != nullptr ? *place : zone->m_center;
    bot->SetTask(CCSBot::RESCUE_HOSTAGES);
    bot->Run();
    bot->MoveTo(&slot.errandGoal, FASTEST_ROUTE);
    // After it: a bot that was moving somewhere forgets how to react as it is sent anew.
    bot->SetDisposition(CCSBot::SELF_DEFENSE);
    if (!slot.errandSent) {
        bot->GetChatter()->EscortingHostages();
    }

    slot.errandSent = true;
}

// Carries out the hostage roles the coordinator gives learned counter-terrorist bots
// (see bb_coordinator_hostage_role). ZBot knows the errand, but led by the coordinator
// its bots went elsewhere, and no hostage was ever fetched.
void AssignHostageRoles() {
    // One whose path ZBot gave up this long ago is sent again.
    constexpr float ResendSeconds = 3.0f;
    // A bot this near its place in the rescue zone is there.
    constexpr float ZoneArrived = 48.0f;
    if (!IsHostageMap()) {
        return;
    }

    const bb_coordinator *coordinator = CoordinatorOf(CT);
    const float now = gpGlobals->time;
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        BrainSlot &slot = g_slots[static_cast<size_t>(index)];
        if (player == nullptr || !player->IsBot() || !player->IsAlive() || player->m_iTeam != CT
            || slot.mode != BotBrainLearned) {
            ForgetErrand(slot);
            continue;
        }

        // Every Counter-Strike bot is a CCSBot.
        CCSBot *bot = static_cast<CCSBot *>(player);
        // ZBot counts again within a second, but only from above 0.
        if (bot->GetHostageEscortCount() == 0 && bot->GetRangeToFarthestEscortedHostage() >= 0.0f) {
            bot->IncreaseHostageEscortCount();
        }

        int hostage = 0;
        const int role = coordinator != nullptr ? bb_coordinator_hostage_role(coordinator, index, &hostage)
                                                : ErrandOfZBot(bot, hostage);
        if (role != slot.errand || hostage != slot.errandHostage) {
            ForgetErrand(slot);
            slot.errand = role;
            slot.errandHostage = hostage;
            slot.led = false;
            slot.ledRegion = -1;
            BotBrainNav_Errand(bot, role == BB_HOSTAGE_ROLE_FETCH ? "fetch"
                    : role == BB_HOSTAGE_ROLE_RESCUE              ? "rescue"
                                                                  : "none");
        }

        if (coordinator == nullptr || role == BB_HOSTAGE_ROLE_NONE || bot->IsAttacking() || bot->IsBuying()
            || ZBotRunsBot(bot) || BotBrainGrenades_Throwing(bot)) {
            continue;
        }

        const bool rescues = role == BB_HOSTAGE_ROLE_RESCUE;
        const bool strays = bot->GetTask() != (rescues ? CCSBot::RESCUE_HOSTAGES : CCSBot::COLLECT_HOSTAGES);
        // Hostages stop some way behind their leader, which may be outside the zone.
        const bool there =
            rescues && slot.errandSent && (slot.errandGoal - bot->pev->origin).Make2D().Length() < ZoneArrived;
        const bool again = now - slot.errandTime >= ResendSeconds && (strays || !bot->HasPath() || there);
        if (!slot.errandSent || again) {
            SendOnErrand(bot, slot);
        }
    }
}

// Whether the bot was put where it cannot have walked since its last command, as
// a new round does.
bool WasMoved(const BrainSlot &slot, const Vector &origin) {
    const float elapsed = gpGlobals->time - slot.positionTime;
    return slot.hasPosition
        && (elapsed < 0.0f || (origin - slot.position).Length() > MaxTravelSpeed * elapsed + TeleportMargin);
}

// The enemies a learned bot has noticed and sees, as of its latest decision, which
// is up to one decision old. None when that says nothing of the bot as it is now:
// before the first decision of its life, while its slot still holds another bot's
// brain, after it was put elsewhere and when it has not decided for a while.
uint32_t NoticedEnemies(CBot *bot, const BrainSlot &slot) {
    if (slot.botId != bot->GetID() || WasMoved(slot, bot->pev->origin)) {
        return 0;
    }

    return KnownEnemies(
        slot.brain, [](const bb_known_enemy &enemy) { return cse::bbot::IsNoticed(enemy, gpGlobals->time); });
}

// Tells the coordinators whom each bot with a reaction calls out: only enemies it
// has noticed, where the coordinators' own test finds what anybody could see. The
// test alone goes for everybody else: people and bots without a reaction. A bot that
// has just joined has its skill before it has a brain, and has noticed nobody.
void TellNoticed() {
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        const BrainSlot &slot = g_slots[static_cast<size_t>(index)];
        const bool slow = UTIL_IsValidPlayer(player) && player->IsBot() && player->IsAlive()
            && SkillFor(static_cast<CBot *>(player)).reaction > 0.0f;
        const uint32_t noticed = slow ? NoticedEnemies(static_cast<CBot *>(player), slot) : 0;
        for (bb_coordinator *coordinator : g_coordinators) {
            if (slow) {
                bb_coordinator_set_noticed(coordinator, index, noticed);
            } else {
                bb_coordinator_clear_noticed(coordinator, index);
            }
        }
    }
}

// Tells the coordinators where everyone is, ten times a second.
void UpdateCoordinators(const bb_player_state *players, uint32_t count) {
    constexpr float UpdateSeconds = 0.1f;
    const float now = gpGlobals->time;
    if (now >= g_coordinatorTime && now - g_coordinatorTime < UpdateSeconds) {
        return;
    }

    g_coordinatorTime = now;
    const bb_round_state round = DescribeRound(false);
    TellHostages();
    TellNoticed();
    for (bb_coordinator *coordinator : g_coordinators) {
        bb_coordinator_update(coordinator, players, count, &round, now);
    }

    if (cv_bot_brain_team.value != 0.0f && g_coordinators[0] != nullptr) {
        AssignBombRoles();
    }

    AssignHostageRoles();
}

// Whether the coordinator may choose where the bot goes: ZBot keeps it while
// it fights, buys, deals with a planted or loose bomb, runs from one, chases
// an enemy or throws a grenade the adapter planned. It keeps the bomb's
// carrier too: recordings do not show who carries the bomb, so the
// coordinator sends it where any terrorist would go. Led, carriers kept to
// the middle of de_dust2 and the bomb went down in one round in eleven;
// ZBot takes them to a site. Nor does it lead one that is after the hostages.
bool CoordinatorMayLead(CCSBot *bot) {
    const BrainSlot &slot = g_slots[static_cast<size_t>(bot->entindex())];
    if (slot.bombRole != BombRole::None || slot.errand != BB_HOSTAGE_ROLE_NONE) {
        return false;
    }

    if (bot->IsAttacking() || bot->IsBuying() || bot->IsDefusingBomb() || bot->IsEscapingFromBomb()
        || BotBrainGrenades_Throwing(bot) || bot->IsCarryingBomb()) {
        return false;
    }

    if (bot->m_iTeam == CT && TheCSBots() != nullptr && TheCSBots()->IsBombPlanted()) {
        return false;
    }

    switch (bot->GetTask()) {
    case CCSBot::PLANT_BOMB:
    case CCSBot::FIND_TICKING_BOMB:
    case CCSBot::DEFUSE_BOMB:
    case CCSBot::GUARD_BOMB_DEFUSER:
    case CCSBot::GUARD_LOOSE_BOMB:
    case CCSBot::ESCAPE_FROM_BOMB:
    case CCSBot::MOVE_TO_LAST_KNOWN_ENEMY_POSITION:
        return false;
    default:
        return true;
    }
}

// Bots go to a bomb site when their team needs them there. Late in a round
// the terrorists take the site their bomb's carrier is nearest, as players
// do once time runs short: bots that held their ground elsewhere let one
// round in six run out with terrorists alive. Counter-terrorists rotate to
// a site the enemy hit. Each bot that does not fight or have a bomb role
// goes there, a carrier too, which plants once it is in the zone; the others
// hold one of the site's hiding spots once they are there. Returns whether
// the bot goes.
bool TakeSite(bb_coordinator *coordinator, CCSBot *bot, BrainSlot &slot) {
    bb_vec3 site {};
    if (coordinator == nullptr || slot.bombRole != BombRole::None || bot->IsAttacking() || bot->IsBuying()
        || ZBotRunsBot(bot) || BotBrainGrenades_Throwing(bot)) {
        return false;
    }

    const bool execute = bot->m_iTeam == TERRORIST && bb_coordinator_execute(coordinator, &site) != 0;
    const bool rotate = bot->m_iTeam == CT && CoordinatorMayLead(bot)
        && bb_coordinator_rotate(coordinator, bot->entindex(), &site) != 0;
    if (!execute && !rotate) {
        return false;
    }

    const int region = bb_world_region(g_world, site);
    const bool ducking = (bot->pev->flags & FL_DUCKING) != 0;
    const Vector feet = bot->pev->origin + (ducking ? VEC_DUCK_HULL_MIN_Z : VEC_HULL_MIN_Z);
    const bool there = region >= 0 && bb_world_region(g_world, ToVec3(feet)) == region;
    if (bot->IsCarryingBomb() || !there) {
        if (!slot.led || slot.ledRegion != region || slot.ledHold) {
            const Vector target(site.x, site.y, site.z);
            bot->SetTask(CCSBot::SEEK_AND_DESTROY);
            bot->MoveTo(&target, FASTEST_ROUTE);
        }

        slot.ledDestination = Vector(site.x, site.y, site.z);
        slot.ledHold = false;
    } else if (!slot.led || slot.ledRegion != region || !slot.ledHold) {
        bb_vec3 spot {};
        const uint32_t seed = static_cast<uint32_t>(RANDOM_LONG(0, std::numeric_limits<int>::max()));
        const bool held = bb_world_hold_spot(g_world, region, bot->IsUsingSniperRifle() ? 1 : 0, seed, &spot) != 0;
        slot.ledDestination = held ? Vector(spot.x, spot.y, spot.z) : Vector(site.x, site.y, site.z);
        slot.ledHold = true;
    }

    slot.led = true;
    slot.ledRegion = region;
    return true;
}

// Leads the bot where the coordinator sends it: its goal follows the bot's
// own way to the region's centre, and once it is in the region, to one of the
// region's hiding spots to hold (a sniper spot for a sniper), which the
// policy holds as it sees fit. ZBot is sent the same way, to the centre and
// then to a hiding spot nearby, so its path, which the goal follows where the
// bot brain's navigation has no way, leads there too.
void FollowCoordinator(CCSBot *bot, BrainSlot &slot) {
    slot.helps = 0;
    // Hiding spots this near count as holding the region (about 448 units across).
    constexpr float HoldRange = 300.0f;
    bb_coordinator *coordinator = CoordinatorOf(bot->m_iTeam);
    // The bot sent for a dropped bomb runs its own way to it: moved by ZBot,
    // fetchers took over half a minute in rounds that then ran out.
    const CBaseEntity *looseBomb = TheCSBots() != nullptr ? TheCSBots()->GetLooseBomb() : nullptr;
    if (slot.bombRole == BombRole::Fetch && looseBomb != nullptr && !bot->IsAttacking()) {
        slot.led = true;
        slot.ledDestination = looseBomb->pev->origin;
        slot.ledRegion = -1;
        return;
    }

    // One after the hostages goes to the one it fetches, or into the rescue zone.
    if (slot.errand != BB_HOSTAGE_ROLE_NONE && coordinator != nullptr) {
        const CHostage *hostage = HostageToFetch(slot);
        const bool rescues = slot.errand == BB_HOSTAGE_ROLE_RESCUE && slot.errandSent;
        slot.ledRegion = -1;
        slot.led = (rescues || hostage != nullptr) && !bot->IsAttacking() && !bot->IsBuying();
        if (slot.led) {
            slot.ledDestination = rescues ? slot.errandGoal : hostage->pev->origin;
        }

        return;
    }

    if (TakeSite(coordinator, bot, slot)) {
        return;
    }

    bb_vec3 point {};
    const int region = coordinator != nullptr ? bb_coordinator_destination(coordinator, bot->entindex(), &point) : -1;
    if (region < 0 || !CoordinatorMayLead(bot)) {
        slot.ledRegion = -1;
        slot.led = false;
        return;
    }

    // Backing up a teammate comes before the plan: the bot heads where the
    // fight is, its lookout on the enemy its team called. ZBot keeps its
    // way to the region, and the bot takes it up again after.
    bb_vec3 support {};
    slot.helps = bb_coordinator_support(coordinator, bot->entindex(), &support);
    if (slot.helps != 0) {
        slot.led = true;
        slot.ledDestination = Vector(support.x, support.y, support.z);
        slot.ledRegion = -1;
        return;
    }

    const bool ducking = (bot->pev->flags & FL_DUCKING) != 0;
    const Vector feet = bot->pev->origin + (ducking ? VEC_DUCK_HULL_MIN_Z : VEC_HULL_MIN_Z);
    if (bb_world_region(g_world, ToVec3(feet)) == region) {
        if (slot.ledRegion != region || !slot.ledHold || !bot->IsHiding()) {
            bot->SetTask(CCSBot::SEEK_AND_DESTROY);
            bot->Hide(nullptr, -1.0f, HoldRange, false);
        }

        if (slot.ledRegion != region || !slot.ledHold || !slot.led) {
            bb_vec3 spot {};
            const uint32_t seed = static_cast<uint32_t>(RANDOM_LONG(0, std::numeric_limits<int>::max()));
            const bool held = bb_world_hold_spot(g_world, region, bot->IsUsingSniperRifle() ? 1 : 0, seed, &spot) != 0;
            slot.ledDestination = held ? Vector(spot.x, spot.y, spot.z) : Vector(point.x, point.y, point.z);
            slot.led = true;
        }

        slot.ledRegion = region;
        slot.ledHold = true;
        return;
    }

    if (slot.ledRegion != region || slot.ledHold || !bot->IsMovingTo()) {
        const Vector target(point.x, point.y, point.z);
        bot->SetTask(CCSBot::SEEK_AND_DESTROY);
        bot->MoveTo(&target, FASTEST_ROUTE);
    }

    slot.ledRegion = region;
    slot.ledHold = false;
    slot.led = true;
    slot.ledDestination = Vector(point.x, point.y, point.z);
}

namespace {

namespace weapons = cse::botbrain_weapons;

static_assert(weapons::NoWeapon == WEAPON_NONE && weapons::Galil == WEAPON_GALIL && weapons::Famas == WEAPON_FAMAS
        && weapons::Usp == WEAPON_USP && weapons::Glock18 == WEAPON_GLOCK18 && weapons::Awp == WEAPON_AWP
        && weapons::M4a1 == WEAPON_M4A1 && weapons::Deagle == WEAPON_DEAGLE && weapons::Ak47 == WEAPON_AK47
        && weapons::Scout == WEAPON_SCOUT && weapons::Aug == WEAPON_AUG && weapons::Sg550 == WEAPON_SG550
        && weapons::M249 == WEAPON_M249 && weapons::G3sg1 == WEAPON_G3SG1 && weapons::Sg552 == WEAPON_SG552,
    "the weapon ids are the game's");
static_assert(weapons::LearnedPrimaries.size() <= std::numeric_limits<uint32_t>::digits,
    "g_triedPrimaries has a bit for each");

// Whether bot_allow_* lets bots have this rifle or sniper rifle; the learned
// primaries are nothing else.
bool AllowedByOwner(int weaponId) {
    switch (WeaponIDToWeaponClass(weaponId)) {
    case WEAPONCLASS_RIFLE:
        return TheCSBots()->AllowRifles();
    case WEAPONCLASS_SNIPERRIFLE:
        return TheCSBots()->AllowSnipers();
    default:
        return false;
    }
}

bool OnTeamsMenu(CCSBot *bot, int weaponId) {
    return CanBuyWeaponByMaptype(bot->m_iTeam, static_cast<WeaponIdType>(weaponId),
        CSGameRules()->m_bMapHasVIPSafetyZone == TRUE);
}

// The first primary of the bot's profile that its team can buy, when it is a
// learned one. What the profile names after it counts for nothing: stock ones
// lead from a weapon nobody learned to the cheapest rifle, however rich the bot.
int PreferredPrimary(CCSBot *bot) {
    const BotProfile *profile = bot->GetProfile();
    for (int i = 0; i < profile->GetWeaponPreferenceCount(); i++) {
        const int weaponId = profile->GetWeaponPreference(i);
        // The shield is a primary here.
        if (IsPrimaryWeapon(weaponId) && OnTeamsMenu(bot, weaponId)) {
            return weapons::IsLearned(weaponId) ? weaponId : weapons::NoWeapon;
        }
    }

    return weapons::NoWeapon;
}

weapons::PrimaryNeed DescribeNeed(CCSBot *bot) {
    weapons::PrimaryNeed need;
    need.terrorist = bot->m_iTeam == TERRORIST;
    need.money = bot->m_iAccount;
    const CBasePlayerItem *held = bot->m_rgpPlayerItems[PRIMARY_WEAPON_SLOT];
    if (held != nullptr) {
        need.held = held->m_iId;
    } else if (bot->HasShield()) {
        need.held = WEAPON_SHIELDGUN;
    }

    need.preferred = PreferredPrimary(bot);
    for (size_t index = 0; index < need.offers.size(); index++) {
        const int weaponId = weapons::LearnedPrimaries[index].weaponId;
        const WeaponInfoStruct *info = GetWeaponInfo(weaponId);
        if (info != nullptr) {
            need.offers[index].price = info->cost;
            need.offers[index].offered = OnTeamsMenu(bot, weaponId) && AllowedByOwner(weaponId);
        }
    }

    return need;
}

} // namespace

bool BotBrain_LimitsWeapons(CCSBot *bot) {
    // Where the policy cannot run, bots keep ZBot's commands and its weapons. Each
    // team may have a model of its own, so one can lack it where the other plays.
    return BrainMode() == BotBrainLearned && cv_bot_brain_any_weapon.value == 0.0f
        && g_worldHasMap && ModelOf(bot->m_iTeam) != nullptr;
}

const char *BotBrain_PrimaryToBuy(CCSBot *bot, int attempt) {
    const int botIndex = bot->entindex();
    if (botIndex <= 0 || botIndex >= static_cast<int>(g_triedPrimaries.size())) {
        return nullptr;
    }

    uint32_t &tried = g_triedPrimaries[static_cast<size_t>(botIndex)];
    if (attempt == 0) {
        tried = 0;
    }

    const uint32_t roll = static_cast<uint32_t>(RANDOM_LONG(0, std::numeric_limits<int>::max()));
    const int index = weapons::ChoosePrimary(DescribeNeed(bot), tried, roll);
    if (index < 0) {
        return nullptr;
    }

    tried |= uint32_t { 1 } << index;
    return WeaponIDToAlias(weapons::LearnedPrimaries[static_cast<size_t>(index)].weaponId);
}

bool BotBrain_WantsPrimary(CCSBot *bot) {
    const int botIndex = bot->entindex();
    if (botIndex <= 0 || botIndex >= static_cast<int>(g_triedPrimaries.size())) {
        return false;
    }

    return weapons::WantsPrimary(DescribeNeed(bot), g_triedPrimaries[static_cast<size_t>(botIndex)]);
}

const char *BotBrain_PistolToBuy() {
    return WeaponIDToAlias(weapons::PistolToBuy);
}

bool BotBrain_TakesDropped(CCSBot *bot, int heldWeaponId, int droppedWeaponId) {
    // One the owner forbids the bot could not pick up, and would stand without a gun.
    return weapons::TakesDropped(heldWeaponId, droppedWeaponId) && AllowedByOwner(droppedWeaponId);
}

bool BotBrain_Overlooks(CCSBot *bot, CBasePlayer *enemy) {
    // The skill kept for the bot holds before the bot has a brain.
    if (enemy == nullptr || SkillFor(bot).reaction <= 0.0f) {
        return false;
    }

    const cse::bbot::EnemySight sight { enemy->entindex(), enemy->m_iTeam == bot->m_iTeam,
        enemy->IsAlive() != FALSE, bot->GetEnemy() == enemy && bot->IsEnemyVisible() };
    return cse::bbot::Overlooks(sight, NoticedEnemies(bot, g_slots[static_cast<size_t>(bot->entindex())]));
}

void BotBrain_RegisterCVars() {
    // The engine copies the texts as it registers them.
    static std::array<std::string, cse::bbot::LevelCount> skillTexts;
    for (size_t level = 0; level < g_skillCVars.size(); level++) {
        skillTexts[level] = cse::bbot::BuiltInText(static_cast<int>(level));
        g_skillCVars[level].string = skillTexts[level].data();
        CVAR_REGISTER(&g_skillCVars[level]);
    }

    CVAR_REGISTER(&cv_bot_type);
    CVAR_REGISTER(&cv_bot_difficulty_t);
    CVAR_REGISTER(&cv_bot_brain);
    CVAR_REGISTER(&cv_bot_brain_model);
    CVAR_REGISTER(&cv_bot_brain_model_t);
    CVAR_REGISTER(&cv_bot_brain_temperature);
    CVAR_REGISTER(&cv_bot_brain_onset);
    CVAR_REGISTER(&cv_bot_brain_odds_off);
    CVAR_REGISTER(&cv_bot_brain_looks);
    CVAR_REGISTER(&cv_bot_brain_looks_rein);
    CVAR_REGISTER(&cv_bot_brain_looks_model);
    CVAR_REGISTER(&cv_bot_brain_stops);
    CVAR_REGISTER(&cv_bot_brain_wall_looks);
    CVAR_REGISTER(&cv_bot_brain_way);
    CVAR_REGISTER(&cv_bot_brain_pace);
    CVAR_REGISTER(&cv_bot_brain_rollout);
    CVAR_REGISTER(&cv_bot_brain_play);
    CVAR_REGISTER(&cv_bot_brain_team);
    CVAR_REGISTER(&cv_bot_brain_nav);
    CVAR_REGISTER(&cv_bot_brain_lookout);
    CVAR_REGISTER(&cv_bot_brain_hurry);
    CVAR_REGISTER(&cv_bot_brain_sidestep);
    CVAR_REGISTER(&cv_bot_brain_place_costs);
    CVAR_REGISTER(&cv_bot_brain_beside_cost);
    CVAR_REGISTER(&cv_bot_brain_any_weapon);
    CVAR_REGISTER(&cv_bot_brain_seed);
    BotBrainNav_RegisterCVars();
    BotBrainSenses_RegisterCVars();
    BotBrainGrenades_RegisterCVars();
}

namespace {

// What bots know of the map from its recordings: of grenades, of where to look and of where to
// stop. A file that does not fit it is refused, and the bots play as without it.
void LoadMapTables(const std::string &mapName) {
    if (!g_worldHasMap) {
        return;
    }

    using LoadTable = bb_result (*)(bb_world *, const uint8_t *, uint32_t);
    const std::pair<const char *, LoadTable> tables[] = { { ".bbpresence", bb_world_load_presence },
        { ".bbnadeplaces", bb_world_load_nade_places }, { ".bbplaces", bb_world_load_places },
        { ".bbopen", bb_world_load_open_places } };
    for (const auto &[extension, load] : tables) {
        const std::string path = "maps/" + mapName + extension;
        const GameFile file(path);
        if (file.Size() != 0 && load(g_world, file.Data(), file.Size()) != BB_OK) {
            CONSOLE_ECHO("bot_brain: %s is broken or was built for another version of the map\n", path.c_str());
        }
    }

    const GameFile stops(StopsPath);
    if (stops.Size() != 0 && bb_world_load_stops(g_world, stops.Data(), stops.Size()) != BB_OK) {
        CONSOLE_ECHO("bot_brain: %s is broken or of another version\n", StopsPath);
    }
}

// Reads the map, its models and what goes with it, for a game that starts or once a
// .nav was made. What was learned and told of the map stays as it is.
void ReadMap() {
    BotBrain_ServerDeactivate();

    const std::string mapName = STRING(gpGlobals->mapname);
    const GameFile bsp("maps/" + mapName + ".bsp");
    const GameFile nav("maps/" + mapName + ".nav");
    const GameFile threats("maps/" + mapName + ".bbthreat");
    const GameFile ways("maps/" + mapName + ".bbways");
    bb_world_desc desc {};
    desc.map_name = mapName.c_str();
    if (bsp.Size() != 0 && nav.Size() != 0) {
        desc.bsp_data = bsp.Data();
        desc.bsp_size = bsp.Size();
        desc.nav_data = nav.Data();
        desc.nav_size = nav.Size();
        if (threats.Size() != 0) {
            desc.threat_data = threats.Data();
            desc.threat_size = threats.Size();
        }

        if (ways.Size() != 0) {
            desc.ways_data = ways.Data();
            desc.ways_size = ways.Size();
        }
    }

    // A map whose files the library cannot read still gets a world, without map data.
    if (bb_world_create(&desc, &g_world) != BB_OK) {
        if (desc.bsp_data != nullptr) {
            CONSOLE_ECHO("bot_brain: cannot use maps/%s.bsp with maps/%s.nav\n", mapName.c_str(), mapName.c_str());
        }

        desc.bsp_data = nullptr;
        desc.nav_data = nullptr;
        desc.threat_data = nullptr;
        desc.ways_data = nullptr;
        if (bb_world_create(&desc, &g_world) != BB_OK) {
            g_world = nullptr;
        }
    }

    g_worldHasMap = g_world != nullptr && desc.bsp_data != nullptr;
    const bool onlyNav = !g_worldHasMap && bb_map_check(bsp.Data(), bsp.Size()) == BB_OK;
    g_onlyNavMissing = onlyNav && nav.Size() == 0;
    g_navMisfit = onlyNav && nav.Size() != 0;
    if (desc.threat_data != nullptr && bb_world_has_threats(g_world) == 0) {
        CONSOLE_ECHO("bot_brain: maps/%s.bbthreat was built for another version of the map\n", mapName.c_str());
    }

    if (desc.ways_data != nullptr && bb_world_ways(g_world) == 0) {
        CONSOLE_ECHO("bot_brain: maps/%s.bbways was built for another version of the map\n", mapName.c_str());
    }

    LoadMapTables(mapName);
    BotBrainNav_Start(g_world, BrainSettings, StartInUse);
    BotBrainSenses_Reset();
    LoadCoordinators(mapName);
    LoadModel();
    LoadWantedLooks();
    OpenRecorder();
    OpenPlayRecord();
}

// The type bot_type asks for. A career match is ZBot's.
BotType WantedType() {
    const std::string text = CVarString(cv_bot_type);
    BotType wanted = BotType::ZBot;
    if (!cse::bbot::ParseBotType(text.c_str(), wanted) && text != g_typeText) {
        CONSOLE_ECHO("%s\n", cse::bbot::UnknownTypeText(text.c_str()).c_str());
    }

    g_typeText = text;
    const bool career = CSGameRules() != nullptr && CSGameRules()->IsCareer();
    return career ? BotType::ZBot : wanted;
}

// Where the type was another one before and is bbot now, it is said anew why no bot joins:
// otherwise all bots would vanish without a word the second time.
void TellAgainAfter(BotType before) {
    if (before != BotType::Bbot && PlaysBbot()) {
        g_toldConsole = false;
        g_toldHost = false;
    }
}

// Brings the type of an empty game, the map and bbot's models up to date.
void CatchUp() {
    const BotType wanted = WantedType();
    if (UTIL_BotsInGame() == 0) {
        const BotType before = g_type.Current();
        g_type.Idle(wanted);
        TellAgainAfter(before);
    }

    if (g_readAgain) {
        g_readAgain = false;
        ReadMap();
    }

    if (PlaysBbot()) {
        LoadRenamedModels();
        LoadWantedLooks();
    }
}

// Whether a bot is at work on the map's .nav, the first one or, where that failed, a
// ZBot after it.
bool LearnsMap() {
    return !g_nobodyLearns && TheCSBots() != nullptr && TheCSBots()->IsLearningMap();
}

// With no bot in the game nobody learns the map, whatever the game says, which would let no
// bot join before the next map. What a learner left behind goes, or the next one would take
// it for its own work and stop there. Areas stay: hostages may know them.
void EndLearning() {
    g_nobodyLearns = false;
    if (TheCSBots() == nullptr || !TheCSBots()->IsLearningMap()) {
        return;
    }

    TheCSBots()->ClearLearningMapFlag();
    if (TheNavAreaList.empty()) {
        DestroyNavigationMap();
    }
}

cse::bbot::JoinInput JoinFacts() {
    return { g_type.Current(), g_model != nullptr, g_worldHasMap, !g_onlyNavMissing, g_learned, UTIL_BotsInGame(),
        g_navMisfit };
}

// Why bbot cannot play this map, or nothing.
std::string WhyNot() {
    return cse::bbot::WhyNoBot(JoinFacts(), g_modelPath, STRING(gpGlobals->mapname));
}

// Says so in the console, and to the host of a listen server in the chat, once each. The
// host has to be in the game: the menus before that cover the chat, and its lines go by.
void TellWhyNot(const std::string &reason) {
    constexpr int HostIndex = 1;
    if (!g_toldConsole) {
        g_toldConsole = true;
        CONSOLE_ECHO("%s\n", reason.c_str());
    }

    CBasePlayer *host = IS_DEDICATED_SERVER() || g_toldHost ? nullptr : UTIL_PlayerByIndex(HostIndex);
    if (host != nullptr && UTIL_IsValidPlayer(host) && !host->IsBot() && host->m_iJoiningState == JOINED) {
        g_toldHost = true;
        ClientPrint(host->pev, HUD_PRINTTALK, "%s\n", reason.c_str());
    }
}

} // namespace

void BotBrain_ServerActivate() {
    g_learned = false;
    g_readAgain = false;
    g_nobodyLearns = false;
    g_toldConsole = false;
    g_toldHost = false;
    g_botsLeave = false;
    ReadMap();
}

void BotBrain_Frame() {
    CatchUp();
    if (UTIL_BotsInGame() == 0) {
        EndLearning();
        return;
    }

    if (!PlaysBbot() || BotsLeave() || LearnsMap() || (g_model != nullptr && g_worldHasMap)) {
        return;
    }

    // bbot does not turn into ZBot. The learner goes too when its work came to nothing,
    // and no other one comes.
    g_learned = true;
    BotBrain_KickBots();
    TellWhyNot(WhyNot());
}

bool BotBrain_BotMayJoin(bool byHand) {
    CatchUp();
    // Those just kicked are still counted.
    if (BotsLeave()) {
        return false;
    }

    if (cse::bbot::MayJoin(JoinFacts()) != cse::bbot::Join::No) {
        return true;
    }

    const std::string reason = WhyNot();
    if (byHand && reason.empty()) {
        CONSOLE_ECHO("bot_type bbot: no bot joins while one learns the map\n");
    } else if (!reason.empty() && (byHand || cv_bot_quota.value > 0.0f)) {
        // Whoever asks gets an answer each time.
        g_toldConsole = g_toldConsole && !byHand;
        TellWhyNot(reason);
    }

    return false;
}

bool BotBrain_RoundRestart() {
    // Its work would be lost.
    if (LearnsMap()) {
        return false;
    }

    const BotType before = g_type.Current();
    const bool leave = g_type.RoundStart(WantedType(), UTIL_BotsInGame() > 0);
    TellAgainAfter(before);
    return leave;
}

void BotBrain_KickBots() {
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player) || !player->IsBot() || FStrEq(STRING(player->pev->netname), "")) {
            continue;
        }

        // Not bot_kick, which takes the bots off bot_quota.
        constexpr std::size_t MaxCommandLength = 128;
        char command[MaxCommandLength];
        std::snprintf(command, sizeof(command), "kick \"%s\"\n", STRING(player->pev->netname));
        SERVER_COMMAND(command);
    }

    // The round that starts spawns them once more: where the map has no .nav they would
    // begin to learn it. BotBrain_Frame takes this back when they are gone.
    if (TheCSBots() != nullptr) {
        TheCSBots()->SetLearningMapFlag();
    }

    g_nobodyLearns = true;
    g_botsLeave = true;
}

void BotBrain_MapLearned() {
    g_learned = true;
    g_readAgain = true;
    BotBrain_LearnerLeft();
}

void BotBrain_LearnerLeft() {
    g_nobodyLearns = TheCSBots() != nullptr && TheCSBots()->IsLearningMap();
}

bool BotBrain_EasiestProfiles() {
    return PlaysBbot();
}

bool BotBrain_Silent(CBasePlayer *player) {
    // Bbots that leave for ZBots stay silent for as long as they are still there.
    return player != nullptr && player->IsBot() && (PlaysBbot() || BotsLeave());
}

bool BotBrain_Silent(CCSBot *bot) {
    return BotBrain_Silent(static_cast<CBasePlayer *>(bot));
}

void BotBrain_ServerDeactivate() {
    for (BrainSlot &slot : g_slots) {
        ReleaseSlot(slot);
    }

    bb_recorder_destroy(g_recorder);
    g_recorder = nullptr;
    g_rolloutPrefix.clear();
    bb_play_record_destroy(g_playRecord);
    g_playRecord = nullptr;
    g_playPrefix.clear();

    for (bb_coordinator *&coordinator : g_coordinators) {
        bb_coordinator_destroy(coordinator);
        coordinator = nullptr;
    }

    g_coordinatorTime = 0.0f;
    g_liveSince = -1.0f;
    BotBrainNav_Stop();
    BotBrainSenses_Reset();
    BotBrainGrenades_Reset();
    bb_world_destroy(g_world);
    g_world = nullptr;
    g_worldHasMap = false;
    g_onlyNavMissing = false;
    g_navMisfit = false;
    bb_model_destroy(g_model);
    g_model = nullptr;
    g_modelPath.clear();
    bb_model_destroy(g_modelT);
    g_modelT = nullptr;
    g_modelTPath.clear();
    g_modelId = 0;
    g_modelTId = 0;
    bb_looks_destroy(g_looks);
    g_looks = nullptr;
    g_looksPath.clear();
    g_reportedMode = BotBrainOff;
    g_triedPrimaries.fill(0);
}

// ZBot sends its commands at most every 1/30 s, which 10 ms server frames
// make every 40 ms: a learned bot's view and movement moved in 40 ms steps
// where a player's client sends a command every 10 ms, and its decisions,
// due every DecisionSeconds, came every 40 ms rather than every 31.25.
bool BotBrain_SetsCommandRate(CBot *bot) {
    if (BrainMode() != BotBrainLearned || g_world == nullptr) {
        return false;
    }

    // The game asks for every bot in every frame, also for the dead and in frames that
    // no bot sends a command in.
    BotBrainNav_Frame();
    BotBrainGrenades_Frame();
    if (!bot->IsAlive()) {
        return false;
    }

    const int botIndex = bot->entindex();
    if (botIndex <= 0 || botIndex >= static_cast<int>(g_slots.size())) {
        return false;
    }

    const BrainSlot &slot = g_slots[static_cast<size_t>(botIndex)];
    return slot.brain != nullptr && slot.mode == BotBrainLearned;
}

bool BotBrain_CommandDue(CBot *bot) {
    // A player's client at 100 commands a second.
    constexpr float CommandSeconds = 0.01f;
    // Frame times land a little either side of the 10 ms mark.
    constexpr float CommandSlack = 0.0005f;
    const int botIndex = bot->entindex();
    if (botIndex <= 0 || botIndex >= static_cast<int>(g_slots.size())) {
        return false;
    }

    BrainSlot &slot = g_slots[static_cast<size_t>(botIndex)];
    const float now = gpGlobals->time;
    // The clock starts again after a new map or a frame late by a whole step.
    const bool onClock = slot.hasCommandClock && now >= slot.nextCommandTime - CommandSeconds
        && now - slot.nextCommandTime < CommandSeconds;
    if (onClock && now < slot.nextCommandTime - CommandSlack) {
        return false;
    }

    slot.nextCommandTime = onClock ? slot.nextCommandTime + CommandSeconds : now + CommandSeconds;
    slot.hasCommandClock = true;
    return true;
}

namespace {

// Whether bot_stop, bot_zombie or bot_freeze keeps the bots where they are. ZBot obeys them
// by itself, which does not stop its learned bots.
bool HeldBySettings() {
    return PlaysBbot() && (cv_bot_stop.value != 0.0f || cv_bot_zombie.value != 0.0f || cv_bot_freeze.value != 0.0f);
}

// Has the bot press nothing and look where it looked.
void StandStill(BrainSlot &slot, CBot *bot, usercmd_t &cmd) {
    if (slot.hasView) {
        cmd.viewangles = slot.view;
    }

    cmd.forwardmove = 0.0f;
    cmd.sidemove = 0.0f;
    cmd.upmove = 0.0f;
    cmd.buttons = 0;
    cmd.impulse = 0;
    slot.view = cmd.viewangles;
    slot.hasView = bot->IsAlive();
    slot.watching = false;
    ForgetPlaces(slot);
    // The rules for a bot that stands start afresh once it may move.
    slot.blocked = false;
    slot.stalled = false;
    slot.zbotMoves = false;
    slot.msecCarry = 0.0;
    HoldStallClock(slot);
    // ZBot's look updates turned it, and the player model follows it.
    bot->pev->v_angle = cmd.viewangles;
}

// What the rules for throws have to know of the bot at this command.
BotBrainGrenadeFacts DescribeForThrow(CCSBot *bot, const BrainSlot &slot, bool wantsToMove) {
    BotBrainGrenadeFacts facts;
    facts.wantsToMove = wantsToMove;
    facts.seesEnemy = NoticedEnemies(bot, slot) != 0;
    facts.hasWay = (slot.routeResult.flags & (BB_ROUTE_PATH | BB_ROUTE_WAIT)) == BB_ROUTE_PATH
        && slot.pathEndDistance >= 0.0f;
    facts.wayYaw = slot.routeResult.path_yaw;
    facts.wayLeft = slot.pathEndDistance;
    return facts;
}

// Has a bot that throws a grenade run on or stay, as the rules for throws say, around
// teammates and off pits; one that another rule moves is left to it. Sets mover, for the log.
// Returns the parts of the command replaced.
uint32_t MoveForThrow(
    const BrainSlot &slot, CCSBot *bot, const usercmd_t &zbotCommand, usercmd_t &cmd, BotMover &mover) {
    float yaw = 0.0f;
    const BotBrainGrenadeFeet feet = BotBrainGrenades_Feet(bot, yaw);
    if (feet == BotBrainGrenadeFeet::Own || mover == BotMover::Unstick || mover == BotMover::Edge) {
        return 0;
    }

    mover = BotMover::Throw;
    if (feet == BotBrainGrenadeFeet::Stand) {
        cmd.forwardmove = 0.0f;
        cmd.sidemove = 0.0f;
        return BB_PART_MOVE;
    }

    MoveToward(yaw, bot->pev->maxspeed, cmd);
    StepAroundTeammates(bot, cmd);
    const uint32_t keptOff = KeepOffEdge(slot, bot, zbotCommand, cmd);
    // At a pit no key may wait for another to be let go.
    mover = (keptOff & BB_PART_MOVE) != 0 ? BotMover::Edge : mover;
    return BB_PART_MOVE | keptOff;
}

} // namespace

void BotBrain_ExecuteCommand(CBot *bot, usercmd_t &cmd, byte &msec) {
    const int mode = BrainMode();
    if ((mode != BotBrainPassThrough && mode != BotBrainLearned) || g_world == nullptr) {
        return;
    }

    const int botIndex = bot->entindex();
    if (botIndex <= 0 || botIndex >= static_cast<int>(g_slots.size())) {
        return;
    }

    LoadRenamedModels();
    LoadWantedLooks();
    if (g_rolloutPrefix != CVarString(cv_bot_brain_rollout)) {
        OpenRecorder();
    }

    if (g_playPrefix != CVarString(cv_bot_brain_play)) {
        OpenPlayRecord();
    }

    BrainSlot &slot = g_slots[botIndex];
    bb_bot *brain = SlotBrain(slot, bot, mode, ModelOf(bot->m_iTeam));
    if (brain == nullptr) {
        // It learns the map or is about to be kicked, and is no ZBot meanwhile.
        if (PlaysBbot()) {
            StandStill(slot, bot, cmd);
        }

        return;
    }

    std::array<bb_player_state, MAX_CLIENTS> players;
    uint32_t playerCount = 0;
    uint32_t self = 0;
    bool foundSelf = false;

    const int lastPlayer = std::min(gpGlobals->maxClients, static_cast<int>(players.size()));
    for (int index = 1; index <= lastPlayer; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player)) {
            continue;
        }

        if (player == bot) {
            self = playerCount;
            foundSelf = true;
        }

        players[playerCount] = DescribePlayer(player);
        playerCount++;
    }

    if (!foundSelf) {
        return;
    }

    const bool learned = mode == BotBrainLearned;
    if (learned) {
        // The policy turns from where it last looked; a new life or a teleport
        // starts from the view the game gave the bot.
        const Vector &origin = bot->pev->origin;
        const float elapsed = gpGlobals->time - slot.positionTime;
        if (WasMoved(slot, origin)) {
            // Training episodes end where the player was teleported, so the
            // bot keeps nothing it saw or did before either.
            ForgetView(slot);
            slot.msecCarry = 0.0;
            slot.leadMissed = false;
            slot.ledInVain = false;
            bb_bot_forget(brain);
        }

        slot.hasPosition = bot->IsAlive();
        slot.position = origin;
        slot.positionTime = gpGlobals->time;
        if (!bot->IsAlive()) {
            ForgetView(slot);
            slot.blocked = false;
            slot.stalled = false;
            slot.zbotMoves = false;
            slot.hasGoal = false;
            slot.pathEndDistance = -1.0f;
            slot.routeResult = bb_route_result {};
            slot.lastCommand = BotBrainNavCommand {};
            slot.waitsForTeam = false;
            bb_route_set_destination(slot.route, nullptr);
            slot.ledRegion = -1;
            slot.led = false;
            slot.helps = 0;
            slot.leadMissed = false;
            slot.ledInVain = false;
            slot.routeMoves = false;
            slot.bombRole = BombRole::None;
            ForgetErrand(slot);
            slot.plantTime = -1.0f;
        } else if (slot.hasView) {
            players[self].view_angles = ToVec3(slot.view);
        }

        // The game gives a frozen bot no time.
        if (!bot->IsAlive() || (bot->pev->flags & FL_FROZEN) != 0) {
            slot.msecCarry = 0.0;
        } else {
            msec = CarryMsec(elapsed, msec, slot.msecCarry);
        }
    }

    // Whether the bot stands beside a hostage to have it follow.
    bool talks = false;
    bb_snapshot snapshot {};
    snapshot.time = gpGlobals->time;
    snapshot.players = players.data();
    snapshot.player_count = playerCount;
    snapshot.self = self;
    snapshot.round = DescribeRound(PlaysAsDrawn(slot));
    snapshot.fallback = ToBrainCommand(cmd, msec);
    if (CSGameRules()->IsFreezePeriod()) {
        if (g_liveSince >= 0.0f) {
            BotBrainNav_NewRound(g_world);
        }

        g_liveSince = -1.0f;
    } else if (g_liveSince < 0.0f) {
        g_liveSince = gpGlobals->time;
    }

    if (learned) {
        BotBrainSenses_Update(g_world);
        UpdateCoordinators(players.data(), playerCount);
        BotBrainNav_Update(g_world, players.data(), playerCount);
    }

    if (HeldBySettings()) {
        // One that dies while held ends its life here, as it does in bb_bot_think.
        if (!bot->IsAlive()) {
            bb_bot_forget(brain);
        }

        StandStill(slot, bot, cmd);
        return;
    }

    if (learned && bot->IsAlive()) {
        // Every Counter-Strike bot is a CCSBot.
        CCSBot *csBot = static_cast<CCSBot *>(bot);
        EscapeBombInTime(csBot);
        PlantOnSite(csBot, slot);
        SaveIfTooLate(csBot, slot);
        const int helped = slot.helps;
        FollowCoordinator(csBot, slot);
        if (slot.helps != helped) {
            BotBrainNav_Errand(csBot, slot.helps != 0 ? "helps" : "stops-helping", slot.helps);
        }

        // A bot that waits for its team must not break its way in alone, but
        // one that is at it goes on, and none waits on a ladder or in the way of
        // the next one up, or on a lift.
        const bool zbotRuns = ZBotRunsBot(csBot);
        const bool onLadder = csBot->IsOnLadder() || (slot.routeResult.flags & (BB_ROUTE_AIM | BB_ROUTE_LOOK)) != 0;
        const bool busy = RouteBreaks(slot) || RouteRides(slot) || onLadder;
        const bool waitsForHostages = !zbotRuns && !busy && WaitsForHostages(csBot, slot);
        slot.waitsForTeam = waitsForHostages || (!zbotRuns && !busy && RetakeWaits(csBot, slot));
        talks = TalksToHostage(csBot, slot);
        slot.lastCommand.routeFlags = slot.routeResult.flags;
        slot.lastCommand.noShot = slot.lastCommand.noShot && RouteBreaks(slot);
        slot.lastCommand.zbotRuns = zbotRuns;
        slot.lastCommand.handsFull =
            zbotRuns || talks || slot.waitsForTeam || BotBrainGrenades_Throwing(csBot);
        slot.lastCommand.stands = zbotRuns || talks || waitsForHostages;
        const bool runsRoute = (slot.bombRole == BombRole::Fetch && slot.led) || RunsErrand(csBot, slot);
        slot.lastCommand.ledElsewhere =
            slot.lastCommand.handsFull || (!runsRoute && ZBotFinishesTask(csBot, slot));
        snapshot.intent = DescribeIntent(slot, bot, players[self]);
        snapshot.team = SharedKnowledgeOf(bot->m_iTeam);
    }

    bb_command command {};
    const uint32_t decisions = bb_bot_decisions(brain);
    if (bb_bot_think(brain, &snapshot, &command) != BB_OK) {
        if (learned) {
            // The game runs ZBot's command.
            CommandRuns(brain, snapshot, cmd, msec);
            if (PlaysAsDrawn(slot) && bot->IsAlive()) {
                // The bot turns on from there. From its own last view it would jump back.
                slot.view = cmd.viewangles;
            }
        }

        return;
    }

    slot.mayStartWatch = slot.reaction <= 0.0f || bb_bot_decisions(brain) != decisions;
    const usercmd_t zbotCommand = cmd;
    const byte zbotMsec = msec;
    ApplyBrainCommand(command, cmd, msec);
    if (learned && bot->IsAlive()) {
        // Every Counter-Strike bot is a CCSBot.
        CCSBot *csBot = static_cast<CCSBot *>(bot);
        constexpr float MillisecondsPerSecond = 1000.0f;
        const bool zbotRuns = ZBotRunsBot(csBot);
        const bool held = !zbotRuns && RouteHolds(csBot, slot);
        const bool breaks = held && RouteBreaks(slot);
        // The policy pressed the keys of its own movement.
        const float policyForward = cmd.forwardmove;
        const float policySide = cmd.sidemove;
        // What of the policy's command did not reach the game, so a rollout
        // learns nothing from it.
        uint32_t overruled = CSGameRules()->IsFreezePeriod() ? BB_PART_MOVE : 0;
        // Whether the bot stands for a reason its route knows nothing of.
        bool stands = zbotRuns;
        // Who has its movement, for the log.
        BotMover mover = BotMover::Policy;
        // Whether a teammate in its line of fire kept the bot from a shot, for the log.
        bool heldShot = false;
        // Whether nothing but the policy decides where the bot goes, though a rule may free it on the way.
        bool policyLeads = false;
        const bool steered = (slot.routeResult.flags & BB_ROUTE_STEER) != 0;
        RestBlindLookout(slot, csBot);
        HoldBackPending(slot);
        slot.lookedOut = false;
        if (zbotRuns) {
            cmd = zbotCommand;
            msec = zbotMsec;
            slot.blocked = false;
            slot.stalled = false;
            slot.zbotMoves = false;
            overruled |= BB_PART_VIEW | BB_PART_MOVE | BB_PART_FIRE | BB_PART_BUTTONS;
            mover = BotMover::ZBot;
            HoldStallClock(slot);
        } else if (held) {
            overruled |= HoldToRoute(slot, csBot, players.data(), playerCount, self, snapshot.team,
                static_cast<float>(msec) / MillisecondsPerSecond, cmd);
            mover = BotMover::Route;
            HoldStallClock(slot);
        } else if (talks) {
            overruled |= TalkToHostage(slot, csBot, static_cast<float>(msec) / MillisecondsPerSecond, cmd);
            stands = true;
            mover = BotMover::Talk;
            HoldStallClock(slot);
        } else if (slot.bombRole == BombRole::Fetch && slot.led && (slot.routeResult.flags & BB_ROUTE_PATH) != 0) {
            // The fetcher runs its own way to the bomb, moved by ZBot a
            // moment when something blocks it, but not where its route moves it:
            // that may hold it still on a ladder behind a teammate.
            mover = BotMover::Fetch;
            MoveToward(slot.routeResult.path_yaw, bot->pev->maxspeed, cmd);
            overruled |= BB_PART_MOVE | FreeBot(slot, csBot, zbotCommand, cmd, mover);
            overruled |= LookUpFromLadder(slot, csBot, static_cast<float>(msec) / MillisecondsPerSecond, cmd);
            overruled |= SteerAlongRoute(slot, bot, cmd);
            mover = steered ? BotMover::Route : mover;
        } else if (slot.waitsForTeam) {
            // The first counter-terrorist to reach the bomb waits for the rest
            // there too, and one that hostages follow for those that fell behind.
            cmd.forwardmove = 0.0f;
            cmd.sidemove = 0.0f;
            slot.blocked = false;
            slot.stalled = false;
            slot.zbotMoves = false;
            stands = true;
            overruled |= BB_PART_MOVE;
            mover = BotMover::Regroup;
            HoldStallClock(slot);
        } else if (RunsErrand(csBot, slot)) {
            // To a hostage and into the rescue zone the bot runs its own way too.
            const float seconds = static_cast<float>(msec) / MillisecondsPerSecond;
            mover = BotMover::Errand;
            MoveToward(slot.routeResult.path_yaw, bot->pev->maxspeed, cmd);
            overruled |= BB_PART_MOVE | FreeBot(slot, csBot, zbotCommand, cmd, mover);
            overruled |= LookUpFromLadder(slot, csBot, seconds, cmd);
            overruled |= SteerAlongRoute(slot, bot, cmd);
            mover = steered ? BotMover::Route : mover;
            overruled |= WatchHostage(slot, csBot, seconds, cmd);
        } else if (ZBotFinishesTask(csBot, slot)) {
            overruled |= MoveLikeZBot(bot, zbotCommand, cmd);
            slot.blocked = false;
            slot.stalled = false;
            slot.zbotMoves = false;
            mover = BotMover::Task;
            HoldStallClock(slot);
        } else {
            const float seconds = static_cast<float>(msec) / MillisecondsPerSecond;
            policyLeads = true;
            const bool asDrawn = PlaysAsDrawn(slot);
            overruled |= FreeBot(slot, csBot, zbotCommand, cmd, mover);
            if (!asDrawn && !slot.zbotMoves && mover != BotMover::Unstick) {
                overruled |= RunWhenHurrying(slot, csBot, seconds, cmd);
                // What it returns also tells of a jump taken away.
                const bool hurried = cmd.forwardmove != policyForward || cmd.sidemove != policySide;
                mover = hurried ? BotMover::Hurry : mover;
                if (cv_bot_brain_sidestep.value != 0.0f) {
                    overruled |= StepAroundTeammates(bot, cmd);
                }
            }

            const uint32_t keptOff = KeepOffEdge(slot, bot, zbotCommand, cmd);
            overruled |= keptOff;
            mover = (keptOff & BB_PART_MOVE) != 0 ? BotMover::Edge : mover;
            overruled |= LookUpFromLadder(slot, csBot, seconds, cmd);
            overruled |= SteerAlongRoute(slot, bot, cmd);
            mover = steered ? BotMover::Route : mover;
            const uint32_t facing = asDrawn ? 0 : FaceTheWay(slot, csBot, seconds, cmd);
            overruled |= facing;
            if (!asDrawn && facing == 0 && !BotBrainGrenades_Throwing(csBot)) {
                overruled |= WatchAngles(slot, csBot, players.data(), playerCount, self, snapshot.team, seconds, cmd);
            }
        }

        // A bot that breaks something or waits plans no throw meanwhile, and on a
        // ladder the view and the keys are the climb's.
        const bool climbs =
            !zbotRuns && (csBot->IsOnLadder() || (slot.routeResult.flags & BB_ROUTE_AIM) != 0);
        if ((!held && !talks) || BotBrainGrenades_Throwing(csBot)) {
            const bool wantsToMove = policyLeads && (policyForward != 0.0f || policySide != 0.0f);
            BotBrainGrenades_Update(csBot, g_world, SharedKnowledgeOf(csBot->m_iTeam), climbs,
                DescribeForThrow(csBot, slot, wantsToMove));
        }

        // A grenade that has just left the hand ends its throw first.
        if (!zbotRuns && !BotBrainGrenades_Throwing(csBot)) {
            if (breaks) {
                WeaponForBreaking(csBot, slot);
            } else {
                ChooseWeapon(csBot, slot);
            }
        }

        if (!zbotRuns) {
            int disciplined = 0;
            if (PlaysAsDrawn(slot)) {
                disciplined = DrawnButtons(csBot, cmd.viewangles, cmd.buttons, zbotCommand.buttons);
            } else {
                const float seconds = static_cast<float>(msec) / MillisecondsPerSecond;
                const int scope = SniperScopeButtons(csBot, slot, cmd.viewangles, seconds, zbotCommand.buttons);
                const int zbotButtons = (zbotCommand.buttons & ~IN_ATTACK2) | scope;
                disciplined = DisciplinedButtons(csBot, cmd.viewangles, cmd.buttons, zbotButtons);
            }

            const int kept = WithoutShotsAtMates(slot, csBot, cmd.viewangles, disciplined);
            heldShot = kept != disciplined;
            const int buttons = DefuseButtons(csBot, slot, kept, zbotCommand.buttons);
            if (((buttons ^ cmd.buttons) & IN_ATTACK) != 0 || csBot->IsUsingSniperRifle() || csBot->IsUsingGrenade()) {
                overruled |= BB_PART_FIRE;
            }

            // On the way to defuse, reload and use are not the policy's.
            if (((buttons ^ cmd.buttons) & (IN_RELOAD | IN_USE)) != 0) {
                overruled |= BB_PART_BUTTONS;
            }

            cmd.buttons = static_cast<unsigned short>(buttons);
            if (breaks || (held && RouteRides(slot))) {
                cmd.buttons = static_cast<unsigned short>(RouteButtons(slot, csBot, cmd.viewangles, buttons));
                overruled |= breaks ? BB_PART_FIRE : BB_PART_BUTTONS;
            } else if (talks && !held) {
                cmd.buttons = static_cast<unsigned short>(TalkButtons(slot, csBot, cmd.viewangles, buttons));
            } else if ((buttons & IN_USE) != 0 && IsHostageMap() && csBot->m_iTeam == CT
                && HostageTakesUse(csBot, cmd.viewangles)) {
                // The policy knows nothing of hostages: its press would have one that
                // follows stop, or follow somebody else.
                cmd.buttons = static_cast<unsigned short>(buttons & ~IN_USE);
                overruled |= BB_PART_BUTTONS;
            }
        }

        const Vector view = slot.hasView ? slot.view : cmd.viewangles;
        // A bot throwing keeps the policy's movement keys, but not its jumps
        // and ducks, which the movement part of a decision draws too.
        const unsigned short throwButtons = cmd.buttons;
        const bool throws =
            BotBrainGrenades_Command(csBot, view, static_cast<float>(msec) / MillisecondsPerSecond, climbs, cmd);
        if (throws) {
            overruled |= BB_PART_VIEW | BB_PART_FIRE | BB_PART_BUTTONS;
            if (((throwButtons ^ cmd.buttons) & (IN_JUMP | IN_DUCK)) != 0) {
                overruled |= BB_PART_MOVE;
            }

            if (policyLeads && !steered && !climbs) {
                overruled |= MoveForThrow(slot, csBot, zbotCommand, cmd, mover);
            }
        }

        // After everything that turns or bends the movement.
        const bool ruledKeys = cmd.forwardmove != policyForward || cmd.sidemove != policySide;
        if (!zbotRuns && ruledKeys) {
            SetMoveKeys(cmd);
        }

        // Not where a moment's delay has the bot fall or miss a jump.
        const bool exactKeys =
            zbotRuns || steered || held || climbs || mover == BotMover::Edge || mover == BotMover::Route;
        if (!exactKeys) {
            overruled |= LetGoFirst(slot, ruledKeys, cmd);
        }

        RewardCrosshair(csBot, slot);
        ChargeForBeside(csBot, mover, policyLeads, static_cast<float>(msec) / MillisecondsPerSecond);
        ChargeForReturn(csBot, slot, mover == BotMover::Policy);
        // What else had the bot meanwhile may have taken it far from the point.
        slot.watching = slot.watching && slot.lookedOut;
        if (slot.hasView) {
            slot.turnLimit.Turned(
                gpGlobals->time, static_cast<float>(NormalizeAngle(cmd.viewangles.y - slot.view.y)));
        }

        // ExecuteCommand turns the player model to v_angle before running the command.
        slot.view = cmd.viewangles;
        slot.hasView = true;
        bot->pev->v_angle = cmd.viewangles;
        bb_bot_overrule(brain, overruled);
        if (!zbotRuns) {
            ReportPush(slot, csBot, players[self], cmd);
        }

        BotBrainNavWatch watch;
        watch.mover = mover;
        watch.policyKeys = policyForward != 0.0f || policySide != 0.0f;
        watch.zbotKeys = zbotCommand.forwardmove != 0.0f || zbotCommand.sidemove != 0.0f;
        watch.throwing = throws;
        watch.stands = stands;
        watch.decided = bb_bot_decisions(brain) != decisions;
        watch.noWay = slot.noWay;
        watch.sent = slot.sent;
        watch.destination = slot.destination;
        watch.stall = slot.stall;
        BotBrainNav_Watch(csBot, g_world, slot.routeResult, cmd, watch);
        if (!CSGameRules()->IsFreezePeriod()) {
            BotBrainSenses_Count(csBot, breaks, heldShot);
        }
    }

    if (learned) {
        CommandRuns(brain, snapshot, cmd, msec);
    }
}
