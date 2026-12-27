#pragma once

#include "tracked_memory.h"

// The production headers that the message handlers use.
#include "server.h"
#include "bspfile.h"
#include "client.h"
#include "cmd.h"
#include "command_send_schedule.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "decals.h"
#include "delta.h"
#include "download_name_folding.h"
#include "draw.h"
#include "eiface.h"
#include "engine_edict.h"
#include "enginecallbacks.h"
#include "filesystem.h"
#include "gl_model.h"
#include "hashpak.h"
#include "host.h"
#include "info.h"
#include "inst_baseline.h"
#include "keys.h"
#include "mem.h"
#include "modinfo.h"
#include "net.h"
#include "pm_defs.h"
#include "pr_dlls.h"
#include "protocol.h"
#include "sys.h"
#include "tmessage.h"
#include "unicode_strtools.h"
#include "usermsg.h"
#include "world.h"
#include "zone.h"
#include "../common/checked_native_index.h"
#include "../common/in_buttons.h"
#include "../pm_shared/pm_movevars.h"

#include <cstddef>
#include <cstdint>

extern playermove_t g_svmove;

namespace stand_in {
constexpr int UpdateBackup = 64; // frames that the server keeps for each player

// Registers the commands that the message handlers accept from a player, and the descriptions of the structures.
void PrepareOnce(const char* deltaTable);

// Clears the times that some commands keep, so that every input starts equally.
void ResetTimes();

// A map with a few entities, resources and files to check.
void StartMap(int maximumClients, bool cheats);

// A player who has just reached the server and one who is in the game.
void ConnectPlayer(int index);
void SpawnPlayer(int index);

void LinkEntity(edict_t* entity);
}
