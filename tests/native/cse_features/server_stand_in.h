// A small server around the production functions that cse_server_policy.cpp needs or that call it: SV_ActivateServer,
// SV_New_f, SetCStrikeFlags and the reader of entity texts. The network, the game library and the disk are stand-ins.
#pragma once

#include "common.h"
#include "eiface.h"
#include "server.h"

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

void SV_ActivateServer(int runPhysics);
void SV_New_f();

namespace stand_in {

struct Disk {
    // The folders behind the path ids GAMECONFIG and GAMEDOWNLOAD.
    std::map<std::string, std::string> game;
    std::map<std::string, std::string> downloads;
    std::set<std::string> unreadable;
    bool writable = true;
    bool canRename = true;
    std::size_t freeBytes = 1024 * 1024;
};
extern Disk disk;
extern std::string console;

struct MapEntity {
    std::string classname;
    std::vector<std::pair<std::string, std::string>> keys;
};

struct Game {
    std::string folder = "cstrike";
    int slots = 4;
    // Entities that fit beside those of the map.
    int room = 4;
    bool hasFogClass = true;
    bool acceptsPlayers = true;
};

// Loads a map as SV_SpawnServer does and activates it. Players of the last map stay.
void StartMap(const char* name, const std::vector<MapEntity>& mapEntities = {}, const Game& game = {});

// What the game library sends to a player: the values of the first env_fog that it can find.
struct GameFog {
    std::array<int, 3> color;
    float density;
};
std::optional<GameFog> FogOfGame();
int CountEntities(const std::string& classname);

// Whether SV_CsePolicyCommand already had an answer for our clients in the first frame of the map.
extern bool decidedBeforeFrames;

enum class From { Internet, Host, Bot };
struct Join {
    // Empty for a player who got in.
    std::string refusal;
    // Everything that the server sent.
    std::string data;
    // Calls of the game library's ClientConnect.
    int gameChecks = 0;
};
// A client sends "new". The slot starts at 0.
Join SendNew(int slot);
Join Connect(int slot, const std::string& userinfo, From from = From::Internet);

void RunCommand(const std::string& name);
}
