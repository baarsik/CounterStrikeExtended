#pragma once

// Publishes the extended features this server allows, from sv_cse_features, in the "cse" key of serverinfo.

// Registers sv_cse_features.
void SV_InitCsePolicy();

// For a new map: removes the key, which would otherwise outlive the map, and forgets the decision.
void SV_ClearCsePolicy();

// The first call after a clear decides for the whole map. A key that the csextended module has written stays.
void SV_PublishCsePolicy();
