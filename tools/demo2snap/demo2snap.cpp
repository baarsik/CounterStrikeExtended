// Converts a Half-Life demo into a bot brain snapshot file, prints one, turns
// one into training samples or a play record, or has a learned bot play it.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "demo/demo_file.h"
#include "demo/grenade_set.h"
#include "demo/map_files.h"
#include "demo/nade_places_builder.h"
#include "demo/output_check.h"
#include "demo/play_set.h"
#include "demo/presence_builder.h"
#include "demo/replay.h"
#include "demo/snapshot_builder.h"
#include "demo/snapshot_file.h"
#include "demo/team_set.h"
#include "demo/threat_builder.h"
#include "demo/training_set.h"
#include "model.h"
#include "play_record.h"
#include "world.h"

namespace {

using namespace cse::botbrain::demo;

constexpr int ExitSuccess = 0;
constexpr int ExitFailure = 1;
constexpr int ExitUsage = 2;

void PrintUsage() {
    std::fprintf(stderr,
        "usage: demo2snap <demo.dem> <output.bbsnap>\n"
        "       demo2snap --dump <file.bbsnap> [frame limit]\n"
        "       demo2snap --grenades <demo.dem> <output.bbnades>\n"
        "         (every throw the demo tells of, and what grenades the recorder carried)\n"
        "       demo2snap --train [--interp <seconds>] <file.bbsnap> <maps directory> <output.bbtrain>\n"
        "         (the maps directory holds <map>.bsp and <map>.nav; --interp is the recorder's\n"
        "         ex_interp, 0.1 by default)\n"
        "       demo2snap --play [--interp <seconds>] <file.bbsnap> <maps directory> <output.bbplay>\n"
        "         (what the recorder did, as bot_brain_play records bots, for tools/botbrain_detect.py)\n"
        "       demo2snap --replay [--seed <number>] [--rollout <output.bbroll>] <policy.bbmodel> <file.bbsnap>\n"
        "         <maps directory> <output.txt>\n"
        "         (what a learned bot does in the recorder's place, bit for bit, to compare two builds;\n"
        "         coordinator.bbteam, looks.bbintent and stops.bbstops beside the policy, <map>.bbthreat and\n"
        "         <map>.bbopen are used when they are there, and <map>.bbplaces for a policy that is told of places)\n"
        "       demo2snap --evaluate <model.bbmodel> <file.bbtrain>...\n"
        "       demo2snap --team <file.bbsnap> <maps directory> <output.bbteams>\n"
        "         (coordinator samples from a recording that shows every player)\n"
        "       demo2snap --threats <maps directory> <output.bbthreat> <file.bbsnap>...\n"
        "         (where recordings of one map first saw enemies; --train reads <map>.bbthreat\n"
        "         from the maps directory when it is there)\n"
        "       demo2snap --presence <maps directory> <output.bbpresence> <file.bbsnap>...\n"
        "         (how often enemies are near each place over a round, from recordings of one map that\n"
        "         show every player)\n"
        "       demo2snap --places <maps directory> <output.bbnadeplaces> <pairs> [--public <pairs>]\n"
        "         (where people threw grenades on one map; a pair is a <file.bbsnap> and a <file.bbnades>\n"
        "         made from the same demo, those after --public of players on public servers)\n");
}

// Whether a command may write its output, which is none of the files it reads;
// says so if not. Ask before anything is written.
bool MayWrite(const char *outputPath, const std::vector<std::string> &inputs) {
    std::string error;
    if (CheckOutputs({ outputPath }, inputs, error)) {
        return true;
    }

    std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
    return false;
}

// As above, for a command that reads recordings and the files of their map.
bool MayWrite(const char *outputPath, std::vector<std::string> inputs, const char *mapsDirectory,
    const std::string &mapName, bool withThreats) {
    const std::vector<std::string> mapFiles = MapFilePaths(mapsDirectory, mapName, withThreats);
    inputs.insert(inputs.end(), mapFiles.begin(), mapFiles.end());
    return MayWrite(outputPath, inputs);
}

int Train(const char *snapshotPath, const char *mapsDirectory, const char *outputPath, float interpSeconds) {
    std::string error;
    SnapshotReader reader;
    if (!reader.Open(snapshotPath, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    const std::string &mapName = reader.Header().mapName;
    constexpr bool WithThreats = true;
    if (!MayWrite(outputPath, { snapshotPath }, mapsDirectory, mapName, WithThreats)) {
        return ExitFailure;
    }

    cse::botbrain::World world(mapName);
    if (!LoadWorld(mapsDirectory, reader.Header().mapCrc, world, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    TrainingWriter writer;
    TrainingExporter exporter(world, interpSeconds);
    ExportStats stats;
    if (!writer.Open(outputPath, mapName, error) || !exporter.Run(reader, writer, stats, error)
        || !writer.Close(error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        // A partial file must not pass for a complete one; close it before removing it.
        std::string ignored;
        writer.Close(ignored);
        std::remove(outputPath);
        return ExitFailure;
    }

    std::printf("%s: map %s, %llu frames, %llu decisions, %llu samples, %llu unlabelled, %llu episodes\n",
        snapshotPath, mapName.c_str(), static_cast<unsigned long long>(stats.frames),
        static_cast<unsigned long long>(stats.decisions), static_cast<unsigned long long>(stats.samples),
        static_cast<unsigned long long>(stats.unlabelled), static_cast<unsigned long long>(stats.episodes));
    return ExitSuccess;
}

int Play(const char *snapshotPath, const char *mapsDirectory, const char *outputPath, float interpSeconds) {
    std::string error;
    SnapshotReader reader;
    if (!reader.Open(snapshotPath, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    const std::string &mapName = reader.Header().mapName;
    constexpr bool WithThreats = true;
    if (!MayWrite(outputPath, { snapshotPath }, mapsDirectory, mapName, WithThreats)) {
        return ExitFailure;
    }

    cse::botbrain::World world(mapName);
    if (!LoadWorld(mapsDirectory, reader.Header().mapCrc, world, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    cse::botbrain::PlayWriter writer;
    PlayExporter exporter(world, interpSeconds);
    PlayExportStats stats;
    bool written = writer.Open(outputPath, mapName, error) && exporter.Run(reader, writer, stats, error);
    if (written && !writer.Close()) {
        error = "cannot finish writing the play file";
        written = false;
    }

    if (!written) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        // A partial file must not pass for a complete one; close it before removing it.
        writer.Close();
        std::remove(outputPath);
        return ExitFailure;
    }

    std::printf("%s: map %s, %llu frames, %llu rows\n", snapshotPath, mapName.c_str(),
        static_cast<unsigned long long>(stats.frames), static_cast<unsigned long long>(stats.rows));
    return ExitSuccess;
}

int Replay(const ReplayInput &input, const char *outputPath) {
    std::string error;
    ReplayStats stats;
    if (!ReplayRecording(input, outputPath, stats, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    const char *places = "not used";
    if (stats.knowsPlaces) {
        places = stats.hasPlaces ? "by table" : "by shape";
    }

    std::printf("%s: threats %s, coordinator model %s, looks %s, places %s, onset %g, %llu frames, %llu decisions: "
                "%llu with a threat place, %llu enemy in sight, %llu enemy lost, %llu enemy known, "
                "%llu lookout point, %llu led, %llu support, %llu rotate, %llu where people stop more or less\n",
        input.snapshotPath.c_str(), stats.hasThreats ? "yes" : "no", stats.hasCoordinatorModel ? "yes" : "no",
        stats.hasLooks ? "yes" : "no", places, static_cast<double>(ServerOnset),
        static_cast<unsigned long long>(stats.frames), static_cast<unsigned long long>(stats.decisions),
        static_cast<unsigned long long>(stats.threatPlaces), static_cast<unsigned long long>(stats.enemiesInSight),
        static_cast<unsigned long long>(stats.enemiesLost), static_cast<unsigned long long>(stats.enemiesKnown),
        static_cast<unsigned long long>(stats.lookouts), static_cast<unsigned long long>(stats.led),
        static_cast<unsigned long long>(stats.supports), static_cast<unsigned long long>(stats.rotations),
        static_cast<unsigned long long>(stats.stops));
    return ExitSuccess;
}

int Team(const char *snapshotPath, const char *mapsDirectory, const char *outputPath) {
    std::string error;
    SnapshotReader reader;
    if (!reader.Open(snapshotPath, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    const std::string &mapName = reader.Header().mapName;
    constexpr bool WithThreats = true;
    if (!MayWrite(outputPath, { snapshotPath }, mapsDirectory, mapName, WithThreats)) {
        return ExitFailure;
    }

    cse::botbrain::World world(mapName);
    if (!LoadWorld(mapsDirectory, reader.Header().mapCrc, world, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    // The same recording always gives the same samples.
    constexpr std::uint64_t FnvOffset = 14695981039346656037ull;
    constexpr std::uint64_t FnvPrime = 1099511628211ull;
    std::uint64_t seed = FnvOffset;
    for (const char *letter = snapshotPath; *letter != '\0'; letter++) {
        seed = (seed ^ static_cast<unsigned char>(*letter)) * FnvPrime;
    }

    std::vector<std::uint8_t> bytes;
    TeamSetStats stats;
    if (!BuildTeamSet(world, reader, seed, bytes, stats, error)) {
        std::fprintf(stderr, "demo2snap: %s: %s\n", snapshotPath, error.c_str());
        return ExitFailure;
    }

    std::FILE *file = std::fopen(outputPath, "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "demo2snap: cannot create %s\n", outputPath);
        return ExitFailure;
    }

    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (std::fclose(file) != 0 || !written) {
        std::remove(outputPath);
        std::fprintf(stderr, "demo2snap: cannot write %s\n", outputPath);
        return ExitFailure;
    }

    std::printf("%s: map %s, %llu frames, %u rounds, %llu samples\n", snapshotPath, mapName.c_str(),
        static_cast<unsigned long long>(stats.frames), stats.rounds, static_cast<unsigned long long>(stats.samples));
    return ExitSuccess;
}

// Whether a recording is of the world's map; without a CRC the name must do.
bool OnMap(const SnapshotFileHeader &header, const cse::botbrain::World &world) {
    const bool sameName = std::equal(header.mapName.begin(), header.mapName.end(), world.MapName().begin(),
        world.MapName().end(), [](unsigned char left, unsigned char right) {
            return std::tolower(left) == std::tolower(right);
        });
    return sameName && (header.mapCrc == 0 || header.mapCrc == world.MapCrc());
}

int WriteTable(const char *outputPath, const std::vector<std::uint8_t> &bytes) {
    std::FILE *file = std::fopen(outputPath, "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "demo2snap: cannot create %s\n", outputPath);
        return ExitFailure;
    }

    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (std::fclose(file) != 0 || !written) {
        std::remove(outputPath);
        std::fprintf(stderr, "demo2snap: cannot write %s\n", outputPath);
        return ExitFailure;
    }

    return ExitSuccess;
}

// Loads the first recording's map and calls add with a reader of each recording
// of it, every step paths, and its place among the paths; files that cannot be
// read or are of another map are named and skipped. False when the map cannot be
// loaded, or when the output is one of the files read.
template <typename Add>
bool ReadRecordings(cse::botbrain::World &world, const char *mapsDirectory, const char *outputPath, char **paths,
    int count, int step, Add add) {
    std::string error;
    // Every table this reads for is one of its own; none needs the threats.
    constexpr bool WithThreats = false;
    SnapshotReader first;
    if (!first.Open(paths[0], error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return false;
    }

    const std::vector<std::string> inputs(paths, paths + count);
    if (!MayWrite(outputPath, inputs, mapsDirectory, first.Header().mapName, WithThreats)) {
        return false;
    }

    if (!LoadWorld(mapsDirectory, first.Header().mapCrc, world, error, WithThreats)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return false;
    }

    for (int index = 0; index + step <= count; index += step) {
        SnapshotReader reader;
        error.clear();
        if (!reader.Open(paths[index], error)) {
            std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        } else if (!OnMap(reader.Header(), world)) {
            std::fprintf(stderr, "demo2snap: %s: recorded on another map, skipped\n", paths[index]);
        } else if (!add(reader, index, error)) {
            std::fprintf(stderr, "demo2snap: %s: %s\n", paths[index], error.c_str());
        }
    }

    return true;
}

std::string MapNameOf(const char *snapshotPath) {
    std::string error;
    SnapshotReader reader;
    return reader.Open(snapshotPath, error) ? reader.Header().mapName : std::string();
}

int Presence(const char *mapsDirectory, const char *outputPath, char **snapshotPaths, int count) {
    cse::botbrain::World world(MapNameOf(snapshotPaths[0]));
    std::unique_ptr<PresenceBuilder> builder;
    const auto add = [&](SnapshotReader &reader, int, std::string &error) {
        if (builder == nullptr) {
            builder = std::make_unique<PresenceBuilder>(world);
        }

        return builder->Add(reader, error);
    };
    if (!ReadRecordings(world, mapsDirectory, outputPath, snapshotPaths, count, 1, add)) {
        return ExitFailure;
    }

    const PresenceStats stats = builder != nullptr ? builder->Stats() : PresenceStats();
    if (stats.recordings < MinPresenceRecordings) {
        std::fprintf(stderr, "demo2snap: %s: %u recordings, presence needs at least %u\n", world.MapName().c_str(),
            stats.recordings, MinPresenceRecordings);
        return ExitFailure;
    }

    const int result = WriteTable(outputPath, builder->Finish());
    if (result == ExitSuccess) {
        std::printf("%s: map %s, %u recordings, %u rounds, %llu samples\n", outputPath, world.MapName().c_str(),
            stats.recordings, stats.rounds, static_cast<unsigned long long>(stats.samples));
    }

    return result;
}

// The first professional of count paths are of professionals' games.
int Places(const char *mapsDirectory, const char *outputPath, char **paths, int count, int professional) {
    constexpr int PairPaths = 2;
    cse::botbrain::World world(MapNameOf(paths[0]));
    NadePlacesBuilder builder;
    const auto add = [&](SnapshotReader &reader, int index, std::string &error) {
        std::vector<std::uint8_t> bytes;
        GrenadeFile grenades;
        return ReadWholeFile(paths[index + 1], bytes, error) && ParseGrenades(bytes, grenades, error)
            && builder.Add(reader, grenades, index < professional, error);
    };
    if (!ReadRecordings(world, mapsDirectory, outputPath, paths, count, PairPaths, add)) {
        return ExitFailure;
    }

    const std::size_t throws = builder.Throws().size();
    if (throws < MinPlacesThrows) {
        std::fprintf(stderr, "demo2snap: %s: %llu throws, places need at least %llu\n", world.MapName().c_str(),
            static_cast<unsigned long long>(throws), static_cast<unsigned long long>(MinPlacesThrows));
        return ExitFailure;
    }

    const int result = WriteTable(outputPath, builder.Finish(world.MapCrc()));
    if (result == ExitSuccess) {
        const auto others = std::count_if(builder.Throws().begin(), builder.Throws().end(),
            [](const cse::botbrain::PersonThrow &thrown) { return !thrown.professional; });
        std::printf("%s: map %s, %u recordings with throws, %u without, %llu throws, %llu on public servers\n",
            outputPath, world.MapName().c_str(), builder.Stats().recordings, builder.Stats().empty,
            static_cast<unsigned long long>(throws), static_cast<unsigned long long>(others));
    }

    return result;
}

int Threats(const char *mapsDirectory, const char *outputPath, char **snapshotPaths, int count) {
    std::string error;
    SnapshotReader first;
    if (!first.Open(snapshotPaths[0], error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    // The map's threat file is about to be replaced, and may not fit a newer
    // map or navigation file.
    constexpr bool WithThreats = false;
    const std::vector<std::string> inputs(snapshotPaths, snapshotPaths + count);
    if (!MayWrite(outputPath, inputs, mapsDirectory, first.Header().mapName, WithThreats)) {
        return ExitFailure;
    }

    cse::botbrain::World world(first.Header().mapName);
    if (!LoadWorld(mapsDirectory, first.Header().mapCrc, world, error, WithThreats)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    // Recordings of other maps or map versions are skipped, as is the map's
    // own threat file: a new one replaces it.
    ThreatBuilder builder(world);
    for (int index = 0; index < count; index++) {
        SnapshotReader reader;
        if (!reader.Open(snapshotPaths[index], error)) {
            std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
            continue;
        }

        const SnapshotFileHeader &header = reader.Header();
        const bool sameName = std::equal(header.mapName.begin(), header.mapName.end(), world.MapName().begin(),
            world.MapName().end(), [](unsigned char left, unsigned char right) {
                return std::tolower(left) == std::tolower(right);
            });
        if (!sameName || (header.mapCrc != 0 && header.mapCrc != world.MapCrc())) {
            std::fprintf(stderr, "demo2snap: %s: recorded on another map, skipped\n", snapshotPaths[index]);
            continue;
        }

        if (!builder.Add(reader, error)) {
            std::fprintf(stderr, "demo2snap: %s: %s\n", snapshotPaths[index], error.c_str());
            error.clear();
        }
    }

    const ThreatStats &stats = builder.Stats();
    if (stats.recordings < MinThreatRecordings) {
        std::fprintf(stderr, "demo2snap: %s: %u recordings, threats need at least %u\n", world.MapName().c_str(),
            stats.recordings, MinThreatRecordings);
        return ExitFailure;
    }

    const std::vector<std::uint8_t> bytes = builder.Finish();
    std::FILE *file = std::fopen(outputPath, "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "demo2snap: cannot create %s\n", outputPath);
        return ExitFailure;
    }

    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (std::fclose(file) != 0 || !written) {
        std::remove(outputPath);
        std::fprintf(stderr, "demo2snap: cannot write %s\n", outputPath);
        return ExitFailure;
    }

    std::printf("%s: map %s, %u recordings, %llu decisions, %llu first sightings\n", outputPath,
        world.MapName().c_str(), stats.recordings, static_cast<unsigned long long>(stats.decisions),
        static_cast<unsigned long long>(stats.sightings));
    return ExitSuccess;
}

int Convert(const char *demoPath, const char *outputPath) {
    if (!MayWrite(outputPath, { demoPath })) {
        return ExitFailure;
    }

    std::string error;
    DemoReader reader;
    if (!reader.Open(demoPath, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    DemoConverter converter;
    SnapshotWriter writer;
    ConversionStats stats;
    if (!converter.Run(reader, writer, outputPath, stats, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    std::printf("%s: map %s, %llu frames, %llu messages, %llu snapshots%s%s\n", demoPath,
        reader.Header().mapName.c_str(), static_cast<unsigned long long>(stats.frames),
        static_cast<unsigned long long>(stats.messages), static_cast<unsigned long long>(stats.snapshots),
        stats.fromSpectator ? " (spectator recording: no player commands)" : "",
        stats.stoppedAtMapChange ? " (stopped at a map change)" : "");
    return ExitSuccess;
}

int Grenades(const char *demoPath, const char *outputPath) {
    if (!MayWrite(outputPath, { demoPath })) {
        return ExitFailure;
    }

    std::string error;
    DemoReader reader;
    GrenadeFile grenades;
    if (!reader.Open(demoPath, error) || !ReadGrenades(reader, grenades, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    const std::vector<std::uint8_t> bytes = SerializeGrenades(grenades);
    std::FILE *file = std::fopen(outputPath, "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "demo2snap: cannot create %s\n", outputPath);
        return ExitFailure;
    }

    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (std::fclose(file) != 0 || !written) {
        std::remove(outputPath);
        std::fprintf(stderr, "demo2snap: cannot write %s\n", outputPath);
        return ExitFailure;
    }

    const auto count = [&grenades](std::uint32_t flag) {
        return static_cast<unsigned long long>(std::count_if(grenades.throws.begin(), grenades.throws.end(),
            [flag](const GrenadeThrow &thrown) {
                return (thrown.flags & flag) != 0;
            }));
    };
    std::printf("%s: map %s, %llu throws, %llu seen thrown, %llu with a burst, %llu by the recorder\n", demoPath,
        grenades.mapName.c_str(), static_cast<unsigned long long>(grenades.throws.size()),
        count(GrenadeThrowSeen), count(GrenadeBurstKnown), count(GrenadeByRecorder));
    return ExitSuccess;
}

void PrintVec3(const char *name, const bb_vec3 &value) {
    std::printf(" %s=(%.2f %.2f %.2f)", name, value.x, value.y, value.z);
}

void PrintCommand(const char *name, const RecordedCommand &recorded) {
    if (!recorded.known) {
        std::printf("  %s: unknown\n", name);
        return;
    }

    const bb_command &command = recorded.command;
    std::printf("  %s: offset=%d demo time=%.4f", name, recorded.frameOffset, recorded.demoTime);
    PrintVec3("view", command.view_angles);
    std::printf(" move=(%.0f %.0f %.0f) buttons=%#x msec=%u\n", command.forward_move, command.side_move,
        command.up_move, command.buttons, command.msec);
}

int Dump(const char *path, unsigned long limit) {
    std::string error;
    SnapshotReader reader;
    if (!reader.Open(path, error)) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    const SnapshotFileHeader &header = reader.Header();
    std::printf("map %s crc %08x game %s protocol %d recorder entity %d max clients %u flags %u\n",
        header.mapName.c_str(), header.mapCrc, header.gameDirectory.c_str(), header.netProtocol,
        header.recorderEntity, header.maxClients, header.flags);

    SnapshotFrame frame;
    unsigned long count = 0;
    while ((limit == 0 || count < limit) && reader.Next(frame, error)) {
        const bb_snapshot &snapshot = frame.snapshot;
        const SnapshotCommands &commands = frame.commands;
        std::printf("t=%.3f frame=%u players=%u self=%d round=%u remaining=%.1f\n", snapshot.time,
            commands.hostFrame, snapshot.player_count,
            snapshot.self == SnapshotNoSelf ? -1 : static_cast<int>(snapshot.self), snapshot.round.flags,
            snapshot.round.time_remaining);
        PrintCommand("previous", commands.previous);
        PrintCommand("response", commands.response);

        for (const bb_player_state &player : frame.players) {
            std::printf("  #%d team=%d flags=%#x", player.entity_index, player.team, player.flags);
            PrintVec3("origin", player.origin);
            PrintVec3("velocity", player.velocity);
            PrintVec3("view", player.view_angles);
            std::printf(" health=%.0f armor=%.0f weapon=%d clip=%d\n", player.health, player.armor, player.weapon_id,
                player.weapon_clip);
        }

        count++;
    }

    if (!error.empty()) {
        std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
        return ExitFailure;
    }

    return ExitSuccess;
}

// Mean negative log-likelihood of the recorded actions under a model, per
// action part, as tools/botbrain_train.py reports it.
int Evaluate(const char *modelPath, char **trainingPaths, int trainingCount) {
    using namespace cse::botbrain;
    std::string error;
    std::vector<std::uint8_t> bytes;
    Model model;
    if (!ReadWholeFile(modelPath, bytes, error) || !model.LoadForEvaluate(bytes.data(), bytes.size(), error)) {
        std::fprintf(stderr, "demo2snap: %s: %s\n", modelPath, error.c_str());
        return ExitFailure;
    }

    const auto crossEntropy = [](const float *logits, int count, int label) {
        const float largest = *std::max_element(logits, logits + count);
        double total = 0.0;
        for (int index = 0; index < count; index++) {
            total += std::exp(static_cast<double>(logits[index] - largest));
        }

        return std::log(total) - static_cast<double>(logits[label] - largest);
    };
    const auto binaryCrossEntropy = [](float logit, bool label) {
        // log(1 + exp(-x)) for the label's sign, without overflow.
        const double margin = label ? logit : -logit;
        return std::max(-margin, 0.0) + std::log1p(std::exp(-std::fabs(margin)));
    };

    double yaw = 0.0;
    double pitch = 0.0;
    double keys = 0.0;
    double flags = 0.0;
    std::uint64_t count = 0;
    TrainingSample sample;
    Outputs outputs;
    for (int file = 0; file < trainingCount; file++) {
        TrainingReader reader;
        if (!reader.Open(trainingPaths[file], error)) {
            std::fprintf(stderr, "demo2snap: %s\n", error.c_str());
            return ExitFailure;
        }

        while (reader.Next(sample, error)) {
            model.Evaluate(sample.features, outputs);
            const Action &action = sample.action;
            yaw += crossEntropy(outputs.data() + OutputYaw, RateBinCount, RateBin(action.yawRate));
            pitch += crossEntropy(outputs.data() + OutputPitch, RateBinCount, RateBin(action.pitchRate));
            keys += crossEntropy(outputs.data() + OutputForward, MoveClassCount, action.forward);
            keys += crossEntropy(outputs.data() + OutputSide, MoveClassCount, action.side);
            flags += binaryCrossEntropy(outputs[OutputWalk], action.walk);
            for (int button = 0; button < ActionButtonCount; button++) {
                flags += binaryCrossEntropy(outputs[static_cast<std::size_t>(OutputButtons + button)],
                    (action.buttons & (1u << button)) != 0);
            }

            count++;
        }

        if (!error.empty()) {
            std::fprintf(stderr, "demo2snap: %s: %s\n", trainingPaths[file], error.c_str());
            return ExitFailure;
        }
    }

    if (count == 0) {
        std::fprintf(stderr, "demo2snap: no samples\n");
        return ExitFailure;
    }

    const double samples = static_cast<double>(count);
    std::printf("samples %llu yaw %.6f pitch %.6f keys %.6f flags %.6f\n", static_cast<unsigned long long>(count),
        yaw / samples, pitch / samples, keys / samples, flags / samples);
    return ExitSuccess;
}

} // namespace

int main(int argc, char **argv) {
    constexpr int ConvertArguments = 3;
    constexpr int DumpArguments = 3;
    constexpr int DumpWithLimitArguments = 4;
    constexpr int TrainArguments = 5;
    constexpr int DecimalBase = 10;

    if (argc >= DumpArguments && std::strcmp(argv[1], "--dump") == 0) {
        if (argc > DumpWithLimitArguments) {
            PrintUsage();
            return ExitUsage;
        }

        const unsigned long limit = argc == DumpWithLimitArguments ? std::strtoul(argv[3], nullptr, DecimalBase) : 0;
        return Dump(argv[2], limit);
    }

    constexpr int GrenadesArguments = 4;
    if (argc >= 2 && std::strcmp(argv[1], "--grenades") == 0) {
        if (argc != GrenadesArguments) {
            PrintUsage();
            return ExitUsage;
        }

        return Grenades(argv[2], argv[3]);
    }

    constexpr int EvaluateMinimumArguments = 4;
    if (argc >= 2 && std::strcmp(argv[1], "--evaluate") == 0) {
        if (argc < EvaluateMinimumArguments) {
            PrintUsage();
            return ExitUsage;
        }

        return Evaluate(argv[2], argv + 3, argc - 3);
    }

    constexpr int ThreatsMinimumArguments = 5;
    if (argc >= 2 && std::strcmp(argv[1], "--threats") == 0) {
        if (argc < ThreatsMinimumArguments) {
            PrintUsage();
            return ExitUsage;
        }

        return Threats(argv[2], argv[3], argv + 4, argc - 4);
    }

    constexpr int PresenceMinimumArguments = 5;
    if (argc >= 2 && std::strcmp(argv[1], "--presence") == 0) {
        if (argc < PresenceMinimumArguments) {
            PrintUsage();
            return ExitUsage;
        }

        return Presence(argv[2], argv[3], argv + 4, argc - 4);
    }

    constexpr int PlacesMinimumArguments = 6;
    if (argc >= 2 && std::strcmp(argv[1], "--places") == 0) {
        std::vector<char *> paths(argv + std::min(argc, 4), argv + argc);
        const auto marker = std::find_if(paths.begin(), paths.end(),
            [](const char *path) { return std::strcmp(path, "--public") == 0; });
        const int professional = static_cast<int>(marker - paths.begin());
        if (marker != paths.end()) {
            paths.erase(marker);
        }

        if (argc < PlacesMinimumArguments || paths.size() < 2 || paths.size() % 2 != 0 || professional % 2 != 0) {
            PrintUsage();
            return ExitUsage;
        }

        return Places(argv[2], argv[3], paths.data(), static_cast<int>(paths.size()), professional);
    }

    constexpr int TeamArguments = 5;
    if (argc >= 2 && std::strcmp(argv[1], "--team") == 0) {
        if (argc != TeamArguments) {
            PrintUsage();
            return ExitUsage;
        }

        return Team(argv[2], argv[3], argv[4]);
    }

    constexpr int ReplayArguments = 6;
    if (argc >= 2 && std::strcmp(argv[1], "--replay") == 0) {
        ReplayInput input;
        int first = 2;
        // Each option has a value.
        while (argc - first > ReplayArguments - 2) {
            const char *value = argv[first + 1];
            if (std::strcmp(argv[first], "--rollout") == 0) {
                input.rolloutPath = value;
            } else if (std::strcmp(argv[first], "--seed") == 0) {
                char *end = nullptr;
                const unsigned long long seed = std::strtoull(value, &end, DecimalBase);
                if (end == value || *end != '\0' || value[0] == '-' || seed > UINT32_MAX) {
                    std::fprintf(stderr, "demo2snap: --seed takes a whole number from 0 to %u\n", UINT32_MAX);
                    return ExitUsage;
                }

                input.seed = static_cast<std::uint32_t>(seed);
            } else {
                break;
            }

            first += 2;
        }

        if (argc - first != ReplayArguments - 2) {
            PrintUsage();
            return ExitUsage;
        }

        input.modelPath = argv[first];
        input.snapshotPath = argv[first + 1];
        input.mapsDirectory = argv[first + 2];
        return Replay(input, argv[first + 3]);
    }

    // Both take the same arguments.
    const bool play = argc >= 2 && std::strcmp(argv[1], "--play") == 0;
    if (play || (argc >= 2 && std::strcmp(argv[1], "--train") == 0)) {
        float interpSeconds = cse::botbrain::demo::DefaultInterpSeconds;
        int first = 2;
        if (argc == TrainArguments + 2 && std::strcmp(argv[2], "--interp") == 0) {
            char *end = nullptr;
            interpSeconds = std::strtof(argv[3], &end);
            if (end == argv[3] || *end != '\0' || !(interpSeconds >= 0.0f)
                || interpSeconds > cse::botbrain::demo::MaxInterpSeconds) {
                std::fprintf(stderr, "demo2snap: --interp takes seconds from 0 to %g\n",
                    static_cast<double>(cse::botbrain::demo::MaxInterpSeconds));
                return ExitUsage;
            }

            first += 2;
        } else if (argc != TrainArguments) {
            PrintUsage();
            return ExitUsage;
        }

        return play ? Play(argv[first], argv[first + 1], argv[first + 2], interpSeconds)
                    : Train(argv[first], argv[first + 1], argv[first + 2], interpSeconds);
    }

    if (argc != ConvertArguments) {
        PrintUsage();
        return ExitUsage;
    }

    return Convert(argv[1], argv[2]);
}
