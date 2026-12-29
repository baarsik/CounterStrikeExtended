#pragma once

#include <string>

// Which extended features this server allows or requires, and its fog, from cse_features.json. Only for games of
// Counter-Strike and Condition Zero with more than one player slot. The server's own serverinfo contains nothing of it.

struct client_s;

// Registers the command cse_feature_list.
void SV_InitCsePolicy();

// For a new map: forgets the decision.
void SV_ClearCsePolicy();

// Reads the file, decides for the whole map and gives the map its fog for other clients than ours. Call it once per map
// when all entities are loaded and before the game library's ServerActivate: that fills the table in which the library
// looks for env_fog when a player joins.
void SV_DecideCsePolicy();

// Why this client may not join, or null. Bots, HLTV proxies and the host of a hosted game always may.
const char* SV_CseRefusal(const client_s& client);

// The command that brings the policy and the fog line to a player who is joining. Empty for other clients than ours,
// and when there is nothing to send.
std::string SV_CsePolicyCommand(const char* userinfo);

// The "fullserverinfo" command for an HLTV proxy, with the policy and the fog line added. Empty when there is nothing
// to add or no room for it. The proxy then gets the ordinary one.
std::string SV_CseHltvServerinfoCommand();
