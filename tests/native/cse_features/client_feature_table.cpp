// The invented features of test_feature_table.cpp for the client test, and one whose first version is gone.
#include "cse_features.h"

#include <iterator>

namespace cse::features {
namespace {
constexpr Feature kFeatures[] = {
    {1, "example_smoke", 1, 2, true, false, true, "Test feature with two versions.", ""},
    {2, "example_fog", 1, 1, true, true, true, "Test feature that decides how fog looks.", ""},
    {3, "example_radar", 1, 1, false, false, false, "Test feature without HLTV support.",
     "It shows more than other players see."},
    {8, "example_sky", 2, 3, true, false, true, "Test feature that has dropped version 1.", ""},
};
}

FeatureTable Features() {
    return {kFeatures, std::size(kFeatures)};
}

} // namespace cse::features
