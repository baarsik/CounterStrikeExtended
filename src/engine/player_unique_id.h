#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cse {

constexpr std::size_t PlayerUniqueIdBytes = 16;

// Writes the identity that client libraries keep for a muted player.
//
// Servers send a hash of what used to be the CD key. Since Steam it is the player's local network address, which many
// players behind home routers share, so muting one of them muted the others. Servers also send the Steam ID, which is
// used when the player has an account. LAN servers and bots have none and keep the hash.
inline void WritePlayerUniqueId(std::uint64_t steamId, const char (&hashedKey)[PlayerUniqueIdBytes], char* output) {
    // Fills the rest of the 16 bytes, so that the identity can't be mistaken for a hash.
    constexpr char SteamIdentity[PlayerUniqueIdBytes - sizeof(steamId)] = {'S', 'T', 'E', 'A', 'M', 'I', 'D', '\0'};
    const std::uint32_t account = static_cast<std::uint32_t>(steamId);
    if (account == 0) {
        std::memcpy(output, hashedKey, sizeof(hashedKey));
        return;
    }
    std::memcpy(output, &steamId, sizeof(steamId));
    std::memcpy(output + sizeof(steamId), SteamIdentity, sizeof(SteamIdentity));
}

} // namespace cse
