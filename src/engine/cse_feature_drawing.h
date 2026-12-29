#pragma once

// The renderer's side of the extended features: starts what draws them, and tells cse_client_features.h what the
// renderer can draw.

// Registers cl_effect_quality, and the answer for each feature that the renderer has to draw.
void CL_InitCseFeatureDrawing();

// Call it when an SDL_GPU renderer has started. Everything stops by itself before that renderer shuts down.
void CL_StartCseFeatureDrawing();

// From cl_effect_quality. False asks for the cheaper drawing.
bool CL_HighEffectQuality();
