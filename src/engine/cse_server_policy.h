#pragma once

#include <string>

// Tells players and HLTV which extended features this server allows, from sv_cse_features. The server's own serverinfo
// never contains the policy.

// Registers sv_cse_features.
void SV_InitCsePolicy();

// For a new map: forgets the policy.
void SV_ClearCsePolicy();

// The first call after a clear decides for the whole map. Until then there is no policy.
void SV_DecideCsePolicy();

// The command that brings the policy to a player who is joining. Empty for other clients than ours, and without a
// policy.
std::string SV_CsePolicyCommand(const char* userinfo);

// The "fullserverinfo" command for an HLTV proxy, with the policy added. Empty without a policy, or when it does not
// fit. The proxy then gets the ordinary one.
std::string SV_CseHltvServerinfoCommand();
