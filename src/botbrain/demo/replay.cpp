#include "replay.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "botbrain/botbrain.h"
#include "features.h"
#include "map_files.h"
#include "output_check.h"
#include "play_record.h"
#include "rollout.h"
#include "snapshot_file.h"
#include "team.h"
#include "vec3.h"

namespace cse::botbrain::demo {

namespace {

template <typename Object, void (*Destroy)(Object *)>
struct Destroyer {
    void operator()(Object *object) const {
        Destroy(object);
    }
};

using WorldHandle = std::unique_ptr<bb_world, Destroyer<bb_world, bb_world_destroy>>;
using ModelHandle = std::unique_ptr<bb_model, Destroyer<bb_model, bb_model_destroy>>;
using LooksHandle = std::unique_ptr<bb_looks, Destroyer<bb_looks, bb_looks_destroy>>;
using RecorderHandle = std::unique_ptr<bb_recorder, Destroyer<bb_recorder, bb_recorder_destroy>>;
using BotHandle = std::unique_ptr<bb_bot, Destroyer<bb_bot, bb_bot_destroy>>;
using CoordinatorHandle = std::unique_ptr<bb_coordinator, Destroyer<bb_coordinator, bb_coordinator_destroy>>;
using RouteHandle = std::unique_ptr<bb_route, Destroyer<bb_route, bb_route_destroy>>;

constexpr std::array<int, 2> Teams = { BB_TEAM_TERRORIST, BB_TEAM_CT };

bool LoadModel(const std::string &path, ModelHandle &model, std::string &error) {
    std::vector<std::uint8_t> bytes;
    if (!ReadWholeFile(path, bytes, error)) {
        return false;
    }

    bb_model *created = nullptr;
    if (bb_model_create(bytes.data(), static_cast<std::uint32_t>(bytes.size()), &created) != BB_OK) {
        error = path + ": not a model for this version's features";
        return false;
    }

    model.reset(created);
    return true;
}

// As LoadWorld, over the C interface.
bool CreateWorld(const std::string &mapsDirectory, const SnapshotFileHeader &header, bool knowsPlaces,
    WorldHandle &world, std::string &error) {
    constexpr bool NeedsNav = true;
    MapFiles files;
    if (!ReadMapFiles(mapsDirectory, header.mapName, NeedsNav, files, error)) {
        return false;
    }

    std::vector<std::uint8_t> threats;
    std::string noThreats;
    const bool hasThreats = ReadWholeFile(files.base + ".bbthreat", threats, noThreats);
    bb_world_desc desc {};
    desc.map_name = header.mapName.c_str();
    desc.bsp_data = files.bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(files.bsp.size());
    desc.nav_data = files.nav.data();
    desc.nav_size = static_cast<std::uint32_t>(files.nav.size());
    desc.threat_data = hasThreats ? threats.data() : nullptr;
    desc.threat_size = static_cast<std::uint32_t>(threats.size());
    bb_world *created = nullptr;
    if (bb_world_create(&desc, &created) != BB_OK) {
        error = files.base + ": damaged map or navigation file";
        return false;
    }

    world.reset(created);
    if (header.mapCrc != 0 && header.mapCrc != bb_world_map_crc(created)) {
        char text[128];
        std::snprintf(text, sizeof(text), ": the demo was recorded on map CRC %08x, the map file has %08x",
            header.mapCrc, bb_world_map_crc(created));
        error = header.mapName + text;
        return false;
    }

    if (hasThreats && bb_world_has_threats(created) == 0) {
        error = files.base + ".bbthreat: damaged, or made for another map or navigation file";
        return false;
    }

    // As a server does.
    const auto load = [created, &files, &error](const char *extension, auto loadTable) {
        std::vector<std::uint8_t> table;
        std::string noTable;
        if (ReadWholeFile(files.base + extension, table, noTable)
            && loadTable(created, table.data(), static_cast<std::uint32_t>(table.size())) != BB_OK) {
            error = files.base + extension + ": damaged, or made for another version of the map";
            return false;
        }

        return true;
    };
    return load(".bbopen", bb_world_load_open_places) && (!knowsPlaces || load(".bbplaces", bb_world_load_places));
}

// The path of a file in the policy's folder.
std::string Beside(const std::string &modelPath, const char *name) {
    const std::size_t slash = modelPath.find_last_of("/\\");
    return (slash == std::string::npos ? std::string() : modelPath.substr(0, slash + 1)) + name;
}

// The held looks of this file, or none without it.
bool LoadLooks(const std::string &path, LooksHandle &looks, std::string &error) {
    std::vector<std::uint8_t> bytes;
    std::string noLooks;
    if (!ReadWholeFile(path, bytes, noLooks)) {
        return true;
    }

    bb_looks *created = nullptr;
    if (bb_looks_create(bytes.data(), static_cast<std::uint32_t>(bytes.size()), &created) != BB_OK) {
        error = path + ": not a file of looks for this version";
        return false;
    }

    looks.reset(created);
    return true;
}

std::string LooksPath(const ReplayInput &input) {
    return Beside(input.modelPath, "looks.bbintent");
}

std::string TeamPath(const ReplayInput &input) {
    return Beside(input.modelPath, "coordinator.bbteam");
}

std::string StopsPath(const ReplayInput &input) {
    return Beside(input.modelPath, "stops.bbstops");
}

// Everything a server keeps for a learned bot, but for the rules of the game.
class Replayer {
public:
    bool Create(const ReplayInput &input, const SnapshotFileHeader &header, ReplayStats &stats, std::string &error);
    bool Run(SnapshotReader &reader, std::FILE *output, ReplayStats &stats, std::string &error);
    // Writes the rest of the rollout: the last decision comes as the bot goes.
    void Finish();

private:
    // Tells the coordinators where everybody is, as a server does. A recording
    // leaves out living players the recorder could not have seen, and without
    // any enemy alive a coordinator takes the round for over and falls silent:
    // those stand where they last were. So does one who has left the game, for
    // the recording does not tell him from the others: he stays alive for the
    // coordinators.
    void UpdateCoordinators(const SnapshotFrame &frame);
    // Whether the recorder, alive, was put elsewhere since the last frame.
    bool Moved(const bb_snapshot &snapshot);
    // The way to where the coordinator sends the bot, as its intent; without
    // one the bot means to stay.
    bb_intent Lead(const bb_snapshot &snapshot, const bb_coordinator *team, bool &led);

    // What uses others is declared, and so destroyed, after them.
    WorldHandle m_world;
    ModelHandle m_model;
    LooksHandle m_looks;
    std::array<CoordinatorHandle, Teams.size()> m_coordinators;
    RecorderHandle m_recorder;
    BotHandle m_bot;
    RouteHandle m_route;
    // By entity index, as last seen alive; index 0 for nobody.
    std::array<bb_player_state, TeamEntityCount> m_lastAlive {};
    std::vector<bb_player_state> m_everybody;
    bool m_hasUpdate = false;
    float m_updateTime = 0.0f;
    bool m_wasAlive = false;
    float m_lastTime = 0.0f;
    Vec3 m_lastOrigin;
};

bool Replayer::Create(const ReplayInput &input, const SnapshotFileHeader &header, ReplayStats &stats,
    std::string &error) {
    if (!LoadModel(input.modelPath, m_model, error)) {
        return false;
    }

    stats.knowsPlaces = bb_model_knows_places(m_model.get()) != 0;
    if (!CreateWorld(input.mapsDirectory, header, stats.knowsPlaces, m_world, error)
        || !LoadLooks(LooksPath(input), m_looks, error)) {
        return false;
    }

    std::vector<std::uint8_t> stops;
    std::string noStops;
    if (ReadWholeFile(StopsPath(input), stops, noStops)
        && bb_world_load_stops(m_world.get(), stops.data(), static_cast<std::uint32_t>(stops.size())) != BB_OK) {
        error = StopsPath(input) + ": damaged, or of another version";
        return false;
    }

    stats.hasLooks = m_looks != nullptr;
    stats.hasPlaces = bb_world_has_places(m_world.get()) != 0;
    stats.hasThreats = bb_world_has_threats(m_world.get()) != 0;
    const std::string teamPath = TeamPath(input);
    std::vector<std::uint8_t> teamModel;
    std::string noTeamModel;
    stats.hasCoordinatorModel = ReadWholeFile(teamPath, teamModel, noTeamModel);
    for (std::size_t index = 0; index < Teams.size(); index++) {
        const auto seed = static_cast<std::uint64_t>(Teams[index]);
        bb_coordinator *coordinator = nullptr;
        if (bb_coordinator_create(m_world.get(), stats.hasCoordinatorModel ? teamModel.data() : nullptr,
                static_cast<std::uint32_t>(teamModel.size()), Teams[index], seed, &coordinator)
            != BB_OK) {
            error = teamPath + ": not a coordinator model for this version's features";
            return false;
        }

        m_coordinators[index].reset(coordinator);
    }

    if (!input.rolloutPath.empty()) {
        if (bb_model_version(m_model.get()) > 1) {
            error = input.modelPath + ": a bot with a model of version 2 writes no rollout";
            return false;
        }

        bb_recorder *recorder = nullptr;
        if (bb_recorder_create(input.rolloutPath.c_str(), &recorder) != BB_OK) {
            error = "cannot create " + input.rolloutPath;
            return false;
        }

        m_recorder.reset(recorder);
    }

    // As the server's, but for the seed. The rest stays zero: the bot plays as
    // the policy and its rules do.
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_LEARNED;
    desc.model = m_model.get();
    desc.seed = input.seed;
    desc.temperature = ServerTemperature;
    desc.onset = ServerOnset;
    desc.odds_off = ServerOddsOff;
    desc.looks = m_looks.get();
    desc.looks_mode = m_looks != nullptr ? ServerLooks : BB_LOOKS_OFF;
    desc.stops = ServerStops;
    desc.wall_looks = ServerWallLooks;
    desc.recorder = m_recorder.get();
    bb_bot *bot = nullptr;
    bb_route *route = nullptr;
    if (bb_bot_create(m_world.get(), &desc, &bot) != BB_OK) {
        error = "cannot create the bot";
        return false;
    }

    m_bot.reset(bot);
    if (bb_route_create(m_world.get(), &route) != BB_OK) {
        error = "cannot create the bot's route";
        return false;
    }

    m_route.reset(route);
    return true;
}

void Replayer::UpdateCoordinators(const SnapshotFrame &frame) {
    constexpr float UpdateSeconds = 0.1f;
    const bb_snapshot &snapshot = frame.snapshot;
    std::array<bool, TeamEntityCount> present {};
    for (const bb_player_state &player : frame.players) {
        if (player.entity_index < 1 || player.entity_index >= TeamEntityCount) {
            continue;
        }

        const auto slot = static_cast<std::size_t>(player.entity_index);
        present[slot] = true;
        if ((player.flags & BB_PLAYER_ALIVE) != 0) {
            m_lastAlive[slot] = player;
        }
    }

    const float now = snapshot.time;
    if (m_hasUpdate && now >= m_updateTime && now - m_updateTime < UpdateSeconds) {
        return;
    }

    m_hasUpdate = true;
    m_updateTime = now;
    m_everybody = frame.players;
    for (std::size_t slot = 1; slot < m_lastAlive.size(); slot++) {
        // The dead are in the recording, as the scoreboard marks them.
        if (!present[slot] && m_lastAlive[slot].entity_index != 0) {
            m_everybody.push_back(m_lastAlive[slot]);
        }
    }

    const auto count = static_cast<std::uint32_t>(m_everybody.size());
    for (const CoordinatorHandle &coordinator : m_coordinators) {
        bb_coordinator_update(coordinator.get(), m_everybody.data(), count, &snapshot.round, now);
    }
}

bool Replayer::Moved(const bb_snapshot &snapshot) {
    const bool present = snapshot.self < snapshot.player_count;
    const bool alive = present && (snapshot.players[snapshot.self].flags & BB_PLAYER_ALIVE) != 0;
    const Vec3 origin = alive ? ToVec3(snapshot.players[snapshot.self].origin) : Vec3();
    const float elapsed = snapshot.time - m_lastTime;
    const bool moved = alive && m_wasAlive
        && (elapsed < 0.0f || Length(origin - m_lastOrigin) > MaxTravelSpeed * elapsed + TeleportMargin);
    m_wasAlive = alive;
    m_lastTime = snapshot.time;
    m_lastOrigin = origin;
    return moved;
}

bb_intent Replayer::Lead(const bb_snapshot &snapshot, const bb_coordinator *team, bool &led) {
    // What the game gives a player with a knife or a pistol.
    constexpr float Gravity = 800.0f;
    constexpr float RunSpeed = 250.0f;
    // The defaults of bot_brain_nav_break, bot_brain_nav_ladders and
    // bot_brain_nav_ways; those of its other flags are off
    // (src/cstrike/regamedll/bot_brain_nav.cpp).
    constexpr std::uint32_t ServerMovement = BB_MOVEMENT_BREAKS | BB_MOVEMENT_LADDER_TURNS | BB_MOVEMENT_WAYS;
    const bb_player_state &self = snapshot.players[snapshot.self];
    bb_intent intent {};
    intent.flags = BB_INTENT_GOAL;
    intent.goal = ToBbVec3(FeetPosition(self));
    bb_vec3 destination {};
    if (bb_coordinator_destination(team, self.entity_index, &destination) >= 0) {
        bb_route_set_destination(m_route.get(), &destination);
    }

    bb_movement movement {};
    movement.gravity = Gravity;
    movement.max_speed = RunSpeed;
    movement.flags = ServerMovement;
    bb_route_result result {};
    led = bb_route_update(m_route.get(), &self, &movement, snapshot.time, RunSpeed * BB_INTENT_GOAL_SECONDS, &result)
            == BB_OK
        && (result.flags & BB_ROUTE_PATH) != 0;
    if (led) {
        intent.goal = result.goal;
    }

    return intent;
}

// The bits of a float, so that nothing is lost to rounding.
void WriteFloat(std::FILE *output, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    std::fprintf(output, " %08" PRIx32, bits);
}

void WriteVector(std::FILE *output, const bb_vec3 &value) {
    WriteFloat(output, value.x);
    WriteFloat(output, value.y);
    WriteFloat(output, value.z);
}

// A point that is there or not.
void WritePoint(std::FILE *output, const char *name, bool found, const bb_vec3 &point) {
    std::fprintf(output, " %s", name);
    if (found) {
        WriteVector(output, point);
    } else {
        std::fputs(" -", output);
    }
}

bool Replayer::Run(SnapshotReader &reader, std::FILE *output, ReplayStats &stats, std::string &error) {
    SnapshotFrame frame;
    while (reader.Next(frame, error)) {
        bb_snapshot &snapshot = frame.snapshot;
        const bool present = snapshot.self < snapshot.player_count;
        if (present) {
            // Coordinators send bots, not people. snapshot.players is this list.
            frame.players[snapshot.self].flags |= BB_PLAYER_BOT;
        }

        if (frame.commands.previous.known) {
            snapshot.fallback = frame.commands.previous.command;
        }

        UpdateCoordinators(frame);
        // As the server: a bot put elsewhere starts afresh, though its way goes
        // on. One that dies needs no telling, but its way ends.
        if (Moved(snapshot) || !present) {
            bb_bot_forget(m_bot.get());
        }

        const bool alive = present && (snapshot.players[snapshot.self].flags & BB_PLAYER_ALIVE) != 0;
        if (!alive) {
            bb_route_set_destination(m_route.get(), nullptr);
        }

        const std::uint32_t before = bb_bot_decisions(m_bot.get());
        bb_command command {};
        bool thought = false;
        bb_vec3 look {};
        bool looks = false;
        bb_vec3 support {};
        bool supports = false;
        bb_vec3 rotation {};
        bool rotates = false;
        bool led = false;
        if (present) {
            const bb_player_state &self = snapshot.players[snapshot.self];
            for (std::size_t index = 0; index < Teams.size(); index++) {
                if (self.team == Teams[index]) {
                    snapshot.team = m_coordinators[index].get();
                }
            }

            const bool plays = alive && snapshot.team != nullptr;
            if (plays) {
                supports = bb_coordinator_support(snapshot.team, self.entity_index, &support) != 0;
                rotates = bb_coordinator_rotate(snapshot.team, self.entity_index, &rotation) != 0;
                snapshot.intent = Lead(snapshot, snapshot.team, led);
            }

            thought = bb_bot_think(m_bot.get(), &snapshot, &command) == BB_OK;
            looks = plays
                && bb_route_lookout(m_route.get(), snapshot.players, snapshot.player_count, snapshot.self,
                       snapshot.team, snapshot.time, &look)
                    != 0;
        }

        const bool decided = bb_bot_decisions(m_bot.get()) != before;
        std::fprintf(output, "%" PRIu64, stats.frames);
        WriteFloat(output, snapshot.time);
        std::fputs(decided ? " d" : " -", output);
        if (thought) {
            WriteVector(output, command.view_angles);
            WriteFloat(output, command.forward_move);
            WriteFloat(output, command.side_move);
            WriteFloat(output, command.up_move);
            std::fprintf(output, " %04x %02x %02x", static_cast<unsigned int>(command.buttons),
                static_cast<unsigned int>(command.impulse), static_cast<unsigned int>(command.msec));
        } else {
            std::fputs(" none", output);
        }

        WritePoint(output, "look", looks, look);
        WritePoint(output, "support", supports, support);
        WritePoint(output, "rotate", rotates, rotation);
        std::fputc('\n', output);
        stats.frames++;
        if (decided) {
            const std::uint32_t basis = bb_bot_decision_basis(m_bot.get());
            stats.decisions++;
            stats.threatPlaces += (basis & BB_BASIS_THREAT_PLACE) != 0 ? 1 : 0;
            stats.enemiesInSight += (basis & BB_BASIS_ENEMY_IN_SIGHT) != 0 ? 1 : 0;
            stats.enemiesLost += (basis & BB_BASIS_ENEMY_LOST) != 0 ? 1 : 0;
            stats.enemiesKnown += (basis & BB_BASIS_ENEMY_KNOWN) != 0 ? 1 : 0;
            stats.stops += (basis & BB_BASIS_STOPS) != 0 ? 1 : 0;
            stats.lookouts += looks ? 1 : 0;
            stats.led += led ? 1 : 0;
            stats.supports += supports ? 1 : 0;
            stats.rotations += rotates ? 1 : 0;
        }
    }

    return error.empty();
}

void Replayer::Finish() {
    m_bot.reset();
    m_recorder.reset();
}

// Whether the rollout holds a record for every decision: a recorder stops
// without a word at the first write that fails.
bool IsWholeRollout(const std::string &path, std::uint64_t decisions) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return false;
    }

    const bool atEnd = std::fseek(file, 0, SEEK_END) == 0;
    const long size = atEnd ? std::ftell(file) : -1;
    std::fclose(file);
    return size >= 0 && static_cast<std::uint64_t>(size) == RolloutHeaderBytes + decisions * RolloutRecordBytes;
}

bool WriteReplay(const ReplayInput &input, SnapshotReader &reader, const std::string &outputPath, ReplayStats &stats,
    std::string &error) {
    Replayer replayer;
    if (!replayer.Create(input, reader.Header(), stats, error)) {
        return false;
    }

    // Binary, or Windows would end its lines otherwise.
    std::FILE *output = std::fopen(outputPath.c_str(), "wb");
    if (output == nullptr) {
        error = "cannot create " + outputPath;
        return false;
    }

    const bool replayed = replayer.Run(reader, output, stats, error);
    replayer.Finish();
    const bool failed = std::ferror(output) != 0;
    if (std::fclose(output) != 0 || failed) {
        error = error.empty() ? "cannot write " + outputPath : error;
        return false;
    }

    if (replayed && !input.rolloutPath.empty() && !IsWholeRollout(input.rolloutPath, stats.decisions)) {
        error = "cannot write " + input.rolloutPath;
        return false;
    }

    return replayed;
}

void RemoveOutputs(const ReplayInput &input, const std::string &outputPath) {
    std::remove(outputPath.c_str());
    if (!input.rolloutPath.empty()) {
        std::remove(input.rolloutPath.c_str());
    }
}

// Whether a file is named as those of maps are.
bool IsNamedAsMapFile(const std::string &path) {
    const std::size_t dot = path.find_last_of('.');
    std::string extension = dot == std::string::npos ? std::string() : path.substr(dot);
    std::transform(extension.begin(), extension.end(), extension.begin(),
        [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return extension == ".bsp" || extension == ".nav" || extension == ".bbthreat" || extension == ".bbplaces"
        || extension == ".bbopen";
}

// As RemoveOutputs, when no recording tells which map's files are read: any map's
// may be the one meant, and stays.
void RemoveOutputsOfNoMap(const ReplayInput &input, const std::string &outputPath) {
    for (const std::string &path : { outputPath, input.rolloutPath }) {
        if (!path.empty() && !IsNamedAsMapFile(path)) {
            std::remove(path.c_str());
        }
    }
}

} // namespace

bool ReplayRecording(const ReplayInput &input, const std::string &outputPath, ReplayStats &stats, std::string &error) {
    stats = ReplayStats();
    error.clear();
    // Before any output is touched: removing one that is an input would destroy it.
    const std::vector<std::string> outputs = { outputPath, input.rolloutPath };
    if (!CheckOutputs(outputs, { input.modelPath, input.snapshotPath, TeamPath(input), LooksPath(input),
            StopsPath(input) }, error)) {
        return false;
    }

    SnapshotReader reader;
    if (!reader.Open(input.snapshotPath, error)) {
        RemoveOutputsOfNoMap(input, outputPath);
        return false;
    }

    constexpr bool WithThreats = true;
    if (!CheckOutputs(outputs, MapFilePaths(input.mapsDirectory, reader.Header().mapName, WithThreats), error)) {
        return false;
    }

    // Those of an earlier replay must not pass for this one's.
    RemoveOutputs(input, outputPath);
    if (!WriteReplay(input, reader, outputPath, stats, error)) {
        RemoveOutputs(input, outputPath);
        return false;
    }

    return true;
}

} // namespace cse::botbrain::demo
