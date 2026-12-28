// Every extended feature of this build. A feature belongs here only if it can affect play or needs server data.
// Servers and clients of different versions know a feature by its number, so a number never changes and is never used
// again, even after its feature is gone. The name appears in cse_features.json and in the client's cl_cse_<name>.
// tests/native/cse_features checks the table.
#include "cse_features.h"

namespace cse::features {

FeatureTable Features() {
    return {nullptr, 0};
}

} // namespace cse::features
