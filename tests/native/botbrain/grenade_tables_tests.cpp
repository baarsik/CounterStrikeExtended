// What bots know of grenades from recordings: how often enemies are near a
// place over a round, and where people throw. The files, what builds them and
// the C interface to them.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "botbrain/botbrain.h"
#include "demo/grenade_set.h"
#include "demo/nade_places_builder.h"
#include "demo/presence_builder.h"
#include "demo/snapshot_file.h"
#include "map_fixture.h"
#include "nade_places.h"
#include "presence.h"
#include "world.h"

namespace {

using namespace cse::botbrain;
using namespace cse::botbrain::demo;
using namespace botbrain_fixture;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "grenade_tables_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr int Explosive = 4;
constexpr int Flash = 25;
constexpr int Smoke = 9;
constexpr float RoundSeconds = 105.0f;

std::string g_directory;

// The areas of TestAreas by index: the west one's centre is (-300, 0, 0), the
// east one's (300, 0, 0).
constexpr int WestArea = 0;
constexpr int EastArea = 2;

std::vector<std::uint8_t> RoomBsp() {
    return RoomMap();
}

std::vector<std::uint8_t> RoomNav(const std::vector<std::uint8_t> &bsp) {
    return NavFile(TestAreas, static_cast<std::uint32_t>(bsp.size()));
}

bool LoadRoom(World &world) {
    std::string error;
    const std::vector<std::uint8_t> bsp = RoomBsp();
    const std::vector<std::uint8_t> nav = RoomNav(bsp);
    return world.LoadMap(bsp.data(), bsp.size(), nav.data(), nav.size(), error);
}

bb_world *CreateRoom() {
    const std::vector<std::uint8_t> bsp = RoomBsp();
    const std::vector<std::uint8_t> nav = RoomNav(bsp);
    bb_world_desc desc {};
    desc.map_name = "room";
    desc.bsp_data = bsp.data();
    desc.bsp_size = static_cast<std::uint32_t>(bsp.size());
    desc.nav_data = nav.data();
    desc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&desc, &world) == BB_OK);
    return world;
}

std::uint32_t SizeOf(const std::vector<std::uint8_t> &bytes) {
    return static_cast<std::uint32_t>(bytes.size());
}

void TestPresenceFile() {
    World world("room");
    CHECK(LoadRoom(world));
    const std::size_t areas = TestAreas.size();
    std::vector<PresenceCell> cells(areas * PresenceTeams);
    cells[WestArea][0] = 51;                                 // terrorists, 0 to 5 s
    cells[WestArea][3] = 255;                                // 15 to 20 s
    cells[WestArea][PresenceBins - 1] = 102;                 // from 100 s on
    cells[areas + WestArea][0] = 204;                        // counter-terrorists
    const std::vector<std::uint8_t> file = PresenceMap::Serialize(world.MapCrc(), 30, cells);
    CHECK(file.size() == PresenceHeaderBytes + areas * PresenceTeams * PresenceBins);

    std::string error;
    CHECK(world.LoadPresence(file.data(), file.size(), error));
    const PresenceMap &presence = world.Presence();
    CHECK(presence.Loaded());
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, 0.0f) == 0.2f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, -3.0f) == 0.2f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, 4.99f) == 0.2f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, 5.0f) == 0.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, 15.0f) == 1.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, 101.0f) == 0.4f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, 1.0e9f) == 0.4f);
    CHECK(presence.ShareFor(BB_TEAM_CT, WestArea, 0.0f) == 0.8f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, NAN) < 0.0f);
    CHECK(presence.ShareFor(BB_TEAM_SPECTATOR, WestArea, 0.0f) < 0.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, -1, 0.0f) < 0.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, static_cast<int>(areas), 0.0f) < 0.0f);

    // A file for another map build or mesh, cut short or of another kind is
    // refused and leaves the world without any.
    const std::vector<std::uint8_t> otherMap = PresenceMap::Serialize(world.MapCrc() + 1, 30, cells);
    CHECK(!world.LoadPresence(otherMap.data(), otherMap.size(), error));
    CHECK(!world.Presence().Loaded() && world.Presence().ShareFor(BB_TEAM_TERRORIST, WestArea, 0.0f) < 0.0f);
    const std::vector<PresenceCell> fewer(cells.begin(), cells.end() - PresenceTeams);
    const std::vector<std::uint8_t> otherMesh = PresenceMap::Serialize(world.MapCrc(), 30, fewer);
    CHECK(!world.LoadPresence(otherMesh.data(), otherMesh.size(), error));
    CHECK(!world.LoadPresence(file.data(), file.size() - 1, error));
    CHECK(!world.LoadPresence(file.data(), PresenceHeaderBytes - 1, error));
    CHECK(!world.LoadPresence(nullptr, 0, error));
    std::vector<std::uint8_t> broken = file;
    broken.push_back(0);
    CHECK(!world.LoadPresence(broken.data(), broken.size(), error));
    broken = file;
    broken[0] = 'X';
    CHECK(!world.LoadPresence(broken.data(), broken.size(), error));
    World bare("room");
    CHECK(!bare.LoadPresence(file.data(), file.size(), error));

    bb_world *shared = CreateRoom();
    const bb_vec3 west = { -300.0f, 10.0f, 40.0f };
    float share = -1.0f;
    CHECK(bb_world_enemy_share(shared, BB_TEAM_CT, west, 1.0f, &share) == 0 && share == -1.0f);
    CHECK(bb_world_load_presence(shared, otherMap.data(), SizeOf(otherMap)) == BB_INVALID_MAP_DATA);
    CHECK(bb_world_enemy_share(shared, BB_TEAM_CT, west, 1.0f, &share) == 0);
    CHECK(bb_world_load_presence(shared, nullptr, 0) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_presence(nullptr, file.data(), SizeOf(file)) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_load_presence(shared, file.data(), SizeOf(file)) == BB_OK);
    CHECK(bb_world_enemy_share(shared, BB_TEAM_CT, west, 1.0f, &share) == 1 && share == 0.8f);
    CHECK(bb_world_enemy_share(shared, BB_TEAM_CT, { NAN, 0.0f, 0.0f }, 1.0f, &share) == 0);
    CHECK(bb_world_enemy_share(nullptr, BB_TEAM_CT, west, 1.0f, &share) == 0);
    bb_world_destroy(shared);
}

PersonThrow Thrown(int recording, float burstX, float seconds = 20.0f, int weaponId = Flash) {
    PersonThrow thrown;
    thrown.origin = Vec3(-300.0f, 0.0f, 36.0f);
    thrown.burst = Vec3(burstX, 0.0f, 5.0f);
    thrown.pitch = -12.34f;
    thrown.yaw = 90.0f;
    thrown.roundSeconds = seconds;
    thrown.team = BB_TEAM_TERRORIST;
    thrown.weaponId = weaponId;
    thrown.recording = recording;
    return thrown;
}

std::vector<NadePlace> PlacesNear(const NadePlaces &places, float x, float seconds, int team = BB_TEAM_TERRORIST,
    bool planted = false, std::size_t limit = 4) {
    std::vector<NadePlace> found;
    places.Find({ team, Vec3(x, 0.0f, 36.0f), seconds, planted }, limit, found);
    return found;
}

NadePlaces Table(const std::vector<PersonThrow> &throws) {
    constexpr std::uint32_t Crc = 7;
    const std::vector<std::uint8_t> file = NadePlaces::Serialize(Crc, 3, throws);
    NadePlaces places;
    std::string error;
    CHECK(places.Load(file.data(), file.size(), Crc, error));
    return places;
}

void TestPlacesFile() {
    constexpr std::uint32_t Crc = 7;
    std::vector<PersonThrow> throws = { Thrown(0, 200.0f), Thrown(1, 210.0f), Thrown(1, 220.0f) };
    throws[1].yaw = 270.0f;
    throws[2].roundSeconds = 1000.0f;
    // What the file cannot hold is left out.
    std::vector<PersonThrow> more = throws;
    more.push_back(Thrown(2, 40000.0f));
    more.push_back(Thrown(2, 200.0f, 20.0f, 7));
    more.push_back(Thrown(2, NAN));
    more.push_back(Thrown(2, 200.0f, -1.0f));
    more.push_back(Thrown(70000, 200.0f));
    more.push_back(Thrown(2, 200.0f));
    more.back().team = BB_TEAM_SPECTATOR;
    const std::vector<std::uint8_t> file = NadePlaces::Serialize(Crc, 3, more);
    CHECK(file.size() == NadePlacesHeaderBytes + throws.size() * NadeThrowBytes);

    NadePlaces places;
    std::string error;
    CHECK(places.Load(file.data(), file.size(), Crc, error));
    CHECK(places.Count() == throws.size());
    CHECK(!places.Load(file.data(), file.size(), Crc + 1, error));
    CHECK(!places.Loaded() && PlacesNear(places, -300.0f, 20.0f).empty());
    CHECK(!places.Load(file.data(), file.size() - 1, Crc, error));
    CHECK(!places.Load(file.data(), NadePlacesHeaderBytes, Crc, error));
    CHECK(!places.Load(file.data(), NadePlacesHeaderBytes - 1, Crc, error));
    CHECK(!places.Load(nullptr, 0, Crc, error));
    // The flags' byte with an unknown kind, then with an unknown flag; a pitch
    // over the top.
    constexpr std::size_t FlagsByte = NadePlacesHeaderBytes + 17;
    constexpr std::size_t PitchByte = NadePlacesHeaderBytes + 13;
    for (const std::uint8_t flags : { std::uint8_t { 3 }, std::uint8_t { 0x80 } }) {
        std::vector<std::uint8_t> broken = file;
        broken[FlagsByte] = flags;
        CHECK(!places.Load(broken.data(), broken.size(), Crc, error));
    }

    std::vector<std::uint8_t> steep = file;
    steep[PitchByte] = 0x7F;
    CHECK(!places.Load(steep.data(), steep.size(), Crc, error));
    std::vector<std::uint8_t> renamed = file;
    renamed[0] = 'X';
    CHECK(!places.Load(renamed.data(), renamed.size(), Crc, error));
}

void TestPlacesLookup() {
    // Four flashes to the east, three smokes north of it and three flashes of
    // one and the same recording at the west wall.
    std::vector<PersonThrow> throws = { Thrown(0, 200.0f), Thrown(1, 230.0f), Thrown(2, 260.0f), Thrown(3, 290.0f),
        Thrown(0, 250.0f, 22.0f, Smoke), Thrown(1, 250.0f, 22.0f, Smoke), Thrown(2, 250.0f, 22.0f, Smoke),
        Thrown(5, -500.0f), Thrown(5, -500.0f), Thrown(5, -500.0f) };
    throws[2].origin.x = -320.0f;
    throws[2].yaw = -45.0f;
    const NadePlaces places = Table(throws);
    const std::vector<NadePlace> found = PlacesNear(places, -330.0f, 24.0f);
    CHECK(found.size() == 2);
    CHECK(found[0].weaponId == Flash && found[0].throws == 4 && found[0].burst.x == 260.0f);
    CHECK(found[1].weaponId == Smoke && found[1].throws == 3);
    // The view of whoever stood nearest comes first.
    CHECK(found[0].viewCount == 4 && found[0].views[0].yaw == -45.0f && found[0].views[1].yaw == 90.0f);
    CHECK(std::fabs(found[0].views[0].pitch + 12.34f) < 0.001f);
    CHECK(PlacesNear(places, -330.0f, 24.0f, BB_TEAM_TERRORIST, false, 1).size() == 1);

    // From elsewhere, another floor, another time, for the others or with the
    // bomb down there is none.
    CHECK(PlacesNear(places, -49.0f, 20.0f).empty());
    CHECK(PlacesNear(places, -51.0f, 20.0f).size() == 2);
    CHECK(PlacesNear(places, -300.0f, 9.0f).empty());
    CHECK(PlacesNear(places, -300.0f, 33.0f).empty());
    CHECK(PlacesNear(places, -300.0f, 20.0f, BB_TEAM_CT).empty());
    CHECK(PlacesNear(places, -300.0f, 20.0f, BB_TEAM_TERRORIST, true).empty());
    CHECK(PlacesNear(places, NAN, 20.0f).empty());
    CHECK(PlacesNear(places, -300.0f, NAN).empty());
    std::vector<NadePlace> above;
    places.Find({ BB_TEAM_TERRORIST, Vec3(-300.0f, 0.0f, 200.0f), 20.0f, false }, 4, above);
    CHECK(above.empty());

    // Very late throws are found however late it is.
    const NadePlaces late = Table({ Thrown(0, 0.0f, 300.0f), Thrown(1, 0.0f, 400.0f), Thrown(2, 0.0f, 500.0f) });
    CHECK(PlacesNear(late, -300.0f, 900.0f).size() == 1);
}

void TestPlacesWeights() {
    // Six throws of professionals and two at their place against three of
    // public players at another one: with eight to three those weigh 8/3 each.
    std::vector<PersonThrow> throws;
    for (int index = 0; index < 8; index++) {
        throws.push_back(Thrown(index % 2, index < 6 ? 200.0f : 210.0f));
    }

    for (int index = 0; index < 3; index++) {
        throws.push_back(Thrown(2 + index % 2, -500.0f));
        throws.back().professional = false;
    }

    std::vector<NadePlace> found = PlacesNear(Table(throws), -300.0f, 20.0f);
    CHECK(found.size() == 2 && found[0].weight == found[1].weight && found[1].throws == 3);
    throws.push_back(throws.back());
    throws.push_back(Thrown(0, 400.0f, 20.0f, Smoke));
    throws.push_back(Thrown(0, 400.0f, 20.0f, Smoke));
    found = PlacesNear(Table(throws), -300.0f, 20.0f);
    // Ten to four: four public throws come to ten, ahead of the eight.
    CHECK(found.size() == 2 && found[0].burst.x == -500.0f && found[0].weight == 10.0f && found[0].throws == 4);
}

void TestPlacesInterface() {
    bb_world *world = CreateRoom();
    bb_nade_place out[2] {};
    const bb_vec3 origin = { -300.0f, 0.0f, 36.0f };
    CHECK(bb_world_nade_places(world, BB_TEAM_TERRORIST, origin, 20.0f, 0, out, 2) == 0);
    const std::vector<PersonThrow> throws = { Thrown(0, 200.0f), Thrown(1, 230.0f), Thrown(2, 260.0f) };
    const std::vector<std::uint8_t> wrong = NadePlaces::Serialize(bb_world_map_crc(world) + 1, 3, throws);
    const std::vector<std::uint8_t> file = NadePlaces::Serialize(bb_world_map_crc(world), 3, throws);
    CHECK(bb_world_load_nade_places(world, wrong.data(), SizeOf(wrong)) == BB_INVALID_MAP_DATA);
    CHECK(bb_world_load_nade_places(world, nullptr, 0) == BB_INVALID_ARGUMENT);
    CHECK(bb_world_nade_places(world, BB_TEAM_TERRORIST, origin, 20.0f, 0, out, 2) == 0);
    CHECK(bb_world_load_nade_places(world, file.data(), SizeOf(file)) == BB_OK);
    CHECK(bb_world_nade_places(world, BB_TEAM_TERRORIST, origin, 20.0f, 0, out, 2) == 1);
    CHECK(out[0].weapon_id == Flash && out[0].throws == 3 && out[0].view_count == 3 && out[0].views[0].y == 90.0f);
    CHECK(bb_world_nade_places(world, BB_TEAM_TERRORIST, origin, 20.0f, 0, out, 0) == 0);
    CHECK(bb_world_nade_places(world, BB_TEAM_TERRORIST, origin, 20.0f, 0, nullptr, 2) == 0);
    CHECK(bb_world_nade_places(nullptr, BB_TEAM_TERRORIST, origin, 20.0f, 0, out, 2) == 0);
    bb_world_destroy(world);
}

bb_player_state Player(int entity, int team, float x, bool alive = true) {
    bb_player_state player {};
    player.entity_index = entity;
    player.team = team;
    player.flags = BB_PLAYER_ON_GROUND | (alive ? BB_PLAYER_ALIVE : 0u);
    player.origin = { x, 0.0f, 36.0f };
    player.health = 100.0f;
    return player;
}

// Records rounds of a terrorist at -600 and a counter-terrorist at its x, a second
// a frame, each after a freeze period.
class Recording {
public:
    Recording(const std::string &name, std::uint32_t mapCrc, std::uint32_t flags) : m_path(g_directory + name) {
        std::string error;
        SnapshotFileHeader header;
        header.mapName = "room";
        header.mapCrc = mapCrc;
        header.flags = flags;
        header.recorderEntity = (flags & SnapshotFromSpectator) != 0 ? 0 : 1;
        CHECK(m_writer.Open(m_path, header, error));
    }

    float Time() const {
        return m_time;
    }

    // As when the server's clock starts anew within a demo.
    void SetTime(float time) {
        m_time = time;
    }

    void Frame(bool freeze, float remaining, float enemyX, bool enemyAlive = true) {
        const std::vector<bb_player_state> players = { Player(1, BB_TEAM_TERRORIST, -600.0f),
            Player(2, BB_TEAM_CT, enemyX, enemyAlive) };
        bb_snapshot snapshot {};
        snapshot.time = m_time;
        snapshot.players = players.data();
        snapshot.player_count = 2;
        snapshot.self = SnapshotNoSelf;
        snapshot.round.flags = freeze ? BB_ROUND_FREEZE_PERIOD : 0u;
        snapshot.round.time_remaining = remaining;
        std::string error;
        CHECK(m_writer.Write(snapshot, SnapshotCommands(), error));
        m_time += 1.0f;
    }

    std::string Close() {
        std::string error;
        CHECK(m_writer.Close(error));
        return m_path;
    }

private:
    std::string m_path;
    SnapshotWriter m_writer;
    float m_time = 100.0f;
};

void TestPresenceBuilder() {
    World world("room");
    CHECK(LoadRoom(world));
    // The counter-terrorist is 200 units from the east area's centre for 10 s,
    // then 1800 from it, and dead from 15 s on. The recording starts within a
    // round, which has no known start.
    Recording recording("presence.bbsnap", world.MapCrc(), SnapshotFromSpectator);
    constexpr int Rounds = 200;
    recording.Frame(false, 40.0f, 500.0f);
    for (int round = 0; round < Rounds; round++) {
        recording.Frame(false, 3.0f, 500.0f);
        for (int second = 0; second < 20; second++) {
            recording.Frame(false, RoundSeconds - static_cast<float>(second), second < 10 ? 500.0f : 2100.0f,
                second < 15);
        }
    }

    const std::string path = recording.Close();
    PresenceBuilder builder(world);
    std::string error;
    SnapshotReader reader;
    CHECK(reader.Open(path, error) && builder.Add(reader, error));
    CHECK(builder.Stats().recordings == 1 && builder.Stats().rounds == Rounds);
    CHECK(builder.Stats().samples == Rounds * 15);
    const std::vector<std::uint8_t> file = builder.Finish();
    CHECK(world.LoadPresence(file.data(), file.size(), error));
    const PresenceMap &presence = world.Presence();
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, EastArea, 2.0f) == 1.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, EastArea, 7.0f) == 1.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, EastArea, 12.0f) == 0.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, WestArea, 2.0f) == 1.0f);
    // The terrorist, the others' enemy, stands 300 from the west centre and 900
    // from the east one.
    CHECK(presence.ShareFor(BB_TEAM_CT, WestArea, 12.0f) == 1.0f);
    // Nothing was seen of the later round: it is as the last part that was.
    CHECK(presence.ShareFor(BB_TEAM_CT, WestArea, 60.0f) == 1.0f);
    CHECK(presence.ShareFor(BB_TEAM_TERRORIST, EastArea, 60.0f) == 0.0f);

    Recording own("own.bbsnap", world.MapCrc(), 0);
    own.Frame(false, RoundSeconds, 0.0f);
    const std::string ownPath = own.Close();
    CHECK(reader.Open(ownPath, error) && !builder.Add(reader, error));
    CHECK(builder.Stats().recordings == 1);
    std::remove(path.c_str());
    std::remove(ownPath.c_str());
}

GrenadeThrow DemoThrow(float time, std::uint32_t flags) {
    GrenadeThrow thrown;
    thrown.thrownAt = time;
    thrown.burstAt = time + 1.5f;
    thrown.weaponId = Explosive;
    thrown.team = BB_TEAM_CT;
    thrown.flags = flags;
    thrown.origin = { 10.0f, 20.0f, 36.0f };
    thrown.view = { -10.0f, 270.0f, 0.0f };
    thrown.burst = { 100.0f, 200.0f, 3.0f };
    return thrown;
}

void TestPlacesBuilder() {
    constexpr std::uint32_t Crc = 9;
    constexpr std::uint32_t Whole = GrenadeThrowSeen | GrenadeBurstKnown;
    std::string error;
    for (const bool spectator : { false, true }) {
        // The round starts at 103, after two frames of freeze time.
        Recording recording("places.bbsnap", Crc, spectator ? SnapshotFromSpectator : 0u);
        recording.Frame(false, 20.0f, 0.0f);
        recording.Frame(!spectator, 3.0f, 0.0f);
        recording.Frame(!spectator, 2.0f, 0.0f);
        const float start = recording.Time();
        recording.Frame(false, RoundSeconds, 0.0f);
        const std::string path = recording.Close();

        GrenadeFile grenades;
        grenades.mapName = "room";
        grenades.mapCrc = Crc;
        grenades.throws = { DemoThrow(start - 2.0f, Whole | GrenadeByRecorder),   // no start known
            DemoThrow(start + 10.0f, Whole | GrenadeByRecorder | GrenadeBombPlanted),
            DemoThrow(start + 11.0f, GrenadeBurstKnown | GrenadeByRecorder),      // not seen leaving the hand
            DemoThrow(start + 12.0f, GrenadeThrowSeen | GrenadeByRecorder),       // no burst
            DemoThrow(start + 13.0f, GrenadeThrowSeen | GrenadeBurstGuessed) };   // someone else's
        SnapshotReader reader;
        CHECK(reader.Open(path, error));
        NadePlacesBuilder builder;
        CHECK(builder.Add(reader, grenades, !spectator, error));
        const std::vector<PersonThrow> &throws = builder.Throws();
        CHECK(throws.size() == (spectator ? 2u : 1u));
        CHECK(throws[0].roundSeconds == 10.0f && throws[0].planted && throws[0].weaponId == Explosive);
        CHECK(throws[0].team == BB_TEAM_CT && throws[0].burst.y == 200.0f && throws[0].professional == !spectator);
        CHECK(builder.Stats().recordings == 1 && builder.Stats().empty == 0);

        reader.Rewind();
        grenades.throws.clear();
        CHECK(builder.Add(reader, grenades, true, error) && builder.Stats().empty == 1);
        const std::vector<std::uint8_t> file = builder.Finish(Crc);
        NadePlaces places;
        CHECK(places.Load(file.data(), file.size(), Crc, error) && places.Count() == throws.size());

        reader.Rewind();
        grenades.mapCrc++;
        CHECK(!builder.Add(reader, grenades, true, error));
        std::remove(path.c_str());
    }
}

// The server's clock goes back within the demo: a throw is timed by the rounds of its own part, and left out where
// both parts have its time.
void TestPlacesClockGoesBack() {
    constexpr std::uint32_t Crc = 9;
    constexpr std::uint32_t Whole = GrenadeThrowSeen | GrenadeBurstKnown | GrenadeByRecorder;
    constexpr float FirstStart = 101.0f;
    constexpr float SecondStart = 1.0f;
    constexpr int FirstFrames = 30;       // to 130
    constexpr int SecondFrames = 120;     // to 120
    Recording recording("clock.bbsnap", Crc, 0);
    for (const auto &[start, frames] : { std::pair(FirstStart, FirstFrames), std::pair(SecondStart, SecondFrames) }) {
        recording.SetTime(start - 1.0f);
        recording.Frame(true, 1.0f, 0.0f);
        for (int second = 0; second < frames; second++) {
            recording.Frame(false, RoundSeconds - static_cast<float>(second), 0.0f);
        }
    }

    const std::string path = recording.Close();
    GrenadeFile grenades;
    grenades.mapName = "room";
    grenades.mapCrc = Crc;
    grenades.throws = { DemoThrow(110.0f, Whole), DemoThrow(125.0f, Whole), DemoThrow(11.0f, Whole),
        DemoThrow(115.0f, Whole) };
    SnapshotReader reader;
    std::string error;
    CHECK(reader.Open(path, error));
    NadePlacesBuilder builder;
    CHECK(builder.Add(reader, grenades, true, error));
    const std::vector<PersonThrow> &throws = builder.Throws();
    CHECK(throws.size() == 2);
    CHECK(throws.size() == 2 && throws[0].roundSeconds == 24.0f && throws[1].roundSeconds == 10.0f);
    std::remove(path.c_str());
}

// A little step back is no new clock: the rest of the round keeps its start.
void TestPlacesClockStumbles() {
    constexpr std::uint32_t Crc = 9;
    constexpr float Step = 0.05f;
    Recording recording("stumble.bbsnap", Crc, 0);
    recording.Frame(true, 1.0f, 0.0f);
    const float start = recording.Time();
    recording.Frame(false, RoundSeconds, 0.0f);
    recording.SetTime(start - Step);
    for (int second = 0; second < 20; second++) {
        recording.Frame(false, RoundSeconds - static_cast<float>(second), 0.0f);
    }

    const std::string path = recording.Close();
    GrenadeFile grenades;
    grenades.mapName = "room";
    grenades.mapCrc = Crc;
    grenades.throws = { DemoThrow(start + 10.0f, GrenadeThrowSeen | GrenadeBurstKnown | GrenadeByRecorder) };
    SnapshotReader reader;
    std::string error;
    CHECK(reader.Open(path, error));
    NadePlacesBuilder builder;
    CHECK(builder.Add(reader, grenades, true, error));
    CHECK(builder.Throws().size() == 1 && builder.Throws()[0].roundSeconds == 10.0f);
    std::remove(path.c_str());
}

void TestTeamSightings() {
    bb_world *world = CreateRoom();
    bb_coordinator *team = nullptr;
    CHECK(bb_coordinator_create(world, nullptr, 0, BB_TEAM_TERRORIST, 1, &team) == BB_OK);
    // The terrorist at (-300, 100) looks east past the pillar at the enemy.
    std::vector<bb_player_state> players = { Player(1, BB_TEAM_TERRORIST, -300.0f), Player(2, BB_TEAM_CT, 200.0f) };
    players[0].origin.y = 100.0f;
    players[1].origin.y = 100.0f;
    bb_round_state round {};
    round.flags = BB_ROUND_FREEZE_PERIOD;
    bb_coordinator_update(team, players.data(), 2, &round, 1.0f);
    round.flags = 0;
    round.time_remaining = RoundSeconds;
    bb_coordinator_update(team, players.data(), 2, &round, 2.0f);
    const bb_vec3 near = { 250.0f, 100.0f, 0.0f };
    CHECK(bb_coordinator_saw_enemy(team, near, 100.0f, 10.0f, 5.0f) == 1);
    CHECK(bb_coordinator_saw_enemy(team, near, 40.0f, 10.0f, 5.0f) == 0);
    CHECK(bb_coordinator_saw_enemy(team, near, 100.0f, 10.0f, 12.5f) == 0);
    CHECK(bb_coordinator_saw_enemy(nullptr, near, 100.0f, 10.0f, 5.0f) == 0);
    CHECK(bb_coordinator_saw_enemy(team, { NAN, 0.0f, 0.0f }, 100.0f, 10.0f, 5.0f) == 0);
    // Turned away it hears the enemy fire, which is no sight.
    players[0].view_angles.y = 180.0f;
    players[1].flags |= BB_PLAYER_FIRING;
    bb_coordinator_update(team, players.data(), 2, &round, 20.0f);
    CHECK(bb_coordinator_saw_enemy(team, near, 100.0f, 10.0f, 20.0f) == 0);
    // The dead are nobody to throw at.
    players[0].view_angles.y = 0.0f;
    bb_coordinator_update(team, players.data(), 2, &round, 21.0f);
    CHECK(bb_coordinator_saw_enemy(team, near, 100.0f, 10.0f, 21.0f) == 1);
    players[1].flags = 0;
    bb_coordinator_update(team, players.data(), 2, &round, 22.0f);
    CHECK(bb_coordinator_saw_enemy(team, near, 100.0f, 10.0f, 22.0f) == 0);
    bb_coordinator_destroy(team);
    bb_world_destroy(world);
}

} // namespace

int main(int argc, char **argv) {
    g_directory = argc > 1 ? std::string(argv[1]) + "/" : std::string();
    TestPresenceFile();
    TestPlacesFile();
    TestPlacesLookup();
    TestPlacesWeights();
    TestPlacesInterface();
    TestPresenceBuilder();
    TestPlacesBuilder();
    TestPlacesClockGoesBack();
    TestPlacesClockStumbles();
    TestTeamSightings();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    std::printf("grenade tables: all checks passed\n");
    return 0;
}
