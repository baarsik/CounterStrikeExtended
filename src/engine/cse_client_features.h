#pragma once

#include "cse_fog.h"

#include <string_view>

// Decides which extended features this client uses on the current map, and whether it can stay on the server.
// src/public/cse_client_features_api.h brings the result to the client library and the options page.

// Registers cl_cse_<name> for every known feature, and the command cse_status.
void CL_InitCseFeatures();

// For a new connection, map or demo: nothing is decided, so no feature is in use and there is no fog of the server.
void CL_ResetCseFeatures();

// The first of the next three calls after a reset decides for the whole map. Later calls do nothing.

// Single-player has no server to ask.
void CL_AllowAllCseFeatures();

// The policy and the fog line that a server sends to this client before serverinfo. The line can be empty.
void CL_SetCsePolicy(const char* text, const char* fogLine);

// The complete serverinfo. It contains a policy only through HLTV. Otherwise the server has none.
void CL_SetCseServerinfo(const char* info);

// Why this client cannot stay on the server, or null. Valid until the next reset.
const char* CL_CseLeaveReason();

// The version in use, or 0 when the feature is off for any reason or nothing is decided yet.
int CL_CseFeatureVersion(std::string_view name);

// Whether the server has set fog that the player cannot turn off.
bool CL_IsCseFogLocked();

enum class Drawing {
    Full,
    // The renderer cannot draw the feature, but flat fog replaces it. The client stays even if it is required.
    Flat,
    // The renderer cannot draw the feature. The client leaves a server that requires it.
    None,
};

// Asked for the current map, with its fog or null.
using DrawingCheck = Drawing (*)(const cse::fog::Fog* fog);

// Sets what the renderer can draw of a feature of this build. Without a check it draws everything. Can be called
// before CL_InitCseFeatures.
void CL_SetCseDrawingCheck(std::string_view feature, DrawingCheck check);
