#pragma once

// DNS SRV lookup for game server addresses (RFC 2782).
//
// A name typed without a port, such as "play.example.com", is looked up as
// "_hlds._udp.play.example.com". The selected record's target and port replace
// the typed name; when no usable record exists the caller keeps the plain host
// lookup. Only client-side name resolution changes: the network protocol and
// the address the engine connects to are the same as for a typed "host:port".

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cse::server_dns {

// Service label for GoldSrc game servers, as used by the HLDS community.
inline constexpr std::string_view ServerSrvPrefix = "_hlds._udp.";
// RFC 1035 limits a name to 255 octets on the wire, 253 characters as text.
inline constexpr size_t MaximumHostNameLength = 253;

struct SrvRecord {
    uint16_t priority = 0;
    uint16_t weight = 0;
    uint16_t port = 0;
    std::string target;
};

// True for "host.domain" text without a port that could name an SRV record.
// Numeric IPv4 addresses, single-label names and "host:port" are excluded.
bool IsSrvCandidate(std::string_view address);

// Parses the SRV answers of a DNS response message. Records whose target is
// the root (".", service unavailable) or not a plain host name are skipped.
// Returns false when the message is malformed or reports an error.
bool ParseSrvResponse(const unsigned char* message, size_t size, std::vector<SrvRecord>& records);

// RFC 2782 selection among the lowest-priority records, weighted by weight.
// randomValue is any uniformly distributed 32-bit value.
std::optional<SrvRecord> SelectSrvRecord(const std::vector<SrvRecord>& records, uint32_t randomValue);

// Blocking platform lookup of "_hlds._udp.<host>". Returns the selected record.
std::optional<SrvRecord> LookupServerSrv(std::string_view host);

// "target:port" for a selected record.
std::string FormatSrvEndpoint(const SrvRecord& record);

}
