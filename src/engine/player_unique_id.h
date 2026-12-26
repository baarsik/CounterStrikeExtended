#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cse {

constexpr std::size_t PlayerUniqueIdBytes = 16;

// Writes the identity that client libraries keep for a muted player.
//
// Original servers send a hash of what used to be the CD key. Since Steam it is the player's local network address,
// which many players behind home routers share, so muting one of them muted the others. Servers also send the Steam ID,
// which takes half of the identity when the player has an account. The hash keeps the other half, because some servers
// give one placeholder Steam ID to every player without Steam. LAN servers and bots have no account and keep the whole
// hash.
inline void WritePlayerUniqueId(std::uint64_t steamId, const char (&hashedKey)[PlayerUniqueIdBytes], char* output) {
    std::memcpy(output, hashedKey, sizeof(hashedKey));
    const std::uint32_t account = static_cast<std::uint32_t>(steamId);
    if (account != 0) {
        std::memcpy(output, &steamId, sizeof(steamId));
    }
}

} // namespace cse
