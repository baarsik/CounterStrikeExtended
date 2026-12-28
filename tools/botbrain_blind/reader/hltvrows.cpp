// Turns a spectator's demo into rows of every player with his shots and the enemies in his view, and marks of rounds.
// hltvrows <demo> <out.rows> <map.bsp>
//
// Built by "botbrain_blind.py build reader" from the project's demo parser with parser.patch. rows.py reads the result.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "demo/message_parser.h"
#include "demo/snapshot_builder.h"
#include "demo/snapshot_file.h"
#include "map/bsp.h"
#include "vec3.h"

using namespace cse::botbrain::demo;
using cse::botbrain::Vec3;

namespace {
#pragma pack(push, 1)
struct Row {
    float server;
    float demo;
    std::int32_t message;
    std::uint8_t entity;
    std::uint8_t team;
    std::uint8_t alive;
    std::uint8_t duck;
    std::uint8_t ladder;
    std::uint8_t shots;
    std::uint8_t spectator;
    std::uint8_t weapon;
    float x;
    float y;
    float z;
    float pitch;
    float yaw;
    std::int16_t sequence;
    std::int16_t gait;
    std::int16_t model;
    std::int16_t effects;
    float frame;
    std::uint32_t person;
    // How many enemies a line of sight reaches and how many of them are in view, and the slot and place of the one
    // nearest the crosshair, those in view first.
    std::uint8_t reached;
    std::uint8_t inView;
    std::uint8_t enemy;
    std::uint8_t mateAlive;
    float enemyYaw;
    float enemyPitch;
    float enemyDistance;
    // Degrees from the crosshair to the nearest enemy behind a wall, and units to the nearest living team mate.
    float hidden;
    float mate;
};

struct Mark {
    float server;
    float demo;
    std::int32_t kind;
    std::int32_t value;
};
#pragma pack(pop)

constexpr std::uint32_t Magic = 0x574f5248u;
constexpr std::int32_t RoundTime = 1;
constexpr std::int32_t Planted = 2;
constexpr std::int32_t RoundEnd = 3;

constexpr float StandingEye = 17.0f;
constexpr float DuckedEye = 12.0f;
constexpr float StandingHalf = 36.0f;
constexpr float DuckedHalf = 18.0f;
// Half of what a view of 90 degrees shows, and a little more.
constexpr float ViewYaw = 50.0f;
constexpr float ViewPitch = 40.0f;
// A hidden enemy closer than this can be heard, so looking at him says nothing.
constexpr float LeastHiddenDistance = 300.0f;
constexpr float NoHidden = 999.0f;
constexpr float NoMate = 9999.0f;
constexpr float DegreesPerRadian = 57.29578f;
constexpr int DuckedHull = 1;
constexpr int LadderMovement = 5;
// A spectator gets a third of the pitch, with the other sign.
constexpr double PitchScale = -3.0;
// A demo that ends in a broken message after this many rows is still of use.
constexpr std::size_t EnoughRows = 1000;

float Eye(const Row &row) {
    return row.duck ? DuckedEye : StandingEye;
}

float Wrap(float angle) {
    angle = std::fmod(angle + 180.0f, 360.0f);
    return (angle < 0.0f ? angle + 360.0f : angle) - 180.0f;
}

bool Plays(const Row &row) {
    return row.alive && row.team >= 1 && row.team <= 2;
}

// Fills in what each player of the last message, whose rows begin at first, sees of the others.
void Look(const cse::botbrain::Bsp &map, std::vector<Row> &rows, std::size_t first) {
    for (std::size_t i = first; i < rows.size(); i++) {
        Row &own = rows[i];
        own.hidden = NoHidden;
        own.mate = NoMate;
        if (!Plays(own)) {
            continue;
        }

        const Vec3 eye(own.x, own.y, own.z + Eye(own));
        bool bestInView = false;
        float bestOff = NoMate;
        for (std::size_t j = first; j < rows.size(); j++) {
            const Row &other = rows[j];
            if (i == j || !Plays(other)) {
                continue;
            }

            const float dx = other.x - own.x;
            const float dy = other.y - own.y;
            const float dz = other.z - own.z;
            const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (other.team == own.team) {
                own.mateAlive++;
                own.mate = std::min(own.mate, distance);
                continue;
            }

            const float half = other.duck ? DuckedHalf : StandingHalf;
            const Vec3 head(other.x, other.y, other.z + Eye(other));
            const bool seen = map.LineOfSight(eye, head) || map.LineOfSight(eye, Vec3(other.x, other.y, other.z))
                || map.LineOfSight(eye, Vec3(other.x, other.y, other.z - half * 0.5f));
            const float level = std::hypot(dx, dy);
            const float yaw = Wrap(std::atan2(dy, dx) * DegreesPerRadian - own.yaw);
            const float up = Wrap(-std::atan2(head.z - eye.z, level) * DegreesPerRadian - own.pitch);
            if (!seen) {
                const float body = Wrap(-std::atan2(other.z - eye.z, level) * DegreesPerRadian - own.pitch);
                if (distance > LeastHiddenDistance) {
                    own.hidden = std::min(own.hidden, std::hypot(yaw, std::min(std::fabs(up), std::fabs(body))));
                }

                continue;
            }

            own.reached++;
            const bool inView = std::fabs(yaw) <= ViewYaw && std::fabs(up) <= ViewPitch;
            own.inView = static_cast<std::uint8_t>(own.inView + inView);
            const float off = std::hypot(yaw, up);
            if ((inView && !bestInView) || (inView == bestInView && off < bestOff)) {
                bestInView = inView;
                bestOff = off;
                own.enemy = other.entity;
                own.enemyYaw = yaw;
                own.enemyPitch = up;
                own.enemyDistance = distance;
            }
        }
    }
}

// Whether a script is that of a gun's shot.
bool IsShot(const std::string &name) {
    if (name.rfind("events/", 0) != 0) {
        return false;
    }

    for (const char *other : { "knife", "createsmoke", "createexplo", "decal_reset", "vehicle", "train" }) {
        if (name.find(other) != std::string::npos) {
            return false;
        }
    }

    return true;
}

Row RowOf(const PacketEntity &entity, const DeltaView &view, const MessageParser &parser) {
    Row row {};
    const std::size_t slot = static_cast<std::size_t>(entity.number);
    row.entity = static_cast<std::uint8_t>(entity.number);
    row.team = static_cast<std::uint8_t>(TeamFromName(parser.Game().teams[slot]));
    row.alive = !(parser.Game().scoreAttributes[slot] & ScoreAttributeDead);
    row.duck = static_cast<int>(view.Number("usehull")) == DuckedHull;
    row.ladder = static_cast<int>(view.Number("movetype")) == LadderMovement;
    row.spectator = view.Number("spectator") != 0.0;
    row.weapon = static_cast<std::uint8_t>(
        WeaponIdForModel(parser.ModelName(static_cast<int>(view.Number("weaponmodel")))));
    row.x = static_cast<float>(view.Number("origin[0]"));
    row.y = static_cast<float>(view.Number("origin[1]"));
    row.z = static_cast<float>(view.Number("origin[2]"));
    const double pitch = view.Number("angles[0]");
    row.pitch = static_cast<float>(PitchScale * (pitch > 180.0 ? pitch - 360.0 : pitch));
    row.yaw = static_cast<float>(view.Number("angles[1]"));
    row.sequence = static_cast<std::int16_t>(view.Number("sequence"));
    row.gait = static_cast<std::int16_t>(view.Number("gaitsequence"));
    row.model = static_cast<std::int16_t>(view.Number("modelindex"));
    row.effects = static_cast<std::int16_t>(view.Number("effects"));
    row.frame = static_cast<float>(view.Number("frame"));
    const auto person = parser.persons.find(entity.number);
    row.person = person == parser.persons.end() ? 0u : person->second;
    return row;
}

bool ReadMap(const char *path, cse::botbrain::Bsp &map) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::string problem;
    if (!map.Load(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size(), problem)) {
        std::fprintf(stderr, "map: %s\n", problem.c_str());
        return false;
    }

    return true;
}

bool Write(const char *path, const std::vector<Row> &rows, const std::vector<Mark> &marks) {
    std::FILE *file = std::fopen(path, "wb");
    if (!file) {
        std::fprintf(stderr, "cannot write %s\n", path);
        return false;
    }

    const std::uint32_t head[] = { Magic, static_cast<std::uint32_t>(rows.size()),
        static_cast<std::uint32_t>(marks.size()), static_cast<std::uint32_t>(sizeof(Row)) };
    bool whole = std::fwrite(head, sizeof(head), 1, file) == 1;
    whole = std::fwrite(rows.data(), sizeof(Row), rows.size(), file) == rows.size() && whole;
    whole = std::fwrite(marks.data(), sizeof(Mark), marks.size(), file) == marks.size() && whole;
    return std::fclose(file) == 0 && whole;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 4) {
        std::fprintf(stderr, "hltvrows <demo> <out.rows> <map.bsp>\n");
        return 2;
    }

    cse::botbrain::Bsp map;
    std::string error;
    DemoReader reader;
    if (!ReadMap(argv[3], map)) {
        return 1;
    }

    if (!reader.Open(argv[1], error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }

    MessageParser parser;
    Frame frame;
    std::vector<Row> rows;
    std::vector<Mark> marks;
    std::string failure;
    bool planted = false;
    std::int32_t messages = 0;
    while (reader.Next(frame, error)) {
        if (frame.type != FrameType::Startup && frame.type != FrameType::Normal) {
            continue;
        }

        messages++;
        if (!parser.Parse(frame, error)) {
            failure = error;
            break;
        }

        const std::string &level = parser.LevelName();
        if (!level.empty() && MapNameForLevel(level) != reader.Header().mapName) {
            failure = "map changed to " + level;
            break;
        }

        const float now = static_cast<float>(parser.ServerTime());
        for (const int seconds : parser.roundTimes) {
            marks.push_back({ now, frame.time, RoundTime, seconds });
        }

        if (parser.Game().bombPlanted != planted) {
            planted = !planted;
            marks.push_back({ now, frame.time, Planted, planted });
        }

        if (parser.roundEnds) {
            marks.push_back({ now, frame.time, RoundEnd, parser.roundEnds });
        }

        std::map<int, int> shots;
        for (const SeenEvent &event : parser.events) {
            if (IsShot(parser.eventNames[event.index])) {
                shots[event.entity]++;
            }
        }

        const DeltaDescription *description = parser.Description("entity_state_player_t");
        if (!parser.EntitiesUpdated() || !parser.CurrentFrame().hasEntities || !description) {
            continue;
        }

        const std::size_t first = rows.size();
        for (const PacketEntity &entity : parser.CurrentFrame().entities) {
            if (entity.kind != EntityKind::Player || entity.number > MaxPlayers) {
                continue;
            }

            Row row = RowOf(entity, DeltaView(description, &entity.state), parser);
            row.server = now;
            row.demo = frame.time;
            row.message = messages;
            row.shots = static_cast<std::uint8_t>(shots[entity.number]);
            rows.push_back(row);
        }

        Look(map, rows, first);
    }

    if (!failure.empty() && rows.size() <= EnoughRows) {
        std::fprintf(stderr, "%s\n", failure.c_str());
        return 1;
    }

    return Write(argv[2], rows, marks) ? 0 : 1;
}
