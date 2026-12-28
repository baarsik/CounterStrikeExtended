// The policy a server publishes about extended features, and how a client is recognized.
// Shared by the engine and the csextended module: standard library only.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cse::features {

inline constexpr int kLevel = 1;
inline constexpr char kPolicyKey[] = "cse";
inline constexpr char kClientKey[] = "*cse";
inline constexpr char kClientValue[] = "1";
inline constexpr std::size_t kMaxNameBytes = 15;
inline constexpr std::size_t kMaxPolicyBytes = 126; // A stock server refuses longer values.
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

// Reads a published value such as "1,pbr:2". Leaves the policy empty when the value is malformed.
bool ParsePolicy(std::string_view value, Policy& policy);

enum class PolicyResult { Unset, Published, Invalid, NoRoom };

// Turns an owner's setting such as "pbr:2, hdr:1" into the value to publish. usedBytes is the length of serverinfo
// without the policy key, and limit the longest length allowed. The value is empty when nothing is to be written.
// A name that the client's command filter blocks is malformed here, although ParsePolicy reads it.
PolicyResult MakePolicy(std::string_view setting, std::size_t usedBytes, std::size_t limit, std::string& value);

// Removes the policy from serverinfo, in place. The engine's Info_RemoveKey is not exact: it removes the first key that
// starts with the name, such as "cse_other", and then stops.
void RemovePolicyKey(char* info);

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
