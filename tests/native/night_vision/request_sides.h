#pragma once

// The two sides of a request for night vision: the client library and the engine, both as they are.

#include "interface.h"

namespace night_vision_requests {

void StartClient(CreateInterfaceFn factory);
void SetStyle(float value);
// The client then watches HLTV, where the game shows no night vision.
void SetHltv(bool on);
// The message of the server. It also sends it to a spectator who looks through the eyes of a player.
void ReceiveToggle(bool on);
// Draws the head-up display. Returns how many overlays of the Classic style that was.
int DrawHud();

void StartEngine();
void* EngineFactory(const char* name, int* result);
void NextFrame();
void SetMainView(bool isMain);
// Whether the renderer can draw the phosphor styles.
void SetRendererWorks(bool works);
// Draws the end of a view. Returns whether the engine has drawn night vision.
bool DrawEndOfView();

} // namespace night_vision_requests
