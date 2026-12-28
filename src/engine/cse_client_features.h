#pragma once

#include <string_view>

// Decides which extended features this client uses on the current map.

// Registers cl_cse_<name> for every known feature, and the command cse_status.
void CL_InitCseFeatures();

// For a new connection or map: nothing is decided, so no feature is in use.
void CL_ResetCseFeatures();

// Single-player has no server to ask. Decides like CL_SetCseServerinfo.
void CL_AllowAllCseFeatures();

// The first call after a reset decides for the whole map. Later calls do nothing.
void CL_SetCseServerinfo(const char* info);

// The version in use, or 0 when the feature is not allowed or nothing is decided yet.
int CL_CseFeatureVersion(std::string_view name);
