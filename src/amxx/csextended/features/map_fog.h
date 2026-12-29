#ifndef CSEXTENDED_MAP_FOG_H
#define CSEXTENDED_MAP_FOG_H

#include "cse_fog.h"

#include <optional>
#include <vector>

// The game's own fog: the map's env_fog entities, and the Fog message that turns it on for every player.

// The fog of the map's first env_fog. Empty without one, and for one that a plugin has created: the game keeps the
// density to itself, so only the map's own text tells it.
std::optional<cse::fog::FlatFog> MapFog();

// The heights of the player spawns.
std::vector<float> SpawnOrigins();

// Removes every env_fog, so that the game sends no fog of its own.
void RemoveMapFog();

// Sends this fog to every player whose HUD starts from now on. Returns false when the game has no fog message.
bool SendFlatFog(const cse::fog::FlatFog& fog);

#endif
