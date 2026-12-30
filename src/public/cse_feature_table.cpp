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
    {2, "volumetric_fog", 1, 1, true, true, true,
     "Fog takes its light from the sun and sky of the map. \"fog\" below decides whether there is any.", ""},
    {3, "ambient_occlusion", 1, 1, true, false, true,
     "Corners and the places where things touch get a soft shade.", ""},
    {4, "bloom", 1, 1, true, false, false, "Lamps and other very bright places get a gentle glow.",
     "a dark player beside a lamp can be easier or harder to see."},
};
}

FeatureTable Features() {
    return {kFeatures, std::size(kFeatures)};
}

} // namespace cse::features
