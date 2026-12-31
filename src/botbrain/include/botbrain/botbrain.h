#pragma once

// Bot brain: game-independent bot decision library.
//
// The host (the GameDLL adapter, or an offline demo tool) describes the world
// as plain snapshots and receives player input commands back. Nothing here
// depends on engine or GameDLL headers, so the same code runs in game and
// over recorded demos.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bb_world bb_world;
typedef struct bb_model bb_model;
typedef struct bb_looks bb_looks;
typedef struct bb_bot bb_bot;
typedef struct bb_recorder bb_recorder;
typedef struct bb_play_record bb_play_record;
typedef struct bb_coordinator bb_coordinator;
typedef struct bb_route bb_route;

typedef enum bb_result {
    BB_OK = 0,
    BB_INVALID_ARGUMENT = 1,
    BB_OUT_OF_MEMORY = 2,
    // The map or navigation data given to bb_world_create is malformed.
    BB_INVALID_MAP_DATA = 3,
    // The model data is malformed or was trained for other features.
    BB_INVALID_MODEL = 4,
} bb_result;

typedef enum bb_policy {
    // Returns the snapshot's fallback command unchanged.
    BB_POLICY_PASSTHROUGH = 0,
    // Runs a learned model; needs a world with map data and a model. Dead
    // bots and bots off the teams run the fallback command.
    BB_POLICY_LEARNED = 1,
} bb_policy;

typedef enum bb_team {
    BB_TEAM_UNASSIGNED = 0,
    BB_TEAM_TERRORIST = 1,
    BB_TEAM_CT = 2,
    BB_TEAM_SPECTATOR = 3,
} bb_team;

typedef enum bb_player_flags {
    BB_PLAYER_ALIVE = 1u << 0,
    BB_PLAYER_ON_GROUND = 1u << 1,
    BB_PLAYER_DUCKING = 1u << 2,
    BB_PLAYER_ON_LADDER = 1u << 3,
    BB_PLAYER_IN_WATER = 1u << 4,      // at least the feet are in water
    BB_PLAYER_BOT = 1u << 5,
    BB_PLAYER_FIRING = 1u << 6,        // fired a weapon in the last quarter second
    BB_PLAYER_HAS_BOMB = 1u << 7,      // carries the bomb, where the host knows it
    BB_PLAYER_BLIND = 1u << 8,         // a flash has blinded it: it sees nobody
} bb_player_flags;

typedef enum bb_round_flags {
    BB_ROUND_FREEZE_PERIOD = 1u << 0,
    BB_ROUND_BOMB_PLANTED = 1u << 1,
    BB_ROUND_BOMB_LOOSE = 1u << 2,     // the bomb lies dropped, at bb_round_state.bomb
} bb_round_flags;

typedef struct bb_vec3 {
    float x;
    float y;
    float z;
} bb_vec3;

// Angles are in degrees: x is pitch, y is yaw and z is roll.
typedef struct bb_player_state {
    int32_t entity_index;
    int32_t team;            // bb_team
    uint32_t flags;          // bb_player_flags
    bb_vec3 origin;
    bb_vec3 velocity;
    bb_vec3 view_angles;
    bb_vec3 punch_angles;
    float health;
    float armor;
    int32_t weapon_id;       // Counter-Strike WEAPON_* value, 0 without a weapon
    int32_t weapon_clip;     // -1 when the weapon has no clip
} bb_player_state;

typedef struct bb_round_state {
    uint32_t flags;          // bb_round_flags
    float time_remaining;    // seconds
    bb_vec3 bomb;            // the bomb's origin, with BB_ROUND_BOMB_LOOSE or BB_ROUND_BOMB_PLANTED
} bb_round_state;

// One player input command, matching the fields of the engine's usercmd_t
// that a bot can set.
typedef struct bb_command {
    bb_vec3 view_angles;
    float forward_move;
    float side_move;
    float up_move;
    uint16_t buttons;        // IN_* button bits
    uint8_t impulse;
    uint8_t msec;            // command duration in milliseconds
} bb_command;

// How far ahead an intent's goal is: training data takes where a player
// stood this many seconds later.
#define BB_INTENT_GOAL_SECONDS 6.0f

typedef enum bb_intent_flags {
    // goal holds a place the bot means to be in about
    // BB_INTENT_GOAL_SECONDS. The policy goes to the map region around it,
    // and chooses its own line, spot and view there; a goal in the bot's own
    // region holds it there.
    BB_INTENT_GOAL = 1u << 0,
    // way_yaw tells where the way to where the bot is sent goes on from where it is now. The
    // policy is not told; bots with bb_bot_desc::keeps_way keep to it.
    BB_INTENT_WAY = 1u << 1,
} bb_intent_flags;

// What the bot means to do, which a learned policy turns into human input.
typedef struct bb_intent {
    uint32_t flags;     // bb_intent_flags
    bb_vec3 goal;       // a feet position: hull bottom, not origin; with BB_INTENT_GOAL
    float way_yaw;      // degrees, as bb_route_result::path_yaw; with BB_INTENT_WAY
} bb_intent;

typedef struct bb_snapshot {
    float time;                       // seconds since map start
    const bb_player_state *players;
    uint32_t player_count;
    uint32_t self;                    // index into players of the bot that thinks
    bb_round_state round;
    bb_command fallback;              // the command the host would run on its own
    bb_intent intent;                 // zero when the host has no plan
    // The coordinator of the bot's team, or null: the bot hears what its
    // team knows of enemies, as players hear callouts. Not stored in files.
    const bb_coordinator *team;
} bb_snapshot;

// Map data is optional: a world without it still runs policies that need no
// map. When given, both the map (.bsp) and its navigation mesh (.nav) are
// required; the world copies what it needs and the data may be freed after
// bb_world_create returns. Threat data (a .bbthreat file built for the same
// map and mesh) is optional with map data; a world refuses threats that do
// not fit its map and runs without them.
typedef struct bb_world_desc {
    const char *map_name;
    const uint8_t *bsp_data;
    uint32_t bsp_size;
    const uint8_t *nav_data;
    uint32_t nav_size;
    const uint8_t *threat_data;
    uint32_t threat_size;
    const uint8_t *ways_data;    // a .bbways file learned on the same map; optional
    uint32_t ways_size;
} bb_world_desc;

// How good a learned bot is. Zero in every field plays as the policy and its
// rules do on their own.
typedef struct bb_skill {
    // Seconds an enemy is in the bot's sight and view before it exists for the bot, 0 to 1. Above 0
    // an enemy with a clear line to the bot from outside its view does not exist for it either.
    float reaction;
    // Seconds within which its turns toward an enemy rather do not pass it,
    // 0.1 to 1, 0 meaning 0.1: the longer, the slower it turns onto one.
    float settle;
    float preaim_cut;    // how much less it looks where enemies show up, 0 (as today) to 1 (not at all)
} bb_skill;

// The rules that scale a learned bot's odds before each draw, beside the onset.
typedef enum bb_odds {
    BB_ODDS_WALL = 1u << 0,           // turn sooner and press forward less at a wall
    BB_ODDS_LOOSE_FIRE = 1u << 1,     // open fire less with the crosshair off the enemy
    BB_ODDS_TRAVEL = 1u << 2,         // let go of forward less on the way
    BB_ODDS_QUIET_PITCH = 1u << 3,    // move the pitch less with no enemy about
    BB_ODDS_THREAT = 1u << 4,         // turn toward where enemies show up
    BB_ODDS_FIGHT = 1u << 5,          // turn toward the enemy in sight
    BB_ODDS_LOST = 1u << 6,           // turn toward an enemy just lost
    BB_ODDS_CORNER = 1u << 7,         // turn toward the corner a known enemy would come round
    BB_ODDS_WALLBANG = 1u << 8,       // open fire through a wall
    BB_ODDS_SPIN = 1u << 9,           // turn less far one way
    BB_ODDS_ALL = (1u << 10) - 1,
} bb_odds;

// What a learned bot does with held looks: a direction to look
// in that lasts, chosen by networks that learned from people, where the policy
// draws every turn anew. A bot has a look unless it saw an enemy or was hurt in
// the last 1.5 seconds; while it has one, BB_ODDS_THREAT, BB_ODDS_CORNER and
// BB_ODDS_SPIN do not apply. Looks draw their own random numbers.
typedef enum bb_looks_mode {
    BB_LOOKS_OFF = 0,
    BB_LOOKS_REIN = 1,        // the policy turns, and turns that leave the look lose odds
    BB_LOOKS_STEER = 2,       // the look turns the view, and the policy keeps movement and buttons
} bb_looks_mode;

typedef struct bb_bot_desc {
    bb_policy policy;
    const bb_model *model;   // BB_POLICY_LEARNED only; must outlive the bot
    uint32_t seed;           // seeds the bot's random choices
    // BB_POLICY_LEARNED only: divides the model's view rate, movement key and
    // walk logits before every draw; buttons are drawn as learned. 1 draws as
    // the model learned, lower values favour its likelier choices and keep a
    // bot from acting on rare draws; 0 (the zero-initialized default) means 1.
    // Negative and non-finite values are refused.
    float temperature;
    // BB_POLICY_LEARNED only: after a decision that held the view's yaw or
    // pitch still, or a movement key released, scales the odds of starting
    // to turn it or to press it. Bots wander into situations their players
    // rarely met and start to act there far more often than people do; below
    // 1 they wait as people wait, then act alike. 1 draws as the model
    // learned; 0 (the zero-initialized default) means 1. Values above 1,
    // negative and non-finite values are refused.
    float onset;
    // BB_POLICY_LEARNED only, optional: receives every decision the bot
    // makes, with the rewards and overrules the host reports for it. Must
    // outlive the bot.
    bb_recorder *recorder;
    // Used by BB_POLICY_LEARNED only. Values out of range are refused.
    bb_skill skill;
    // BB_POLICY_LEARNED only: the bb_odds left out, for policies that learned
    // to do without them. Other bits are refused.
    uint32_t odds_off;
    // BB_POLICY_LEARNED only: the networks of held looks, which must outlive the
    // bot, and a bb_looks_mode, which without them must be BB_LOOKS_OFF. Half of
    // all seeds look as professionals do and half as players on public servers.
    const bb_looks *looks;
    uint32_t looks_mode;
    // With BB_LOOKS_REIN: the factor on the odds of a turn that leaves the
    // look, up to 1; 0 (the zero-initialized default) means 0.3. Negative and
    // non-finite values and those above 1 are refused.
    float looks_rein;
    // BB_POLICY_LEARNED with a model of version 1 only: with 1, and no enemy about, the bot
    // stops more often under cover and less in the open, and goes on sooner there, as
    // the world's files say (bb_world_load_open_places and bb_world_load_stops; nothing
    // without both). 0 stops as the model learned; other values are refused.
    uint32_t stops;
    // With looks only: with 1 a bot that stands with no enemy about looks past the
    // walls next to it, as people do: a side where something solid is within 150 units before its
    // eyes hardly counts as one where an enemy may come into sight. 0 looks as the looks learned;
    // other values are refused.
    uint32_t wall_looks;
    // BB_POLICY_LEARNED with a model of version 1 only: with 1, a bot that runs with no enemy about
    // presses the movement keys that lead along its way (BB_INTENT_WAY) more often, and those that lead
    // back less often. 0 draws them as the model learned; other values are refused.
    uint32_t keeps_way;
} bb_bot_desc;

// Parts of a bot's command a host can replace with its own.
typedef enum bb_part {
    BB_PART_VIEW = 1u << 0,
    BB_PART_MOVE = 1u << 1,       // movement keys, walk, jump and duck
    BB_PART_FIRE = 1u << 2,
    BB_PART_BUTTONS = 1u << 3,    // every other button
} bb_part;

// Worlds own per-map knowledge. Destroy every bot of a world before the world.
bb_result bb_world_create(const bb_world_desc *desc, bb_world **out_world);
void bb_world_destroy(bb_world *world);
// Whether bb_world_create could read this map (.bsp) if it were given a navigation mesh
// for it: BB_OK, or BB_INVALID_MAP_DATA. BB_INVALID_ARGUMENT for null data.
bb_result bb_map_check(const uint8_t *bsp_data, uint32_t bsp_size);
const char *bb_world_map_name(const bb_world *world);
// The map's CRC as demos record it; 0 without map data or for a null world.
uint32_t bb_world_map_crc(const bb_world *world);
// Tells the world that a new round begins: what stood in a way in the last
// one is back in place, what was blocked is tried again, routes start
// afresh, and smoke is gone. Call it once a round, when players are put at their spawns. Ignored
// for a null world.
void bb_world_new_round(bb_world *world);

typedef enum bb_brush_flags {
    BB_BRUSH_GONE = 1u << 0,         // not solid now
    BB_BRUSH_BREAKABLE = 1u << 1,    // a player's weapon can break it now
} bb_brush_flags;

typedef struct bb_brush_state {
    uint32_t model;      // brush model number, N of the entity's "*N"
    uint32_t flags;      // bb_brush_flags
    float health;        // with BB_BRUSH_BREAKABLE
    bb_vec3 origin;      // the entity's origin now
    bb_vec3 velocity;
} bb_brush_state;

// The brush models whose live state the world's navigation depends on, what
// players can break and the lifts, in ascending order: writes up to capacity of them and returns how many there
// are. 0 without map data or for a null world.
uint32_t bb_world_brushes(const bb_world *world, uint32_t *models, uint32_t capacity);
// Tells the world how those brushes are now. States stay until told again,
// also over a new round; models bb_world_brushes does not list are ignored,
// and of two states for one model the last counts. A brush never told of
// counts as intact and unbreakable, and a lift never told of is not taken. Tell
// where lifts are every server frame. BB_INVALID_ARGUMENT, with nothing
// changed, for a null world, null brushes with a count, or a value that is
// not finite.
bb_result bb_world_set_brushes(bb_world *world, const bb_brush_state *brushes, uint32_t count);
// Tells the world where all players are, for ways that depend on others. Call
// it once per server frame, before the frame's first bb_route_update. Without
// it, or half a second after the last call, nobody takes turns on ladders or
// looks for room on a lift.
// Players that are dead, on neither team or not at a finite place and velocity
// are left out. BB_INVALID_ARGUMENT, with nothing changed, for a null world,
// null players with a count, or a time that is not finite.
bb_result bb_world_set_players(bb_world *world, const bb_player_state *players, uint32_t count, float time);

// The cloud of a smoke grenade that has burst, a sphere.
typedef struct bb_smoke {
    bb_vec3 center;
    float radius;
} bb_smoke;

// As many clouds as a world keeps.
#define BB_MAX_SMOKES 32

// Tells the world which clouds block sight now; they replace those told before.
// A sight line is blocked once more than 0.7 of a cloud's radius of it lies in
// smoke, over all clouds. Call it once per server frame, before the frame's
// first coordinator update or bot. A new round clears them.
// BB_INVALID_ARGUMENT, with nothing changed, for a null world, null clouds with
// a count, more than BB_MAX_SMOKES, a value that is not finite or a radius
// that is not positive.
bb_result bb_world_set_smoke(bb_world *world, const bb_smoke *clouds, uint32_t count);

// How many of the learned ways it was given the world's navigation uses: those a
// simulated player crosses on this map. 0 when they were learned on another
// version of the map, without any, or for a null world.
int bb_world_ways(const bb_world *world);
// A checksum of the navigation the world generated, but for the links of learned ways,
// to tell the logs of one graph from those of another. Worked out at each call. 0
// without navigation or for a null world.
uint32_t bb_world_graph_id(const bb_world *world);
// Whether the world took the threat data it was given; 0 for a null world.
int bb_world_has_threats(const bb_world *world);
// How often a player of team (BB_TEAM_TERRORIST or BB_TEAM_CT) standing at
// position first saw an enemy in the recordings the world's threats came
// from, per minute spent there: 0 where they never did, negative without
// threats for the world's map.
float bb_world_threat_rate(const bb_world *world, int team, bb_vec3 position);
// Places a world's threats keep for each team and area, the likeliest first.
#define BB_THREAT_PLACES 3
// The slot-th place (0 to BB_THREAT_PLACES - 1) where players of team
// standing at position first saw enemies: the share of their first sightings
// there in out_share and the mean head position of those enemies in
// out_point. Returns 0, leaving both alone, for an empty or unknown slot and
// without threats for the world's map.
int bb_world_threat_place(const bb_world *world, int team, bb_vec3 position, int slot, bb_vec3 *out_point,
    float *out_share);
// Whether an enemy of team's can have run from its spawn to where its head
// would be at position, round_seconds after the freeze time ended: 0 when none
// can be there yet, 1 when one can or when that is unknown. The way is measured
// from position to the spawn: where the way out drops down a ledge the way
// back is longer, and the answer comes some seconds late (3 on de_nuke).
int bb_world_enemy_can_reach(const bb_world *world, int team, bb_vec3 position, float round_seconds);
// Gives the world how often enemies are near each place over a round (a .bbpresence
// file built for the same map and mesh). BB_INVALID_ARGUMENT for null arguments;
// BB_INVALID_MAP_DATA for a file that is broken or does not fit, which leaves
// the world without any.
bb_result bb_world_load_presence(bb_world *world, const uint8_t *data, uint32_t size);
// How often a living enemy of team's was within 1000 units of point in the
// recordings, round_seconds after the freeze time ended, as a share from 0 to 1 in
// out_share. Returns 0, leaving it alone, when the world was not given that.
int bb_world_enemy_share(const bb_world *world, int team, bb_vec3 point, float round_seconds, float *out_share);

// Gives the world where people throw grenades (a .bbnadeplaces file recorded on
// the same map); as bb_world_load_presence.
bb_result bb_world_load_nade_places(bb_world *world, const uint8_t *data, uint32_t size);
#define BB_NADE_VIEWS 4
// A place people threw one kind of grenade at.
typedef struct bb_nade_place {
    int32_t weapon_id;       // of an explosive, a flash or a smoke
    bb_vec3 burst;           // where the throw in the middle of the others went off
    int32_t throws;          // how many went there
    int32_t view_count;
    // The views of those thrown nearest to the asker, the nearest first; z is 0.
    bb_vec3 views[BB_NADE_VIEWS];
} bb_nade_place;
// The places people of team threw at from within 250 units of origin (a player's)
// and 10 s of round_seconds after the freeze time ended, with the bomb down or not
// as planted says, the most often used first, in out_places. Returns how many
// there are, at most capacity; 0 when the world was not given any.
int bb_world_nade_places(const bb_world *world, int team, bb_vec3 origin, float round_seconds, int planted,
    bb_nade_place *out_places, int capacity);

// Gives the world where people look and where enemies come into sight there (a .bbplaces
// file built for the same map), for models that know places; as bb_world_load_presence.
// Without it such models go by the shape of a place.
bb_result bb_world_load_places(bb_world *world, const uint8_t *data, uint32_t size);
// Whether the world was given that.
int bb_world_has_places(const bb_world *world);

// Gives the world how open each place is to where enemies usually are (a .bbopen file
// built for the same map), and what bots with bb_bot_desc::stops make of it (a .bbstops
// file, for every map); as bb_world_load_presence, but that the second needs no map data.
bb_result bb_world_load_open_places(bb_world *world, const uint8_t *data, uint32_t size);
bb_result bb_world_load_stops(bb_world *world, const uint8_t *data, uint32_t size);
// Whether the world was given both.
int bb_world_has_stops(const bb_world *world);

// Models are learned policies, independent of maps. Destroy every bot that
// uses a model before the model.
bb_result bb_model_create(const uint8_t *data, uint32_t size, bb_model **out_model);
void bb_model_destroy(bb_model *model);
// The version of the model's file, 1 or 2; 0 for a null model. A model of version 2
// plays as it was drawn: its bots decide at the model's own pace and turn evenly from one
// decision to the next, and of bb_bot_desc only the seed and the skill's reaction
// apply to them. A recorder gets nothing from them: a rollout has no room for what
// they go by. Such a file can hold three parts more, each on its own:
// - networks that tell the shape of places, with which its bots are told of places
//   (bb_model_knows_places) by the world's table (bb_world_load_places) or, without one,
//   by that shape;
// - people's habits, of which a bot draws one person's for each life, by its seed;
// - the numbers of a coordinator that goes by its bots' ways, which only
//   bb_coordinator_plan_by_course reads.
uint32_t bb_model_version(const bb_model *model);
// The seconds from one decision of the model's bots to the next; 0 for a null model.
float bb_model_decision_seconds(const bb_model *model);
// Whether the model is told of the places its bots are at; 0 for a null model. For any other
// model a table of places is of no use.
int bb_model_knows_places(const bb_model *model);

// Reads a file of held looks (.bbintent, tools/botbrain_intent.py), which fits
// every map. Destroy every bot that uses it first. It remembers what can be seen
// from where on the maps it knows, so bots that share one think on one thread.
bb_result bb_looks_create(const uint8_t *data, uint32_t size, bb_looks **out_looks);
void bb_looks_destroy(bb_looks *looks);

bb_result bb_bot_create(bb_world *world, const bb_bot_desc *desc, bb_bot **out_bot);
void bb_bot_destroy(bb_bot *bot);
// Returns BB_POLICY_PASSTHROUGH for a null bot.
bb_policy bb_bot_policy(const bb_bot *bot);
// Changes the bot's skill from its next decision on; it keeps what it knows. An
// enemy it has noticed stays noticed, and time in sight before the change counts.
// BB_INVALID_ARGUMENT, leaving the skill as it was, for a null bot or skill
// or a value out of range.
bb_result bb_bot_set_skill(bb_bot *bot, const bb_skill *skill);

// Recorders write what learned bots decided and what came of it to a rollout
// file, which tools/botbrain_rl.py learns from; path is created or replaced.
// Destroy every bot that uses a recorder before the recorder.
bb_result bb_recorder_create(const char *path, bb_recorder **out_recorder);
void bb_recorder_destroy(bb_recorder *recorder);

// Starts the bot afresh, as after a death, when the host moved it somewhere
// it could not have walked to, such as its spawn at a new round: what it saw
// and did before no longer applies, and a recorded bot's episode ends.
void bb_bot_forget(bb_bot *bot);
// Tells the bot that a shot or a stab of the enemy with this entity index hurt it. At its
// next decision it takes that enemy to have been heard then, where it stands if that is
// nearer than 300 units and otherwise in the middle of its area, and notices it no sooner
// for that. No other bot learns of it. It changes nothing for a bot with a
// bb_skill::reaction of 0, about an enemy that the bot itself saw within the last
// second or sees and has noticed at the next decision, and before a bot's first decision
// of a life. An entity that is no live enemy in the next decision's snapshot is ignored,
// so is a null bot. A bot with held looks also lets go of the one it has.
void bb_bot_hurt(bb_bot *bot, int entity_index);
// Credits reward to the decision a recorded bot holds: what came of it, such
// as damage dealt or taken. Ignored for bots without a recorder and before
// a bot's first decision of a life.
void bb_bot_reward(bb_bot *bot, float reward);
// The same for what the host pays for where the bot's view was, such as how far off an
// enemy came into sight. Ignored while held looks turn the view (BB_LOOKS_STEER) and in the
// first decision after: the policy did not turn it, and its keys would be paid for that.
void bb_bot_reward_view(bb_bot *bot, float reward);
// Tells a bot that the host replaced parts (bb_part bits) of the commands of the
// decision it holds. Its recorder learns nothing about those parts from it, and
// after BB_PART_VIEW the bot's next turn does not go on from its own last speed.
void bb_bot_overrule(bb_bot *bot, uint32_t parts);
// Tells a bot what the game ran in place of the last command it gave, whoever made it. A bot whose
// model draws whole turns is shown its past, and that is the turn really made and the keys really held,
// as in the recordings it learned from. Not told, it takes its own command to have run, and the
// fallback of the snapshot where bb_bot_think failed. Changes nothing for bots of version 1.
void bb_bot_ran(bb_bot *bot, const bb_command *command);

// How many decisions the bot's learned policy has made since the bot was created: a
// command between two of them carries the last one out. 0 for a null bot.
uint32_t bb_bot_decisions(const bb_bot *bot);

// What a learned bot's rules had to go by in a decision.
typedef enum bb_decision_basis {
    BB_BASIS_THREAT_PLACE = 1u << 0,      // with no enemy about, a place to watch where enemies show up
    BB_BASIS_ENEMY_IN_SIGHT = 1u << 1,
    BB_BASIS_ENEMY_LOST = 1u << 2,        // an enemy it just lost sight of, and where it should be now
    BB_BASIS_ENEMY_KNOWN = 1u << 3,       // an enemy out of sight, and where it would come into it
    BB_BASIS_LOOK = 1u << 4,              // a held look (bb_bot_desc::looks)
    BB_BASIS_STOPS = 1u << 5,             // with no enemy about, a place people stop at more or less (stops)
    BB_BASIS_WAY = 1u << 6,               // on the run with no enemy about, where its way leads (keeps_way)
} bb_decision_basis;

// The bb_decision_basis bits of the bot's latest decision, to tell what a replay
// or a log covers. 0 before a bot's first decision and for a null bot.
uint32_t bb_bot_decision_basis(const bb_bot *bot);

// What a learned bot knows of one enemy, as of its latest decision. In sight means a clear
// line to it, with neither smoke nor a flash hiding it, and within the bot's view.
typedef struct bb_known_enemy {
    int entity_index;
    int noticed;          // in sight now, and for as long as bb_skill::reaction asks
    int pending;          // in sight now, but not yet long enough; never with a reaction of 0
    float noticed_time;   // when it last was noticed, a snapshot's time; below 0 when never
    // Where the bot last knew it, a player's origin: where it saw it, or the middle of the
    // area where a teammate saw it, the team heard it or it hurt the bot, though one that hurt
    // it from nearer than 300 units is where it stood. All zero for one it never knew. That an
    // enemy is pending does not move it: also after the 5 seconds below it is still the old
    // place, unless the team hears the enemy fire or it hurts the bot.
    bb_vec3 position;
} bb_known_enemy;

// Writes up to capacity of the enemies the bot has pending or knows, in ascending order of
// entity index, and returns how many there are. It knows those it noticed, that hurt it, or
// that its team called out, within the last 5 seconds, as its policy does; what is called out
// counts as half a second old when it comes, so it lasts 4.5 seconds. A dead enemy is not among
// them from the first decision that finds it dead. One that is gone from the snapshot is
// neither noticed nor pending, and is known for the rest of those 5 seconds, like one
// out of sight. 0 for a null or pass-through bot, before a bot's first decision, and while
// it is dead or after bb_bot_forget. With a null out nothing is written.
uint32_t bb_bot_known_enemies(const bb_bot *bot, bb_known_enemy *out, uint32_t capacity);

// Produces the bot's next command. On failure out_command is left unchanged,
// and the host should run its fallback command.
bb_result bb_bot_think(bb_bot *bot, const bb_snapshot *snapshot, bb_command *out_command);

// Play records write what players did, as a spectator would see it, to a play
// file, from which bots are told from people; path is created or replaced, and
// its layout is in play_record.h. They need a world with map data and change
// nothing of how bots play. Destroy every play record before its world.
// BB_INVALID_ARGUMENT for null arguments and a path that cannot be written,
// BB_INVALID_MAP_DATA for a world without map data, BB_OUT_OF_MEMORY.
bb_result bb_play_record_create(bb_world *world, const char *path, bb_play_record **out_record);
void bb_play_record_destroy(bb_play_record *record);
// Adds the command the game ran for snapshot.self, after every rule of the
// host; call it for each command, also while the player is dead. Its view is
// the command's, whatever the snapshot has, and its movement keys are read from
// its buttons, not its move values. Recording stops, without an error, at the
// first write that fails. BB_INVALID_ARGUMENT, with nothing recorded, for
// null arguments, a snapshot or command with values that are not finite, and a
// self that is no player's entity index (1 to 32).
bb_result bb_play_record_add(bb_play_record *record, const bb_snapshot *snapshot, const bb_command *command);

// Coordinators send the players of one team (BB_TEAM_TERRORIST or
// BB_TEAM_CT) where a team of players would go: what the team's players see
// they share, and every few seconds the coordinator gives each live player a
// region of the map to head for. model_data is a coordinator file
// (tools/botbrain_team_train.py), which fits every map with navigation
// data; it is copied. Without a model (model_data null, model_size 0) the
// coordinator only shares what the team knows and sends nobody anywhere.
// Coordinators steer bots only: nothing of them reaches players. Destroy
// every coordinator of a world before the world.
bb_result bb_coordinator_create(bb_world *world, const uint8_t *model_data, uint32_t model_size, int team,
    uint64_t seed, bb_coordinator **out_coordinator);
void bb_coordinator_destroy(bb_coordinator *coordinator);
// From now on the coordinator goes by its bots' own ways too, if the model holds the numbers
// for that: for each bot it weighs every region by how much of the bot's last 2 s of way led
// there. They are copied. Returns whether it does; with another model, or null, it goes by its
// own file alone again, as at first. Leaves alone what it tells of people.
int bb_coordinator_plan_by_course(bb_coordinator *coordinator, const bb_model *model);
// The same by numbers that were learned from people, for a model that holds none, and only
// while the team knows of no enemy: none was seen or heard in the last 5 s. A later
// bb_coordinator_plan_by_course ends it. Ignored for a null coordinator.
void bb_coordinator_plan_by_people(bb_coordinator *coordinator);
// Tells the coordinator where every player is, at the server time in
// seconds; call it often (ten times a second) and in time order.
void bb_coordinator_update(bb_coordinator *coordinator, const bb_player_state *players, uint32_t player_count,
    const bb_round_state *round, float time);
// Which enemies (bit entity_index - 1) the player at spotter has noticed and sees, for a
// player slower to notice than the coordinator's own test. Of those the test has it see it
// calls out these alone, from the next update on, until told again or cleared, also over
// rounds. Enemies it hears fire are called out all the same. Ignored for a null
// coordinator and a spotter that is no player's entity index (1 to 32).
void bb_coordinator_set_noticed(bb_coordinator *coordinator, int spotter, uint32_t enemies);
// Whether a player of the team saw a live enemy within reach units of point, this
// round and in the last seconds before time; 0 for a null coordinator.
int bb_coordinator_saw_enemy(const bb_coordinator *coordinator, bb_vec3 point, float reach, float seconds, float time);
// The player at spotter is judged as everybody else again, by the coordinator's test alone.
void bb_coordinator_clear_noticed(bb_coordinator *coordinator, int spotter);
// The region the bot with entity_index is sent to (for a player without
// BB_PLAYER_BOT, the region it is taken to be heading for), with the feet
// position of its centre in out_point, or -1 when it is sent nowhere.
int bb_coordinator_destination(const bb_coordinator *coordinator, int entity_index, bb_vec3 *out_point);
// Where the bot with entity_index should go to back up a teammate in a fight
// or trade one who fell in the last few seconds, as a feet position in
// out_feet: the two nearest bots within 1200 units of each are sent, each to
// the nearest it is wanted at, and not while it is in a fight itself or was within
// the last second. One that is sent stays with that teammate until 3 s after his
// last shot or his death. A player, bot or person, is in a fight when it fires
// (BB_PLAYER_FIRING) and itself saw an enemy within the last second; a shot at
// nothing calls nobody and holds nobody back. Returns that teammate's entity index,
// or 0, leaving out_feet alone, when it is not needed. Works without a model.
int bb_coordinator_support(const bb_coordinator *coordinator, int entity_index, bb_vec3 *out_feet);
typedef enum bb_bomb_role {
    BB_BOMB_ROLE_NONE = 0,
    BB_BOMB_ROLE_FETCH = 1,          // pick up the dropped bomb
    BB_BOMB_ROLE_GUARD_LOOSE = 2,    // guard the dropped bomb from terrorists
    BB_BOMB_ROLE_GUARD_PLANTED = 3,  // guard the planted bomb from counter-terrorists
} bb_bomb_role;

// The bomb role of the bot with entity_index (a bb_bomb_role). The
// terrorist bot nearest a dropped bomb fetches it, unless a person of its
// team stands within 500 units of it; the counter-terrorist bot nearest a
// dropped bomb its team has seen guards it; once the bomb is planted, every
// terrorist bot guards it. A bot keeps its role while the bomb stays where
// it is and the bot lives. Bots that fire are not given a new role. Works
// without a model.
int bb_coordinator_bomb_role(const bb_coordinator *coordinator, int entity_index);
// Whether a terrorist coordinator's team takes a bomb site now: with 45 s or
// less of the round left, the bomb not planted and a live terrorist carrying
// it (BB_PLAYER_HAS_BOMB), every bot of the team, the carrier too, goes to
// the site the carrier was nearest when the execute began, whose point is
// out_feet. Returns 0, leaving out_feet alone, otherwise. Works without a
// model.
int bb_coordinator_execute(const bb_coordinator *coordinator, bb_vec3 *out_feet);
// Whether the bot with entity_index, of a counter-terrorist coordinator's
// team, rotates to a bomb site the enemy hit: two or more enemies the team
// saw or heard within 1000 units' walk of it in the last 5 s, the bomb not
// down. The team's bots farther from it go, all but the player nearest the
// other site while three or more live, for 20 s after the last such
// callout; out_feet is the site's point. Returns 0, leaving out_feet alone,
// otherwise. Works without a model.
int bb_coordinator_rotate(const bb_coordinator *coordinator, int entity_index, bb_vec3 *out_feet);
// Whether the counter-terrorist with entity_index holds where it is before
// retaking the planted bomb at bomb_feet, which blows in bomb_seconds_left,
// defusing taking defuse_seconds: players regroup rather than walk in one at
// a time. Within 1000 units of the bomb a player holds while fewer than two
// of its team (or all of them, if fewer live) stand within 1300, unless the
// time left is too short to wait; its feet now go to out_hold. Returns 0,
// leaving out_hold alone, otherwise. Works without a model.
int bb_coordinator_retake(const bb_coordinator *coordinator, int entity_index, bb_vec3 bomb_feet,
    float bomb_seconds_left, float defuse_seconds, bb_vec3 *out_hold);

// A living hostage that is not yet rescued.
typedef struct bb_hostage {
    int32_t entity_index;
    bb_vec3 feet;
    int32_t leader;      // entity index of the player it follows, or 0
} bb_hostage;

#define BB_MAX_HOSTAGES 12
#define BB_MAX_RESCUE_POINTS 4

typedef enum bb_hostage_role {
    BB_HOSTAGE_ROLE_NONE = 0,
    BB_HOSTAGE_ROLE_FETCH = 1,   // go to a free hostage and have it follow
    BB_HOSTAGE_ROLE_RESCUE = 2,  // lead those that follow to a rescue zone
} bb_hostage_role;

// Tells a counter-terrorist coordinator the hostages and the middles of the rescue
// zones, for the updates after it; without a call there are none. Copied. Refuses,
// and keeps what it had, too many, positions that are not finite, and hostages whose
// entity index is not positive or whose leader is no player's index or 0.
bb_result bb_coordinator_set_hostages(bb_coordinator *coordinator, const bb_hostage *hostages, uint32_t count,
    const bb_vec3 *rescue_points, uint32_t rescue_count);
// The role (a bb_hostage_role) of the bot with entity_index; with FETCH
// out_hostage, if given, is the hostage's entity index. One bot at a time fetches a
// free hostage, the one with the shortest walk to it, unless a person of its team has
// stood within 500 units of the hostage for less than 10 s; a bot that hostages follow
// leads them to a rescue zone, or fetches another free one first where that is nearer
// and the round leaves time for both. A bot keeps its role until it is done, dies or
// loses its hostages. Bots that fire are not sent to fetch. Works without a model.
int bb_coordinator_hostage_role(const bb_coordinator *coordinator, int entity_index, int32_t *out_hostage);
// Whether the player with entity_index should stand and wait for hostages that follow
// it: one is over 500 units away, until all are within 200, for at most 10 s at a time
// and not again for 3 s after that.
int bb_coordinator_waits_for_hostages(const bb_coordinator *coordinator, int entity_index);

// The region of the navigation area under position, or -1 without map data.
int bb_world_region(const bb_world *world, bb_vec3 position);
// A spot in region for a player to hold, a feet position in out_spot: one of
// the navigation mesh's hiding spots there, sniper spots first when sniper is
// nonzero, picked by seed. Returns 0, leaving out_spot alone, when the region
// has none.
int bb_world_hold_spot(const bb_world *world, int region, int sniper, uint32_t seed, bb_vec3 *out_spot);

typedef enum bb_movement_flags {
    // The player fights, is under fire or has its hands full: its route
    // breaks nothing meanwhile, and the time for that does not run. Nor does it
    // have the player wait for a ladder, though that time runs, and it begins no
    // climb out of turn.
    BB_MOVEMENT_BUSY = 1u << 0,
    // The player breaks what stands in its way where that is quicker. Without
    // it routes still use the ways that others broke open.
    BB_MOVEMENT_BREAKS = 1u << 1,
    // The player plans around what others found blocked, and tells them what
    // it finds (bb_route_push).
    BB_MOVEMENT_SHARES_BLOCKS = 1u << 2,
    // The player takes turns with its team on ladders (bb_world_set_players):
    // it waits before one that is in use, and does not climb into teammates.
    BB_MOVEMENT_LADDER_TURNS = 1u << 3,
    // The player takes learned ways: moves people were seen to make. Without it
    // one on its run-up gives the way up, which is no failure.
    BB_MOVEMENT_WAYS = 1u << 4,
    // The player takes lifts (bb_world_set_brushes). Without it one that waits
    // for a lift gives the ride up, which is no failure.
    BB_MOVEMENT_RIDES = 1u << 5,
    // The game or the host holds the player still, as in the freeze period: its
    // route shows the way but begins no move, and no move's time runs. One under
    // way ends without an event once the player stands on the ground, unless it
    // is a climb or a lift ride: after that the route leads on from there.
    BB_MOVEMENT_FROZEN = 1u << 6,
    // A teammate stood in the player's line of fire at its last command, so
    // it did not shoot at what it breaks.
    BB_MOVEMENT_NO_SHOT = 1u << 7,
    // Hostages follow the player: ways they cannot take (ladders, gaps, learned
    // ways, crawling, jumps of 40 units and more) count as much longer.
    BB_MOVEMENT_ESCORTS = 1u << 8,
} bb_movement_flags;

// How a player moves on the server, for ways it can take: a jump's height
// follows from gravity and jump speed, a gap's length from them and the
// running speed, a safe fall from gravity.
typedef struct bb_movement {
    float gravity;       // units per second squared: sv_gravity times the player's gravity
    float max_speed;     // the player's maxspeed
    // Upward speed of a jump, sqrt(2 * 800 * jump_height); 0 for the
    // default 268.33 (jump_height 45).
    float jump_speed;
    uint32_t flags;      // bb_movement_flags
    // What is left of the last jump's stamina, in milliseconds (the engine's
    // fuser2), 0 for rested legs: a jump right after another is lower, so a route
    // has the player rest before one onto something high.
    float stamina_ms;
} bb_movement;

typedef enum bb_route_flags {
    // goal lies on a way to the destination.
    BB_ROUTE_PATH = 1u << 0,
    // The route moves the bot: a jump, gap, drop, ladder, learned way, ride or
    // teleport is under way, or the bot breaks something, waits, or has its turn on
    // a ladder and goes there. Toward move_yaw at move_speed, 0 to stand, with
    // buttons. After a climb it also moves the bot on, out of the way of the next
    // climber. It comes without BB_ROUTE_PATH while a climb or a ride goes on
    // although the destination was taken away, and while the bot only gets off a ladder it was caught on:
    // update the route also then, and do as it asks.
    BB_ROUTE_STEER = 1u << 1,
    // Climbing a ladder, the route also aims the view: view_angles, from the bot's
    // view as fast as people turn there. Set it before the keys: on the
    // ladder move_yaw is a multiple of 45 degrees from it, as keys are bits there.
    BB_ROUTE_AIM = 1u << 2,
    // Turn the view, at a player's pace, toward look: to where the bot breaks
    // something, to a lift or its button, or level again after a climb, then also
    // without any other flag.
    BB_ROUTE_LOOK = 1u << 3,
    // The bot breaks what stands in its way: draw a weapon that does it, and
    // attack while buttons says so, which is when view_angles of the player
    // are on it.
    BB_ROUTE_BREAK = 1u << 4,
    // With BB_ROUTE_BREAK: a knife reaches it.
    BB_ROUTE_KNIFE = 1u << 5,
    // The bot waits for its turn: goal is the place to wait at, where
    // BB_ROUTE_STEER leads it and has it stand. remaining is still the whole way.
    BB_ROUTE_WAIT = 1u << 6,
    // With BB_ROUTE_STEER: the bot waits for a lift, calls it, is on it or gets
    // off it. It must move as it is asked to: beside it is the shaft.
    BB_ROUTE_RIDE = 1u << 7,
    // With BB_ROUTE_STEER: the bot only walks, so the host may bend its way
    // around teammates. Without this flag it must move as it is asked to.
    BB_ROUTE_WALK = 1u << 8,
} bb_route_flags;

#define BB_BUTTON_ATTACK (1u << 0)  // IN_ATTACK
#define BB_BUTTON_JUMP (1u << 1)    // IN_JUMP
#define BB_BUTTON_DUCK (1u << 2)    // IN_DUCK
#define BB_BUTTON_USE (1u << 5)     // IN_USE

// The moves an event can name.
#define BB_ROUTE_MOVES 11
// The name of a move by its number in bb_route_event: "walk", "crouch",
// "drop", "jump", "crouchjump", "gap", "ladder", "way", "ride", "teleport" and
// "break"; "unknown" for any other number.
const char *bb_route_move_name(int32_t move);

typedef enum bb_route_event_kind {
    BB_ROUTE_EVENT_NONE = 0,
    BB_ROUTE_EVENT_LANDED = 1,    // a move ended where it should, or a breakable broke
    BB_ROUTE_EVENT_FAILED = 2,    // the route gave it up
} bb_route_event_kind;

typedef enum bb_route_cause {
    BB_ROUTE_CAUSE_TIME = 0,      // it did not land or break in time, or fell short
    // A teammate stood in the line of fire too long, or the turn on a ladder did
    // not come.
    BB_ROUTE_CAUSE_WAITED = 1,
    BB_ROUTE_CAUSE_TURNED_BACK = 2,    // a teammate was in the way on the ladder
    BB_ROUTE_CAUSE_JUMPED_OFF = 3,     // held on the ladder from both sides
} bb_route_cause;

// The longest rest an attempt tells of, in seconds.
#define BB_LONG_REST 9.9f

// What a player did on a move its route steered, for a log. A try begins when the
// player leaves the ground or gets onto the ladder, or is in the air already as the
// move begins; onto something higher only if the route had it jump or found it on its
// way up. Of several tries it tells of the first, or of a later one that rose more than 1 unit higher
// when the landing is above the takeoff.
typedef struct bb_route_attempt {
    int32_t known;           // 0 for a break, a ride, a teleport and a turn that never came
    int32_t tries;
    int32_t touched;         // whether it stood again after the try told of
    bb_vec3 took_off;        // feet when it last stood; with tries, as are the rest
    bb_vec3 touch;           // feet where it next stood; with touched
    float speed;             // on the ground plane as it left the ground
    float rest;              // seconds on the ground before, BB_LONG_REST at most
    float rose;              // highest feet over the move's from; to a lower landing the lowest
} bb_route_attempt;

// How a move the route steers, or breaking something, ended.
typedef struct bb_route_event {
    int32_t kind;            // bb_route_event_kind
    int32_t move;            // below BB_ROUTE_MOVES, see bb_route_move_name
    int32_t cause;           // bb_route_cause, with BB_ROUTE_EVENT_FAILED
    bb_vec3 from;            // the move's ends, feet positions
    bb_vec3 to;
    float seconds;           // since it began
    bb_route_attempt attempt;
    bb_vec3 at;              // the player's feet as it ended
} bb_route_event;

typedef struct bb_route_result {
    uint32_t flags;          // bb_route_flags
    bb_vec3 goal;            // feet position reach along the way, or its end; with BB_ROUTE_PATH
    float remaining;         // how far the way still runs; negative without one
    float move_yaw;          // degrees; with BB_ROUTE_STEER
    float move_speed;
    // Degrees toward the next point of the way, to walk the way where the
    // player does not walk it itself; with BB_ROUTE_PATH. Where that is a lift
    // and the player is BB_MOVEMENT_BUSY: toward the place to wait for it. Where that is
    // a gap that the player does not cross yet: toward the takeoff.
    float path_yaw;
    // BB_BUTTON_JUMP, BB_BUTTON_DUCK and, with BB_ROUTE_BREAK,
    // BB_BUTTON_ATTACK to hold. With BB_ROUTE_RIDE BB_BUTTON_USE, for the one
    // update in which the bot presses the button at look. Duck is also asked where standing does not
    // fit, with or without BB_ROUTE_STEER.
    uint16_t buttons;
    bb_vec3 view_angles;     // with BB_ROUTE_AIM
    bb_vec3 look;            // with BB_ROUTE_LOOK
    // Set for the one update in which a move ended, with or without a path:
    // read it before looking at flags.
    bb_route_event event;
    // The next point of the way, a feet position, and the move that leads there, see
    // bb_route_move_name; with BB_ROUTE_PATH.
    bb_vec3 next;
    int32_t next_move;
} bb_route_result;

// Routes lead one player over navigation the world generates from its map's
// geometry: the quickest way for how the player moves, pulled tight, planned
// again when the destination moves or the player strays. The player walks
// toward the route's goal itself; jumps, crouch jumps, gaps, drops, ladders,
// teleports and, with BB_MOVEMENT_WAYS and BB_MOVEMENT_RIDES, learned ways and
// lifts the route steers through. It leads nobody under a lift. With
// BB_MOVEMENT_BREAKS it also leads through what a player can break, and has the
// player break it. A move that
// failed, or a thing that did not break, is left out of the route's plans for
// a while; with BB_MOVEMENT_SHARES_BLOCKS so are, for every route of the world,
// ways that two players found blocked, unless there is no better one. With
// BB_MOVEMENT_LADDER_TURNS the players of a team take turns on ladders; one waits
// at most 10 s and then plans without that ladder for 20 s. When the
// player is put somewhere else, a new round begins or the route was not updated
// for a second, it plans afresh from where the player is. Needs a world with map
// data. Destroy every route of a world before the world.
bb_result bb_route_create(bb_world *world, bb_route **out_route);
void bb_route_destroy(bb_route *route);
// Where the route leads, as a feet position; null for nowhere. A player on a
// ladder is still led to the end of its climb.
void bb_route_set_destination(bb_route *route, const bb_vec3 *feet);
// Advances the route for the player self at time (seconds), with its goal
// reach units along the way.
bb_result bb_route_update(bb_route *route, const bb_player_state *self, const bb_movement *movement, float time,
    float reach, bb_route_result *out_result);

// What stands in the way of a player that does not get on.
typedef enum bb_obstacle {
    BB_OBSTACLE_NONE = 0,      // nothing found; counts as a person
    BB_OBSTACLE_MAP = 1,       // the world, or a brush at rest
    BB_OBSTACLE_PERSON = 2,    // a player or a hostage
    BB_OBSTACLE_MOVING = 3,    // a door or lift under way
} bb_obstacle;

// The share of its speed below which a player that pushes is not getting on.
#define BB_PUSH_STUCK_SHARE 0.25f

// Where a player's movement keys took it, as the host sent them.
typedef struct bb_push {
    float yaw;                 // degrees, on the ground plane
    float speed;               // 0: pressed nothing
    int32_t obstacle;          // bb_obstacle
} bb_push;

// A way that bots could not take.
typedef struct bb_block {
    bb_vec3 from;              // the link's ends, as feet positions
    bb_vec3 to;
    uint32_t strikes;          // how often it was found blocked
    float seconds;             // until it opens
} bb_block;

// Tells the route what its player pushed toward with the command after the
// last bb_route_update, at most once per command. Returns 1 when the player
// is stuck on its way: the route plans again in its next update. out_block
// (may be null) then says what was blocked; strikes is above 0 when this
// push began or prolonged a block that all routes plan around, and 0 when only
// this route avoids it or when it now heard of a block it did not know. Returns
// 0 and does nothing when that update came without BB_MOVEMENT_SHARES_BLOCKS,
// for a null route, self or push, a value that is not finite or a speed below 0.
int bb_route_push(bb_route *route, const bb_player_state *self, const bb_push *push, float time,
    bb_block *out_block);

// Where players[self], following this route, checks for enemies while none
// is in sight, as an eye-level point in out_point: what its team (team's
// coordinator, may be null) knows of enemies, and where the world's threats
// say enemies show up from where it stands and along the way ahead, of what
// it can see. Places a teammate near them sees count less, and so do places
// it has held a while, so it clears one angle after another. Returns 0,
// leaving out_point alone, when nothing is worth turning for. A blinded player
// checks nothing: it gets 0, and the place it was looking at stops counting as
// held, as after bb_route_rest_lookout. Call it after bb_route_update, at most
// once per command.
int bb_route_lookout(bb_route *route, const bb_player_state *players, uint32_t player_count, uint32_t self,
    const bb_coordinator *team, float time, bb_vec3 *out_point);
// Enemies (bit entity_index - 1) the route's player has in sight and has not noticed:
// lookouts leave out what the team saw of them, and take one the team heard fire to be in
// the middle of the area there. One that is new among them also ends the look under way,
// as bb_route_rest_lookout does: the host lets go of the place it was given before. It
// holds until told again; 0 as a route starts. Null is ignored.
void bb_route_set_pending(bb_route *route, uint32_t enemies);
// Tells the route that its player does not look at the place bb_route_lookout
// gave last, blinded or because the host did not turn it there: the time that
// passes does not count as time spent looking. Null is ignored.
void bb_route_rest_lookout(bb_route *route);

#ifdef __cplusplus
}
#endif
