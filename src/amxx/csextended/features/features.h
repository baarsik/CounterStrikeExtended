#ifndef CSEXTENDED_FEATURES_H
#define CSEXTENDED_FEATURES_H

#include "cse_features.h"

#include "amxxmodule.h"

// What the features tell the other parts of the module.

// The choice for this map. Null until it has been made.
const cse::features::Policy* FeaturesPolicy();

// Whether the player's client reports an extension level. Bots and HLTV proxies do not count.
bool IsOurClient(edict_t* player);

// Reports an error and returns false when a plugin passes fewer arguments.
bool HasArguments(AMX* amx, const cell* params, int count);

// The feature with the name in this argument. Null for a name that this build does not know.
const cse::features::Feature* FeatureArgument(AMX* amx, cell address);

#endif
