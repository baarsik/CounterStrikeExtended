#pragma once

#include "match_hud_model.h"

#include <cstdint>
#include <optional>
#include <string>

// Asks a game server for one of its rules with A2S_RULES over UDP, without blocking. Steam's own rules query
// cannot read GoldSrc's split replies, so the client asks the server directly on its game port.
class ServerRulesQuery {
public:
    ServerRulesQuery() = default;
    ServerRulesQuery(const ServerRulesQuery&) = delete;
    ServerRulesQuery& operator=(const ServerRulesQuery&) = delete;
    ~ServerRulesQuery();

    // Starts asking the server at an IPv4 address and port, both in host byte order, for one rule.
    void Start(std::uint32_t address, std::uint16_t port, const char* rule, double now);
    // Reads replies that have arrived. Returns the rule's value once the server sent it; the query then ends.
    std::optional<std::string> Poll(double now);
    void Cancel();

private:
    void Send(std::int32_t challenge);

    std::intptr_t socket_{-1};
    std::string rule_;
    double deadline_{};
    int challenges_{};
    cse::matchhud::RulesReply reply_;
};
