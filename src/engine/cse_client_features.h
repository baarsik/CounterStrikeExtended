#pragma once

#include "cse_features.h"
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

// The features that this client uses on this map, in the policy format and without required ones. Unlike
// CL_CseFeatureVersion it includes those that are left out only for now, by cl_effect_quality or because there is no
// fog.
cse::features::Policy CL_CseFeaturesInUse();

// Whether the player is on a server that has sent a valid policy. Not in demos, through HLTV or in single-player.
bool CL_IsOnCseServer();

// The fog line of this map, or null. Valid until the next reset.
const cse::fog::Fog* CL_CseFog();

// Whether the server has set fog that the player cannot turn off.
bool CL_IsCseFogLocked();

enum class Drawing {
    Full,
    // The renderer cannot draw the feature, but flat fog replaces it. The client stays even if it is required.
    Flat,
    // The renderer cannot draw the feature. The client leaves a server that requires it.
    None,
    // The same, but it could if the player turned antialiasing off.
    OnlyWithoutAntialiasing,
    // The renderer can draw the feature, but the player has chosen Low for cl_effect_quality, which leaves it out
    // unless the server requires it.
    OnlyHighQuality,
};

// Asked for the current map, with its fog or null. Without mayCreate this player does not get to see the feature. The
// check then creates nothing, and answers Full if it does not know yet.
using DrawingCheck = Drawing (*)(const cse::fog::Fog* fog, bool mayCreate);

// Whether cl_effect_quality changes how the renderer draws a feature. Also asked outside a game, when nobody may need
// the feature, so the answer should cost nothing.
using EffectQualityCheck = bool (*)();

// Sets what the renderer can draw of a feature of this build. Without a check it draws everything. Can be called
// before CL_InitCseFeatures. The check is first asked while the map loads, if this player gets to see the feature, so
// it can create what the renderer needs.
void CL_SetCseDrawingCheck(std::string_view feature, DrawingCheck check, EffectQualityCheck usesQuality = nullptr);

// Sets what tells whether the views have volumetric fog now. Without it they have flat fog.
void CL_SetCseFogCheck(bool (*isVolumetric)());

// Sets what prints the end of cse_status. Not called while nothing is decided.
void CL_SetCseStatusEnd(void (*print)());
