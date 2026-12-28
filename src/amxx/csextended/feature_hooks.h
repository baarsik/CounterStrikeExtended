#ifndef CSEXTENDED_FEATURE_HOOKS_H
#define CSEXTENDED_FEATURE_HOOKS_H

#include "amxxmodule.h"

// Feature handlers that module.cpp dispatches to. Handlers registered through moduleconfig.h set the Metamod
// result themselves; the dispatchers keep the result of the last handler that sets one.

// Registers everything the module offers. attach.cpp calls it once the server is known to be ReHLDS.
void CseAttach();

void FeaturesAttach();
void FeaturesDetach();
void FeaturesServerActivate();
void FeaturesServerDeactivate();
void FeaturesStartFrame();
void FeaturesClientEnter(edict_t* entity);
void FeaturesClientLeave(edict_t* entity);

void StatsAttach();
void StatsServerActivate();
void StatsServerActivated();
void StatsServerDeactivate();
void StatsStartFrame();
void StatsClientEnter(edict_t* entity);
void StatsClientLeave(edict_t* entity);
void StatsCvarReply(const edict_t* entity, int request, const char* name, const char* value);
void StatsMessageBegin(int destination, int type, const float* origin, edict_t* entity);
void StatsMessageEnd();
void StatsWriteByte(int value);
void StatsWriteShort(int value);

void FormsAttach();
void FormsPluginsLoaded();
void FormsPluginsUnloading();
void FormsServerActivate();
void FormsServerDeactivate();
void FormsStartFrame();
void FormsClientEnter(edict_t* entity);
void FormsClientLeave(edict_t* entity);
void FormsClientCommand(edict_t* entity);

// Server HUD handlers never set a Metamod result.
void HudAttach();
void HudPluginsLoaded();
void HudPluginsUnloading();
void HudServerActivate();
void HudServerActivated();
void HudServerDeactivate();
void HudStartFrame();
void HudClientEnter(edict_t* entity);
void HudClientLeave(edict_t* entity);
// Returns true for the server HUD's own command, which the caller supersedes.
bool HudClientCommand(edict_t* entity);
void HudCvarReply(const edict_t* entity, int request, const char* name, const char* value);
void HudMessageBegin(int destination, int type, edict_t* entity);
void HudMessageEnd();
void HudWriteByte(int value);
void HudWriteShort(int value);
void HudWriteCoord(float value);
void HudWriteString(const char* text);

#endif
