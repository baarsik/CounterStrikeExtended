#include "botbrain/botbrain.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <vector>

#include "bot.h"
#include "intent.h"
#include "lookout.h"
#include "map/route.h"
#include "model.h"
#include "play_record.h"
#include "rollout.h"
#include "team.h"
#include "turn_network.h"
#include "world.h"

using cse::botbrain::Bot;
using cse::botbrain::Model;
using cse::botbrain::Recorder;
using cse::botbrain::World;

struct bb_world {
    explicit bb_world(const char *mapName) : world(mapName) {
    }

    World world;
    unsigned int liveBots = 0;
};

struct bb_model {
    Model model;
    // Bots hold their model as const; counting them does not change it.
    mutable unsigned int liveBots = 0;
};

struct bb_looks {
    cse::botbrain::IntentModel model;
    mutable unsigned int liveBots = 0;
};

struct bb_recorder {
    Recorder recorder;
    unsigned int liveBots = 0;
};

struct bb_play_record {
    explicit bb_play_record(bb_world &owner) : world(owner) {
    }

    bb_world &world;
    cse::botbrain::PlayWriter writer;
    // By entity index.
    std::array<cse::botbrain::PlayTrack, cse::botbrain::TeamEntityCount> tracks;
};

struct bb_coordinator {
    bb_coordinator(bb_world &owner, int team, std::uint64_t seed) : world(owner), coordinator(team, seed) {
    }

    bb_world &world;
    cse::botbrain::TeamModel model;
    cse::botbrain::Coordinator coordinator;
};

struct bb_bot {
    bb_bot(bb_world &owner, const bb_bot_desc &desc)
        : world(owner), model(desc.model), recorder(desc.recorder), looks(desc.looks),
          bot(owner.world, desc.policy, model != nullptr ? &model->model : nullptr, desc.seed, desc.temperature,
              desc.onset, recorder != nullptr ? &recorder->recorder : nullptr, desc.odds_off,
              { looks != nullptr ? &looks->model : nullptr, static_cast<bb_looks_mode>(desc.looks_mode),
                  desc.looks_rein }) {
        bot.SetSkill(desc.skill);
        bot.SetStops(desc.stops != 0);
        bot.SetWallLooks(desc.wall_looks != 0);
        bot.SetKeepsWay(desc.keeps_way != 0);
    }

    bb_world &world;
    const bb_model *model;
    bb_recorder *recorder;
    const bb_looks *looks;
    Bot bot;
    // What the team of the snapshot's coordinator knows, gathered for each
    // think.
    std::vector<cse::botbrain::Callout> callouts;
};

struct bb_route {
    explicit bb_route(bb_world &owner) : world(owner) {
    }

    bb_world &world;
    cse::botbrain::Route route;
    cse::botbrain::Lookout lookout;
    // The enemies its player has in sight and has not noticed, bit entity - 1.
    std::uint32_t pending = 0;
    // How the player moved at the last update; no flags before the first.
    bb_movement movement {};
    // Who that was, for its turn on a ladder; nobody before the first.
    int32_t entity = -1;
};

namespace {

bool Finite(const bb_vec3 &vector) {
    return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
}

// What a route has to know of its player, but how far ahead its goal lies.
cse::botbrain::RouteInput RouteInputOf(const bb_player_state &self, const bb_movement &movement, float time) {
    // The ducking hull's origin is half its height above the feet, the
    // standing hull's half of a standing player's.
    constexpr float StandingHalfHeight = 36.0f;
    constexpr float DuckingHalfHeight = 18.0f;
    constexpr int KnifeId = 29;
    cse::botbrain::RouteInput input;
    const bool ducking = (self.flags & BB_PLAYER_DUCKING) != 0;
    input.feet = cse::botbrain::ToVec3(self.origin)
        - cse::botbrain::Vec3(0.0f, 0.0f, ducking ? DuckingHalfHeight : StandingHalfHeight);
    input.velocity = cse::botbrain::ToVec3(self.velocity);
    input.onGround = (self.flags & BB_PLAYER_ON_GROUND) != 0;
    input.onLadder = (self.flags & BB_PLAYER_ON_LADDER) != 0;
    input.time = time;
    input.movement.gravity = movement.gravity;
    input.movement.maxSpeed = movement.max_speed;
    if (movement.jump_speed > 0.0f) {
        input.movement.jumpSpeed = movement.jump_speed;
    }

    input.flags = movement.flags;
    input.eye = cse::botbrain::EyePosition(self);
    input.pitch = self.view_angles.x;
    input.yaw = self.view_angles.y;
    // A gun with an empty clip breaks nothing until it is loaded; a knife
    // is quicker.
    input.knife = self.weapon_id == KnifeId || self.weapon_clip == 0;
    input.entity = self.entity_index;
    input.team = self.team;
    // What a jump sets it to, rounded up.
    constexpr float MostStaminaMs = 1316.0f;
    input.staminaMs = std::clamp(movement.stamina_ms, 0.0f, MostStaminaMs);
    input.ducked = ducking;
    return input;
}

// Runs a C entry point's body: no exception may leave the C interface, and an
// allocation failure inside the library reports as one. Builds without
// exceptions stop on such a failure instead.
template <typename Body>
bb_result Guarded(Body body) {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    try {
        return body();
    } catch (const std::bad_alloc &) {
        return BB_OUT_OF_MEMORY;
    }
#else
    return body();
#endif
}

} // namespace

extern "C" {

bb_result bb_world_create(const bb_world_desc *desc, bb_world **out_world) {
    if (desc == nullptr || desc->map_name == nullptr || out_world == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([desc, out_world]() {
        std::unique_ptr<bb_world> world(new (std::nothrow) bb_world(desc->map_name));
        if (world == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        if (desc->bsp_data != nullptr || desc->nav_data != nullptr) {
            std::string error;
            if (desc->bsp_data == nullptr || desc->nav_data == nullptr
                || !world->world.LoadMap(desc->bsp_data, desc->bsp_size, desc->nav_data, desc->nav_size, error)) {
                return BB_INVALID_MAP_DATA;
            }

            // Ways and threats only add to what bots know: a world runs without
            // them.
            if (desc->ways_data != nullptr) {
                world->world.LoadWays(desc->ways_data, desc->ways_size, error);
            }

            world->world.BuildGraph();
            if (desc->threat_data != nullptr) {
                world->world.LoadThreats(desc->threat_data, desc->threat_size, error);
            }
        }

        *out_world = world.release();
        return BB_OK;
    });
}

void bb_world_destroy(bb_world *world) {
    if (world == nullptr) {
        return;
    }

    assert(world->liveBots == 0 && "destroy every bot, play record, coordinator and route before its world");
    delete world;
}

bb_result bb_map_check(const uint8_t *bsp_data, uint32_t bsp_size) {
    if (bsp_data == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([bsp_data, bsp_size]() {
        cse::botbrain::Bsp bsp;
        std::uint32_t crc = 0;
        std::string error;
        const bool reads = bsp.Load(bsp_data, bsp_size, error)
            && cse::botbrain::MapCrc(bsp_data, bsp_size, crc, error);
        return reads ? BB_OK : BB_INVALID_MAP_DATA;
    });
}

int bb_world_ways(const bb_world *world) {
    return world != nullptr && world->world.HasGraph() ? static_cast<int>(world->world.Graph().Ways().size()) : 0;
}

uint32_t bb_world_graph_id(const bb_world *world) {
    return world != nullptr && world->world.HasGraph() ? world->world.Graph().Id() : 0;
}

int bb_world_has_threats(const bb_world *world) {
    return world != nullptr && world->world.Threats().Loaded() ? 1 : 0;
}

float bb_world_threat_rate(const bb_world *world, int team, bb_vec3 position) {
    constexpr float Unknown = -1.0f;
    if (world == nullptr || !world->world.HasMapData()) {
        return Unknown;
    }

    const cse::botbrain::Vec3 point = cse::botbrain::ToVec3(position);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
        return Unknown;
    }

    const cse::botbrain::ThreatCell *cell =
        world->world.Threats().CellFor(team, world->world.AreaFor(point));
    if (cell == nullptr) {
        return Unknown;
    }

    // A cell with no place is an area where players never first saw an
    // enemy, and holds a rate of 0.
    return cell->rate;
}

int bb_world_threat_place(const bb_world *world, int team, bb_vec3 position, int slot, bb_vec3 *out_point,
    float *out_share) {
    static_assert(BB_THREAT_PLACES == cse::botbrain::ThreatSlots, "the header counts the places threats keep");
    if (world == nullptr || !world->world.HasMapData() || slot < 0 || slot >= BB_THREAT_PLACES
        || out_point == nullptr || out_share == nullptr) {
        return 0;
    }

    const cse::botbrain::Vec3 point = cse::botbrain::ToVec3(position);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
        return 0;
    }

    const cse::botbrain::ThreatCell *cell =
        world->world.Threats().CellFor(team, world->world.AreaFor(point));
    if (cell == nullptr) {
        return 0;
    }

    const cse::botbrain::ThreatPlace &place = cell->places[static_cast<std::size_t>(slot)];
    if (place.share <= 0.0f) {
        return 0;
    }

    *out_point = cse::botbrain::ToBbVec3(place.point);
    *out_share = place.share;
    return 1;
}

int bb_world_enemy_can_reach(const bb_world *world, int team, bb_vec3 position, float round_seconds) {
    const cse::botbrain::Vec3 head = cse::botbrain::ToVec3(position);
    if (world == nullptr || !std::isfinite(head.x) || !std::isfinite(head.y) || !std::isfinite(head.z)) {
        return 1;
    }

    return cse::botbrain::EnemyCanHaveReached(world->world, team, head, round_seconds) ? 1 : 0;
}

bb_result bb_world_load_presence(bb_world *world, const uint8_t *data, uint32_t size) {
    if (world == nullptr || data == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, data, size]() {
        std::string error;
        return world->world.LoadPresence(data, size, error) ? BB_OK : BB_INVALID_MAP_DATA;
    });
}

bb_result bb_world_load_places(bb_world *world, const uint8_t *data, uint32_t size) {
    if (world == nullptr || data == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, data, size]() {
        std::string error;
        return world->world.LoadPlaces(data, size, error) ? BB_OK : BB_INVALID_MAP_DATA;
    });
}

bb_result bb_world_load_open_places(bb_world *world, const uint8_t *data, uint32_t size) {
    if (world == nullptr || data == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, data, size]() {
        std::string error;
        return world->world.LoadOpenPlaces(data, size, error) ? BB_OK : BB_INVALID_MAP_DATA;
    });
}

bb_result bb_world_load_stops(bb_world *world, const uint8_t *data, uint32_t size) {
    if (world == nullptr || data == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, data, size]() {
        std::string error;
        return world->world.LoadStops(data, size, error) ? BB_OK : BB_INVALID_MAP_DATA;
    });
}

int bb_world_has_stops(const bb_world *world) {
    return world != nullptr && world->world.KnowsStops() ? 1 : 0;
}

int bb_world_has_places(const bb_world *world) {
    return world != nullptr && world->world.Places().Loaded() ? 1 : 0;
}

int bb_world_enemy_share(const bb_world *world, int team, bb_vec3 point, float round_seconds, float *out_share) {
    if (world == nullptr || !world->world.Presence().Loaded() || !Finite(point) || out_share == nullptr) {
        return 0;
    }

    const float share =
        world->world.Presence().ShareFor(team, world->world.AreaFor(cse::botbrain::ToVec3(point)), round_seconds);
    if (share < 0.0f) {
        return 0;
    }

    *out_share = share;
    return 1;
}

bb_result bb_world_load_nade_places(bb_world *world, const uint8_t *data, uint32_t size) {
    if (world == nullptr || data == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, data, size]() {
        std::string error;
        return world->world.LoadNadePlaces(data, size, error) ? BB_OK : BB_INVALID_MAP_DATA;
    });
}

int bb_world_nade_places(const bb_world *world, int team, bb_vec3 origin, float round_seconds, int planted,
    bb_nade_place *out_places, int capacity) {
    static_assert(BB_NADE_VIEWS == cse::botbrain::NadePlaceViews, "the header counts the views a place keeps");
    if (world == nullptr || !world->world.PeoplesNades().Loaded() || out_places == nullptr || capacity <= 0) {
        return 0;
    }

    int found = 0;
    Guarded([&]() {
        cse::botbrain::NadeQuery query;
        query.team = team;
        query.origin = cse::botbrain::ToVec3(origin);
        query.roundSeconds = round_seconds;
        query.planted = planted != 0;
        std::vector<cse::botbrain::NadePlace> places;
        world->world.PeoplesNades().Find(query, static_cast<std::size_t>(capacity), places);
        for (const cse::botbrain::NadePlace &place : places) {
            bb_nade_place &out = out_places[found];
            out = {};
            out.weapon_id = place.weaponId;
            out.burst = cse::botbrain::ToBbVec3(place.burst);
            out.throws = place.throws;
            out.view_count = place.viewCount;
            for (int index = 0; index < place.viewCount; index++) {
                const cse::botbrain::NadeView &view = place.views[static_cast<std::size_t>(index)];
                out.views[index] = { view.pitch, view.yaw, 0.0f };
            }

            found++;
        }

        return BB_OK;
    });
    return found;
}

const char *bb_world_map_name(const bb_world *world) {
    if (world == nullptr) {
        return "";
    }

    return world->world.MapName().c_str();
}

uint32_t bb_world_map_crc(const bb_world *world) {
    return world != nullptr ? world->world.MapCrc() : 0;
}

void bb_world_new_round(bb_world *world) {
    if (world == nullptr) {
        return;
    }

    world->world.Live().NewRound();
    world->world.Smoke().Clear();
}

uint32_t bb_world_brushes(const bb_world *world, uint32_t *models, uint32_t capacity) {
    if (world == nullptr) {
        return 0;
    }

    const std::vector<int> &tracked = world->world.Live().brushes.Tracked();
    const uint32_t count = static_cast<uint32_t>(tracked.size());
    for (uint32_t index = 0; models != nullptr && index < std::min(count, capacity); index++) {
        models[index] = static_cast<uint32_t>(tracked[index]);
    }

    return count;
}

bb_result bb_world_set_brushes(bb_world *world, const bb_brush_state *brushes, uint32_t count) {
    if (world == nullptr || (brushes == nullptr && count > 0)) {
        return BB_INVALID_ARGUMENT;
    }

    for (uint32_t index = 0; index < count; index++) {
        const bb_brush_state &brush = brushes[index];
        if (!std::isfinite(brush.health) || !Finite(brush.origin) || !Finite(brush.velocity)) {
            return BB_INVALID_ARGUMENT;
        }
    }

    // Setting the state of a brush allocates nothing.
    for (uint32_t index = 0; index < count; index++) {
        const bb_brush_state &brush = brushes[index];
        if (brush.model > static_cast<uint32_t>(std::numeric_limits<int>::max())) {
            continue;
        }

        cse::botbrain::NavBrushState state;
        state.gone = (brush.flags & BB_BRUSH_GONE) != 0;
        state.breakable = (brush.flags & BB_BRUSH_BREAKABLE) != 0;
        state.health = brush.health;
        state.origin = cse::botbrain::ToVec3(brush.origin);
        state.velocity = cse::botbrain::ToVec3(brush.velocity);
        world->world.Live().brushes.Set(static_cast<int>(brush.model), state);
    }

    return BB_OK;
}

bb_result bb_world_set_players(bb_world *world, const bb_player_state *players, uint32_t count, float time) {
    if (world == nullptr || (players == nullptr && count > 0) || !std::isfinite(time)) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, players, count, time]() {
        world->world.Live().ladders.SetPlayers(world->world.Graph(), players, count, time);
        world->world.Live().lifts.SetPlayers(world->world.Graph().Movers(), players, count, time);
        return BB_OK;
    });
}

bb_result bb_world_set_smoke(bb_world *world, const bb_smoke *clouds, uint32_t count) {
    if (world == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, clouds, count]() {
        return world->world.Smoke().Set(clouds, count) ? BB_OK : BB_INVALID_ARGUMENT;
    });
}

bb_result bb_model_create(const uint8_t *data, uint32_t size, bb_model **out_model) {
    if (data == nullptr || out_model == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([data, size, out_model]() {
        std::unique_ptr<bb_model> model(new (std::nothrow) bb_model());
        if (model == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        std::string error;
        if (!model->model.Load(data, size, error)) {
            return BB_INVALID_MODEL;
        }

        *out_model = model.release();
        return BB_OK;
    });
}

void bb_model_destroy(bb_model *model) {
    if (model == nullptr) {
        return;
    }

    assert(model->liveBots == 0 && "destroy every bot that uses a model before the model");
    delete model;
}

uint32_t bb_model_version(const bb_model *model) {
    if (model == nullptr) {
        return 0;
    }

    return model->model.GetTurnNetwork() != nullptr ? cse::botbrain::TurnModelFileVersion
                                                    : cse::botbrain::ModelFileVersion;
}

float bb_model_decision_seconds(const bb_model *model) {
    if (model == nullptr) {
        return 0.0f;
    }

    const cse::botbrain::TurnNetwork *network = model->model.GetTurnNetwork();
    return network != nullptr ? network->Seconds() : cse::botbrain::DecisionSeconds;
}

int bb_model_knows_places(const bb_model *model) {
    const cse::botbrain::TurnNetwork *network = model != nullptr ? model->model.GetTurnNetwork() : nullptr;
    return network != nullptr && network->KnowsPlaces() ? 1 : 0;
}

bb_result bb_looks_create(const uint8_t *data, uint32_t size, bb_looks **out_looks) {
    if (data == nullptr || out_looks == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([data, size, out_looks]() {
        std::unique_ptr<bb_looks> looks(new (std::nothrow) bb_looks());
        if (looks == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        std::string error;
        if (!looks->model.Load(data, size, error)) {
            return BB_INVALID_MODEL;
        }

        *out_looks = looks.release();
        return BB_OK;
    });
}

void bb_looks_destroy(bb_looks *looks) {
    if (looks == nullptr) {
        return;
    }

    assert(looks->liveBots == 0 && "destroy every bot that uses looks before the looks");
    delete looks;
}

bb_result bb_bot_create(bb_world *world, const bb_bot_desc *desc, bb_bot **out_bot) {
    if (world == nullptr || desc == nullptr || out_bot == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    // A caller can pass any number here, and reading one that bb_policy does not name as bb_policy is undefined.
    std::underlying_type_t<bb_policy> policy = 0;
    std::memcpy(&policy, &desc->policy, sizeof(policy));
    if (!cse::botbrain::IsSupportedPolicy(policy) || !std::isfinite(desc->temperature)
        || desc->temperature < 0.0f || !std::isfinite(desc->onset) || desc->onset < 0.0f
        || desc->onset > cse::botbrain::ModelOnset || !cse::botbrain::IsValidSkill(desc->skill)
        || (desc->odds_off & ~static_cast<std::uint32_t>(BB_ODDS_ALL)) != 0 || desc->looks_mode > BB_LOOKS_STEER
        || desc->stops > 1 || desc->wall_looks > 1 || desc->keeps_way > 1
        || !std::isfinite(desc->looks_rein) || desc->looks_rein < 0.0f
        || desc->looks_rein > cse::botbrain::ModelOnset) {
        return BB_INVALID_ARGUMENT;
    }

    // A learned policy sees the map through the world and acts through its model.
    const bool learned = desc->policy == BB_POLICY_LEARNED;
    const bool looks = desc->looks_mode != BB_LOOKS_OFF;
    if (learned && (desc->model == nullptr || !world->world.HasMapData() || (looks && desc->looks == nullptr))) {
        return BB_INVALID_ARGUMENT;
    }

    bb_bot_desc used = *desc;
    if (!learned) {
        used.model = nullptr;
        used.recorder = nullptr;
    }

    if (!learned || !looks) {
        used.looks = nullptr;
    }

    if (used.looks_rein == 0.0f) {
        used.looks_rein = cse::botbrain::LooksRein;
    }

    if (used.temperature == 0.0f) {
        used.temperature = cse::botbrain::ModelTemperature;
    }

    if (used.onset == 0.0f) {
        used.onset = cse::botbrain::ModelOnset;
    }

    return Guarded([world, &used, out_bot]() {
        bb_bot *bot = new (std::nothrow) bb_bot(*world, used);
        if (bot == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        ++world->liveBots;
        if (bot->model != nullptr) {
            ++bot->model->liveBots;
        }

        if (bot->recorder != nullptr) {
            ++bot->recorder->liveBots;
        }

        if (bot->looks != nullptr) {
            ++bot->looks->liveBots;
        }

        *out_bot = bot;
        return BB_OK;
    });
}

void bb_bot_destroy(bb_bot *bot) {
    if (bot == nullptr) {
        return;
    }

    --bot->world.liveBots;
    if (bot->model != nullptr) {
        --bot->model->liveBots;
    }

    if (bot->looks != nullptr) {
        --bot->looks->liveBots;
    }

    bb_recorder *recorder = bot->recorder;
    // The bot writes its last decision as it goes.
    delete bot;
    if (recorder != nullptr) {
        --recorder->liveBots;
    }
}

bb_result bb_recorder_create(const char *path, bb_recorder **out_recorder) {
    if (path == nullptr || out_recorder == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([path, out_recorder]() {
        std::unique_ptr<bb_recorder> recorder(new (std::nothrow) bb_recorder());
        if (recorder == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        std::string error;
        if (!recorder->recorder.Open(path, error)) {
            return BB_INVALID_ARGUMENT;
        }

        *out_recorder = recorder.release();
        return BB_OK;
    });
}

void bb_recorder_destroy(bb_recorder *recorder) {
    if (recorder == nullptr) {
        return;
    }

    assert(recorder->liveBots == 0 && "destroy every bot before its recorder");
    delete recorder;
}

void bb_bot_forget(bb_bot *bot) {
    if (bot != nullptr) {
        bot->bot.Forget();
    }
}

void bb_bot_hurt(bb_bot *bot, int entity_index) {
    if (bot != nullptr) {
        bot->bot.Hurt(entity_index);
    }
}

void bb_bot_reward(bb_bot *bot, float reward) {
    if (bot != nullptr) {
        bot->bot.Reward(reward);
    }
}

void bb_bot_reward_view(bb_bot *bot, float reward) {
    if (bot != nullptr) {
        bot->bot.RewardView(reward);
    }
}

void bb_bot_overrule(bb_bot *bot, uint32_t parts) {
    if (bot != nullptr) {
        bot->bot.Overrule(parts);
    }
}

void bb_bot_ran(bb_bot *bot, const bb_command *command) {
    if (bot != nullptr && command != nullptr) {
        bot->bot.Ran(*command);
    }
}

bb_policy bb_bot_policy(const bb_bot *bot) {
    if (bot == nullptr) {
        return BB_POLICY_PASSTHROUGH;
    }

    return bot->bot.Policy();
}

bb_result bb_bot_set_skill(bb_bot *bot, const bb_skill *skill) {
    if (bot == nullptr || skill == nullptr || !cse::botbrain::IsValidSkill(*skill)) {
        return BB_INVALID_ARGUMENT;
    }

    bot->bot.SetSkill(*skill);
    return BB_OK;
}

uint32_t bb_bot_decisions(const bb_bot *bot) {
    return bot != nullptr ? bot->bot.Decisions() : 0;
}

uint32_t bb_bot_decision_basis(const bb_bot *bot) {
    return bot != nullptr ? bot->bot.DecisionBasis() : 0;
}

uint32_t bb_bot_known_enemies(const bb_bot *bot, bb_known_enemy *out, uint32_t capacity) {
    return bot != nullptr ? bot->bot.KnownEnemies(out, out != nullptr ? capacity : 0) : 0;
}

bb_result bb_bot_think(bb_bot *bot, const bb_snapshot *snapshot, bb_command *out_command) {
    if (bot == nullptr || snapshot == nullptr || out_command == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([bot, snapshot, out_command]() {
        const bb_coordinator *team = snapshot->team;
        if (team == nullptr || &team->world != &bot->world) {
            return bot->bot.Think(*snapshot, *out_command);
        }

        const cse::botbrain::TeamMemory &memory = team->coordinator.Memory();
        memory.Callouts(bot->callouts);
        const float roundStart = memory.RoundLive() ? memory.RoundStart() : -1.0f;
        return bot->bot.Think(*snapshot, *out_command, &bot->callouts, roundStart);
    });
}

bb_result bb_play_record_create(bb_world *world, const char *path, bb_play_record **out_record) {
    if (world == nullptr || path == nullptr || out_record == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, path, out_record]() {
        // Without the map every player would count as visible.
        if (!world->world.HasMapData()) {
            return BB_INVALID_MAP_DATA;
        }

        std::unique_ptr<bb_play_record> record(new (std::nothrow) bb_play_record(*world));
        if (record == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        std::string error;
        if (!record->writer.Open(path, world->world.MapName(), error)) {
            return BB_INVALID_ARGUMENT;
        }

        ++world->liveBots;
        *out_record = record.release();
        return BB_OK;
    });
}

void bb_play_record_destroy(bb_play_record *record) {
    if (record == nullptr) {
        return;
    }

    --record->world.liveBots;
    delete record;
}

bb_result bb_play_record_add(bb_play_record *record, const bb_snapshot *snapshot, const bb_command *command) {
    if (record == nullptr || snapshot == nullptr || command == nullptr || !cse::botbrain::IsValidSnapshot(*snapshot)
        || !cse::botbrain::IsValidCommand(*command)) {
        return BB_INVALID_ARGUMENT;
    }

    const int32_t entity = snapshot->players[snapshot->self].entity_index;
    if (entity < 1 || entity >= cse::botbrain::TeamEntityCount) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([record, snapshot, command, entity]() {
        // A bot's commands run on the server's clock, one at a time.
        cse::botbrain::PlayTrack &track = record->tracks[static_cast<std::size_t>(entity)];
        cse::botbrain::PlayRow row;
        if (track.Add(record->world.world, *snapshot, *command, snapshot->time, 0, row)) {
            record->writer.Write(row);
        }

        return BB_OK;
    });
}

bb_result bb_coordinator_create(bb_world *world, const uint8_t *model_data, uint32_t model_size, int team,
    uint64_t seed, bb_coordinator **out_coordinator) {
    if (world == nullptr || (model_data == nullptr && model_size != 0) || out_coordinator == nullptr
        || (team != BB_TEAM_TERRORIST && team != BB_TEAM_CT)) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, model_data, model_size, team, seed, out_coordinator]() {
        std::unique_ptr<bb_coordinator> coordinator(new (std::nothrow) bb_coordinator(*world, team, seed));
        if (coordinator == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        std::string error;
        if (!world->world.HasMapData()
            || (model_data != nullptr && !coordinator->model.Load(model_data, model_size, error))) {
            return BB_INVALID_MODEL;
        }

        ++world->liveBots;
        *out_coordinator = coordinator.release();
        return BB_OK;
    });
}

void bb_coordinator_destroy(bb_coordinator *coordinator) {
    if (coordinator == nullptr) {
        return;
    }

    --coordinator->world.liveBots;
    delete coordinator;
}

void bb_coordinator_update(bb_coordinator *coordinator, const bb_player_state *players, uint32_t player_count,
    const bb_round_state *round, float time) {
    if (coordinator == nullptr || (players == nullptr && player_count != 0) || round == nullptr
        || !std::isfinite(time)) {
        return;
    }

    Guarded([coordinator, players, player_count, round, time]() {
        coordinator->coordinator.Update(coordinator->world.world, coordinator->model, players, player_count, *round,
            time);
        return BB_OK;
    });
}

int bb_coordinator_plan_by_course(bb_coordinator *coordinator, const bb_model *model) {
    if (coordinator == nullptr) {
        return 0;
    }

    const cse::botbrain::TurnNetwork *network = model != nullptr ? model->model.GetTurnNetwork() : nullptr;
    const cse::botbrain::CoursePlan *plan = network != nullptr ? network->Plan() : nullptr;
    coordinator->coordinator.PlanByCourse(plan);
    return plan != nullptr ? 1 : 0;
}

void bb_coordinator_plan_by_people(bb_coordinator *coordinator) {
    if (coordinator != nullptr) {
        coordinator->coordinator.PlanByCourse(&cse::botbrain::PeoplesCoursePlan, true);
    }
}

void bb_coordinator_set_noticed(bb_coordinator *coordinator, int spotter, uint32_t enemies) {
    if (coordinator != nullptr) {
        coordinator->coordinator.SetNoticed(spotter, enemies);
    }
}

void bb_coordinator_clear_noticed(bb_coordinator *coordinator, int spotter) {
    if (coordinator != nullptr) {
        coordinator->coordinator.ClearNoticed(spotter);
    }
}

int bb_coordinator_saw_enemy(const bb_coordinator *coordinator, bb_vec3 point, float reach, float seconds,
    float time) {
    if (coordinator == nullptr || !Finite(point)) {
        return 0;
    }

    const cse::botbrain::Vec3 place = cse::botbrain::ToVec3(point);
    return coordinator->coordinator.Memory().SawEnemyNear(place, reach, seconds, time) ? 1 : 0;
}

int bb_coordinator_destination(const bb_coordinator *coordinator, int entity_index, bb_vec3 *out_point) {
    if (coordinator == nullptr) {
        return -1;
    }

    const int region = coordinator->coordinator.Destination(entity_index);
    const World &world = coordinator->world.world;
    if (region < 0 || region >= world.RegionCount()) {
        return -1;
    }

    if (out_point != nullptr) {
        *out_point = cse::botbrain::ToBbVec3(world.RegionAt(region).point);
    }

    return region;
}

int bb_coordinator_retake(const bb_coordinator *coordinator, int entity_index, bb_vec3 bomb_feet,
    float bomb_seconds_left, float defuse_seconds, bb_vec3 *out_hold) {
    const cse::botbrain::Vec3 bomb = cse::botbrain::ToVec3(bomb_feet);
    cse::botbrain::Vec3 hold;
    if (coordinator == nullptr || out_hold == nullptr || !std::isfinite(bomb.x) || !std::isfinite(bomb.y)
        || !std::isfinite(bomb.z) || !std::isfinite(defuse_seconds)
        || !coordinator->coordinator.Retake(entity_index, bomb, bomb_seconds_left, defuse_seconds, hold)) {
        return 0;
    }

    *out_hold = cse::botbrain::ToBbVec3(hold);
    return 1;
}

int bb_coordinator_bomb_role(const bb_coordinator *coordinator, int entity_index) {
    return coordinator != nullptr ? coordinator->coordinator.BombRole(entity_index) : BB_BOMB_ROLE_NONE;
}

int bb_coordinator_rotate(const bb_coordinator *coordinator, int entity_index, bb_vec3 *out_feet) {
    cse::botbrain::Vec3 feet;
    if (coordinator == nullptr || out_feet == nullptr || !coordinator->coordinator.Rotate(entity_index, feet)) {
        return 0;
    }

    *out_feet = cse::botbrain::ToBbVec3(feet);
    return 1;
}

int bb_coordinator_execute(const bb_coordinator *coordinator, bb_vec3 *out_feet) {
    cse::botbrain::Vec3 feet;
    if (coordinator == nullptr || out_feet == nullptr || !coordinator->coordinator.Execute(feet)) {
        return 0;
    }

    *out_feet = cse::botbrain::ToBbVec3(feet);
    return 1;
}

int bb_coordinator_support(const bb_coordinator *coordinator, int entity_index, bb_vec3 *out_feet) {
    cse::botbrain::Vec3 feet;
    const int helped =
        coordinator != nullptr && out_feet != nullptr ? coordinator->coordinator.Support(entity_index, feet) : 0;
    if (helped != 0) {
        *out_feet = cse::botbrain::ToBbVec3(feet);
    }

    return helped;
}

bb_result bb_coordinator_set_hostages(bb_coordinator *coordinator, const bb_hostage *hostages, uint32_t count,
    const bb_vec3 *rescue_points, uint32_t rescue_count) {
    if (coordinator == nullptr || (hostages == nullptr && count != 0) || count > BB_MAX_HOSTAGES
        || (rescue_points == nullptr && rescue_count != 0) || rescue_count > BB_MAX_RESCUE_POINTS) {
        return BB_INVALID_ARGUMENT;
    }

    for (uint32_t index = 0; index < count; index++) {
        const bb_hostage &hostage = hostages[index];
        if (hostage.entity_index <= 0 || !Finite(hostage.feet) || hostage.leader < 0
            || hostage.leader >= cse::botbrain::TeamEntityCount) {
            return BB_INVALID_ARGUMENT;
        }
    }

    for (uint32_t index = 0; index < rescue_count; index++) {
        if (!Finite(rescue_points[index])) {
            return BB_INVALID_ARGUMENT;
        }
    }

    return Guarded([coordinator, hostages, count, rescue_points, rescue_count]() {
        std::vector<cse::botbrain::Vec3> points;
        for (uint32_t index = 0; index < rescue_count; index++) {
            points.push_back(cse::botbrain::ToVec3(rescue_points[index]));
        }

        coordinator->coordinator.SetHostages(std::vector<bb_hostage>(hostages, hostages + count), points);
        return BB_OK;
    });
}

int bb_coordinator_hostage_role(const bb_coordinator *coordinator, int entity_index, int32_t *out_hostage) {
    int hostage = 0;
    const int role = coordinator != nullptr ? coordinator->coordinator.HostageRole(entity_index, hostage)
                                            : static_cast<int>(BB_HOSTAGE_ROLE_NONE);
    if (out_hostage != nullptr && role == BB_HOSTAGE_ROLE_FETCH) {
        *out_hostage = hostage;
    }

    return role;
}

int bb_coordinator_waits_for_hostages(const bb_coordinator *coordinator, int entity_index) {
    return coordinator != nullptr && coordinator->coordinator.WaitsForHostages(entity_index) ? 1 : 0;
}

int bb_world_region(const bb_world *world, bb_vec3 position) {
    if (world == nullptr || !world->world.HasMapData()) {
        return -1;
    }

    const cse::botbrain::Vec3 point = cse::botbrain::ToVec3(position);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
        return -1;
    }

    return world->world.RegionFor(point);
}

int bb_world_hold_spot(const bb_world *world, int region, int sniper, uint32_t seed, bb_vec3 *out_spot) {
    if (world == nullptr || out_spot == nullptr) {
        return 0;
    }

    cse::botbrain::Vec3 spot;
    if (!world->world.HoldSpot(region, sniper != 0, seed, spot)) {
        return 0;
    }

    *out_spot = cse::botbrain::ToBbVec3(spot);
    return 1;
}

} // extern "C"

extern "C" {

bb_result bb_route_create(bb_world *world, bb_route **out_route) {
    if (world == nullptr || out_route == nullptr) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([world, out_route]() {
        if (!world->world.HasGraph()) {
            return BB_INVALID_MAP_DATA;
        }

        std::unique_ptr<bb_route> route(new (std::nothrow) bb_route(*world));
        if (route == nullptr) {
            return BB_OUT_OF_MEMORY;
        }

        ++world->liveBots;
        *out_route = route.release();
        return BB_OK;
    });
}

void bb_route_destroy(bb_route *route) {
    if (route == nullptr) {
        return;
    }

    route->world.world.Live().ladders.Release(route->entity);
    route->world.world.Live().ways.Release(route->entity);
    --route->world.liveBots;
    delete route;
}

void bb_route_set_destination(bb_route *route, const bb_vec3 *feet) {
    if (route == nullptr) {
        return;
    }

    const cse::botbrain::Vec3 point = feet != nullptr ? cse::botbrain::ToVec3(*feet) : cse::botbrain::Vec3();
    if (feet == nullptr || !std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
        route->route.Clear();
        route->lookout.Reset();
        return;
    }

    route->route.SetGoal(point);
}

const char *bb_route_move_name(int32_t move) {
    // The graph's moves come before it.
    constexpr int32_t BreakMove = cse::botbrain::BreakMove;
    if (move == BreakMove) {
        return "break";
    }

    return move >= 0 && move < BreakMove ? cse::botbrain::MoveName(static_cast<cse::botbrain::NavMove>(move))
                                         : "unknown";
}

bb_result bb_route_update(bb_route *route, const bb_player_state *self, const bb_movement *movement, float time,
    float reach, bb_route_result *out_result) {
    if (route == nullptr || self == nullptr || movement == nullptr || out_result == nullptr || !std::isfinite(time)
        || !std::isfinite(reach) || !std::isfinite(movement->gravity) || !std::isfinite(movement->max_speed)
        || !std::isfinite(movement->jump_speed) || !std::isfinite(movement->stamina_ms) || !Finite(self->origin)
        || !Finite(self->velocity)) {
        return BB_INVALID_ARGUMENT;
    }

    return Guarded([route, self, movement, time, reach, out_result]() {
        cse::botbrain::RouteInput input = RouteInputOf(*self, *movement, time);
        input.reach = std::max(reach, 0.0f);
        route->movement = *movement;
        route->entity = self->entity_index;
        cse::botbrain::RouteOutput output;
        cse::botbrain::World &world = route->world.world;
        route->route.Update(world.Graph(), input, output, &world.Map(), &world.Live());
        bb_route_result result {};
        result.flags = (output.hasPath ? BB_ROUTE_PATH : 0u) | (output.steering ? BB_ROUTE_STEER : 0u)
            | (output.aims ? BB_ROUTE_AIM : 0u) | (output.looks ? BB_ROUTE_LOOK : 0u)
            | (output.breaking ? BB_ROUTE_BREAK : 0u)
            | (output.breaking && output.knifeReaches ? BB_ROUTE_KNIFE : 0u) | (output.waits ? BB_ROUTE_WAIT : 0u)
            | (output.rides ? BB_ROUTE_RIDE : 0u) | (output.steering && output.walks ? BB_ROUTE_WALK : 0u);
        result.goal = cse::botbrain::ToBbVec3(output.goal);
        result.remaining = output.remaining;
        result.move_yaw = output.moveYaw;
        result.move_speed = output.moveSpeed;
        result.path_yaw = output.pathYaw;
        const uint32_t jump = output.jump ? BB_BUTTON_JUMP : 0u;
        const uint32_t duck = output.duck ? BB_BUTTON_DUCK : 0u;
        const uint32_t attack = output.attack ? BB_BUTTON_ATTACK : 0u;
        const uint32_t use = output.use ? BB_BUTTON_USE : 0u;
        result.buttons = static_cast<uint16_t>(jump | duck | attack | use);
        result.view_angles = { output.pitch, output.yaw, 0.0f };
        result.look = cse::botbrain::ToBbVec3(output.look);
        result.event = output.event;
        result.next = cse::botbrain::ToBbVec3(output.next);
        result.next_move = static_cast<int32_t>(output.nextMove);
        *out_result = result;
        return BB_OK;
    });
}

int bb_route_push(bb_route *route, const bb_player_state *self, const bb_push *push, float time,
    bb_block *out_block) {
    if (route == nullptr || self == nullptr || push == nullptr || !std::isfinite(time) || !std::isfinite(push->yaw)
        || !std::isfinite(push->speed) || push->speed < 0.0f || !Finite(self->origin) || !Finite(self->velocity)) {
        return 0;
    }

    int stuck = 0;
    const bb_result result = Guarded([&]() {
        cse::botbrain::RoutePush pushed;
        pushed.yaw = push->yaw;
        pushed.speed = push->speed;
        pushed.moving = push->obstacle == BB_OBSTACLE_MOVING;
        // Where nothing was found somebody just moved out of the way.
        pushed.person = push->obstacle != BB_OBSTACLE_MAP && !pushed.moving;
        cse::botbrain::World &world = route->world.world;
        const cse::botbrain::RouteInput input = RouteInputOf(*self, route->movement, time);
        cse::botbrain::NavBlock block;
        if (!route->route.Push(world.Graph(), input, pushed, world.Live(), block)) {
            return BB_OK;
        }

        stuck = 1;
        if (out_block != nullptr) {
            const cse::botbrain::NavNode &area =
                world.Graph().Areas()[static_cast<std::size_t>(block.key.area)];
            const cse::botbrain::NavLink &link = area.links[static_cast<std::size_t>(block.key.link)];
            out_block->from = cse::botbrain::ToBbVec3(link.from);
            out_block->to = cse::botbrain::ToBbVec3(link.to);
            out_block->strikes = static_cast<uint32_t>(block.strikes);
            out_block->seconds = block.opensAt - time;
        }

        return BB_OK;
    });
    return result == BB_OK ? stuck : 0;
}

int bb_route_lookout(bb_route *route, const bb_player_state *players, uint32_t player_count, uint32_t self,
    const bb_coordinator *team, float time, bb_vec3 *out_point) {
    if (route == nullptr || players == nullptr || self >= player_count || out_point == nullptr || !std::isfinite(time)
        || (team != nullptr && &team->world != &route->world)) {
        return 0;
    }

    const bb_player_state &player = players[self];
    if (cse::botbrain::Blinded(player)) {
        // The time it stays blind must not count as time spent looking.
        route->lookout.Stop();
        return 0;
    }

    int found = 0;
    const bb_result result = Guarded([&]() {
        cse::botbrain::LookoutInput input;
        input.team = player.team;
        input.time = time;
        input.eye = cse::botbrain::EyePosition(player);
        input.velocity = cse::botbrain::ToVec3(player.velocity);
        input.way = &route->route.Points();
        input.next = route->route.Next();
        input.pending = route->pending;
        for (uint32_t index = 0; index < player_count; index++) {
            const bb_player_state &other = players[index];
            if (index != self && other.team == player.team && (other.flags & BB_PLAYER_ALIVE) != 0
                && !cse::botbrain::Blinded(other)) {
                input.teammateEyes.push_back(cse::botbrain::EyePosition(other));
            }
        }

        if (team != nullptr) {
            team->coordinator.Memory().Callouts(input.callouts);
        }

        cse::botbrain::Vec3 point;
        if (route->lookout.Update(route->world.world, input, point)) {
            *out_point = cse::botbrain::ToBbVec3(point);
            found = 1;
        }

        return BB_OK;
    });
    return result == BB_OK ? found : 0;
}

void bb_route_set_pending(bb_route *route, uint32_t enemies) {
    if (route == nullptr) {
        return;
    }

    // The place it looks at may be where the team saw the enemy that is new here.
    if ((enemies & ~route->pending) != 0) {
        route->lookout.Stop();
    }

    route->pending = enemies;
}

void bb_route_rest_lookout(bb_route *route) {
    if (route != nullptr) {
        route->lookout.Stop();
    }
}

} // extern "C"
