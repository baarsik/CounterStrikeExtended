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
typedef struct bb_bot bb_bot;
typedef struct bb_recorder bb_recorder;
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
} bb_intent_flags;

// What the bot means to do, which a learned policy turns into human input.
typedef struct bb_intent {
    uint32_t flags;     // bb_intent_flags
    bb_vec3 goal;       // a feet position: hull bottom, not origin; with BB_INTENT_GOAL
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
} bb_world_desc;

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
const char *bb_world_map_name(const bb_world *world);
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

// Models are learned policies, independent of maps. Destroy every bot that
// uses a model before the model.
bb_result bb_model_create(const uint8_t *data, uint32_t size, bb_model **out_model);
void bb_model_destroy(bb_model *model);

bb_result bb_bot_create(bb_world *world, const bb_bot_desc *desc, bb_bot **out_bot);
void bb_bot_destroy(bb_bot *bot);
// Returns BB_POLICY_PASSTHROUGH for a null bot.
bb_policy bb_bot_policy(const bb_bot *bot);

// Recorders write what learned bots decided and what came of it to a rollout
// file, which tools/botbrain_rl.py learns from; path is created or replaced.
// Destroy every bot that uses a recorder before the recorder.
bb_result bb_recorder_create(const char *path, bb_recorder **out_recorder);
void bb_recorder_destroy(bb_recorder *recorder);

// Starts the bot afresh, as after a death, when the host moved it somewhere
// it could not have walked to, such as its spawn at a new round: what it saw
// and did before no longer applies, and a recorded bot's episode ends.
void bb_bot_forget(bb_bot *bot);
// Credits reward to the decision a recorded bot holds: what came of it, such
// as damage dealt or taken. Ignored for bots without a recorder and before
// a bot's first decision of a life.
void bb_bot_reward(bb_bot *bot, float reward);
// Tells a recorded bot's recorder that the host replaced parts (bb_part
// bits) of the commands of the decision the bot holds, so nothing is learned
// about those parts from it.
void bb_bot_overrule(bb_bot *bot, uint32_t parts);

// Produces the bot's next command. On failure out_command is left unchanged,
// and the host should run its fallback command.
bb_result bb_bot_think(bb_bot *bot, const bb_snapshot *snapshot, bb_command *out_command);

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
// Tells the coordinator where every player is, at the server time in
// seconds; call it often (ten times a second) and in time order.
void bb_coordinator_update(bb_coordinator *coordinator, const bb_player_state *players, uint32_t player_count,
    const bb_round_state *round, float time);
// The region the bot with entity_index is sent to (for a player without
// BB_PLAYER_BOT, the region it is taken to be heading for), with the feet
// position of its centre in out_point, or -1 when it is sent nowhere.
int bb_coordinator_destination(const bb_coordinator *coordinator, int entity_index, bb_vec3 *out_point);
// Where the bot with entity_index should go to back up a teammate in a fight
// or trade one who fell in the last few seconds, as a feet position in
// out_feet: the two nearest bots within 1200 units of each are sent, each to
// the nearest it is wanted at, and not while it fights itself. Returns 0,
// leaving out_feet alone, when it is not needed. Works without a model.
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
// The region of the navigation area under position, or -1 without map data.
int bb_world_region(const bb_world *world, bb_vec3 position);
// A spot in region for a player to hold, a feet position in out_spot: one of
// the navigation mesh's hiding spots there, sniper spots first when sniper is
// nonzero, picked by seed. Returns 0, leaving out_spot alone, when the region
// has none.
int bb_world_hold_spot(const bb_world *world, int region, int sniper, uint32_t seed, bb_vec3 *out_spot);

// How a player moves on the server, for ways it can take: a jump's height
// follows from gravity and jump speed, a gap's length from them and the
// running speed, a safe fall from gravity.
typedef struct bb_movement {
    float gravity;       // units per second squared: sv_gravity times the player's gravity
    float max_speed;     // the player's maxspeed
    // Upward speed of a jump, sqrt(2 * 800 * jump_height); 0 for the
    // default 268.33 (jump_height 45).
    float jump_speed;
} bb_movement;

typedef enum bb_route_flags {
    // goal lies on a way to the destination.
    BB_ROUTE_PATH = 1u << 0,
    // A jump, gap, drop or ladder is under way and the route moves the bot:
    // toward move_yaw at move_speed, with buttons.
    BB_ROUTE_STEER = 1u << 1,
    // Climbing a ladder, the route also aims the view: view_angles.
    BB_ROUTE_AIM = 1u << 2,
} bb_route_flags;

#define BB_BUTTON_JUMP (1u << 1)    // IN_JUMP
#define BB_BUTTON_DUCK (1u << 2)    // IN_DUCK

typedef struct bb_route_result {
    uint32_t flags;          // bb_route_flags
    bb_vec3 goal;            // feet position reach along the way, or its end; with BB_ROUTE_PATH
    float remaining;         // how far the way still runs; negative without one
    float move_yaw;          // degrees; with BB_ROUTE_STEER
    float move_speed;
    // Degrees toward the next point of the way, to walk the way where the
    // player does not walk it itself; with BB_ROUTE_PATH.
    float path_yaw;
    // BB_BUTTON_JUMP and BB_BUTTON_DUCK to hold. Duck is also asked where
    // standing does not fit, with or without BB_ROUTE_STEER.
    uint16_t buttons;
    bb_vec3 view_angles;     // with BB_ROUTE_AIM
} bb_route_result;

// Routes lead one player over navigation the world generates from its map's
// geometry: the quickest way for how the player moves, pulled tight, planned
// again when the destination moves or the player strays. The player walks
// toward the route's goal itself; jumps, crouch jumps, gaps, drops and
// ladders the route steers through. Needs a world with map data. Destroy
// every route of a world before the world.
bb_result bb_route_create(bb_world *world, bb_route **out_route);
void bb_route_destroy(bb_route *route);
// Where the route leads, as a feet position; null for nowhere.
void bb_route_set_destination(bb_route *route, const bb_vec3 *feet);
// Advances the route for the player self at time (seconds), with its goal
// reach units along the way.
bb_result bb_route_update(bb_route *route, const bb_player_state *self, const bb_movement *movement, float time,
    float reach, bb_route_result *out_result);
// Where players[self], following this route, checks for enemies while none
// is in sight, as an eye-level point in out_point: what its team (team's
// coordinator, may be null) knows of enemies, and where the world's threats
// say enemies show up from where it stands and along the way ahead, of what
// it can see; places a teammate near them sees count less, and so do places
// it has held a while, so it clears one angle after another. Returns 0,
// leaving out_point alone, when nothing is worth turning for. Call it after
// bb_route_update, at most once per command.
int bb_route_lookout(bb_route *route, const bb_player_state *players, uint32_t player_count, uint32_t self,
    const bb_coordinator *team, float time, bb_vec3 *out_point);

#ifdef __cplusplus
}
#endif
