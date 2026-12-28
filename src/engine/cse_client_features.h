#pragma once

#include <string_view>

// Decides which extended features this client uses on the current map.

// Registers cl_cse_<name> for every known feature, and the command cse_status.
void CL_InitCseFeatures();

// For a new connection or map: nothing is decided, so no feature is in use.
void CL_ResetCseFeatures();

// The first of the next three calls after a reset decides for the whole map. Later calls do nothing.

// Single-player has no server to ask.
void CL_AllowAllCseFeatures();

// The policy that a server sends to this client before serverinfo.
void CL_SetCsePolicy(const char* text);

// The complete serverinfo. It contains a policy only through HLTV. Otherwise the server has none.
void CL_SetCseServerinfo(const char* info);

// The version in use, or 0 when the feature is not allowed or nothing is decided yet.
int CL_CseFeatureVersion(std::string_view name);
