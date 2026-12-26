// Mutes players through the engine's own identity function and the ban list.
#include "player_unique_id.h"
#include "voice_banmgr.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

using qboolean = int;
constexpr qboolean FALSE = 0;
constexpr qboolean TRUE = 1;

struct player_info_t {
    char userinfo[256];
    char name[32];
    char hashedcdkey[16];
    std::uint64_t m_nSteamID;
};

static struct {
    int maxclients;
    player_info_t players[4];
} cl;

static struct {
    void GetPlayerUniqueID(int*, char**) {}
} g_engdstAddrs;

static void Q_memcpy(void* output, const void* input, int bytes) {
    std::memcpy(output, input, static_cast<std::size_t>(bytes));
}

#include "player_id.inc"

namespace {
constexpr std::uint64_t FIRST_STEAM_ID = 76561197960265729;
constexpr std::uint64_t EMPTY_STEAM_ACCOUNT = 76561197960265728;
constexpr char SHARED_KEY = 7;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

void SetPlayer(int slot, char key, std::uint64_t steamId) {
    player_info_t& player = cl.players[slot - 1];
    std::strcpy(player.userinfo, "\\name\\player");
    std::strcpy(player.name, "player");
    std::memset(player.hashedcdkey, key, sizeof(player.hashedcdkey));
    player.m_nSteamID = steamId;
}

struct Identity {
    char bytes[16];
};

Identity Player(int slot) {
    Identity identity{};
    Require(GetPlayerUniqueID(slot, identity.bytes) == TRUE, "a player has an identity");
    return identity;
}
}

int main() {
    cl.maxclients = 4;
    CVoiceBanMgr bans;

    // Players behind home routers often share the local address that the old identity comes from.
    SetPlayer(1, SHARED_KEY, FIRST_STEAM_ID);
    SetPlayer(2, SHARED_KEY, FIRST_STEAM_ID + 1);
    bans.SetPlayerBan(Player(1).bytes, true);
    Require(bans.GetPlayerBan(Player(1).bytes), "the muted player is muted");
    Require(!bans.GetPlayerBan(Player(2).bytes), "muting a player muted another one with the same address");

    // The mute follows the player to another slot and session.
    cl.players[0] = {};
    SetPlayer(3, SHARED_KEY, FIRST_STEAM_ID);
    Require(bans.GetPlayerBan(Player(3).bytes), "the mute was lost when the player reconnected");
    bans.SetPlayerBan(Player(3).bytes, false);
    Require(!bans.GetPlayerBan(Player(3).bytes), "the player could not be unmuted");
    cl.players[2] = {};

    // LAN servers and bots have no Steam account, so the identity that the server sends stays.
    for (const std::uint64_t steamId : {std::uint64_t{0}, EMPTY_STEAM_ACCOUNT}) {
        SetPlayer(1, SHARED_KEY, steamId);
        SetPlayer(2, SHARED_KEY + 1, steamId);
        const Identity identity = Player(1);
        Require(std::memcmp(identity.bytes, cl.players[0].hashedcdkey, sizeof(identity.bytes)) == 0,
            "a player without a Steam account lost the old identity");
        bans.SetPlayerBan(identity.bytes, true);
        Require(!bans.GetPlayerBan(Player(2).bytes), "muting a player without a Steam account muted another one");
    }

    // Some servers give the same placeholder to every player without Steam.
    SetPlayer(1, SHARED_KEY, FIRST_STEAM_ID);
    SetPlayer(2, SHARED_KEY + 1, FIRST_STEAM_ID);
    SetPlayer(3, SHARED_KEY + 2, FIRST_STEAM_ID + 1);
    CVoiceBanMgr sharedIds;
    sharedIds.SetPlayerBan(Player(1).bytes, true);
    Require(sharedIds.GetPlayerBan(Player(1).bytes), "a player with a shared Steam ID can't be muted");
    Require(!sharedIds.GetPlayerBan(Player(2).bytes) && !sharedIds.GetPlayerBan(Player(3).bytes),
        "muting a player muted another one with the same Steam ID");
    // The mute stays when the others leave and come back.
    const player_info_t other = cl.players[1];
    cl.players[1] = {};
    Require(sharedIds.GetPlayerBan(Player(1).bytes), "the mute was lost when a player with the same Steam ID left");
    sharedIds.SetPlayerBan(Player(1).bytes, false);
    sharedIds.SetPlayerBan(Player(1).bytes, true);
    cl.players[1] = other;
    Require(sharedIds.GetPlayerBan(Player(1).bytes), "the mute was lost when a player with the same Steam ID joined");
    Require(!sharedIds.GetPlayerBan(Player(2).bytes), "a player with the same Steam ID joined muted");

    char output[16]{};
    cl.players[3] = {};
    Require(GetPlayerUniqueID(0, output) == FALSE && GetPlayerUniqueID(4, output) == FALSE
            && GetPlayerUniqueID(5, output) == FALSE, "an empty slot has no identity");
}
