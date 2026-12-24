#pragma once

#include <cstdint>

namespace cse {

// Exactly the loopback and RFC 1918 ranges: 127/8, 10/8, 172.16/12 and 192.168/16.
constexpr bool IsPrivateIPv4(const std::uint8_t (&ip)[4]) {
    constexpr std::uint8_t LOOPBACK_NETWORK = 127;
    constexpr std::uint8_t CLASS_A_NETWORK = 10;
    constexpr std::uint8_t CLASS_B_NETWORK = 172;
    constexpr std::uint8_t CLASS_B_FIRST_SUBNET = 16;
    constexpr std::uint8_t CLASS_B_LAST_SUBNET = 31;
    constexpr std::uint8_t CLASS_C_NETWORK = 192;
    constexpr std::uint8_t CLASS_C_SUBNET = 168;
    return ip[0] == LOOPBACK_NETWORK || ip[0] == CLASS_A_NETWORK
        || (ip[0] == CLASS_B_NETWORK && ip[1] >= CLASS_B_FIRST_SUBNET && ip[1] <= CLASS_B_LAST_SUBNET)
        || (ip[0] == CLASS_C_NETWORK && ip[1] == CLASS_C_SUBNET);
}

}
