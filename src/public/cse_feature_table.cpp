// Every extended feature of this build. A feature belongs here only if it can affect play or needs server data.
// Its name must not contain a word that the client's command filter blocks, such as "rate", or start with a prefix such
// as "r_": a client could then drop the server's whole serverinfo. MakePolicy refuses these names, and
// tests/native/cse_features checks the table.
#include "cse_features.h"

namespace cse::features {

FeatureTable Features() {
    return {nullptr, 0};
}

} // namespace cse::features
