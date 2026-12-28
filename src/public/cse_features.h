// The policy a server sends about extended features, and how a client is recognized.
// Shared by the engine and the csextended module: standard library only.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cse::features {

inline constexpr int kLevel = 1;
// The command that brings the policy to our clients while they join.
inline constexpr char kPolicyCommand[] = "cse_features";
// The serverinfo key that brings it to viewers through HLTV. Only the proxy's own copy of serverinfo has it.
inline constexpr char kPolicyKey[] = "cse";
inline constexpr char kClientKey[] = "*cse";
inline constexpr char kClientValue[] = "1";
inline constexpr std::size_t kMaxNameBytes = 15;
// Together with the command it stays below 512 characters.
inline constexpr std::size_t kMaxPolicyBytes = 480;
// HLTV proxies store values of up to 127 characters and serverinfo of up to 255, and add their "proxy" key to it.
inline constexpr std::size_t kMaxHltvPolicyBytes = 126;
inline constexpr std::size_t kHltvProxyKeyBytes = 40;
inline constexpr std::size_t kMaxHltvServerinfoBytes = 255 - kHltvProxyKeyBytes;
inline constexpr int kMaxVersion = 255;

struct Feature {
    std::string_view name;
    int minVersion;
    int maxVersion;
    bool hltv;
    std::string_view summary;
};

struct FeatureTable {
    const Feature* data;
    std::size_t size;
};

// The features this build knows, from cse_feature_table.cpp.
FeatureTable Features();

struct Offer {
    std::string name;
    int version;
};

struct Policy {
    int level = 0;
    std::vector<Offer> offers;
};

// Reads a policy such as "1,pbr:2". Leaves the policy empty when the value is malformed.
bool ParsePolicy(std::string_view value, Policy& policy);

enum class PolicyResult { Unset, Valid, Invalid, TooLong };

// Turns an owner's setting such as "pbr:2, hdr:1" into the policy to send. A setting that cannot be used gives a policy
// that allows nothing, and an empty one gives an empty policy, which is not sent. A name that the client's command
// filter blocks is malformed here, although ParsePolicy reads it.
PolicyResult MakePolicy(std::string_view setting, std::string& policy);

// The command for one of our clients.
std::string PolicyCommand(std::string_view policy);

// The "fullserverinfo" command for an HLTV proxy, with the policy added. Empty when it does not fit.
std::string HltvServerinfoCommand(std::string_view serverinfo, std::string_view policy);

// The version the policy offers, or 0 when it does not name the feature.
int OfferedVersion(const Policy& policy, std::string_view name);

// The version to use of a known feature, or 0 when it is not allowed.
int AllowedVersion(const Feature& feature, const Policy& policy, bool throughHltv);

// The level of a client with this marker, at most kLevel. 0 when the marker is missing or malformed.
int ClientLevel(std::string_view marker);

int FormsVersion(int level);

// Whether the marker fits into userinfo of this length. The capacity includes the final zero.
bool CanAddClientMarker(std::size_t userinfoBytes, std::size_t capacity);

} // namespace cse::features
