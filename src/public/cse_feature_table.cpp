// Every extended feature of this build. A feature belongs here only if it can affect play or needs server data.
// Servers and clients of different versions know a feature by its number, so a number never changes and is never used
// again, even after its feature is gone. The name appears in cse_features.json and in the client's cl_cse_<name>.
// tests/native/cse_features checks the table.
#include "cse_features.h"

#include <iterator>

namespace cse::features {
namespace {
// Number, name, lowest and highest version, HLTV, decides how fog looks, allowed by default, summary, reason if not.
constexpr Feature kFeatures[] = {
    {1, "soft_smoke", 1, 1, true, false, true,
     "Smoke grenades fade out at walls and floors instead of ending in a hard edge.", ""},
};
}

FeatureTable Features() {
    return {kFeatures, std::size(kFeatures)};
}

} // namespace cse::features
