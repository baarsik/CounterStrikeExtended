// Checks what our server does with cse_features.json: the file on the disk, the decision for a map, the map's fog, who
// may join and what players and HLTV are sent. The stand-in runs the production SV_ActivateServer and SV_New_f.
#include "cse_feature_file.h"
#include "cse_server_policy.h"
#include "info.h"
#include "server_stand_in.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
using namespace stand_in;

constexpr char kFile[] = "cse_features.json";
constexpr char kOurClient[] = "\\name\\ours\\*cse\\1";
constexpr char kStockClient[] = "\\name\\stock";
constexpr char kStockText[] =
    "This server requires CounterStrikeExtended. Get it at github.com/baarsik/CounterStrikeExtended";
constexpr char kOlderText[] = "This server requires a newer CounterStrikeExtended. Please update your game.";
constexpr char kRequiresFog[] = R"({"features": {"example_fog": "require"}, "fog": {"show": "on"}})";
constexpr char kNothing[] =
    R"({"features": {"example_smoke": "off", "example_fog": "off", "example_radar": "off"}})";

char serverInfo[SERVERINFO_BUFFER_SIZE] = "\\*gamedir\\cstrike";

// A new server folder with this file.
void UseFile(const std::string& text) {
    disk = {};
    disk.game[kFile] = text;
}

bool Printed(const std::string& text) {
    return console.find(text) != std::string::npos;
}

std::ptrdiff_t ConsoleLines() {
    return std::count(console.begin(), console.end(), '\n');
}

std::string Policy() {
    return SV_CsePolicyCommand(kOurClient);
}

bool SeesFog(const std::array<int, 3>& color, float density) {
    const auto fog = FogOfGame();
    return fog && fog->color == color && fog->density == density;
}

MapEntity Fog(const std::string& density, const std::string& color) {
    return {"env_fog", {{"density", density}, {"rendercolor", color}}};
}

MapEntity Spawn(const std::string& classname, const std::string& height) {
    return {classname, {{"origin", "0 0 " + height}}};
}

// Has to run before a file has worked.
void TestMistakeWithoutEarlierFile() {
    UseFile("{\n  \"features\": {\"example_fog\": \"requird\"},\n  \"fog\": {\"show\": \"off\"}\n}");
    StartMap("de_dust2", {Fog("0.002", "10 20 30")});
    assert(Printed("cse_features.json, line 2, column 16: "));
    assert(Printed("no extended features are allowed and maps keep their own fog"));
    assert(Policy().empty() && SV_CseHltvServerinfoCommand().empty());
    assert(SeesFog({10, 20, 30}, 0.002f));
    assert(Connect(0, kStockClient).refusal.empty());
    console.clear();
    RunCommand("cse_feature_list");
    assert(Printed("cse_features.json has a mistake or cannot be read"));

    disk.unreadable.insert(kFile);
    StartMap("de_dust2");
    assert(Printed("cse_features.json exists but cannot be read.\n") && Policy().empty());
    assert(disk.game.size() == 1 && disk.game[kFile].find("requird") != std::string::npos);
}

void TestMissingFile() {
    disk = {};
    StartMap("de_dust2");
    assert(disk.game.size() == 1);
    assert(disk.game[kFile] == cse::features::DefaultFeatureFile(cse::features::Features()));
    assert(console == "Created cse_features.json with the defaults.\n");
    // The built-in choices of our own server.
    assert(Policy() == "cse_features \"1,21\"\n");
    assert(decidedBeforeFrames);

    StartMap("de_dust2");
    assert(console.empty() && Policy() == "cse_features \"1,21\"\n");
}

void TestFileThatCannotBeWritten() {
    Disk readOnly;
    readOnly.writable = false;
    Disk full;
    full.freeBytes = 100;
    Disk withoutRename;
    withoutRename.canRename = false;
    for (const Disk& bad : {readOnly, full, withoutRename}) {
        disk = bad;
        StartMap("de_dust2");
        assert(disk.game.empty());
        assert(console == "cse_features.json does not exist and could not be created. The defaults apply.\n");
        assert(Policy() == "cse_features \"1,21\"\n");
    }
}

// Another server can put a file with this name into the folder for downloads.
void TestDownloadedFile() {
    disk = {};
    disk.downloads[kFile] = kRequiresFog;
    StartMap("de_dust2");
    assert(Policy() == "cse_features \"1,21\"\n" && !FogOfGame());
    assert(disk.game.count(kFile) == 1 && disk.downloads[kFile] == kRequiresFog);
}

void TestMistakeWhileRunning() {
    UseFile(kRequiresFog);
    StartMap("de_dust2");
    const std::string policy = Policy();
    assert(policy == "cse_features \"1,2!1\" \"1 1 200 190 170 500 15 90 15 100\"\n");
    const auto keepsLastFile = [&policy] {
        StartMap("de_dust2");
        return Policy() == policy && SeesFog({200, 190, 170}, 0.0005f) &&
               Printed("The last version of cse_features.json that worked stays in use.\n") &&
               Connect(0, kOurClient).refusal.empty();
    };

    disk.game[kFile] = "{\"features\": }";
    assert(keepsLastFile() && Printed("cse_features.json, line 1, column 14: "));
    disk.game[kFile] = std::string(cse::features::kMaxFeatureFileBytes + 5, ' ');
    assert(keepsLastFile());
    disk.unreadable.insert(kFile);
    assert(keepsLastFile() && Printed("cse_features.json exists but cannot be read.\n"));
    assert(disk.game.size() == 1);

    // The corrected file counts from the next map.
    UseFile(kNothing);
    assert(Policy() == policy);
    StartMap("de_dust2");
    assert(Policy().empty() && console.empty() && !FogOfGame());
}

// A feature that the file does not name is reported once, an unknown name at every reading. Has to run before other
// files without example_radar.
void TestNotes() {
    UseFile(R"({"features": {"example_smoke": "off", "example_fog": "off", "example_sky": "allow"}})");
    StartMap("de_dust2");
    assert(Printed("example_radar") && Printed("line 1, column 61: ") && ConsoleLines() == 2);
    StartMap("de_dust2");
    assert(!Printed("example_radar") && Printed("example_sky") && ConsoleLines() == 1);
}

void TestOtherGames() {
    Game halfLife;
    halfLife.folder = "valve";
    Game alone;
    alone.slots = 1;
    for (const Game& game : {halfLife, alone}) {
        disk = {};
        disk.downloads[kFile] = kRequiresFog;
        StartMap("crossfire", {Fog("0.002", "10 20 30")}, game);
        assert(disk.game.empty() && console.empty());
        assert(Policy().empty() && SV_CseHltvServerinfoCommand().empty() && SeesFog({10, 20, 30}, 0.002f));
        assert(Connect(0, kStockClient).refusal.empty());
        RunCommand("cse_feature_list");
        assert(console == "Extended features need a running multiplayer game of Counter-Strike or Condition Zero.\n");
    }

    Game conditionZero;
    conditionZero.folder = "czero";
    disk = {};
    StartMap("de_dust2_cz", {}, conditionZero);
    assert(Policy() == "cse_features \"1,21\"\n");
}

void TestFogForEverybody() {
    UseFile(R"({"fog": {"show": "on", "color": [1, 2, 3], "density": 0.01}})");
    StartMap("de_dust2");
    assert(CountEntities("env_fog") == 1 && SeesFog({1, 2, 3}, 0.01f));
    StartMap("de_dust2", {Fog("0.002", "10 20 30"), {"info_target", {}}, Fog("0.003", "40 50 60")});
    assert(CountEntities("env_fog") == 1 && SeesFog({1, 2, 3}, 0.01f) && CountEntities("info_target") == 1);

    // Free fog has replacement values for the game's own fog.
    UseFile(R"({"fog": {"show": "on", "kind": "free", "color": [100, 50, 10], "density": 0.0004}})");
    StartMap("de_dust2");
    assert(SeesFog({60, 30, 6}, 0.0006f));
    assert(Printed("see distant players less clearly") && Printed("\"require\""));
}

void TestFogOff() {
    UseFile(R"({"fog": {"show": "off"}})");
    StartMap("de_dust2", {Fog("0.002", "10 20 30"), {"info_target", {}}, Fog("0.003", "40 50 60")});
    assert(!FogOfGame() && CountEntities("info_target") == 1);
    assert(Policy() == "cse_features \"1,21\"\n");
}

void TestMapFog() {
    const auto line = [](const std::vector<MapEntity>& mapEntities) {
        StartMap("de_dust2", mapEntities);
        const std::string command = Policy();
        const std::size_t begin = command.find("\" \"");
        return begin == std::string::npos ? std::string() : command.substr(begin + 3, command.rfind('"') - begin - 3);
    };
    UseFile("{}");
    assert(line({}).empty());
    // The first one counts, and the map keeps both.
    assert(line({{"info_target", {}}, Fog("0.002", "10 20 30"), Fog("0.003", "40 50 60")}) ==
           "0 1 10 20 30 2000 15 90 15 100");
    assert(CountEntities("env_fog") == 2 && SeesFog({10, 20, 30}, 0.002f));
    // The last of two equal keys counts, spaces after a key do not.
    assert(line({{"env_fog", {{"density", "0.5"}, {"density ", "0.001"}, {"rendercolor", "300 -5"}}}}) ==
           "0 1 255 0 0 1000 15 90 15 100");
    // A fog that the map has only outside of deathmatch.
    assert(line({{"env_fog", {{"density", "0.002"}, {"spawnflags", "2048"}}}, Fog("0.003", "40 50 60")}) ==
           "0 1 40 50 60 3000 15 90 15 100");
    for (const char* none : {"0", "-1", "0.011", "nan", "1e99", "x"}) {
        assert(line({Fog(none, "10 20 30")}).empty());
    }
    assert(line({{"env_fog", {}}}).empty());

    UseFile(kNothing);
    assert(line({Fog("0.002", "10 20 30")}).empty() && Policy().empty() && SeesFog({10, 20, 30}, 0.002f));
}

void TestFogPerMap() {
    UseFile(R"({"fog": {"show": "on"},
        "maps": {"DE_*": {"fog": {"density": 0.001}}, "de_nuke": {"fog": {"show": "off"}}}})");
    StartMap("de_dust2");
    assert(SeesFog({200, 190, 170}, 0.001f));
    StartMap("de_nuke");
    assert(!FogOfGame());
    StartMap("cs_office");
    assert(SeesFog({200, 190, 170}, 0.0005f));
}

// The height of the ground for free fog.
void TestSpawnHeight() {
    UseFile(R"({"features": {"example_fog": "require"}, "fog": {"show": "on", "kind": "free"}})");
    StartMap("de_dust2", {Spawn("info_player_start", "136"), Spawn("info_player_deathmatch", "1036"),
                          Spawn("info_target", "-4000"), Spawn("info_player_deathmatch", "46")});
    assert(Policy() == "cse_features \"1,2!1\" \"1 2 200 190 170 400 100 500 300\"\n");
}

void TestFogThatCannotBeCreated() {
    constexpr char kMessage[] = "Only players with CounterStrikeExtended see the fog.\n";
    UseFile(kRequiresFog);
    Game full;
    full.room = 0;
    StartMap("de_dust2", {}, full);
    assert(Printed(kMessage) && !FogOfGame() && Policy().find("\"1 1 200 190 170") != std::string::npos);
    // The place of an entity that was left out while the map was loading.
    StartMap("de_dust2", {{"info_target", {{"spawnflags", "2048"}}}}, full);
    assert(console.empty() && SeesFog({200, 190, 170}, 0.0005f));

    Game withoutFog;
    withoutFog.hasFogClass = false;
    StartMap("de_dust2", {}, withoutFog);
    assert(Printed(kMessage) && !FogOfGame());
}

void TestWhoMayJoin() {
    UseFile(kRequiresFog);
    StartMap("de_dust2");
    const auto refusal = [](const std::string& userinfo, From from = From::Internet) {
        const Join join = Connect(0, userinfo, from);
        // The game library does not learn about a player who is refused, and nothing of the map is sent.
        assert(join.refusal.empty() == (join.gameChecks == 1) && join.refusal.empty() != join.data.empty());
        constexpr char kBefore[] = "Server refused connection because:  ";
        assert(join.refusal.empty() || join.refusal.find(kBefore) == 0);
        return join.refusal.empty() ? std::string() : join.refusal.substr(sizeof(kBefore) - 1);
    };
    assert(refusal(kOurClient).empty());
    assert(refusal(kStockClient) == kStockText && refusal("") == kStockText);
    assert(refusal("\\name\\x\\*cse\\0") == kStockText && refusal("\\*cse\\yes") == kStockText);
    assert(refusal("\\name\\older\\*cseforms\\2") == kOlderText);
    assert(refusal("\\name\\both\\*cseforms\\2\\*cse\\1").empty());
    assert(refusal("\\name\\proxy\\*hltv\\1").empty());
    // A viewer of a proxy never joins the server itself, so another value is a player.
    assert(refusal("\\name\\x\\*hltv\\2") == kStockText);
    assert(refusal(kStockClient, From::Host).empty() && refusal(kStockClient, From::Bot).empty());

    // "allow" and fog for everybody need no special client.
    UseFile(R"({"features": {"example_smoke": "allow"}, "fog": {"show": "on"}})");
    StartMap("de_dust2");
    assert(refusal(kStockClient).empty() && refusal("\\*cseforms\\2").empty());

    // The game library's own refusal still works.
    Game closed;
    closed.acceptsPlayers = false;
    StartMap("de_dust2", {}, closed);
    assert(Connect(0, kOurClient).refusal == "Server refused connection because:  refused by the game");
}

// Players stay when the map changes. The engine asks them to send "new" again.
void TestMapChange() {
    UseFile(R"({"maps": {"de_nuke": {"features": {"example_smoke": "require"}}}})");
    StartMap("de_dust2");
    assert(Connect(0, kStockClient).refusal.empty() && Connect(1, kOurClient).refusal.empty());
    StartMap("de_nuke");
    assert(SendNew(0).refusal.find(kStockText) != std::string::npos);
    const Join ours = SendNew(1);
    assert(ours.refusal.empty() && ours.data.find("cse_features \"1,!21\"\n") != std::string::npos);
    StartMap("de_dust2");
    assert(Connect(0, kStockClient).refusal.empty() && SendNew(1).data.find("\"1,21\"") != std::string::npos);
}

void TestWhatIsSent() {
    UseFile(kNothing);
    StartMap("de_dust2");
    const std::string plain = Connect(0, kStockClient).data;
    assert(!plain.empty() && Connect(0, kOurClient).data == plain);
    assert(Connect(0, "\\*hltv\\1").data == plain);

    UseFile(R"({"features": {"example_fog": "allow"}, "fog": {"show": "on"}})");
    StartMap("de_dust2");
    assert(Connect(0, kStockClient).data == plain && Connect(0, "\\*cseforms\\2").data == plain);
    // In the same block as serverinfo, before anything else.
    const std::string ours = Connect(0, kOurClient).data;
    constexpr char kCommand[] = "\x09" "cse_features \"1,21\" \"1 1 200 190 170 500 15 90 15 100\"\n";
    assert(ours.size() == plain.size() + sizeof(kCommand) && ours.find(kCommand) == 1);
    const std::string proxy = Connect(0, "\\*hltv\\1").data;
    assert(proxy.find("fullserverinfo \"\\*gamedir\\cstrike\\cse\\1,21"
                      "\\csefog\\1 1 200 190 170 500 15 90 15 100\"\n") != std::string::npos);
    assert(std::string(serverInfo) == "\\*gamedir\\cstrike");
}

void TestNoRoomForHltv() {
    UseFile(R"({"features": {"example_fog": "allow"}, "fog": {"show": "on"}})");
    const std::string ordinary = serverInfo;
    const auto fill = [](std::size_t bytes) {
        const std::string value = "\\b\\" + std::string(bytes / 2 - 3, 'x');
        std::strcpy(serverInfo, ("\\a" + value.substr(2) + value).c_str());
    };
    fill(195);
    StartMap("de_dust2");
    assert(console.empty());
    const std::string command = SV_CseHltvServerinfoCommand();
    assert(command.find("\\cse\\1,21") != std::string::npos && command.find("csefog") == std::string::npos);
    assert(Printed("do not get this server's fog values") && ConsoleLines() == 1);
    assert(!SV_CseHltvServerinfoCommand().empty() && ConsoleLines() == 1); // Once a map.
    // Later on the same map the features do not fit either, which is another loss.
    fill(214);
    assert(SV_CseHltvServerinfoCommand().empty() && ConsoleLines() == 2);
    assert(Printed("can use no extended features"));
    fill(195);
    assert(!SV_CseHltvServerinfoCommand().empty() && ConsoleLines() == 2);

    fill(214);
    StartMap("de_dust2");
    assert(SV_CseHltvServerinfoCommand().empty() && ConsoleLines() == 1);
    assert(Printed("can use no extended features"));
    // It works again when the owner removes a key.
    std::strcpy(serverInfo, ordinary.c_str());
    assert(SV_CseHltvServerinfoCommand().find("csefog") != std::string::npos);
}

void TestFeatureList() {
    UseFile(R"({"features": {"example_smoke": "off", "example_radar": "require"}, "fog": {"show": "off"}})");
    StartMap("de_dust2");
    console.clear();
    RunCommand("cse_feature_list");
    assert(console == "example_smoke: off (from cse_features.json)\n"
                      "example_fog: allowed, version 1 (from the default)\n"
                      "example_radar: required, version 1 (from cse_features.json)\n"
                      "Fog: off\n");
}
}

char* Info_Serverinfo() {
    return serverInfo;
}

int main() {
    SV_InitCsePolicy();
    TestMistakeWithoutEarlierFile();
    TestNotes();
    TestMissingFile();
    TestFileThatCannotBeWritten();
    TestDownloadedFile();
    TestMistakeWhileRunning();
    TestOtherGames();
    TestFogForEverybody();
    TestFogOff();
    TestMapFog();
    TestFogPerMap();
    TestSpawnHeight();
    TestFogThatCannotBeCreated();
    TestWhoMayJoin();
    TestMapChange();
    TestWhatIsSent();
    TestNoRoomForHltv();
    TestFeatureList();
    return 0;
}
