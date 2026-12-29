// The policy a server sends about extended features, and how a client is recognized.
// Shared by the engine and the csextended module: standard library only.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cse::features {

inline constexpr int kLevel = 1;
// The command that brings the policy and the fog line to our clients while they join.
inline constexpr char kPolicyCommand[] = "cse_features";
// The serverinfo keys that bring them to viewers through HLTV. Only the proxy's own copy of serverinfo has them.
inline constexpr char kPolicyKey[] = "cse";
inline constexpr char kFogKey[] = "csefog";
inline constexpr char kClientKey[] = "*cse";
inline constexpr char kClientValue[] = "1";
// Together with the command and a fog line it stays below 512 characters.
inline constexpr std::size_t kMaxPolicyBytes = 400;
// HLTV proxies store values of up to 127 characters and serverinfo of up to 255, and add their "proxy" key to it.
inline constexpr std::size_t kMaxHltvValueBytes = 126;
inline constexpr std::size_t kHltvProxyKeyBytes = 40;
inline constexpr std::size_t kMaxHltvServerinfoBytes = 255 - kHltvProxyKeyBytes;
inline constexpr int kMaxLevel = 255;
// One digit. A feature that needs a tenth version gets a new number.
inline constexpr int kMaxVersion = 9;

struct Feature {
    // Permanent, starting at 1. A number is never used again for another feature.
    int number;
    std::string_view name;
    int minVersion;
    int maxVersion;
    bool hltv;
    // Whether this feature decides how the server's fog looks.
    bool fog;
    // Only for our own server. The csextended module allows nothing by default.
    bool allowedByDefault;
    std::string_view summary;
    // Why it is not allowed by default, or empty.
    std::string_view reason;
};

struct FeatureTable {
    const Feature* data;
    std::size_t size;
};

// The features this build knows, from cse_feature_table.cpp.
FeatureTable Features();

struct Choice {
    // 0 when the feature is off.
    int version = 0;
    bool required = false;
};

struct Policy {
    int level = 0;
    // The feature with number n is at n - 1.
    std::vector<Choice> choices;
};

// Reads a policy such as "1,1!2": feature 1 allowed in version 1, feature 2 required in version 2. Accepts only what
// WritePolicy writes. Otherwise returns false and leaves the policy empty.
bool ParsePolicy(std::string_view text, Policy& policy);

std::string WritePolicy(const Policy& policy);

bool AllowsAnything(const Policy& policy);

// The choice for this feature number. Off when the policy does not reach it.
Choice ChoiceOf(const Policy& policy, int number);

// The version to use of a known feature, or 0 when it is not allowed or not in a version that this build supports.
int AllowedVersion(const Feature& feature, const Policy& policy, bool throughHltv);

// The command for one of our clients. Empty when nothing is allowed and there is no fog line.
std::string PolicyCommand(const Policy& policy, std::string_view fogLine);

// What HLTV viewers do without because serverinfo is too long. Each value includes the ones before it.
enum class HltvLoss { Nothing, Fog, Everything };

struct HltvCommand {
    // Empty when there is nothing to send, or no room for it. The proxy then keeps the ordinary serverinfo.
    std::string text;
    // What had to be left out because serverinfo is too long.
    bool withoutFog = false;
    bool withoutPolicy = false;

    HltvLoss Loss() const {
        if (withoutPolicy) {
            return HltvLoss::Everything;
        }
        return withoutFog ? HltvLoss::Fog : HltvLoss::Nothing;
    }
};

// The "fullserverinfo" command for an HLTV proxy, with the policy and the fog line added.
HltvCommand HltvServerinfoCommand(std::string_view serverinfo, const Policy& policy, std::string_view fogLine);

// The level of a client with this marker, at most kLevel. 0 when the marker is missing or malformed.
int ClientLevel(std::string_view marker);

int FormsVersion(int level);

// Why a client may not join while a feature is required, in at most 127 characters. Null for one of our clients. Takes
// its settings kClientKey and "*cseforms", which our clients sent before there was a marker.
const char* JoinRefusal(std::string_view marker, std::string_view formsMarker);

// Adds the marker to a copy of the player's settings. The capacity includes the final zero. While there is no room, it
// removes the largest setting that the server does not need, and names it in removedKeys. Returns false and leaves the
// settings as they were when the marker still does not fit.
bool FitClientMarker(std::string& userinfo, std::size_t capacity, std::vector<std::string>& removedKeys);

} // namespace cse::features
